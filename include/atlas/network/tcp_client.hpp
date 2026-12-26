#pragma once

#include "atlas/common/status.hpp"
#include "atlas/network/protocol.hpp"

#include <cstdint>
#include <string>

namespace atlas {

// RAII POSIX TCP client supporting connect/read/write timeouts and framed request/response RPCs.
class TcpClient {
public:
    TcpClient() = default;
    ~TcpClient();

    TcpClient(const TcpClient&) = delete;
    TcpClient& operator=(const TcpClient&) = delete;

    TcpClient(TcpClient&& other) noexcept;
    TcpClient& operator=(TcpClient&& other) noexcept;

    Status connect(const std::string& host, uint16_t port, int timeout_ms = 2000);
    void close();
    bool is_connected() const noexcept { return fd_ >= 0; }

    Result<Response> send_request(const Request& req, int timeout_ms = 2000);

    // One-shot helper: connects, sends one request, returns response, closes socket.
    static Result<Response> call(
        const std::string& host, uint16_t port, const Request& req, int timeout_ms = 2000);

private:
    int fd_ = -1;
};

}  // namespace atlas
