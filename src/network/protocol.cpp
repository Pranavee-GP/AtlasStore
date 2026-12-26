#include "atlas/network/protocol.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace atlas {

namespace {

void push_u32_be(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24U) & 0xFFU));
    out.push_back(static_cast<uint8_t>((v >> 16U) & 0xFFU));
    out.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
    out.push_back(static_cast<uint8_t>(v & 0xFFU));
}

bool read_u32_be(const uint8_t* data, size_t len, size_t& pos, uint32_t& out) {
    if (pos + 4 > len) {
        return false;
    }
    out = (static_cast<uint32_t>(data[pos]) << 24U) |
          (static_cast<uint32_t>(data[pos + 1]) << 16U) |
          (static_cast<uint32_t>(data[pos + 2]) << 8U) |
          static_cast<uint32_t>(data[pos + 3]);
    pos += 4;
    return true;
}

void push_str(std::vector<uint8_t>& out, const std::string& s) {
    push_u32_be(out, static_cast<uint32_t>(s.size()));
    out.insert(out.end(), s.begin(), s.end());
}

bool read_str(const uint8_t* data, size_t len, size_t& pos, std::string& out) {
    uint32_t slen = 0;
    if (!read_u32_be(data, len, pos, slen)) {
        return false;
    }
    if (pos + slen > len) {
        return false;
    }
    out.assign(reinterpret_cast<const char*>(data + pos), slen);
    pos += slen;
    return true;
}

Status send_all_timed(int fd, const uint8_t* buf, size_t len, int timeout_ms) {
    using clock = std::chrono::steady_clock;
    auto deadline = clock::now() + std::chrono::milliseconds(timeout_ms);

    size_t sent = 0;
    while (sent < len) {
        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                             deadline - clock::now())
                             .count();
        if (remaining <= 0) {
            return Status::Timeout("socket send timed out");
        }
        struct pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLOUT;
        int pr = ::poll(&pfd, 1, static_cast<int>(remaining));
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
            return Status::IoError(std::string("poll(POLLOUT) failed: ") + std::strerror(errno));
        }
        if (pr == 0) {
            return Status::Timeout("socket send timed out");
        }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            return Status::IoError("peer closed connection during send");
        }
        ssize_t n = ::send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return Status::IoError(std::string("send failed: ") + std::strerror(errno));
        }
        if (n == 0) {
            return Status::IoError("peer closed connection during send");
        }
        sent += static_cast<size_t>(n);
    }
    return Status::Ok();
}

Status recv_all_timed(int fd, uint8_t* buf, size_t len, int timeout_ms) {
    using clock = std::chrono::steady_clock;
    auto deadline = clock::now() + std::chrono::milliseconds(timeout_ms);

    size_t received = 0;
    while (received < len) {
        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                             deadline - clock::now())
                             .count();
        if (remaining <= 0) {
            return Status::Timeout("socket recv timed out");
        }
        struct pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLIN;
        int pr = ::poll(&pfd, 1, static_cast<int>(remaining));
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
            return Status::IoError(std::string("poll(POLLIN) failed: ") + std::strerror(errno));
        }
        if (pr == 0) {
            return Status::Timeout("socket recv timed out");
        }
        ssize_t n = ::recv(fd, buf + received, len - received, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return Status::IoError(std::string("recv failed: ") + std::strerror(errno));
        }
        if (n == 0) {
            return Status::IoError("peer closed connection");
        }
        received += static_cast<size_t>(n);
    }
    return Status::Ok();
}

}  // namespace

std::vector<uint8_t> Protocol::encode_request(const Request& req) {
    std::vector<uint8_t> out;
    out.reserve(64);
    push_str(out, req.op);
    push_u32_be(out, static_cast<uint32_t>(req.args.size()));
    for (const auto& arg : req.args) {
        push_str(out, arg);
    }
    return out;
}

