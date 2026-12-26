#include "atlas/network/tcp_client.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace atlas {

TcpClient::~TcpClient() {
    close();
}

TcpClient::TcpClient(TcpClient&& other) noexcept : fd_(other.fd_) {
    other.fd_ = -1;
}

TcpClient& TcpClient::operator=(TcpClient&& other) noexcept {
    if (this != &other) {
        close();
        fd_ = other.fd_;
        other.fd_ = -1;
    }
    return *this;
}

Status TcpClient::connect(const std::string& host, uint16_t port, int timeout_ms) {
    close();

    struct addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo* res = nullptr;
    std::string port_str = std::to_string(port);
    int gai = ::getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res);
    if (gai != 0 || !res) {
        return Status::Unavailable("failed to resolve host " + host + ": " + gai_strerror(gai));
    }

    int fd = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        ::freeaddrinfo(res);
        return Status::IoError(std::string("socket() failed: ") + std::strerror(errno));
    }

    int flags = ::fcntl(fd, F_GETFL, 0);
    (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    int rc = ::connect(fd, res->ai_addr, res->ai_addrlen);
    int err = errno;
    ::freeaddrinfo(res);

    if (rc < 0 && err != EINPROGRESS) {
        ::close(fd);
        return Status::Unavailable("connect() failed: " + std::string(std::strerror(err)));
    }

    if (rc < 0) {
        struct pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLOUT;
        int pr = ::poll(&pfd, 1, timeout_ms);
        if (pr == 0) {
            ::close(fd);
            return Status::Timeout("TCP connect timed out");
        }
        if (pr < 0) {
            int perr = errno;
            ::close(fd);
            return Status::Unavailable(std::string("connect poll failed: ") + std::strerror(perr));
        }
        int so_err = 0;
        socklen_t slen = sizeof(so_err);
        if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) != 0 || so_err != 0) {
            ::close(fd);
            return Status::Unavailable(
                std::string("TCP connect failed: ") + std::strerror(so_err ? so_err : errno));
        }
    }

    // Restore blocking mode for poll-driven framed I/O
    (void)::fcntl(fd, F_SETFL, flags);
    int nodelay = 1;
    (void)::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));

    fd_ = fd;
    return Status::Ok();
}

void TcpClient::close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

Result<Response> TcpClient::send_request(const Request& req, int timeout_ms) {
    if (fd_ < 0) {
        return Status::Unavailable("TCP client not connected");
    }
    auto payload = Protocol::encode_request(req);
    Status st = Protocol::send_frame(fd_, payload, timeout_ms);
    if (!st.ok()) {
        return st;
    }
    auto resp_frame = Protocol::recv_frame(fd_, timeout_ms);
    if (!resp_frame.ok()) {
        return resp_frame.status();
    }
    return Protocol::decode_response(resp_frame.value().data(), resp_frame.value().size());
}

Result<Response> TcpClient::call(
    const std::string& host, uint16_t port, const Request& req, int timeout_ms) {
    TcpClient client;
    Status st = client.connect(host, port, timeout_ms);
    if (!st.ok()) {
        return st;
    }
    return client.send_request(req, timeout_ms);
}

}  // namespace atlas
