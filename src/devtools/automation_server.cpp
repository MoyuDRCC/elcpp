// 跨进程 / AI Agent 自动化服务端实现：
// - 强制 LocalPipe（Windows \\.\pipe\... / Linux Unix Socket），拒绝 TCP 暴露
// - NDJSON 协议：windows / tree / act / input / capture / idle
// - 单调不复用 @eN 短引用 + 取消令牌防退出死锁 + 隐藏/最小化窗口主动结清状态
#include "el/devtools/automation.h"

#ifdef EL_ENABLE_AUTOMATION

#include "el/core/composer.h"
#include "el/core/input.h"
#include "el/core/log.h"
#include "el/plat/platform.h"
#include "el/sys/ipc.h"
#include "json.h"
#include "utf.h"

#include "../core/debug_bridge.h"
#include "../core/runtime.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace el::devtools {

namespace {

namespace dbg = el::detail::debug;

// 将用户提供的管道名规范化为本机 LocalPipe 路径；显式拒绝 tcp:// 或 host:port 形式
std::wstring normalizeLocalPipePath(const std::string& rawUtf8) {
    if (rawUtf8.empty()) return {};
    if (rawUtf8.find("://") != std::string::npos) return {};
#ifdef _WIN32
    if (rawUtf8.rfind("\\\\.\\pipe\\", 0) == 0) {
        return el::detail::utf8ToWide(rawUtf8);
    }
    if (rawUtf8.find(':') != std::string::npos) return {};
    return el::detail::utf8ToWide("\\\\.\\pipe\\" + rawUtf8);
#else
    if (rawUtf8[0] == '/') return el::detail::utf8ToWide(rawUtf8);
    if (rawUtf8.find(':') != std::string::npos) return {};
    return el::detail::utf8ToWide("/tmp/elcpp-" + rawUtf8 + ".sock");
#endif
}

std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    out.push_back('"');
    for (unsigned char ch : s) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", ch);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string jsonEscapeW(std::wstring_view ws) {
    return jsonEscape(el::detail::wideToUtf8(ws));
}

std::string formatStatsJson(const el::FrameWorkStats& st) {
    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "{\"nodeBytes\":%zu,\"composeRuns\":%llu,\"memoSkips\":%llu,\"layoutRuns\":%llu,"
                  "\"partialPaintFrames\":%llu,\"fullPaintFrames\":%llu,\"framesRendered\":%llu,"
                  "\"nodesCreated\":%llu,\"nodesDestroyed\":%llu}",
                  el::detail::nodeByteSize(),
                  static_cast<unsigned long long>(st.composeRuns),
                  static_cast<unsigned long long>(st.memoSkips),
                  static_cast<unsigned long long>(st.layoutRuns),
                  static_cast<unsigned long long>(st.partialPaintFrames),
                  static_cast<unsigned long long>(st.fullPaintFrames),
                  static_cast<unsigned long long>(st.framesRendered),
                  static_cast<unsigned long long>(st.nodesCreated),
                  static_cast<unsigned long long>(st.nodesDestroyed));
    return buf;
}

int parseKeyNameToVk(const std::string& name) {
    if (name.size() == 1) {
        const unsigned char c = static_cast<unsigned char>(name[0]);
        if (c >= 'a' && c <= 'z') return c - 'a' + 'A';
        return c;
    }
    if (name == "Enter" || name == "Return") return el::Key::kEnter;
    if (name == "Escape" || name == "Esc") return el::Key::kEscape;
    if (name == "Tab") return el::Key::kTab;
    if (name == "Backspace") return el::Key::kBack;
    if (name == "Delete") return el::Key::kDelete;
    if (name == "Space") return el::Key::kSpace;
    if (name == "Left") return el::Key::kLeft;
    if (name == "Right") return el::Key::kRight;
    if (name == "Up") return el::Key::kUp;
    if (name == "Down") return el::Key::kDown;
    if (name == "Home") return el::Key::kHome;
    if (name == "End") return el::Key::kEnd;
    if (name == "PageUp") return el::Key::kPageUp;
    if (name == "PageDown") return el::Key::kPageDown;
    if (name == "F12") return el::Key::kF12;
    if (name == "F9") return el::Key::kF9;
    return std::atoi(name.c_str());
}

}  // namespace

struct AutomationServer::Impl {
    struct RefTarget {
        int windowId = 0;
        uint32_t a11yId = 0;
        el::Rect bounds{};
    };

