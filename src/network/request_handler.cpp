#include "atlas/network/request_handler.hpp"

#include <limits>
#include <sstream>

namespace atlas {

namespace {

size_t parse_limit(const std::string& s, size_t fallback) {
    try {
        return static_cast<size_t>(std::stoull(s));
    } catch (...) {
        return fallback;
    }
}

Timestamp parse_ts(const std::string& s, bool& ok) {
    try {
        ok = true;
        return static_cast<Timestamp>(std::stoull(s));
    } catch (...) {
        ok = false;
        return 0;
    }
}

}  // namespace

LocalRequestHandler::LocalRequestHandler(Database& db, std::string node_id)
    : db_(db), node_id_(std::move(node_id)) {}

Response LocalRequestHandler::handle(const Request& req) {
    const std::string& op = req.op;

    if (op == "PUT") {
        Status st = db_.put(req.args[0], req.args[1]);
        return Response::FromStatus(st);
    }
    if (op == "GET") {
        auto res = db_.get(req.args[0]);
        if (!res.ok()) {
            return Response::FromStatus(res.status());
        }
        return Response::Ok({res.take_value()});
    }
    if (op == "UPDATE") {
        Status st = db_.update(req.args[0], req.args[1]);
        return Response::FromStatus(st);
    }
    if (op == "DELETE") {
        Status st = db_.del(req.args[0]);
        return Response::FromStatus(st);
    }
    if (op == "EXISTS") {
        auto res = db_.exists(req.args[0]);
        if (!res.ok()) {
            return Response::FromStatus(res.status());
        }
        return Response::Ok({res.value() ? "1" : "0"});
    }
    if (op == "SCAN") {
        size_t limit = req.args.size() >= 2
                           ? parse_limit(req.args[1], std::numeric_limits<size_t>::max())
                           : std::numeric_limits<size_t>::max();
        auto res = db_.scan_prefix(req.args[0], limit);
        if (!res.ok()) {
            return Response::FromStatus(res.status());
        }
        std::vector<std::string> items;
        items.reserve(res.value().size() * 3);
        for (const auto& kv : res.value()) {
            items.push_back(kv.key);
            items.push_back(kv.value);
            items.push_back(std::to_string(kv.timestamp));
        }
        return Response::Ok(std::move(items));
    }
    if (op == "QUERY_RANGE") {
        size_t limit = req.args.size() >= 3
                           ? parse_limit(req.args[2], std::numeric_limits<size_t>::max())
                           : std::numeric_limits<size_t>::max();
        auto res = db_.range_query(req.args[0], req.args[1], limit);
        if (!res.ok()) {
            return Response::FromStatus(res.status());
        }
        std::vector<std::string> items;
        items.reserve(res.value().size() * 3);
        for (const auto& kv : res.value()) {
            items.push_back(kv.key);
            items.push_back(kv.value);
            items.push_back(std::to_string(kv.timestamp));
        }
        return Response::Ok(std::move(items));
    }
    if (op == "QUERY_INDEX") {
        size_t limit = req.args.size() >= 3
                           ? parse_limit(req.args[2], std::numeric_limits<size_t>::max())
                           : std::numeric_limits<size_t>::max();
        auto res = db_.query_index(req.args[0], req.args[1], limit);
        if (!res.ok()) {
            return Response::FromStatus(res.status());
        }
        std::vector<std::string> items;
        items.reserve(res.value().size() * 3);
        for (const auto& kv : res.value()) {
            items.push_back(kv.key);
            items.push_back(kv.value);
            items.push_back(std::to_string(kv.timestamp));
        }
        return Response::Ok(std::move(items));
    }
    if (op == "FLUSH") {
        return Response::FromStatus(db_.flush());
    }
    if (op == "COMPACT") {
        return Response::FromStatus(db_.compact());
    }
    if (op == "HEALTH") {
        return Response::Ok({node_id_, "UP"});
    }
    if (op == "STATS") {
        auto st = db_.stats();
        std::ostringstream oss;
        oss << "node=" << node_id_
            << " memtable_entries=" << st.memtable_entries
            << " memtable_bytes=" << st.memtable_bytes
            << " sstable_count=" << st.sstable_count
            << " secondary_index_entries=" << st.secondary_index_entries
            << " " << st.metrics.format();
        return Response::Ok({oss.str()});
    }
    if (op == "REPL_PUT") {
        bool ok = false;
        Timestamp ts = parse_ts(req.args[2], ok);
        if (!ok) {
            return Response::FromStatus(Status::InvalidArgument("invalid timestamp"));
        }
        return Response::FromStatus(db_.put_with_timestamp(req.args[0], req.args[1], ts));
    }
    if (op == "REPL_DELETE") {
        bool ok = false;
        Timestamp ts = parse_ts(req.args[1], ok);
        if (!ok) {
            return Response::FromStatus(Status::InvalidArgument("invalid timestamp"));
        }
        return Response::FromStatus(db_.del_with_timestamp(req.args[0], ts));
    }
    if (op == "REPL_GET") {
        auto res = db_.get_record(req.args[0]);
        if (!res.ok()) {
            return Response::FromStatus(res.status());
        }
        if (!res.value().has_value()) {
            return Response::Ok({"MISSING", "0", ""});
        }
        const auto& rec = *res.value();
        return Response::Ok({
            rec.tombstone ? "TOMBSTONE" : "LIVE",
            std::to_string(rec.timestamp),
            rec.value
        });
    }
    if (op == "SYNC_EXPORT") {
        auto res = db_.export_all_records();
        if (!res.ok()) {
            return Response::FromStatus(res.status());
        }
        std::vector<std::string> items;
        items.reserve(res.value().size() * 4);
        for (const auto& rec : res.value()) {
            items.push_back(rec.key);
            items.push_back(rec.value);
            items.push_back(std::to_string(rec.timestamp));
            items.push_back(rec.tombstone ? "1" : "0");
        }
        return Response::Ok(std::move(items));
    }

    return Response::FromStatus(Status::InvalidArgument("unsupported operation: " + op));
}

}  // namespace atlas
