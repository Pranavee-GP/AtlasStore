#pragma once

#include "atlas/common/config.hpp"
#include "atlas/common/status.hpp"
#include "atlas/database/database.hpp"
#include "atlas/network/request_handler.hpp"
#include "atlas/network/request_router.hpp"
#include "atlas/network/tcp_server.hpp"

#include <memory>
#include <string>

namespace atlas {

// Self-contained storage node combining a persistent Database with a multi-threaded TcpServer.
class Node {
public:
    explicit Node(NodeConfig config);
    ~Node();

    Node(const Node&) = delete;
    Node& operator=(const Node&) = delete;

    Status start();
    void stop();

    bool is_running() const noexcept;
    const std::string& node_id() const noexcept { return config_.node_id; }
    uint16_t port() const noexcept;
    Database& database() noexcept { return *db_; }
    const Database& database() const noexcept { return *db_; }

private:
    NodeConfig config_;
    std::unique_ptr<Database> db_;
    std::shared_ptr<LocalRequestHandler> handler_;
    std::shared_ptr<RequestRouter> router_;
    std::unique_ptr<TcpServer> server_;
};

}  // namespace atlas