    struct ClientConn {
        std::unique_ptr<el::sys::ByteStream> stream;
        std::string recvBuf;
        std::atomic<bool> closed{ false };
    };

    UiPostFn postToUi;
    std::unique_ptr<el::sys::ByteStreamServer> server;
    std::shared_ptr<std::atomic<bool>> cancelFlag = std::make_shared<std::atomic<bool>>(false);
    std::mutex cancelMu;
    std::condition_variable cancelCv;

    std::mutex clientsMu;
    std::vector<std::shared_ptr<ClientConn>> clients;

    // 会话单调递增短引用表（@e1, @e2, ...），永不复用历史编号，杜绝陈旧引用误点
    std::mutex refsMu;
    uint64_t nextRefId = 1;
    std::unordered_map<std::string, RefTarget> refs;

    // 同步投递到 UI 线程执行并等待结果：
    // - 投递闭包仅持有共享取消标志与 WaitState，绝不捕获裸 this；
    // - 超时或退场时若 UI 尚未进入 task 则置 abandoned 令其安全跳过，若正在执行则短暂等待完成，杜绝栈引用悬空。
    bool runOnUiSync(std::function<void()> fn, int timeoutMs = 4000) {
        if (cancelFlag->load(std::memory_order_acquire) || !postToUi) return false;
        struct WaitState {
            std::mutex mu;
            std::condition_variable cv;
            bool running = false;
            bool done = false;
            bool abandoned = false;
        };
        auto st = std::make_shared<WaitState>();
        auto cancel = cancelFlag;
        postToUi([st, cancel, task = std::move(fn)]() mutable {
            {
                std::lock_guard<std::mutex> lock(st->mu);
                if (st->abandoned || cancel->load(std::memory_order_acquire)) {
                    st->done = true;
                    st->cv.notify_all();
                    return;
                }
                st->running = true;
            }
            task();
            {
                std::lock_guard<std::mutex> lock(st->mu);
                st->running = false;
                st->done = true;
            }
            st->cv.notify_all();
        });

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        std::unique_lock<std::mutex> lock(st->mu);
        while (!st->done) {
            if (cancel->load(std::memory_order_acquire) || std::chrono::steady_clock::now() >= deadline) {
                st->abandoned = true;
                if (st->running) {
                    st->cv.wait(lock, [&] { return st->done; });
                }
                return st->done && !cancel->load(std::memory_order_acquire);
            }
            st->cv.wait_until(lock, std::min(deadline, std::chrono::steady_clock::now() +
                                                           std::chrono::milliseconds(40)),
                              [&] { return st->done; });
        }
        return !cancel->load(std::memory_order_acquire);
    }

    std::string makeError(int64_t reqId, const char* msg) {
        return "{\"id\":" + std::to_string(reqId) + ",\"ok\":false,\"error\":" + jsonEscape(msg) + "}\n";
    }

    std::string handleWindows(int64_t reqId) {
        std::string payload;
        const bool ok = runOnUiSync([&] {
            const auto wins = dbg::listWindows();
            payload = "[";
            for (size_t i = 0; i < wins.size(); ++i) {
                const auto& w = wins[i];
                if (i > 0) payload += ",";
                char buf[256];
                std::snprintf(buf, sizeof(buf),
                              "{\"id\":%d,\"width\":%.1f,\"height\":%.1f,\"dpi\":%.1f,\"visible\":%s,\"active\":%s,\"stats\":",
                              w.windowId, w.size.w, w.size.h, w.dpi,
                              w.visible ? "true" : "false", w.active ? "true" : "false");
                payload += buf;
                payload += w.view ? formatStatsJson(w.view->workStats()) : "{}";
                payload += "}";
            }
            payload += "]";
        });
        if (!ok) return makeError(reqId, "ui_cancelled_or_timeout");
        return "{\"id\":" + std::to_string(reqId) + ",\"ok\":true,\"windows\":" + payload + "}\n";
    }

