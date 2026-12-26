#include "atlas/network/request_router.hpp"

namespace atlas {

RequestRouter::RequestRouter(std::shared_ptr<IRequestHandler> handler)
    : handler_(std::move(handler)) {}

Status RequestRouter::validate_request(const Request& req) {
    const std::string& op = req.op;
    if (op.empty()) {
        return Status::InvalidArgument("operation name must not be empty");
    }
    if (op == "PUT" || op == "UPDATE") {
        if (req.args.size() != 2) {
            return Status::InvalidArgument(op + " requires 2 arguments: <key> <value>");
        }
        return Status::Ok();
    }
    if (op == "GET" || op == "DELETE" || op == "EXISTS" || op == "REPL_GET") {
        if (req.args.size() != 1) {
            return Status::InvalidArgument(op + " requires 1 argument: <key>");
        }
        return Status::Ok();
    }
    if (op == "SCAN") {
        if (req.args.empty() || req.args.size() > 2) {
            return Status::InvalidArgument("SCAN requires 1 or 2 arguments: <prefix> [limit]");
        }
        return Status::Ok();
    }
    if (op == "QUERY_RANGE" || op == "QUERY_INDEX") {
        if (req.args.size() < 2 || req.args.size() > 3) {
            return Status::InvalidArgument(op + " requires 2 or 3 arguments");
        }
        return Status::Ok();
    }
    if (op == "REPL_PUT") {
        if (req.args.size() != 3) {
            return Status::InvalidArgument("REPL_PUT requires 3 arguments: <key> <value> <ts>");
        }
        return Status::Ok();
    }
    if (op == "REPL_DELETE") {
        if (req.args.size() != 2) {
            return Status::InvalidArgument("REPL_DELETE requires 2 arguments: <key> <ts>");
        }
        return Status::Ok();
    }
    if (op == "HEALTH" || op == "STATS" || op == "FLUSH" || op == "COMPACT" ||
        op == "SYNC_EXPORT") {
        return Status::Ok();
    }
    return Status::InvalidArgument("unknown operation: " + op);
}

Response RequestRouter::route(const Request& req) const {
    if (!handler_) {
        return Response::FromStatus(Status::InternalError("no request handler registered"));
    }
    Status valid = validate_request(req);
    if (!valid.ok()) {
        return Response::FromStatus(valid);
    }
    return handler_->handle(req);
}

}  // namespace atlas
