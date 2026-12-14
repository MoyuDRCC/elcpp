// 轻量 AI Agent 自动化客户端 CLI（el_auto）：
// 仅通过本机 LocalPipe 连接目标 elcpp 进程，提供行式 @eN 语义快照、交互执行、--settle 增量 diff 与截图。
#include "el/sys/ipc.h"
#include "json.h"
#include "utf.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

std::wstring normalizePipe(const std::string& raw) {
    if (raw.empty() || raw.find("://") != std::string::npos) return {};
#ifdef _WIN32
    if (raw.rfind("\\\\.\\pipe\\", 0) == 0) return el::detail::utf8ToWide(raw);
    return el::detail::utf8ToWide("\\\\.\\pipe\\" + raw);
#else
    if (raw[0] == '/') return el::detail::utf8ToWide(raw);
    return el::detail::utf8ToWide("/tmp/elcpp-" + raw + ".sock");
#endif
}

std::string jsonEscape(std::string_view s) {
    std::string out = "\"";
    for (unsigned char ch : s) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(static_cast<char>(ch)); break;
        }
    }
    out.push_back('"');
    return out;
}

class PipeClient {
public:
    bool connect(const std::wstring& pipePath, int timeoutMs = 3000) {
        el::sys::IpcEndpoint ep;
        ep.kind = el::sys::IpcEndpoint::Kind::LocalPipe;
        ep.pipePath = pipePath;
        stream_ = el::sys::ByteStream::connect(ep, timeoutMs);
        if (!stream_) return false;
        stream_->setOnData([this](std::string_view chunk) {
            std::lock_guard<std::mutex> lock(mu_);
            buf_.append(chunk.data(), chunk.size());
            cv_.notify_all();
        });
        stream_->setOnClose([this]() {
            std::lock_guard<std::mutex> lock(mu_);
            closed_ = true;
            cv_.notify_all();
        });
        return true;
    }

    ~PipeClient() {
        if (stream_) stream_->close();
    }

    bool request(const std::string& reqJsonLine, el::detail::JsonValue* out, int timeoutMs = 5000) {
        if (!stream_ || !stream_->isOpen()) return false;
        std::string wire = reqJsonLine;
        if (wire.empty() || wire.back() != '\n') wire.push_back('\n');
        if (!stream_->write(wire)) return false;

        std::string line;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        {
            std::unique_lock<std::mutex> lock(mu_);
            for (;;) {
                const size_t nl = buf_.find('\n');
                if (nl != std::string::npos) {
                    line = buf_.substr(0, nl);
                    buf_.erase(0, nl + 1);
                    break;
                }
                if (closed_) return false;
                if (cv_.wait_until(lock, deadline) == std::cv_status::timeout) return false;
            }
        }
        std::string err;
        return el::detail::parseJson(line, out, &err);
    }

private:
    std::unique_ptr<el::sys::ByteStream> stream_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::string buf_;
    bool closed_ = false;
};

struct FlatNode {
    uint32_t a11yId = 0;
    std::string ref;
    std::string role;
    std::string name;
    std::string value;
    bool focused = false;
    bool checked = false;
    bool selected = false;
    bool expanded = false;
    bool enabled = true;

    std::string summaryLine() const {
        std::string out = ref + " [" + role + "]";
        if (!name.empty()) out += " \"" + name + "\"";
        if (!value.empty()) out += " val=\"" + value + "\"";
        if (focused) out += " *focused";
        if (checked) out += " *checked";
        if (selected) out += " *selected";
        if (expanded) out += " *expanded";
        if (!enabled) out += " *disabled";
        return out;
    }

    std::string semanticSignature() const {
        return role + "|" + name + "|" + value + "|" +
               (focused ? "F" : "") + (checked ? "C" : "") +
               (selected ? "S" : "") + (expanded ? "E" : "") +
               (enabled ? "1" : "0");
    }
};

std::vector<FlatNode> parseNodes(const el::detail::JsonValue& resp) {
    std::vector<FlatNode> out;
    const auto* arr = resp.field("nodes") ? resp.field("nodes")->asArray() : nullptr;
    if (!arr) return out;
    for (const auto& item : *arr) {
        FlatNode n;
        n.a11yId = static_cast<uint32_t>(item.field("a11yId") ? item.field("a11yId")->asNumber(0) : 0);
        if (const auto* s = item.field("ref") ? item.field("ref")->asString() : nullptr) n.ref = *s;
        if (const auto* s = item.field("role") ? item.field("role")->asString() : nullptr) n.role = *s;
        if (const auto* s = item.field("name") ? item.field("name")->asString() : nullptr) n.name = *s;
        if (const auto* s = item.field("value") ? item.field("value")->asString() : nullptr) n.value = *s;
        n.focused = item.field("focused") && item.field("focused")->asBool(false);
        n.checked = item.field("checked") && item.field("checked")->asBool(false);
        n.selected = item.field("selected") && item.field("selected")->asBool(false);
        n.expanded = item.field("expanded") && item.field("expanded")->asBool(false);
        n.enabled = !item.field("enabled") || item.field("enabled")->asBool(true);
        out.push_back(std::move(n));
    }
    return out;
}