    std::string handleTree(int64_t reqId, int windowId) {
        std::string nodesJson;
        int resolvedWinId = windowId;
        bool found = false;
        const bool ok = runOnUiSync([&] {
            el::detail::View* view = dbg::findViewByWindowId(windowId);
            if (!view) return;
            found = true;
            resolvedWinId = view->windowOrNull() ? view->windowOrNull()->id() : 0;
            dbg::settleHiddenView(*view);

            std::vector<el::A11yNode> a11y;
            view->collectA11y(a11y);

            std::lock_guard<std::mutex> rlock(refsMu);
            if (refs.size() > 8192) refs.clear();
            nodesJson = "[";
            for (size_t i = 0; i < a11y.size(); ++i) {
                const auto& n = a11y[i];
                const std::string ref = "@e" + std::to_string(nextRefId++);
                refs[ref] = RefTarget{ resolvedWinId, n.id, n.bounds };
                if (i > 0) nodesJson += ",";
                const uint32_t parentA11yId =
                    (n.parent >= 0 && static_cast<size_t>(n.parent) < a11y.size()) ? a11y[n.parent].id : 0u;
                char head[256];
                std::snprintf(head, sizeof(head),
                              "{\"ref\":\"%s\",\"a11yId\":%u,\"parentId\":%u,\"role\":\"%s\","
                              "\"rect\":[%.1f,%.1f,%.1f,%.1f],\"enabled\":%s,\"focused\":%s,"
                              "\"checked\":%s,\"selected\":%s,\"expanded\":%s,\"name\":",
                              ref.c_str(), n.id, parentA11yId, dbg::roleName(n.role),
                              n.bounds.x, n.bounds.y, n.bounds.w, n.bounds.h,
                              n.disabled ? "false" : "true",
                              n.focused ? "true" : "false",
                              n.checked ? "true" : "false",
                              n.selected ? "true" : "false",
                              n.expanded ? "true" : "false");
                nodesJson += head;
                nodesJson += jsonEscapeW(n.label);
                nodesJson += ",\"value\":";
                nodesJson += jsonEscapeW(n.value);
                nodesJson += "}";
            }
            nodesJson += "]";
        });
        if (!ok) return makeError(reqId, "ui_cancelled_or_timeout");
        if (!found) return makeError(reqId, "window_not_found");
        return "{\"id\":" + std::to_string(reqId) + ",\"ok\":true,\"window\":" +
               std::to_string(resolvedWinId) + ",\"nodes\":" + nodesJson + "}\n";
    }

    std::string handleAct(int64_t reqId, const el::detail::JsonValue& req) {
        int windowId = static_cast<int>(req.field("window") ? req.field("window")->asNumber(0) : 0);
        uint32_t a11yId = static_cast<uint32_t>(req.field("a11yId") ? req.field("a11yId")->asNumber(0) : 0);
        el::Rect fallbackBounds{};
        if (const auto* rf = req.field("ref"); rf && rf->asString()) {
            std::lock_guard<std::mutex> rlock(refsMu);
            auto it = refs.find(*rf->asString());
            if (it == refs.end()) return makeError(reqId, "unknown_ref");
            if (windowId <= 0) windowId = it->second.windowId;
            a11yId = it->second.a11yId;
            fallbackBounds = it->second.bounds;
        }
        const std::string action = (req.field("action") && req.field("action")->asString())
                                       ? *req.field("action")->asString()
                                       : "click";
        const std::string valUtf8 = (req.field("value") && req.field("value")->asString())
                                        ? *req.field("value")->asString()
                                        : "";
        const double numVal = req.field("numValue")
                                  ? req.field("numValue")->asNumber(0.0)
                                  : (!valUtf8.empty() ? std::strtod(valUtf8.c_str(), nullptr) : 0.0);

        bool acted = false;
        std::string errMsg;
        const bool ok = runOnUiSync([&] {
            el::detail::View* view = dbg::findViewByWindowId(windowId);
            if (!view) {
                errMsg = "window_not_found";
                return;
            }
            el::detail::ViewScope scope(*view);
            if (action == "invoke") {
                acted = view->invokeA11y(a11yId);
            } else if (action == "click") {
                acted = view->invokeA11y(a11yId);
                if (!acted) {
                    // 无显式 invoke 语义时，按节点当前中心点派发真实指针按下/抬起
                    el::Rect b = fallbackBounds;
                    if (el::detail::Node* n = view->findStableNode(a11yId)) {
                        if (!n->abs.empty()) b = n->abs;
                    }
                    if (!b.empty()) {
                        const el::Point pt = b.center();
                        el::InputEvent mv{};
                        mv.type = el::InputType::PointerMove;
                        mv.pos = pt;
                        view->onInput(mv);
                        el::InputEvent dn{};
                        dn.type = el::InputType::PointerDown;
                        dn.pos = pt;
                        dn.button = 0;
                        view->onInput(dn);
                        el::InputEvent up{};
                        up.type = el::InputType::PointerUp;
                        up.pos = pt;
                        up.button = 0;
                        view->onInput(up);
                        acted = true;
                    }
                }
            } else if (action == "focus") {
                acted = view->setA11yFocus(a11yId);
            } else if (action == "setValue") {
                const std::wstring wv = el::detail::utf8ToWide(valUtf8);
                acted = view->setA11yValue(a11yId, wv.c_str());
            } else if (action == "select") {
                acted = view->selectA11y(a11yId);
            } else if (action == "expand") {
                acted = view->toggleExpandA11y(a11yId);
            } else if (action == "range") {
                acted = view->setA11yRangeValue(a11yId, numVal);
            } else {
                errMsg = "unsupported_action";
            }
            if (!acted && errMsg.empty()) errMsg = "action_failed";
        });
        if (!ok) return makeError(reqId, "ui_cancelled_or_timeout");
        if (!acted) return makeError(reqId, errMsg.c_str());
        return "{\"id\":" + std::to_string(reqId) + ",\"ok\":true}\n";
    }

