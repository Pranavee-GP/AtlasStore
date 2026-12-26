#pragma once

#include "atlas/common/status.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace atlas {

struct Request {
    std::string op;
    std::vector<std::string> args;
};

struct Response {
    StatusCode status = StatusCode::OK;
    std::string message;
    std::vector<std::string> items;

    static Response Ok(std::vector<std::string> items = {}, std::string msg = "OK") {
        return Response{StatusCode::OK, std::move(msg), std::move(items)};
    }

    static Response FromStatus(const Status& st) {
        return Response{st.code(), st.ok() ? "OK" : st.message(), {}};
    }
};

// Binary-safe length-prefixed wire protocol over TCP.
// Outer frame: [payload_len: 4B BE][payload]
// Request payload:  [op_len: 4B BE][op][arg_count: 4B BE]([arg_len: 4B BE][arg])*
// Response payload: [status_code: 4B BE][msg_len: 4B BE][msg][item_count: 4B BE]([item_len: 4B BE][item])*
class Protocol {
public:
    static constexpr uint32_t kMaxFrameBytes = 4U * 1024U * 1024U;

    static std::vector<uint8_t> encode_request(const Request& req);
    static Result<Request> decode_request(const uint8_t* data, size_t len);

    static std::vector<uint8_t> encode_response(const Response& resp);
    static Result<Response> decode_response(const uint8_t* data, size_t len);

    static Status send_frame(int fd, const std::vector<uint8_t>& payload, int timeout_ms);
    static Result<std::vector<uint8_t>> recv_frame(int fd, int timeout_ms);
};

}  // namespace atlas