void printSemanticDiff(const std::vector<FlatNode>& before, const std::vector<FlatNode>& after) {
    std::unordered_map<uint32_t, const FlatNode*> oldMap;
    std::unordered_map<uint32_t, const FlatNode*> newMap;
    for (const auto& n : before) oldMap[n.a11yId] = &n;
    for (const auto& n : after) newMap[n.a11yId] = &n;

    int added = 0, removed = 0, changed = 0;
    for (const auto& n : before) {
        if (newMap.find(n.a11yId) == newMap.end()) {
            std::printf("- %s\n", n.summaryLine().c_str());
            ++removed;
        }
    }
    for (const auto& n : after) {
        auto it = oldMap.find(n.a11yId);
        if (it == oldMap.end()) {
            std::printf("+ %s\n", n.summaryLine().c_str());
            ++added;
        } else if (it->second->semanticSignature() != n.semanticSignature()) {
            std::printf("~ %s\n", n.summaryLine().c_str());
            ++changed;
        }
    }
    std::printf("= diff summary: +%d -%d ~%d (total=%zu)\n", added, removed, changed, after.size());
}

void printUsage() {
    std::printf(
        "Usage: el_auto [--pipe <name>] [--window <id>] <command> [args] [--settle]\n"
        "Commands:\n"
        "  windows                                  列出窗口与 FrameWorkStats\n"
        "  snapshot                                 输出行式 @eN 语义树快照\n"
        "  act <@eN> <click|invoke|focus|setValue|select|expand|range> [value]\n"
        "  input click <x> <y> | move <x> <y> | wheel <x> <y> <delta> | key <name> | char <text>\n"
        "  screenshot <out.png>                     导出当前窗口 PNG 快照\n"
        "  idle [timeoutMs]                         等待视图收敛至空闲\n");
}

}  // namespace

