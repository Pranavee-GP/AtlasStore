#include "atlas/distributed/node.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <iostream>
#include <string>
#include <thread>

namespace {
std::atomic<bool> g_stop{false};
void handle_signal(int) {
    g_stop.store(true, std::memory_order_release);
}
}  // namespace

static void print_usage(const char* prog) {
    std::cout << "Usage: " << prog << " [options]\n"
              << "  --id <node_id>          Node identifier (default: node1)\n"
              << "  --host <ip>             Bind address (default: 127.0.0.1)\n"
              << "  --port <port>           TCP port (default: 7001)\n"
              << "  --data <dir>            Storage directory (default: ./data/node1)\n"
              << "  --threads <n>           Worker thread count (default: 4)\n"
              << "  --sync <always|batch|none> WAL durability policy (default: batch)\n"
              << "  --memtable-kb <kb>      MemTable flush threshold in KiB (default: 256)\n";
}

int main(int argc, char** argv) {
    atlas::NodeConfig cfg;
    cfg.node_id = "node1";
    cfg.server.host = "127.0.0.1";
    cfg.server.port = 7001;
    cfg.server.worker_threads = 4;
    cfg.storage.data_dir = "./data/node1";

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto next_val = [&](const std::string& flag) -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for " << flag << "\n";
                std::exit(1);
            }
            return argv[++i];
        };

        if (arg == "--id") {
            cfg.node_id = next_val(arg);
        } else if (arg == "--host") {
            cfg.server.host = next_val(arg);
        } else if (arg == "--port") {
            cfg.server.port = static_cast<uint16_t>(std::stoi(next_val(arg)));
        } else if (arg == "--data") {
            cfg.storage.data_dir = next_val(arg);
        } else if (arg == "--threads") {
            cfg.server.worker_threads = static_cast<size_t>(std::stoul(next_val(arg)));
        } else if (arg == "--memtable-kb") {
            cfg.storage.memtable_max_bytes = static_cast<size_t>(std::stoul(next_val(arg))) * 1024U;
        } else if (arg == "--sync") {
            std::string mode = next_val(arg);
            if (mode == "always") {
                cfg.storage.wal_sync_policy = atlas::SyncPolicy::ALWAYS;
            } else if (mode == "batch") {
                cfg.storage.wal_sync_policy = atlas::SyncPolicy::BATCH;
            } else if (mode == "none") {
                cfg.storage.wal_sync_policy = atlas::SyncPolicy::NONE;
            } else {
                std::cerr << "Unknown sync mode: " << mode << "\n";
                return 1;
            }
        } else if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            print_usage(argv[0]);
            return 1;
        }
    }

    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);
    std::signal(SIGPIPE, SIG_IGN);

    atlas::Node node(cfg);
    atlas::Status st = node.start();
    if (!st.ok()) {
        std::cerr << "Failed to start node: " << st.to_string() << "\n";
        return 1;
    }

    std::cout << "AtlasStore node '" << cfg.node_id << "' listening on "
              << cfg.server.host << ":" << node.port()
              << " (data_dir=" << cfg.storage.data_dir << ")\n"
              << std::flush;

    while (!g_stop.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::cout << "\nShutting down node '" << cfg.node_id << "'...\n";
    node.stop();
    return 0;
}