    std::string handleInput(int64_t reqId, const el::detail::JsonValue& req) {
        const int windowId = static_cast<int>(req.field("window") ? req.field("window")->asNumber(0) : 0);
        const std::string kind = (req.field("kind") && req.field("kind")->asString())
                                     ? *req.field("kind")->asString()
                                     : "";
        const float x = static_cast<float>(req.field("x") ? req.field("x")->asNumber(0.0) : 0.0);
        const float y = static_cast<float>(req.field("y") ? req.field("y")->asNumber(0.0) : 0.0);
        const int button = static_cast<int>(req.field("button") ? req.field("button")->asNumber(0.0) : 0.0);
        const float wheelY = static_cast<float>(req.field("wheelY") ? req.field("wheelY")->asNumber(0.0) : 0.0);
        const std::string keyName = (req.field("key") && req.field("key")->asString())
                                        ? *req.field("key")->asString()
                                        : "";
        const std::string textUtf8 = (req.field("text") && req.field("text")->asString())
                                         ? *req.field("text")->asString()
                                         : "";
        const bool ctrl = req.field("ctrl") && req.field("ctrl")->asBool(false);
        const bool shift = req.field("shift") && req.field("shift")->asBool(false);
        const bool alt = req.field("alt") && req.field("alt")->asBool(false);
        if (kind != "click" && kind != "move" && kind != "wheel" && kind != "key" && kind != "char") {
            return makeError(reqId, "unsupported_input_kind");
        }

        bool found = false;
        const bool ok = runOnUiSync([&] {
            el::detail::View* view = dbg::findViewByWindowId(windowId);
            if (!view) return;
            found = true;
            el::detail::ViewScope scope(*view);
            if (kind == "click") {
                el::InputEvent mv{};
                mv.type = el::InputType::PointerMove;
                mv.pos = { x, y };
                view->onInput(mv);
                el::InputEvent dn{};
                dn.type = el::InputType::PointerDown;
                dn.pos = { x, y };
                dn.button = button;
                dn.ctrl = ctrl;
                dn.shift = shift;
                dn.alt = alt;
                view->onInput(dn);
                el::InputEvent up = dn;
                up.type = el::InputType::PointerUp;
                view->onInput(up);
            } else if (kind == "move") {
                el::InputEvent mv{};
                mv.type = el::InputType::PointerMove;
                mv.pos = { x, y };
                view->onInput(mv);
            } else if (kind == "wheel") {
                el::InputEvent wh{};
                wh.type = el::InputType::Wheel;
                wh.pos = { x, y };
                wh.wheel = wheelY;
                wh.ctrl = ctrl;
                wh.shift = shift;
                wh.alt = alt;
                view->onInput(wh);
            } else if (kind == "key") {
                const int vk = parseKeyNameToVk(keyName);
                el::InputEvent kd{};
                kd.type = el::InputType::KeyDown;
                kd.vk = vk;
                kd.ctrl = ctrl;
                kd.shift = shift;
                kd.alt = alt;
                view->onInput(kd);
                el::InputEvent ku = kd;
                ku.type = el::InputType::KeyUp;
                view->onInput(ku);
            } else if (kind == "char") {
                const std::wstring ws = el::detail::utf8ToWide(textUtf8);
                for (wchar_t ch : ws) {
                    el::InputEvent ce{};
                    ce.type = el::InputType::Char;
                    ce.ch = static_cast<uint32_t>(ch);
                    view->onInput(ce);
                }
            }
        });
        if (!ok) return makeError(reqId, "ui_cancelled_or_timeout");
        if (!found) return makeError(reqId, "window_not_found");
        return "{\"id\":" + std::to_string(reqId) + ",\"ok\":true}\n";
    }

