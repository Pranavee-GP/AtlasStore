#pragma once

#include "atlas/database/database.hpp"
#include "atlas/network/protocol.hpp"

namespace atlas {

// Polymorphic request handler interface implemented by LocalRequestHandler and ClusterRouter.
class IRequestHandler {
public:
    virtual ~IRequestHandler() = default;
    virtual Response handle(const Request& req) = 0;
};

// Executes client and internal replica RPC commands against a local Database instance.
class LocalRequestHandler : public IRequestHandler {
public:
    explicit LocalRequestHandler(Database& db, std::string node_id = "local");

    Response handle(const Request& req) override;

private:
    Database& db_;
    std::string node_id_;
};

}  // namespace atlas
