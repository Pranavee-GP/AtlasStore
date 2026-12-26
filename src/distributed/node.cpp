#include "atlas/distributed/node.hpp"

namespace atlas {

Node::Node(NodeConfig config) : config_(std::move(config)) {}

Node::~Node() {
    stop();
}

Status Node::start() {
    if (server_ && server_->is_running()) {
        return Status::Ok();
    }
    db_ = std::make_unique<Database>(config_.storage);
    Status st = db_->open();
    if (!st.ok()) {
        db_.reset();
        return st;
    }

    handler_ = std::make_shared<LocalRequestHandler>(*db_, config_.node_id);
    router_ = std::make_shared<RequestRouter>(handler_);
    server_ = std::make_unique<TcpServer>(config_.server, router_, &db_->metrics());

    st = server_->start();
    if (!st.ok()) {
        server_.reset();
        db_->close();
        db_.reset();
        return st;
    }
    return Status::Ok();
}

void Node::stop() {
    if (server_) {
        server_->stop();
        server_.reset();
    }
    router_.reset();
    handler_.reset();
    if (db_) {
        db_->close();
        db_.reset();
    }
}

bool Node::is_running() const noexcept {
    return server_ && server_->is_running();
}

uint16_t Node::port() const noexcept {
    return server_ ? server_->bound_port() : config_.server.port;
}

}  // namespace atlas