int main(int argc, char** argv) {
    std::string pipeName;
    if (const char* env = std::getenv("EL_AUTOMATION_PIPE")) pipeName = env;
    int windowId = 0;
    bool settle = false;
    std::vector<std::string> pos;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--pipe" && i + 1 < argc) {
            pipeName = argv[++i];
        } else if (a == "--window" && i + 1 < argc) {
            windowId = std::atoi(argv[++i]);
        } else if (a == "--settle") {
            settle = true;
        } else if (a == "-h" || a == "--help") {
            printUsage();
            return 0;
        } else {
            pos.push_back(a);
        }
    }

    if (pos.empty()) {
        printUsage();
        return 2;
    }
    const std::wstring pipePath = normalizePipe(pipeName);
    if (pipePath.empty()) {
        std::fprintf(stderr, "error: missing or invalid --pipe (or EL_AUTOMATION_PIPE)\n");
        return 2;
    }

    PipeClient client;
    if (!client.connect(pipePath, 3000)) {
        std::fprintf(stderr, "error: cannot connect to local pipe '%s'\n", pipeName.c_str());
        return 1;
    }

    const std::string& cmd = pos[0];
    int nextId = 1;
    auto fetchTree = [&](std::vector<FlatNode>* outNodes) -> bool {
        el::detail::JsonValue resp;
        const std::string req = "{\"id\":" + std::to_string(nextId++) + ",\"cmd\":\"tree\",\"window\":" +
                                std::to_string(windowId) + "}";
        if (!client.request(req, &resp) || !resp.field("ok") || !resp.field("ok")->asBool(false)) return false;
        *outNodes = parseNodes(resp);
        return true;
    };

    if (cmd == "windows") {
        el::detail::JsonValue resp;
        if (!client.request("{\"id\":1,\"cmd\":\"windows\"}", &resp)) return 1;
        const auto* arr = resp.field("windows") ? resp.field("windows")->asArray() : nullptr;
        if (!arr) return 1;
        for (const auto& w : *arr) {
            const int id = static_cast<int>(w.field("id") ? w.field("id")->asNumber(0) : 0);
            const double ww = w.field("width") ? w.field("width")->asNumber(0) : 0;
            const double wh = w.field("height") ? w.field("height")->asNumber(0) : 0;
            const double dpi = w.field("dpi") ? w.field("dpi")->asNumber(96) : 96;
            const auto* st = w.field("stats");
            const uint64_t comp = st && st->field("composeRuns") ? static_cast<uint64_t>(st->field("composeRuns")->asNumber(0)) : 0;
            const uint64_t part = st && st->field("partialPaintFrames") ? static_cast<uint64_t>(st->field("partialPaintFrames")->asNumber(0)) : 0;
            const uint64_t full = st && st->field("fullPaintFrames") ? static_cast<uint64_t>(st->field("fullPaintFrames")->asNumber(0)) : 0;
            std::printf("window#%d %.0fx%.0f dpi=%.0f compose=%llu partial=%llu full=%llu\n",
                        id, ww, wh, dpi,
                        static_cast<unsigned long long>(comp),
                        static_cast<unsigned long long>(part),
                        static_cast<unsigned long long>(full));
        }
        return 0;
    }

    if (cmd == "snapshot") {
        std::vector<FlatNode> nodes;
        if (!fetchTree(&nodes)) {
            std::fprintf(stderr, "error: snapshot failed\n");
            return 1;
        }
        for (const auto& n : nodes) {
            std::printf("%s\n", n.summaryLine().c_str());
        }
        return 0;
    }

    if (cmd == "act") {
        if (pos.size() < 3) {
            std::fprintf(stderr, "usage: el_auto act <@eN> <action> [value] [--settle]\n");
            return 2;
        }
        std::vector<FlatNode> before;
        if (settle) fetchTree(&before);

        std::string req = "{\"id\":" + std::to_string(nextId++) + ",\"cmd\":\"act\",\"window\":" +
                          std::to_string(windowId) + ",\"ref\":" + jsonEscape(pos[1]) +
                          ",\"action\":" + jsonEscape(pos[2]);
        if (pos.size() >= 4) {
            if (pos[2] == "range") req += ",\"numValue\":" + pos[3];
            else req += ",\"value\":" + jsonEscape(pos[3]);
        }
        req += "}";
        el::detail::JsonValue resp;
        if (!client.request(req, &resp) || !resp.field("ok") || !resp.field("ok")->asBool(false)) {
            const auto* err = resp.field("error") ? resp.field("error")->asString() : nullptr;
            std::fprintf(stderr, "error: act failed (%s)\n", err ? err->c_str() : "transport");
            return 1;
        }
        if (settle) {
            el::detail::JsonValue idleResp;
            client.request("{\"id\":" + std::to_string(nextId++) + ",\"cmd\":\"idle\",\"window\":" +
                               std::to_string(windowId) + "}",
                           &idleResp);
            std::vector<FlatNode> after;
            if (fetchTree(&after)) printSemanticDiff(before, after);
        } else {
            std::printf("ok\n");
        }
        return 0;
    }

    if (cmd == "input") {
        if (pos.size() < 2) return 2;
        std::vector<FlatNode> before;
        if (settle) fetchTree(&before);

        const std::string& kind = pos[1];
        std::string req = "{\"id\":" + std::to_string(nextId++) + ",\"cmd\":\"input\",\"window\":" +
                          std::to_string(windowId) + ",\"kind\":" + jsonEscape(kind);
        if ((kind == "click" || kind == "move") && pos.size() >= 4) {
            req += ",\"x\":" + pos[2] + ",\"y\":" + pos[3];
        } else if (kind == "wheel" && pos.size() >= 5) {
            req += ",\"x\":" + pos[2] + ",\"y\":" + pos[3] + ",\"wheelY\":" + pos[4];
        } else if (kind == "key" && pos.size() >= 3) {
            req += ",\"key\":" + jsonEscape(pos[2]);
        } else if (kind == "char" && pos.size() >= 3) {
            req += ",\"text\":" + jsonEscape(pos[2]);
        }
        req += "}";
        el::detail::JsonValue resp;
        if (!client.request(req, &resp) || !resp.field("ok") || !resp.field("ok")->asBool(false)) {
            std::fprintf(stderr, "error: input failed\n");
            return 1;
        }
        if (settle) {
            el::detail::JsonValue idleResp;
            client.request("{\"id\":" + std::to_string(nextId++) + ",\"cmd\":\"idle\",\"window\":" +
                               std::to_string(windowId) + "}",
                           &idleResp);
            std::vector<FlatNode> after;
            if (fetchTree(&after)) printSemanticDiff(before, after);
        } else {
            std::printf("ok\n");
        }
        return 0;
    }

    if (cmd == "screenshot") {
        if (pos.size() < 2) return 2;
        el::detail::JsonValue resp;
        const std::string req = "{\"id\":" + std::to_string(nextId++) + ",\"cmd\":\"capture\",\"window\":" +
                                std::to_string(windowId) + ",\"path\":" + jsonEscape(pos[1]) + "}";
        if (!client.request(req, &resp) || !resp.field("ok") || !resp.field("ok")->asBool(false)) {
            const auto* err = resp.field("error") ? resp.field("error")->asString() : nullptr;
            std::fprintf(stderr, "error: screenshot failed (%s)\n", err ? err->c_str() : "transport");
            return 1;
        }
        std::printf("saved %s\n", pos[1].c_str());
        return 0;
    }

    if (cmd == "idle") {
        const int ms = pos.size() >= 2 ? std::atoi(pos[1].c_str()) : 3000;
        el::detail::JsonValue resp;
        const std::string req = "{\"id\":" + std::to_string(nextId++) + ",\"cmd\":\"idle\",\"window\":" +
                                std::to_string(windowId) + ",\"timeoutMs\":" + std::to_string(ms) + "}";
        if (!client.request(req, &resp, ms + 2000) || !resp.field("ok") || !resp.field("ok")->asBool(false)) {
            return 1;
        }
        const bool settled = resp.field("settled") && resp.field("settled")->asBool(false);
        std::printf("settled=%s\n", settled ? "true" : "false");
        return settled ? 0 : 1;
    }

    printUsage();
    return 2;
}
