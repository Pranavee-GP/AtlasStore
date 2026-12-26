#include "atlas/distributed/cluster_router.hpp"
#include "atlas/network/request_router.hpp"
#include "atlas/network/tcp_server.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {
std::atomic<bool> g_stop{false};
void handle_signal(int) {
    g_stop.store(true, std::memory_order_release);
}

std::vector<atlas::NodeEndpoint> parse_nodes(const std::string& spec) {
    std::vector<atlas::NodeEndpoint> out;
    std::stringstream ss(spec);
    std::string item;
    while (std::getline(ss, item, ',')) {
        if (item.empty()) {
            continue;
        }
        auto eq = item.find('=');
        auto colon = item.rfind(':');
        if (eq == std::string::npos || colon == std::string::npos || colon <= eq) {
            std::cerr << "Invalid node spec (expected id=host:port): " << item << "\n";
            std::exit(1);
        }
        atlas::NodeEndpoint ep;
        ep.node_id = item.substr(0, eq);
        ep.host = item.substr(eq + 1, colon - eq - 1);
        ep.port = static_cast<uint16_t>(std::stoi(item.substr(colon + 1)));
        out.push_back(std::move(ep));
    }
    return out;
}
}  // namespace

static void print_usage(const char* prog) {
    std::cout << "Usage: " << prog << " [options]\n"
              << "  --host <ip>       Bind address (default: 127.0.0.1)\n"
              << "  --port <port>     Router TCP port (default: 7000)\n"
              << "  --nodes <spec>    Comma-separated id=host:port list\n"
              << "                    (default: node1=127.0.0.1:7001,node2=127.0.0.1:7002,node3=127.0.0.1:7003)\n"
              << "  --rf <n>          Replication factor N (default: 3)\n"
              << "  --w <n>           Write quorum W (default: 2)\n"
              << "  --r <n>           Read quorum R (default: 2)\n"
              << "  --threads <n>     Worker thread count (default: 4)\n";
}

int main(int argc, char** argv) {
    atlas::ServerConfig scfg;
    scfg.host = "127.0.0.1";
    scfg.port = 7000;
    scfg.worker_threads = 4;

    atlas::ClusterConfig ccfg;
    std::string nodes_spec = "node1=127.0.0.1:7001,node2=127.0.0.1:7002,node3=127.0.0.1:7003";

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
            scfg.host = next_val(arg);
        } else if (arg == "--port") {
            scfg.port = static_cast<uint16_t>(std::stoi(next_val(arg)));
        } else if (arg == "--nodes") {
            nodes_spec = next_val(arg);
        } else if (arg == "--rf") {
            ccfg.replication_factor = static_cast<size_t>(std::stoul(next_val(arg)));
        } else if (arg == "--w") {
            ccfg.write_quorum = static_cast<size_t>(std::stoul(next_val(arg)));
        } else if (arg == "--r") {
            ccfg.read_quorum = static_cast<size_t>(std::stoul(next_val(arg)));
        } else if (arg == "--threads") {
            scfg.worker_threads = static_cast<size_t>(std::stoul(next_val(arg)));
        } else if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            print_usage(argv[0]);
            return 1;
        }
    }

    ccfg.nodes = parse_nodes(nodes_spec);

    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);
    std::signal(SIGPIPE, SIG_IGN);

    auto cluster_router = std::make_shared<atlas::ClusterRouter>(ccfg);
    atlas::Status st = cluster_router->start();
    if (!st.ok()) {
        std::cerr << "Failed to start cluster router: " << st.to_string() << "\n";
        return 1;
    }

    auto req_router = std::make_shared<atlas::RequestRouter>(cluster_router);
    atlas::TcpServer server(scfg, req_router);
    st = server.start();
    if (!st.ok()) {
        std::cerr << "Failed to start router TCP server: " << st.to_string() << "\n";
        cluster_router->stop();
        return 1;
    }

    std::cout << "AtlasStore cluster router listening on " << scfg.host << ":" << server.bound_port()
              << " (nodes=" << ccfg.nodes.size()
              << " N=" << ccfg.replication_factor
              << " W=" << ccfg.write_quorum
              << " R=" << ccfg.read_quorum << ")\n"
              << std::flush;

    while (!g_stop.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::cout << "\nShutting down cluster router...\n";
    server.stop();
    cluster_router->stop();
    return 0;
}
