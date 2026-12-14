// el_sys 与 el::fs 回归测试：文件系统原语、TaskPool 调度、ChildProcess 管道、ByteStream IPC、FileWatcher 与多屏几何。
#include "el/backends.h"
#include "el/fs/fs.h"
#include "el/plat/platform.h"
#include "el/sys/ipc.h"
#include "el/sys/process.h"
#include "el/sys/task.h"
#include "el/sys/watcher.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

#define CHECK(cond)                                                                                   \
    do {                                                                                              \
        if (!(cond)) {                                                                                \
            std::fprintf(stderr, "FAIL at line %d: %s\n", __LINE__, #cond);                           \
            std::exit(1);                                                                             \
        }                                                                                             \
    } while (0)

std::wstring makeTempRoot() {
    std::wstring base = el::fs::homeDir();
    if (base.empty()) base = L".";
#ifdef _WIN32
    const wchar_t* tmp = _wgetenv(L"TEMP");
    if (tmp && *tmp) base = tmp;
    return el::fs::normalize(base + L"\\elcpp_sys_test_root");
#else
    return el::fs::normalize(L"/tmp/elcpp_sys_test_root");
#endif
}

std::wstring joinPath(const std::wstring& a, const std::wstring& b) {
#ifdef _WIN32
    return a + L"\\" + b;
#else
    return a + L"/" + b;
#endif
}

void testFsOperations(const std::wstring& root) {
    std::wstring err;
    el::fs::removeDirRecursive(root, &err);
    const std::wstring sub = joinPath(root, L"src\\nested");
    const std::wstring ignored = joinPath(root, L".git\\objects");
    CHECK(el::fs::createDirectories(sub, &err));
    CHECK(el::fs::createDirectories(ignored, &err));

    const std::wstring f1 = joinPath(sub, L"hello.txt");
    CHECK(el::fs::writeFileAtomic(f1, "line1\nline2\n", &err));
    CHECK(el::fs::writeFileAtomic(joinPath(ignored, L"obj"), "skip", &err));

    std::string content;
    CHECK(el::fs::readFileBytes(f1, 1024 * 1024, content, &err));
    CHECK(content == "line1\nline2\n");

    const std::wstring f2 = joinPath(sub, L"copy.txt");
    CHECK(el::fs::copyFile(f1, f2, true, &err));
    const std::wstring f3 = joinPath(sub, L"moved.txt");
    CHECK(el::fs::movePath(f2, f3, &err));
    CHECK(!el::fs::exists(f2) && el::fs::exists(f3));

    el::fs::WalkOptions wo;
    wo.ignoreDirNames = { L".git" };
    std::vector<std::wstring> names;
    CHECK(el::fs::walkDir(
        root, wo,
        [&](const el::fs::WalkEntry& e) {
            names.push_back(e.name);
            return true;
        },
        &err));
    bool sawHello = false;
    bool sawObj = false;
    for (const auto& n : names) {
        if (n == L"hello.txt") sawHello = true;
        if (n == L"obj") sawObj = true;
    }
    CHECK(sawHello && !sawObj);

    CHECK(el::fs::removeFile(f3, &err));
    CHECK(!el::fs::exists(f3));
    std::printf("[PASS] testFsOperations\n");
}

void testTaskPoolAndCancel() {
    el::sys::TaskPool pool(2);
    std::atomic<int> count{ 0 };
    el::sys::CancelSource cs;
    for (int i = 0; i < 16; ++i) {
        pool.submit(el::sys::TaskPriority::Background, cs.token(), [&](const el::sys::CancelToken& tok) {
            if (!tok.isCancelled()) count.fetch_add(1, std::memory_order_relaxed);
        });
    }
    std::atomic<bool> hiDone{ false };
    pool.submit(el::sys::TaskPriority::Interactive, [&] { hiDone.store(true, std::memory_order_release); });
    pool.waitIdle();
    CHECK(count.load() == 16 && hiDone.load());

    std::atomic<bool> cbFired{ false };
    cs.token().onCancel([&] { cbFired.store(true, std::memory_order_release); });
    cs.cancel();
    CHECK(cbFired.load() && cs.token().isCancelled());
    std::printf("[PASS] testTaskPoolAndCancel\n");
}

void testChildProcess() {
    el::sys::ProcessOptions opt;
#ifdef _WIN32
    opt.command = L"cmd.exe";
    opt.args = { L"/c", L"echo elcpp_pipe_ok" };
#else
    opt.command = L"/bin/sh";
    opt.args = { L"-c", L"echo elcpp_pipe_ok" };
#endif
    auto proc = el::sys::ChildProcess::spawn(opt);
    CHECK(proc != nullptr);

    std::mutex mu;
    std::string out;
    proc->setOnStdout([&](std::string_view chunk) {
        std::lock_guard<std::mutex> lock(mu);
        out.append(chunk);
    });
    CHECK(proc->wait(5000));
    CHECK(proc->exitCode() == 0);
    {
        std::lock_guard<std::mutex> lock(mu);
        CHECK(out.find("elcpp_pipe_ok") != std::string::npos);
    }

    // 验证长驻子进程级联强杀
    el::sys::ProcessOptions holdOpt;
#ifdef _WIN32
    holdOpt.command = L"cmd.exe";
    holdOpt.args = { L"/c", L"more" };
#else
    holdOpt.command = L"/bin/cat";
#endif
    auto holder = el::sys::ChildProcess::spawn(holdOpt);
    CHECK(holder != nullptr && holder->isAlive());
    holder->kill();
    CHECK(!holder->isAlive());

    // 回调内部自毁：onExit 中直接 reset ChildProcess 不得引发 std::thread self-join 崩溃
    {
        std::mutex exitMu;
        std::condition_variable exitCv;
        bool selfDestroyed = false;
        auto selfProc = el::sys::ChildProcess::spawn(opt);
        CHECK(selfProc != nullptr);
        std::shared_ptr<std::unique_ptr<el::sys::ChildProcess>> box =
            std::make_shared<std::unique_ptr<el::sys::ChildProcess>>(std::move(selfProc));
        std::weak_ptr<std::unique_ptr<el::sys::ChildProcess>> weakBox = box;
        (*box)->setOnExit([box, &exitMu, &exitCv, &selfDestroyed](int) mutable {
            box->reset();
            std::lock_guard<std::mutex> lock(exitMu);
            selfDestroyed = true;
            exitCv.notify_all();
        });
        std::unique_lock<std::mutex> lock(exitMu);
        CHECK(exitCv.wait_for(lock, std::chrono::seconds(5), [&] { return selfDestroyed; }));
        (void)weakBox;
    }
    std::printf("[PASS] testChildProcess\n");
}

void verifyIpcPair(const el::sys::IpcEndpoint& listenEp, el::sys::IpcEndpoint connectEp) {
    auto srv = el::sys::ByteStreamServer::listen(listenEp);
    CHECK(srv != nullptr && srv->isListening());
    if (listenEp.kind == el::sys::IpcEndpoint::Kind::Tcp) {
        connectEp.port = srv->boundPort();
        CHECK(connectEp.port != 0);
    }

    std::mutex mu;
    std::condition_variable cv;
    std::unique_ptr<el::sys::ByteStream> serverConn;
    std::string serverRecv;
    std::string clientRecv;

    srv->setOnAccept([&](std::unique_ptr<el::sys::ByteStream> conn) {
        std::lock_guard<std::mutex> lock(mu);
        serverConn = std::move(conn);
        serverConn->setOnData([&](std::string_view bytes) {
            std::lock_guard<std::mutex> lk(mu);
            serverRecv.append(bytes);
            cv.notify_all();
        });
        cv.notify_all();
    });

    auto cli = el::sys::ByteStream::connect(connectEp, 3000);
    CHECK(cli != nullptr && cli->isOpen());
    cli->setOnData([&](std::string_view bytes) {
        std::lock_guard<std::mutex> lk(mu);
        clientRecv.append(bytes);
        cv.notify_all();
    });

    {
        std::unique_lock<std::mutex> lock(mu);
        CHECK(cv.wait_for(lock, std::chrono::seconds(3), [&] { return serverConn != nullptr; }));
    }
    CHECK(cli->write("ping-ipc"));
    {
        std::unique_lock<std::mutex> lock(mu);
        CHECK(cv.wait_for(lock, std::chrono::seconds(3), [&] { return serverRecv == "ping-ipc"; }));
        CHECK(serverConn->write("pong-ipc"));
        CHECK(cv.wait_for(lock, std::chrono::seconds(3), [&] { return clientRecv == "pong-ipc"; }));
    }
    cli->close();
    srv->close();
}

void testIpcStreams() {
    el::sys::IpcEndpoint tcpEp;
    tcpEp.kind = el::sys::IpcEndpoint::Kind::Tcp;
    tcpEp.host = "127.0.0.1";
    tcpEp.port = 0;
    verifyIpcPair(tcpEp, tcpEp);

    el::sys::IpcEndpoint pipeEp;
    pipeEp.kind = el::sys::IpcEndpoint::Kind::LocalPipe;
#ifdef _WIN32
    pipeEp.pipePath = L"\\\\.\\pipe\\elcpp_sys_test_pipe";
#else
    pipeEp.pipePath = L"/tmp/elcpp_sys_test_sock";
#endif
    verifyIpcPair(pipeEp, pipeEp);

    // ByteStream onClose 回调内部自毁测试
    {
        auto srv = el::sys::ByteStreamServer::listen(tcpEp);
        CHECK(srv != nullptr && srv->isListening());
        el::sys::IpcEndpoint connEp = tcpEp;
        connEp.port = srv->boundPort();

        std::mutex closeMu;
        std::condition_variable closeCv;
        std::unique_ptr<el::sys::ByteStream> accepted;
        srv->setOnAccept([&](std::unique_ptr<el::sys::ByteStream> s) {
            std::lock_guard<std::mutex> lock(closeMu);
            accepted = std::move(s);
            closeCv.notify_all();
        });

        auto rawCli = el::sys::ByteStream::connect(connEp, 3000);
        CHECK(rawCli != nullptr && rawCli->isOpen());
        {
            std::unique_lock<std::mutex> lock(closeMu);
            CHECK(closeCv.wait_for(lock, std::chrono::seconds(3), [&] { return accepted != nullptr; }));
        }

        bool closedInCb = false;
        auto box = std::make_shared<std::unique_ptr<el::sys::ByteStream>>(std::move(rawCli));
        (*box)->setOnClose([box, &closeMu, &closeCv, &closedInCb]() mutable {
            box->reset();
            std::lock_guard<std::mutex> lock(closeMu);
            closedInCb = true;
            closeCv.notify_all();
        });
        // 服务端关闭触发客户端读线程 EOF -> onClose 内自毁 ByteStream
        accepted->close();
        {
            std::unique_lock<std::mutex> lock(closeMu);
            CHECK(closeCv.wait_for(lock, std::chrono::seconds(3), [&] { return closedInCb; }));
        }
        srv->close();
    }
    std::printf("[PASS] testIpcStreams (TCP + LocalPipe)\n");
}

void testFileWatcher(const std::wstring& root) {
    el::sys::WatchOptions opt;
    opt.recursive = true;
    opt.debounceMs = 30;
    opt.ignoreDirNames = { L".git" };

    std::mutex mu;
    std::condition_variable cv;
    std::vector<el::sys::WatchEvent> events;
    auto watcher = el::sys::FileWatcher::create(root, opt, [&](std::vector<el::sys::WatchEvent> batch) {
        std::lock_guard<std::mutex> lock(mu);
        events.insert(events.end(), batch.begin(), batch.end());
        cv.notify_all();
    });
    CHECK(watcher != nullptr && watcher->isRunning());

    std::wstring err;
    const std::wstring watchFile = joinPath(root, L"src\\watched.cpp");
    const std::wstring ignoredFile = joinPath(root, L".git\\ignored_file");
    CHECK(el::fs::writeFileAtomic(ignoredFile, "ignore me", &err));
    CHECK(el::fs::writeFileAtomic(watchFile, "int main() { return 0; }\n", &err));

    {
        std::unique_lock<std::mutex> lock(mu);
        const bool got = cv.wait_for(lock, std::chrono::seconds(4), [&] {
            for (const auto& ev : events) {
                if (ev.path.find(L"watched.cpp") != std::wstring::npos) return true;
            }
            return false;
        });
        CHECK(got);
        for (const auto& ev : events) {
            CHECK(ev.path.find(L"ignored_file") == std::wstring::npos);
        }
    }
    watcher->stop();
    CHECK(!watcher->isRunning());
    std::printf("[PASS] testFileWatcher\n");
}

void testDisplays() {
    std::unique_ptr<el::Platform> plat(el::createDefaultPlatform());
    CHECK(plat != nullptr);
    const auto list = plat->displays();
    CHECK(!list.empty());
    bool anyPrimary = false;
    for (const auto& d : list) {
        CHECK(d.boundsDip.w > 0.f && d.boundsDip.h > 0.f);
        if (d.primary) anyPrimary = true;
    }
    CHECK(anyPrimary);
    std::printf("[PASS] testDisplays (%zu monitors)\n", list.size());
}

}  // namespace

int main() {
    const std::wstring root = makeTempRoot();
    testFsOperations(root);
    testTaskPoolAndCancel();
    testChildProcess();
    testIpcStreams();
    testFileWatcher(root);
    testDisplays();
    el::fs::removeDirRecursive(root);
    std::printf("ALL SYS TESTS PASSED!\n");
    return 0;
}
