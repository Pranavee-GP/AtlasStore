#include "test_framework.hpp"

#include "atlas/distributed/node.hpp"
#include "atlas/network/protocol.hpp"
#include "atlas/network/tcp_client.hpp"

#include <arpa/inet.h>
#include <atomic>
#include <filesystem>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace atlas;
namespace fs = std::filesystem;

namespace {

std::string make_temp_dir(const std::string& suffix) {
    std::string dir = "/tmp/atlas_net_" + suffix;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

}  // namespace

ATLAS_TEST(ProtocolRoundTripAndValidation) {
    Request req{"PUT", {"key with spaces", std::string("val\0binary\nline", 15)}};
    auto enc = Protocol::encode_request(req);
    auto dec = Protocol::decode_request(enc.data(), enc.size());
    ASSERT_TRUE(dec.ok());
    ASSERT_EQ(dec.value().op, req.op);
    ASSERT_EQ(dec.value().args.size(), 2U);
    ASSERT_EQ(dec.value().args[0], req.args[0]);
    ASSERT_EQ(dec.value().args[1], req.args[1]);

    Response resp = Response::Ok({"item1", "item2"}, "done");
    auto renc = Protocol::encode_response(resp);
    auto rdec = Protocol::decode_response(renc.data(), renc.size());
    ASSERT_TRUE(rdec.ok());
    ASSERT_EQ(rdec.value().status, StatusCode::OK);
    ASSERT_EQ(rdec.value().message, "done");
    ASSERT_EQ(rdec.value().items.size(), 2U);

    // Truncated payload must fail cleanly
    ASSERT_FALSE(Protocol::decode_request(enc.data(), 3).ok());
    ASSERT_FALSE(Protocol::decode_response(renc.data(), 3).ok());
}

ATLAS_TEST(TcpServerClientCrudScanQueryAndDisconnect) {
    NodeConfig cfg;
    cfg.node_id = "net_node";
    cfg.server.host = "127.0.0.1";
    cfg.server.port = 0;  // OS assigns free ephemeral port
    cfg.server.worker_threads = 4;
    cfg.storage.data_dir = make_temp_dir("tcp_crud");

    Node node(cfg);
    ASSERT_TRUE(node.start().ok());
    const uint16_t port = node.port();
    ASSERT_TRUE(port > 0);

    TcpClient client;
    ASSERT_TRUE(client.connect("127.0.0.1", port, 2000).ok());

    auto r_health = client.send_request(Request{"HEALTH", {}});
    ASSERT_TRUE(r_health.ok());
    ASSERT_EQ(r_health.value().status, StatusCode::OK);
    ASSERT_EQ(r_health.value().items[0], "net_node");

    ASSERT_EQ(
        client.send_request(Request{"PUT", {"user:1", "team=core;role=sde"}}).value().status,
        StatusCode::OK);
    ASSERT_EQ(
        client.send_request(Request{"PUT", {"user:2", "team=core;role=lead"}}).value().status,
        StatusCode::OK);

    auto r_get = client.send_request(Request{"GET", {"user:1"}});
    ASSERT_EQ(r_get.value().status, StatusCode::OK);
    ASSERT_EQ(r_get.value().items[0], "team=core;role=sde");

    ASSERT_EQ(
        client.send_request(Request{"UPDATE", {"user:1", "team=storage;role=sde"}}).value().status,
        StatusCode::OK);
    ASSERT_EQ(
        client.send_request(Request{"UPDATE", {"missing", "x"}}).value().status,
        StatusCode::NOT_FOUND);

    auto r_exists = client.send_request(Request{"EXISTS", {"user:1"}});
    ASSERT_EQ(r_exists.value().items[0], "1");

    auto r_scan = client.send_request(Request{"SCAN", {"user:"}});
    ASSERT_EQ(r_scan.value().status, StatusCode::OK);
    ASSERT_EQ(r_scan.value().items.size(), 6U);  // 2 entries * (key, val, ts)

    auto r_query = client.send_request(Request{"QUERY_INDEX", {"role", "sde"}});
    ASSERT_EQ(r_query.value().status, StatusCode::OK);
    ASSERT_EQ(r_query.value().items.size(), 3U);
    ASSERT_EQ(r_query.value().items[0], "user:1");

    ASSERT_EQ(client.send_request(Request{"DELETE", {"user:2"}}).value().status, StatusCode::OK);
    ASSERT_EQ(client.send_request(Request{"GET", {"user:2"}}).value().status, StatusCode::NOT_FOUND);

    // Simulate abrupt client disconnect after partial frame header
    {
        int raw_fd = ::socket(AF_INET, SOCK_STREAM, 0);
        ASSERT_TRUE(raw_fd >= 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        ASSERT_EQ(::connect(raw_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)), 0);
        const char partial[2] = {0, 1};
        (void)::send(raw_fd, partial, 2, MSG_NOSIGNAL);
        ::close(raw_fd);
    }

    // Server must remain responsive after abrupt disconnect
    auto r_after = client.send_request(Request{"GET", {"user:1"}});
    ASSERT_TRUE(r_after.ok());
    ASSERT_EQ(r_after.value().items[0], "team=storage;role=sde");

    // Concurrent multi-client test
    std::atomic<int> err_count{0};
    std::vector<std::thread> clients;
    for (int c = 0; c < 4; ++c) {
        clients.emplace_back([&, c]() {
            TcpClient tc;
            if (!tc.connect("127.0.0.1", port, 2000).ok()) {
                err_count.fetch_add(1);
                return;
            }
            for (int i = 0; i < 30; ++i) {
                std::string k = "c" + std::to_string(c) + "_" + std::to_string(i);
                auto p = tc.send_request(Request{"PUT", {k, "v"}});
                if (!p.ok() || p.value().status != StatusCode::OK) {
                    err_count.fetch_add(1);
                }
                auto g = tc.send_request(Request{"GET", {k}});
                if (!g.ok() || g.value().status != StatusCode::OK || g.value().items[0] != "v") {
                    err_count.fetch_add(1);
                }
            }
        });
    }
    for (auto& t : clients) {
        t.join();
    }
    ASSERT_EQ(err_count.load(), 0);

    client.close();
    node.stop();
}

ATLAS_TEST_MAIN()