    std::string handleCapture(int64_t reqId, const el::detail::JsonValue& req) {
        const int windowId = static_cast<int>(req.field("window") ? req.field("window")->asNumber(0) : 0);
        const std::string path = (req.field("path") && req.field("path")->asString())
                                     ? *req.field("path")->asString()
                                     : "";
        if (path.empty()) return makeError(reqId, "missing_path");
        bool saved = false;
        std::string errMsg;
        const bool ok = runOnUiSync([&] {
            el::detail::View* view = dbg::findViewByWindowId(windowId);
            if (!view) {
                errMsg = "window_not_found";
                return;
            }
            saved = view->surface().saveSnapshotPng(path);
            if (!saved) errMsg = "capture_unsupported_or_failed";
        });
        if (!ok) return makeError(reqId, "ui_cancelled_or_timeout");
        if (!saved) return makeError(reqId, errMsg.c_str());
        return "{\"id\":" + std::to_string(reqId) + ",\"ok\":true,\"path\":" + jsonEscape(path) + "}\n";
    }

    std::string handleIdle(int64_t reqId, const el::detail::JsonValue& req) {
        const int windowId = static_cast<int>(req.field("window") ? req.field("window")->asNumber(0) : 0);
        const int timeoutMs = std::clamp(
            static_cast<int>(req.field("timeoutMs") ? req.field("timeoutMs")->asNumber(3000.0) : 3000.0),
            50, 15000);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);

        std::string statsJson = "{}";
        bool settled = false;
        int quietPolls = 0;

        while (!cancelFlag->load(std::memory_order_acquire)) {
            bool idleNow = false;
            bool found = false;
            const bool ok = runOnUiSync([&] {
                el::detail::View* view = dbg::findViewByWindowId(windowId);
                if (!view) return;
                found = true;
                // 最小化/隐藏窗口不会收到系统绘制信号，主动结清一次 compose+layout 避免无限阻塞
                dbg::settleHiddenView(*view);
                idleNow = dbg::isViewIdle(*view);
                statsJson = formatStatsJson(view->workStats());
            }, 1000);
            if (!ok) return makeError(reqId, "ui_cancelled_or_timeout");
            if (!found) return makeError(reqId, "window_not_found");
            if (idleNow) {
                if (++quietPolls >= 2) {
                    settled = true;
                    break;
                }
            } else {
                quietPolls = 0;
            }
            if (std::chrono::steady_clock::now() >= deadline) break;
            std::unique_lock<std::mutex> lock(cancelMu);
            cancelCv.wait_for(lock, std::chrono::milliseconds(25), [&] {
                return cancelFlag->load(std::memory_order_acquire);
            });
        }
        return "{\"id\":" + std::to_string(reqId) + ",\"ok\":true,\"settled\":" +
               (settled ? "true" : "false") + ",\"stats\":" + statsJson + "}\n";
    }

    std::string dispatchLine(const std::string& line) {
        el::detail::JsonValue req;
        std::string parseErr;
        if (!el::detail::parseJson(line, &req, &parseErr) || req.type != el::detail::JsonValue::Type::Object) {
            return makeError(0, "invalid_json");
        }
        const int64_t reqId = static_cast<int64_t>(req.field("id") ? req.field("id")->asNumber(0) : 0);
        const auto* cmdVal = req.field("cmd");
        if (!cmdVal || !cmdVal->asString()) return makeError(reqId, "missing_cmd");
        const std::string& cmd = *cmdVal->asString();
        const int windowId = static_cast<int>(req.field("window") ? req.field("window")->asNumber(0) : 0);

        if (cmd == "windows") return handleWindows(reqId);
        if (cmd == "tree") return handleTree(reqId, windowId);
        if (cmd == "act") return handleAct(reqId, req);
        if (cmd == "input") return handleInput(reqId, req);
        if (cmd == "capture") return handleCapture(reqId, req);
        if (cmd == "idle") return handleIdle(reqId, req);
        return makeError(reqId, "unknown_cmd");
    }

    void pruneClosedClients() {
        std::vector<std::shared_ptr<ClientConn>> dead;
        {
            std::lock_guard<std::mutex> lock(clientsMu);
            auto it = std::remove_if(clients.begin(), clients.end(), [&](const std::shared_ptr<ClientConn>& c) {
                if (c->closed.load(std::memory_order_acquire)) {
                    dead.push_back(c);
                    return true;
                }
                return false;
            });
            clients.erase(it, clients.end());
        }
        for (auto& d : dead) {
            if (d->stream) d->stream->close();
        }
    }

    void onAcceptClient(std::unique_ptr<el::sys::ByteStream> stream) {
        if (!stream || cancelFlag->load(std::memory_order_acquire)) return;
        pruneClosedClients();
        auto conn = std::make_shared<ClientConn>();
        conn->stream = std::move(stream);
        std::weak_ptr<ClientConn> weakConn = conn;
        conn->stream->setOnData([this, weakConn](std::string_view chunk) {
            auto c = weakConn.lock();
            if (!c || cancelFlag->load(std::memory_order_acquire)) return;
            c->recvBuf.append(chunk.data(), chunk.size());
            if (c->recvBuf.size() > 4u * 1024u * 1024u) {
                c->recvBuf.clear();
                return;
            }
            size_t nl = 0;
            while ((nl = c->recvBuf.find('\n')) != std::string::npos) {
                std::string line = c->recvBuf.substr(0, nl);
                c->recvBuf.erase(0, nl + 1);
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                if (line.empty()) continue;
                const std::string reply = dispatchLine(line);
                if (c->stream && c->stream->isOpen()) c->stream->write(reply);
            }
        });
        conn->stream->setOnClose([weakConn]() {
            if (auto c = weakConn.lock()) {
                c->closed.store(true, std::memory_order_release);
            }
        });
        std::lock_guard<std::mutex> lock(clientsMu);
        clients.push_back(std::move(conn));
    }
};

