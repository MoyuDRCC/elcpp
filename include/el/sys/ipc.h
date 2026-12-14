// 本地 IPC 与回环 Socket 异步字节流传输抽象（R2 零平台头，支持 NamedPipe / Unix Socket / TCP）。
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace el::sys {

struct IpcEndpoint {
    enum class Kind : uint8_t { Tcp, LocalPipe };

    Kind kind = Kind::Tcp;
    std::string host = "127.0.0.1";  // Tcp 主机地址
    uint16_t port = 0;               // Tcp 端口（Server 传 0 由系统分配）
    std::wstring pipePath;           // LocalPipe：Windows 为 \\.\pipe\name，Linux 为 Unix Socket 文件路径
};

// 全双工异步字节流连接
class ByteStream {
public:
    virtual ~ByteStream() = default;

    static std::unique_ptr<ByteStream> connect(const IpcEndpoint& endpoint, int timeoutMs = 3000);

    virtual bool write(std::string_view bytes) = 0;
    virtual void close() = 0;
    virtual bool isOpen() const = 0;

    virtual void setOnData(std::function<void(std::string_view)> cb) = 0;
    virtual void setOnClose(std::function<void()> cb) = 0;
};

// 本地监听服务端（用于进程间协作与自测回环）
class ByteStreamServer {
public:
    virtual ~ByteStreamServer() = default;

    static std::unique_ptr<ByteStreamServer> listen(const IpcEndpoint& endpoint);

    virtual uint16_t boundPort() const = 0;  // Tcp 模式下返回实际监听端口
    virtual void close() = 0;
    virtual bool isListening() const = 0;

    virtual void setOnAccept(std::function<void(std::unique_ptr<ByteStream>)> cb) = 0;
};

}  // namespace el::sys
