#pragma once

#include <optional>
#include <string>
#include <utility>

namespace atlas {

enum class StatusCode : int {
    OK = 0,
    NOT_FOUND = 1,
    ALREADY_EXISTS = 2,
    INVALID_ARGUMENT = 3,
    IO_ERROR = 4,
    CORRUPTION = 5,
    TIMEOUT = 6,
    UNAVAILABLE = 7,
    QUORUM_FAILED = 8,
    INTERNAL_ERROR = 9,
    SHUTDOWN = 10
};

inline const char* status_code_name(StatusCode code) {
    switch (code) {
        case StatusCode::OK: return "OK";
        case StatusCode::NOT_FOUND: return "NOT_FOUND";
        case StatusCode::ALREADY_EXISTS: return "ALREADY_EXISTS";
        case StatusCode::INVALID_ARGUMENT: return "INVALID_ARGUMENT";
        case StatusCode::IO_ERROR: return "IO_ERROR";
        case StatusCode::CORRUPTION: return "CORRUPTION";
        case StatusCode::TIMEOUT: return "TIMEOUT";
        case StatusCode::UNAVAILABLE: return "UNAVAILABLE";
        case StatusCode::QUORUM_FAILED: return "QUORUM_FAILED";
        case StatusCode::INTERNAL_ERROR: return "INTERNAL_ERROR";
        case StatusCode::SHUTDOWN: return "SHUTDOWN";
    }
    return "UNKNOWN";
}

class Status {
public:
    Status() : code_(StatusCode::OK) {}
    Status(StatusCode code, std::string message)
        : code_(code), message_(std::move(message)) {}

    static Status Ok() { return Status(); }
    static Status NotFound(std::string msg = "key not found") {
        return Status(StatusCode::NOT_FOUND, std::move(msg));
    }
    static Status AlreadyExists(std::string msg = "key already exists") {
        return Status(StatusCode::ALREADY_EXISTS, std::move(msg));
    }
    static Status InvalidArgument(std::string msg) {
        return Status(StatusCode::INVALID_ARGUMENT, std::move(msg));
    }
    static Status IoError(std::string msg) {
        return Status(StatusCode::IO_ERROR, std::move(msg));
    }
    static Status Corruption(std::string msg) {
        return Status(StatusCode::CORRUPTION, std::move(msg));
    }
    static Status Timeout(std::string msg = "operation timed out") {
        return Status(StatusCode::TIMEOUT, std::move(msg));
    }
    static Status Unavailable(std::string msg = "service unavailable") {
        return Status(StatusCode::UNAVAILABLE, std::move(msg));
    }
    static Status QuorumFailed(std::string msg = "quorum not reached") {
        return Status(StatusCode::QUORUM_FAILED, std::move(msg));
    }
    static Status InternalError(std::string msg) {
        return Status(StatusCode::INTERNAL_ERROR, std::move(msg));
    }
    static Status Shutdown(std::string msg = "server shutting down") {
        return Status(StatusCode::SHUTDOWN, std::move(msg));
    }

    bool ok() const noexcept { return code_ == StatusCode::OK; }
    StatusCode code() const noexcept { return code_; }
    const std::string& message() const noexcept { return message_; }

    std::string to_string() const {
        if (ok()) {
            return "OK";
        }
        std::string out = status_code_name(code_);
        if (!message_.empty()) {
            out += ": ";
            out += message_;
        }
        return out;
    }

private:
    StatusCode code_;
    std::string message_;
};

template <typename T>
class Result {
public:
    Result(T value) : status_(Status::Ok()), value_(std::move(value)) {}
    Result(Status status) : status_(std::move(status)), value_(std::nullopt) {}

    bool ok() const noexcept { return status_.ok(); }
    const Status& status() const noexcept { return status_; }
    const T& value() const { return *value_; }
    T& value() { return *value_; }
    T&& take_value() { return std::move(*value_); }

private:
    Status status_;
    std::optional<T> value_;
};

}  // namespace atlas