AutomationServer::AutomationServer() : impl_(std::make_unique<Impl>()) {}
AutomationServer::~AutomationServer() { stop(); }

bool AutomationServer::startFromEnv(UiPostFn postToUi) {
    const char* env = std::getenv("EL_AUTOMATION_PIPE");
    if (!env || !*env) return false;
    return start(env, std::move(postToUi));
}

bool AutomationServer::start(const std::string& pipeNameUtf8, UiPostFn postToUi) {
    stop();
    const std::wstring pipePath = normalizeLocalPipePath(pipeNameUtf8);
    if (pipePath.empty()) {
        el::logMessage(el::LogLevel::Warn, "auto ", "rejected non-local automation pipe: %s", pipeNameUtf8.c_str());
        return false;
    }
    impl_->cancelFlag->store(false, std::memory_order_release);
    impl_->postToUi = std::move(postToUi);

    el::sys::IpcEndpoint ep;
    ep.kind = el::sys::IpcEndpoint::Kind::LocalPipe;
    ep.pipePath = pipePath;
    auto srv = el::sys::ByteStreamServer::listen(ep);
    if (!srv) {
        el::logMessage(el::LogLevel::Warn, "auto ", "failed to listen automation pipe: %s", pipeNameUtf8.c_str());
        return false;
    }
    srv->setOnAccept([this](std::unique_ptr<el::sys::ByteStream> s) {
        impl_->onAcceptClient(std::move(s));
    });
    impl_->server = std::move(srv);
    el::logMessage(el::LogLevel::Info, "auto ", "automation pipe listening: %s", pipeNameUtf8.c_str());
    return true;
}

void AutomationServer::stop() {
    if (!impl_) return;
    impl_->cancelFlag->store(true, std::memory_order_release);
    impl_->cancelCv.notify_all();
    if (impl_->server) {
        impl_->server->close();
        impl_->server.reset();
    }
    std::vector<std::shared_ptr<Impl::ClientConn>> all;
    {
        std::lock_guard<std::mutex> lock(impl_->clientsMu);
        all.swap(impl_->clients);
    }
    for (auto& c : all) {
        c->closed.store(true, std::memory_order_release);
        if (c->stream) c->stream->close();
    }
    impl_->postToUi = nullptr;
}

bool AutomationServer::isRunning() const {
    return impl_ && impl_->server && impl_->server->isListening();
}

}  // namespace el::devtools

#endif  // EL_ENABLE_AUTOMATION