Result<Request> Protocol::decode_request(const uint8_t* data, size_t len) {
    size_t pos = 0;
    Request req;
    if (!read_str(data, len, pos, req.op)) {
        return Status::InvalidArgument("malformed request op");
    }
    uint32_t arg_count = 0;
    if (!read_u32_be(data, len, pos, arg_count) || arg_count > 1024) {
        return Status::InvalidArgument("malformed request arg_count");
    }
    req.args.reserve(arg_count);
    for (uint32_t i = 0; i < arg_count; ++i) {
        std::string arg;
        if (!read_str(data, len, pos, arg)) {
            return Status::InvalidArgument("malformed request argument");
        }
        req.args.push_back(std::move(arg));
    }
    if (pos != len) {
        return Status::InvalidArgument("trailing bytes in request frame");
    }
    return req;
}

std::vector<uint8_t> Protocol::encode_response(const Response& resp) {
    std::vector<uint8_t> out;
    out.reserve(64);
    push_u32_be(out, static_cast<uint32_t>(static_cast<int>(resp.status)));
    push_str(out, resp.message);
    push_u32_be(out, static_cast<uint32_t>(resp.items.size()));
    for (const auto& item : resp.items) {
        push_str(out, item);
    }
    return out;
}

Result<Response> Protocol::decode_response(const uint8_t* data, size_t len) {
    size_t pos = 0;
    uint32_t code_raw = 0;
    if (!read_u32_be(data, len, pos, code_raw)) {
        return Status::Corruption("malformed response status code");
    }
    Response resp;
    resp.status = static_cast<StatusCode>(static_cast<int>(code_raw));
    if (!read_str(data, len, pos, resp.message)) {
        return Status::Corruption("malformed response message");
    }
    uint32_t item_count = 0;
    if (!read_u32_be(data, len, pos, item_count) || item_count > 1000000) {
        return Status::Corruption("malformed response item_count");
    }
    resp.items.reserve(item_count);
    for (uint32_t i = 0; i < item_count; ++i) {
        std::string item;
        if (!read_str(data, len, pos, item)) {
            return Status::Corruption("malformed response item");
        }
        resp.items.push_back(std::move(item));
    }
    if (pos != len) {
        return Status::Corruption("trailing bytes in response frame");
    }
    return resp;
}

Status Protocol::send_frame(int fd, const std::vector<uint8_t>& payload, int timeout_ms) {
    if (payload.size() > kMaxFrameBytes) {
        return Status::InvalidArgument("frame exceeds maximum size");
    }
    uint8_t header[4];
    uint32_t n = static_cast<uint32_t>(payload.size());
    header[0] = static_cast<uint8_t>((n >> 24U) & 0xFFU);
    header[1] = static_cast<uint8_t>((n >> 16U) & 0xFFU);
    header[2] = static_cast<uint8_t>((n >> 8U) & 0xFFU);
    header[3] = static_cast<uint8_t>(n & 0xFFU);

    Status st = send_all_timed(fd, header, 4, timeout_ms);
    if (!st.ok()) {
        return st;
    }
    if (!payload.empty()) {
        return send_all_timed(fd, payload.data(), payload.size(), timeout_ms);
    }
    return Status::Ok();
}

Result<std::vector<uint8_t>> Protocol::recv_frame(int fd, int timeout_ms) {
    uint8_t header[4];
    Status st = recv_all_timed(fd, header, 4, timeout_ms);
    if (!st.ok()) {
        return st;
    }
    uint32_t n = (static_cast<uint32_t>(header[0]) << 24U) |
                 (static_cast<uint32_t>(header[1]) << 16U) |
                 (static_cast<uint32_t>(header[2]) << 8U) |
                 static_cast<uint32_t>(header[3]);
    if (n == 0 || n > kMaxFrameBytes) {
        return Status::InvalidArgument("invalid frame length");
    }
    std::vector<uint8_t> payload(n);
    st = recv_all_timed(fd, payload.data(), n, timeout_ms);
    if (!st.ok()) {
        return st;
    }
    return payload;
}

}  // namespace atlas
