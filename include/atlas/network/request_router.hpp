#pragma once

#include "atlas/network/protocol.hpp"
#include "atlas/network/request_handler.hpp"

#include <memory>

namespace atlas {

// Validates framed requests and routes them to an injected IRequestHandler.
class RequestRouter {
public:
    explicit RequestRouter(std::shared_ptr<IRequestHandler> handler);

    Response route(const Request& req) const;

private:
    static Status validate_request(const Request& req);

    std::shared_ptr<IRequestHandler> handler_;
};

}  // namespace atlas
