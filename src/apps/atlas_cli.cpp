#include "atlas/network/protocol.hpp"
#include "atlas/network/tcp_client.hpp"

#include <algorithm>
#include <cctype>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::vector<std::string> tokenize_command(const std::string& line) {
    std::vector<std::string> tokens;
    size_t i = 0;
    const size_t n = line.size();
    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(line[i]))) {
            ++i;
        }
        if (i >= n) {
            break;
        }
        std::string tok;
        if (line[i] == '"' || line[i] == '\'') {
            char quote = line[i++];
            while (i < n && line[i] != quote) {
                if (line[i] == '\\' && i + 1 < n) {
                    ++i;
                }
                tok.push_back(line[i++]);
            }
            if (i < n && line[i] == quote) {
                ++i;
            }
        } else {
            while (i < n && !std::isspace(static_cast<unsigned char>(line[i]))) {
                tok.push_back(line[i++]);
            }
        }
        tokens.push_back(std::move(tok));
    }
    return tokens;
}

std::string to_upper(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

void print_help() {
    std::cout << "AtlasStore CLI Commands:\n"
              << "  PUT <key> <value>                    Insert or overwrite a key-value record\n"
              << "  GET <key>                            Retrieve value by key\n"
              << "  UPDATE <key> <value>                 Update an existing key (fails if absent)\n"
              << "  DELETE <key>                         Delete a key\n"
              << "  EXISTS <key>                         Check if key exists (true/false)\n"
              << "  SCAN <prefix> [limit]                Prefix scan in sorted key order\n"
              << "  QUERY RANGE <start> <end> [limit]    Ordered key range query\n"
              << "  QUERY INDEX <field> <val> [limit]    Secondary attribute index lookup\n"
              << "  QUERY <field>=<val> [limit]          Shorthand for QUERY INDEX\n"
              << "  FLUSH                                Flush MemTable to SSTable (node mode)\n"
              << "  COMPACT                              Trigger SSTable compaction (node mode)\n"
              << "  STATS                                Show storage/router metrics\n"
              << "  HEALTH                               Show node or cluster health\n"
              << "  HELP                                 Show this help\n"
              << "  QUIT / EXIT                          Exit CLI\n";
}

bool build_request(const std::vector<std::string>& tokens, atlas::Request& req, std::string& err) {
    if (tokens.empty()) {
        return false;
    }
    std::string cmd = to_upper(tokens[0]);
    if (cmd == "PUT" || cmd == "UPDATE") {
        if (tokens.size() < 3) {
            err = "Usage: " + cmd + " <key> <value>";
            return false;
        }
        // Rejoin trailing unquoted tokens as value if user passed unquoted multi-word value
        std::string val = tokens[2];
        for (size_t i = 3; i < tokens.size(); ++i) {
            val += " " + tokens[i];
        }
        req = atlas::Request{cmd, {tokens[1], val}};
        return true;
    }
    if (cmd == "GET" || cmd == "DELETE" || cmd == "EXISTS") {
        if (tokens.size() != 2) {
            err = "Usage: " + cmd + " <key>";
            return false;
        }
        req = atlas::Request{cmd, {tokens[1]}};
        return true;
    }
    if (cmd == "SCAN") {
        if (tokens.size() < 2 || tokens.size() > 3) {
            err = "Usage: SCAN <prefix> [limit]";
            return false;
        }
        req.op = "SCAN";
        req.args.assign(tokens.begin() + 1, tokens.end());
        return true;
    }
    if (cmd == "QUERY") {
        if (tokens.size() < 2) {
            err = "Usage: QUERY RANGE <start> <end> [limit] | QUERY INDEX <field> <value> [limit] | QUERY <field>=<value> [limit]";
            return false;
        }
        std::string sub = to_upper(tokens[1]);
        if (sub == "RANGE") {
            if (tokens.size() < 4 || tokens.size() > 5) {
                err = "Usage: QUERY RANGE <start> <end> [limit]";
                return false;
            }
            req.op = "QUERY_RANGE";
            req.args.assign(tokens.begin() + 2, tokens.end());
            return true;
        }
        if (sub == "INDEX") {
            if (tokens.size() < 4 || tokens.size() > 5) {
                err = "Usage: QUERY INDEX <field> <value> [limit]";
                return false;
            }
            req.op = "QUERY_INDEX";
            req.args.assign(tokens.begin() + 2, tokens.end());
            return true;
        }
        auto eq = tokens[1].find('=');
        if (eq != std::string::npos && eq > 0 && eq + 1 < tokens[1].size()) {
            req.op = "QUERY_INDEX";
            req.args = {tokens[1].substr(0, eq), tokens[1].substr(eq + 1)};
            if (tokens.size() >= 3) {
                req.args.push_back(tokens[2]);
            }
            return true;
        }
        err = "Invalid QUERY syntax. Try HELP.";
        return false;
    }
    if (cmd == "FLUSH" || cmd == "COMPACT" || cmd == "STATS" || cmd == "HEALTH") {
        req = atlas::Request{cmd, {}};
        return true;
    }
    err = "Unknown command: " + tokens[0] + " (type HELP)";
    return false;
}

void print_response(const std::string& op, const atlas::Response& resp) {
    if (resp.status != atlas::StatusCode::OK) {
        std::cout << "ERR [" << atlas::status_code_name(resp.status) << "] " << resp.message << "\n";
        return;
    }
    if (op == "GET") {
        if (!resp.items.empty()) {
            std::cout << resp.items[0] << "\n";
        }
    } else if (op == "EXISTS") {
        std::cout << (!resp.items.empty() && resp.items[0] == "1" ? "true" : "false") << "\n";
    } else if (op == "SCAN" || op == "QUERY_RANGE" || op == "QUERY_INDEX") {
        if (resp.items.empty()) {
            std::cout << "(empty)\n";
        } else {
            for (size_t i = 0; i + 2 < resp.items.size(); i += 3) {
                std::cout << resp.items[i] << " => " << resp.items[i + 1] << "\n";
            }
        }
    } else if (!resp.items.empty()) {
        for (size_t i = 0; i < resp.items.size(); ++i) {
            if (i > 0) {
                std::cout << " ";
            }
            std::cout << resp.items[i];
        }
        std::cout << "\n";
    } else {
        std::cout << "OK\n";
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::string host = "127.0.0.1";
    uint16_t port = 7000;
    std::string single_cmd;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto next_val = [&](const std::string& flag) -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for " << flag << "\n";
                std::exit(1);
            }
            return argv[++i];
        };
        if (arg == "--host") {
            host = next_val(arg);
        } else if (arg == "--port") {
            port = static_cast<uint16_t>(std::stoi(next_val(arg)));
        } else if (arg == "--cmd" || arg == "-c") {
            single_cmd = next_val(arg);
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: " << argv[0] << " [--host 127.0.0.1] [--port 7000] [--cmd \"...\"]\n";
            print_help();
            return 0;
        }
    }

    atlas::TcpClient client;
    atlas::Status st = client.connect(host, port, 3000);
    if (!st.ok()) {
        std::cerr << "Failed to connect to " << host << ":" << port << " (" << st.to_string() << ")\n";
        return 1;
    }

    auto execute_line = [&](const std::string& line) -> bool {
        auto tokens = tokenize_command(line);
        if (tokens.empty()) {
            return true;
        }
        std::string upper = to_upper(tokens[0]);
        if (upper == "QUIT" || upper == "EXIT") {
            return false;
        }
        if (upper == "HELP") {
            print_help();
            return true;
        }
        atlas::Request req;
        std::string err;
        if (!build_request(tokens, req, err)) {
            std::cout << "ERR [INVALID_ARGUMENT] " << err << "\n";
            return true;
        }
        auto res = client.send_request(req, 5000);
        if (!res.ok()) {
            std::cout << "ERR [" << atlas::status_code_name(res.status().code()) << "] "
                      << res.status().message() << "\n";
            return true;
        }
        print_response(req.op, res.value());
        return true;
    };

    if (!single_cmd.empty()) {
        execute_line(single_cmd);
        return 0;
    }

    std::cout << "Connected to AtlasStore at " << host << ":" << port
              << ". Type HELP for commands.\n";
    std::string line;
    while (true) {
        std::cout << "atlas> " << std::flush;
        if (!std::getline(std::cin, line)) {
            break;
        }
        if (!execute_line(line)) {
            break;
        }
    }
    return 0;
}
