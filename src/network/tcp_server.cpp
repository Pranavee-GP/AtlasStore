#include "atlas/network/tcp_server.hpp"
#include "atlas/network/protocol.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace atlas {

TcpServer::TcpServer(
    ServerConfig config,
    std::shared_ptr<RequestRouter> router,
    MetricsCollector* metrics)
    : config_(std::move(config)), router_(std::move(router)), metrics_(metrics) {}

TcpServer::~TcpServer() {
    stop();
}

Status TcpServer::start() {
    if (running_.load(std::memory_order_acquire)) {
        return Status::Ok();
    }

    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return Status::IoError(std::string("socket() failed: ") + std::strerror(errno));
    }

    int opt = 1;
    (void)::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(config_.port);
    if (config_.host.empty() || config_.host == "0.0.0.0") {
        addr.sin_addr.s_addr = INADDR_ANY;
    } else if (::inet_pton(AF_INET, config_.host.c_str(), &addr.sin_addr) != 1) {
        ::close(fd);
        return Status::InvalidArgument("invalid bind IP address: " + config_.host);
    }

    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        int err = errno;
        ::close(fd);
        return Status::IoError("bind() failed on port " + std::to_string(config_.port) + ": " +
                               std::strerror(err));
    }

    if (::listen(fd, 128) != 0) {
        int err = errno;
        ::close(fd);
        return Status::IoError(std::string("listen() failed: ") + std::strerror(err));
    }

    sockaddr_in bound_addr{};
    socklen_t len = sizeof(bound_addr);
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&bound_addr), &len) == 0) {
        bound_port_ = ntohs(bound_addr.sin_port);
    } else {
        bound_port_ = config_.port;
    }

    listen_fd_ = fd;
    conn_mgr_ = std::make_unique<ConnectionManager>(config_.max_connections, metrics_);
    pool_ = std::make_unique<ThreadPool>(config_.worker_threads, config_.max_queue_size);
    running_.store(true, std::memory_order_release);

    accept_thread_ = std::thread([this]() { accept_loop(); });
    return Status::Ok();
}

void TcpServer::stop() {
    bool expected = true;
    if (!running_.compare_exchange_strong(expected, false, std::memory_order_acq_rel)) {
        return;
    }

    if (listen_fd_ >= 0) {
        ::shutdown(listen_fd_, SHUT_RDWR);
    }
    if (accept_thread_.joinable()) {
        accept_thread_.join();
    }
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
    if (conn_mgr_) {
        conn_mgr_->shutdown_all();
    }
    if (pool_) {
        pool_->shutdown(true);
    }
}

void TcpServer::accept_loop() {
    while (running_.load(std::memory_order_acquire)) {
        struct pollfd pfd{};
        pfd.fd = listen_fd_;
        pfd.events = POLLIN;
        int pr = ::poll(&pfd, 1, 100);
        if (pr <= 0) {
            continue;
        }
        if (!(pfd.revents & POLLIN)) {
            continue;
        }

        sockaddr_in client_addr{};
        socklen_t client_len = sizeof(client_addr);
        int client_fd = ::accept(listen_fd_, reinterpret_cast<sockaddr*>(&client_addr), &client_len);
        if (client_fd < 0) {
            continue;
        }

        int nodelay = 1;
        (void)::setsockopt(client_fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));

        if (!conn_mgr_->register_connection(client_fd)) {
            if (metrics_) {
                metrics_->inc_rejected_requests();
            }
            Response busy = Response::FromStatus(Status::Unavailable("connection limit reached"));
            (void)Protocol::send_frame(client_fd, Protocol::encode_response(busy), 500);
            ::close(client_fd);
            continue;
        }

        bool submitted = pool_->try_submit([this, client_fd]() { handle_client(client_fd); });
        if (!submitted) {
            if (metrics_) {
                metrics_->inc_rejected_requests();
            }
            Response busy = Response::FromStatus(Status::Unavailable("server worker queue full"));
            (void)Protocol::send_frame(client_fd, Protocol::encode_response(busy), 500);
            conn_mgr_->unregister_connection(client_fd);
            ::close(client_fd);
        }
    }
}

void TcpServer::handle_client(int client_fd) {
    while (running_.load(std::memory_order_acquire)) {
        auto frame_res = Protocol::recv_frame(client_fd, config_.io_timeout_ms);
        if (!frame_res.ok()) {
            // Normal client EOF, timeout, or abrupt disconnect.
            break;
        }

        auto req_res = Protocol::decode_request(frame_res.value().data(), frame_res.value().size());
        Response resp;
        if (!req_res.ok()) {
            resp = Response::FromStatus(req_res.status());
        } else {
            resp = router_->route(req_res.value());
        }

        Status send_st = Protocol::send_frame(
            client_fd, Protocol::encode_response(resp), config_.io_timeout_ms);
        if (!send_st.ok()) {
            break;
        }
    }

    conn_mgr_->unregister_connection(client_fd);
    ::close(client_fd);
}

}  // namespace atlas
