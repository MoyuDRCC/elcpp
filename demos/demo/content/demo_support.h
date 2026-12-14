// 示例渲染的共用小件：色块、示例数据与选项表（各组的 demo 都从这里取）。
#pragma once

#include "el/ui.h"
#include "el/widgets/interaction.h"
#include "ui/primitives.h"

#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace showcase {

using namespace el;
using namespace el::ui;

// 文本与字体助手来自 demo 的通用原语层，content 文件直接复用，避免各写一份
using demo::makeFont;
using demo::makeMono;
using demo::StyledText;
using demo::widen;

// 展示用色块：带内边距、圆角与背景的文本；父容器拉伸时自动铺满宽度
inline void chip(const wchar_t* label, TokenId bg) {
    Text(TextProps{ .content = label, .color = Tk::kColorTextPrimary },
         Mod().padding(Tok::number(Tk::kSpaceSm), Tok::number(Tk::kSpaceXs))
             .radius(Tok::number(Tk::kRadiusSm))
             .background(Tok::color(bg)));
}

// 示例表格列：文字列按 grow 自适应，状态与实例固定宽
inline const std::vector<TableColumn>& sampleColumns() {
    static const std::vector<TableColumn> kColumns = {
        { L"服务名", -1.f, 2.f }, { L"状态", 96.f, 0.f }, { L"实例", 72.f, 0.f }, { L"更新时间", -1.f, 1.5f },
    };
    return kColumns;
}

// 50 行示例数据由行列现算，不额外维护数据表
inline std::wstring sampleCell(size_t row, size_t col) {
    switch (col) {
        case 0: return L"edge-gateway-" + std::to_wstring(row + 1);
        case 1: return row % 3 == 0 ? L"运行中" : (row % 3 == 1 ? L"已停止" : L"重启中");
        case 2: return std::to_wstring(2 + row % 5) + L" 个";
        default: return L"2026-11-" + std::to_wstring(10 + row % 9);
    }
}

inline const std::vector<SelectOption>& sampleRoles() {
    static const std::vector<SelectOption> kOptions = {
        { L"系统管理员", L"admin" }, { L"运营人员", L"operator" }, { L"只读访客", L"guest" },
    };
    return kOptions;
}

// ---------------- 进程能力（内容页用） ----------------
// 内容页的渲染函数是无参函数指针，拿不到根闭包里的 App：由 main 在建主窗口前登记一次，
// 跨线程投递演示用它把后台结果送回 UI 线程（EX-4）
inline App*& hostAppSlot() {
    static App* app = nullptr;
    return app;
}
inline void setHostApp(App* app) { hostAppSlot() = app; }
inline App* hostApp() { return hostAppSlot(); }

// 后台线程登记：内容页不持有线程生命周期，main 在 run() 返回后 join，再析构 App。
// 这正是 App::post 的前提——投递线程必须先于 App 停止
inline std::vector<std::thread>& workerThreads() {
    static std::vector<std::thread> threads;
    return threads;
}
inline void spawnWorker(std::function<void()> work) { workerThreads().emplace_back(std::move(work)); }
inline void joinWorkers() {
    for (auto& t : workerThreads()) {
        if (t.joinable()) t.join();
    }
    workerThreads().clear();
}

}  // namespace showcase
