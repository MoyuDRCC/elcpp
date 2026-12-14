// 上传（element-plus Upload 完整对标）：
// - 三种列表形态：Text 文本行 / Picture 缩略图行 / PictureCard 照片墙（环形进度 + 悬停遮罩 + 内联 "+" 卡）
// - 受控 / 非受控双模式：files 非空为受控，nullptr 时由组件内部自持列表
// - 选择入口：框架自绘文件/目录对话框（支持 directory 递归扫描）、自定义 triggerSlot、外部拖入 DropFiles
// - 完整生命周期：accept / maxFileSize / beforeUpload / beforeRemove / onExceed / onReject / onPreview（内置大图查看器）
// - 可插拔上传管线：uploadHandler + autoUpload + UploadController（submit / abort / clearFiles / openPicker）
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

enum class UploadStatus : uint8_t { Ready, Uploading, Success, Fail };

struct UploadFile {
    std::wstring id;            // 稳定身份：行 Key 与回调回传
    std::wstring name;          // 显示名
    double size = 0.0;          // 字节数
    UploadStatus status = UploadStatus::Ready;
    float progress = 0.f;       // 0..100，status == Uploading 时显示进度条/进度环
    std::wstring error;         // 失败原因（status == Fail 时显示）
    std::wstring path;          // 本地路径：Picture / PictureCard 缩略图与内置图片预览来源
    std::wstring relativePath;  // 目录上传时保留相对路径（如 L"docs/spec.pdf"）
};

// 列表样式：文本行（默认）/ 缩略图列表行 / 照片墙网格
enum class UploadListType : uint8_t { Text, Picture, PictureCard };

// 可插拔上传请求上下文（对应 Element Plus httpRequest 的 options）：
// onProgress / onSuccess / onError 需在 UI 线程调用（后台线程请经 platform().post 切回主线程）
struct UploadRequestContext {
    UploadFile file;
    std::function<void(float percent)> onProgress;        // 上报 0..100 进度
    std::function<void()> onSuccess;                      // 标记上传成功
    std::function<void(std::wstring error)> onError;      // 标记上传失败并填写原因
    std::function<bool()> isAborted;                      // 查询当前上传任务是否已被取消/删除
    std::function<void(std::function<void()>)> onAbort;   // 注册中止回调：abort() 或删除文件时触发
};

using UploadRequestFn = std::function<void(const UploadRequestContext&)>;

// 命令式控制器：通过 UploadProps::onReady 获取（对应 Element Plus defineExpose）
struct UploadController {
    std::function<void()> submit;                                         // 触发上传全部 Ready 文件（autoUpload=false 时用）
    std::function<void(std::wstring_view id)> abort;                      // 取消指定 id 上传（空串取消全部上传中任务）
    std::function<void()> clearFiles;                                     // 清空全部文件
    std::function<void(UploadStatus status)> clearByStatus;               // 按状态清理文件
    std::function<void()> openPicker;                                     // 代码触发文件/目录选择器
    std::function<void(const std::wstring& id)> removeFile;               // 按 id 移除文件（走 beforeRemove 钩子）
    std::function<void(const std::vector<std::wstring>& paths)> addPaths; // 代码追加本地文件/目录路径
};

struct UploadProps {
    // ---- 基础与受控属性 ----
    const std::vector<UploadFile>* files = nullptr;   // 受控列表；nullptr 时组件内部自持列表
    bool multiple = false;                            // 允许多选
    std::wstring_view accept;                         // 扩展名/MIME 过滤（".png,.jpg" 或 "image/*" 或 "image/png,application/pdf"）
    int limit = 0;                                    // 文件数上限，0 = 不限
    bool disabled = false;                            // 禁用（同时继承 FormItemStatus::disabled）
    bool useNativePicker = true;                      // 无 onPickRequested 时由组件打开框架文件/目录对话框
    bool drag = true;                                 // Text/Picture 下显示拖放区；false 时显示选择按钮
    UploadListType listType = UploadListType::Text;
    std::wstring_view pickText = L"选择文件";
    std::wstring_view dragText = L"将文件拖到此处，或";
    float dragHeight = 120.f;
    std::function<void()> onPickRequested;
    std::function<void(const std::wstring&)> onRemove;
    std::function<void(const std::wstring&)> onRetry;
    std::function<void(std::vector<UploadFile>)> onChange;

    // ---- Element Plus 对标增强属性 ----
    bool showFileList = true;
    bool autoUpload = true;
    bool directory = false;
    bool builtinPreview = true;
    double maxFileSize = 0.0;
    float cardSize = 104.f;
    std::wstring_view tip;

    // ---- 自定义插槽 ----
    Slot triggerSlot;
    Slot extraSlot;
    Slot tipSlot;
    std::function<void(const UploadFile& file, size_t index)> fileSlot;

    // ---- 生命周期钩子与上传执行器 ----
    UploadRequestFn uploadHandler;
    std::function<bool(const UploadFile& file)> beforeUpload;
    std::function<bool(const UploadFile& file, const std::vector<UploadFile>& files)> beforeRemove;
    std::function<void(const UploadFile& file)> onPreview;
    std::function<void(const std::vector<UploadFile>& incoming,
                       const std::vector<UploadFile>& current)> onExceed;
    std::function<void(const UploadFile& file, const std::wstring& reason)> onReject;
    std::function<void(const UploadFile& file, float percent)> onProgress;
    std::function<void(const UploadFile& file)> onSuccess;
    std::function<void(const UploadFile& file, const std::wstring& error)> onError;
    std::function<void(UploadController)> onReady;

    // ---- 表单与目录扫描安全约束 ----
    ControlSize size = ControlSize::Md;               // 按钮尺寸档（遵循 FormItemStatus）
    int maxDirectoryFiles = 500;                      // 目录递归扫描上限，防止大目录卡顿 UI（<=0 表示不限）
};

void Upload(const UploadProps& props, Modifier m = {});

}  // namespace el::ui
