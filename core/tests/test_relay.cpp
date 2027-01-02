// Forg3 relay: rooms reachable from any network through the relay server.
#include "harness.hpp"

#include <nexlevel/core/relay/build_key.hpp>
#include <nexlevel/core/relay/protocol.hpp>
#include <nexlevel/core/relay/relay_server.hpp>
#include <nexlevel/core/session/client.hpp>
#include <nexlevel/core/session/host.hpp>
#include <nexlevel/core/session/room_code.hpp>

#include <asio.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <memory>
#include <thread>
#include <system_error>

using namespace nexlevel;
using namespace nexlevel::session;
using sync::Op;
using sync::PropMap;

namespace {

bool waitFor(const std::function<void()>& pump, const std::function<bool()>& done, int ms) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < deadline) {
        pump();
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

std::string relayCode(const SessionHost& host) {
    RoomAddress a;
    a.relayRoom = host.relayRoomId();
    a.relayId = host.relayId();
    a.key = host.roomKey();
    return encodeRoomCode(a);
}

void testRelayCode() {
    RoomAddress a;
    a.relayRoom = 0x1EADBEEF;
    a.relayId = 7;
    a.key = 2047;
    auto code = encodeRoomCode(a);
    CHECK(code.size() == 11);  // 10 symbols + dash
    auto back = decodeRoomCode(code);
    CHECK(back && back->relayRoom == 0x1EADBEEF && back->key == 2047 && back->relayId == 7);
    int caught = 0, total = 0;
    for (std::size_t i = 0; i < code.size(); ++i) {
        if (code[i] == '-') continue;
        for (char c : std::string("0123456789ABCDEFGHJKMNPQRSTVWXYZ")) {
            if (c == code[i]) continue;
            auto bad = code;
            bad[i] = c;
            ++total;
            if (!decodeRoomCode(bad)) ++caught;
        }
    }
    std::printf("  relay code %s, %d/%d single-char typos caught\n", code.c_str(), caught, total);
    CHECK(caught * 100 >= total * 90);
}

void testRelaySession() {
    relay::RelayServer::Options many;
    many.maxNewConnectionsPerIpPerMinute = 1000000;  // this test asks for the room list all the time
    relay::RelayServer relayServer(many);
    std::string err;
    auto rport = relayServer.start(0, true, &err);
    CHECK(rport.has_value());
    if (!rport) return;

    SessionHost host(GameTarget::GD2208, "Host");
    CHECK(host.start(0, true));
    for (int i = 0; i < 20; ++i) host.submitLocal(Op::create(host.newId(), PropMap{{1, "1"}, {2, std::to_string(i * 30)}, {3, "105"}}));
    host.startRelay("127.0.0.1", *rport, 3);  // relay id 3 in the directory
    CHECK(waitFor([&] { host.pump(); }, [&] { return host.relayState() == RelayState::Ready; }, 3000));
    // The host measures its own round trip to the relay (shown in its Network tab).
    CHECK(waitFor([&] { host.pump(); }, [&] {
        auto st = host.relayPingStats();
        return st && st->ms.has_value();
    }, 4000));
    CHECK(host.relayRoomId() != 0);
    const auto code = relayCode(host);

    std::vector<std::unique_ptr<SessionClient>> clients;
    for (int i = 0; i < 3; ++i) {
        clients.push_back(std::make_unique<SessionClient>(GameTarget::GD2208, "Far" + std::to_string(i)));
        clients.back()->setRelayDirectory({relay::RelayEndpoint{3, "test", "127.0.0.1", *rport}});
        CHECK(clients.back()->connectCode(code));
    }
    auto pumpAll = [&] { host.pump(); for (auto& c : clients) c->pump(); };
    bool joined = waitFor(pumpAll, [&] {
        for (auto& c : clients) if (c->state() != ClientState::Joined) return false;
        return true;
    }, 5000);
    CHECK(joined);
    if (joined) {  // public counters: 1 room, host + 3 players
        auto counters = relay::queryRelayStats({relay::RelayEndpoint{3, "test", "127.0.0.1", *rport}}, std::chrono::milliseconds(1500));
        CHECK(counters.size() == 1 && counters[0].has_value() && counters[0]->rooms == 1 && counters[0]->players == 4);
    }
    if (joined) {  // public room list: listed, then unlisted
        const relay::RelayEndpoint ep{3, "test", "127.0.0.1", *rport};
        host.setPublicListing(relay::encodeListing(true, 3, 8, host.roomKey(), "HostName", "My Level", false, 10));
        std::vector<relay::PublicRoom> rooms;
        CHECK(waitFor(pumpAll, [&] {
            rooms = relay::listPublicRooms(ep, std::chrono::milliseconds(800));
            return rooms.size() == 1;
        }, 5000));
        if (rooms.size() == 1) {
            CHECK(rooms[0].roomId == host.relayRoomId() && rooms[0].roomKey == host.roomKey());
            CHECK(rooms[0].host == "HostName" && rooms[0].level == "My Level" && rooms[0].players == 3 && rooms[0].maxPlayers == 8);
            CHECK(rooms[0].protocol == 10);
        }
        // Private listing: shown without the key; a join request reaches the host, who accepts one
        // (the player gets the key) and declines another.
        host.setPublicListing(relay::encodeListing(true, 3, 8, host.roomKey(), "HostName", "Secret", true));
        CHECK(waitFor(pumpAll, [&] {
            rooms = relay::listPublicRooms(ep, std::chrono::milliseconds(800));
            return rooms.size() == 1 && rooms[0].privateRoom;
        }, 5000));
        if (rooms.size() == 1) CHECK(rooms[0].roomKey == 0 && rooms[0].level == "Secret");
        for (bool accept : {true, false}) {
            relay::JoinRequestResult result;
            std::atomic<bool> done{false};
            std::thread asker([&] {
                result = relay::requestJoin(ep, host.relayRoomId(), "Asker", 42, std::chrono::milliseconds(5000));
                done = true;
            });
            std::vector<SessionHost::JoinRequest> asks;
            CHECK(waitFor(pumpAll, [&] {
                for (auto& r : host.takeJoinRequests()) asks.push_back(r);
                return !asks.empty();
            }, 4000));
            if (!asks.empty()) {
                CHECK(asks[0].name == "Asker" && asks[0].accountId == 42);
                host.answerJoinRequest(asks[0].id, accept);
            }
            waitFor(pumpAll, [&] { return done.load(); }, 5000);
            asker.join();
            if (accept) CHECK(result.status == relay::JoinRequestResult::Status::Accepted && result.roomKey == host.roomKey());
            else CHECK(result.status == relay::JoinRequestResult::Status::Declined && result.roomKey == 0);
        }
        // Public rooms can't be asked (they have a code); unknown rooms neither.
        CHECK(relay::requestJoin(ep, 12345, "X", 0, std::chrono::milliseconds(2000)).status == relay::JoinRequestResult::Status::Failed);
        host.setPublicListing(std::nullopt);
        CHECK(waitFor(pumpAll, [&] { return relay::listPublicRooms(ep, std::chrono::milliseconds(800)).empty(); }, 5000));
    }
    if (!joined) {
        for (auto& c : clients) std::printf("  client state %d err '%s'\n", static_cast<int>(c->state()), c->lastError().c_str());
        return;
    }
    CHECK(host.peers().size() == 4);
    CHECK(relayServer.stats().pipes == 3);

    // Everyone edits; all converge through the relay.
    for (int round = 0; round < 30; ++round) {
        host.submitLocal(Op::create(host.newId(), PropMap{{1, "8"}, {2, std::to_string(round)}, {3, "15"}}));
        for (auto& c : clients) {
            if (auto id = c->newId()) c->submitLocal(Op::create(*id, PropMap{{1, "1"}, {2, std::to_string(900 + round)}, {3, "45"}}));
        }
    }
    bool converged = waitFor(pumpAll, [&] {
        for (auto& c : clients) {
            if (!c->replica()->pending().empty() || c->replica()->view().fingerprint() != host.state().fingerprint()) return false;
        }
        return true;
    }, 5000);
    CHECK(converged);
    CHECK(host.state().objects().size() == 20 + 30 + 90);

    // The relay's control link drops: the host reclaims the SAME room, players stay connected,
    // and new players can still join with the same code.
    const auto roomBefore = host.relayRoomId();
    host.simulateRelayDrop();
    CHECK(waitFor(pumpAll, [&] { return host.relayState() != RelayState::Ready; }, 3000));
    CHECK(waitFor(pumpAll, [&] { return host.relayState() == RelayState::Ready; }, 6000));
    CHECK(host.relayRoomId() == roomBefore);
    for (auto& c : clients) CHECK(c->state() == ClientState::Joined);
    SessionClient late(GameTarget::GD2208, "Late");
    late.setRelayDirectory({relay::RelayEndpoint{3, "test", "127.0.0.1", *rport}});
    CHECK(late.connectCode(code));
    CHECK(waitFor([&] { pumpAll(); late.pump(); }, [&] { return late.state() == ClientState::Joined; }, 5000));
    CHECK(late.replica() && late.replica()->view().objects().size() == host.state().objects().size());

    auto st = relayServer.stats();
    std::printf("  relay: %zu room(s), %zu pipe(s), %llu bytes relayed\n", st.rooms, st.pipes, static_cast<unsigned long long>(st.bytesRelayed));
    CHECK(st.bytesRelayed > 0);

    host.stop();
    bool allClosed = waitFor([&] { for (auto& c : clients) c->pump(); late.pump(); }, [&] {
        for (auto& c : clients) if (c->state() != ClientState::RoomClosed) return false;
        return late.state() == ClientState::RoomClosed;
    }, 3000);
    CHECK(allClosed);  // the Closing notice travels through the relay too
    relayServer.stop();
}

void testRelayErrors() {
    relay::RelayServer::Options opt;
    opt.pairTimeout = std::chrono::seconds(1);
    relay::RelayServer relayServer(opt);
    auto rport = relayServer.start(0, true);
    CHECK(rport.has_value());
    if (!rport) return;

    // Unknown room.
    SessionClient c(GameTarget::GD2208, "Lost");
    c.setRelayServer("127.0.0.1", *rport);
    RoomAddress a;
    a.relayRoom = 12345;
    a.relayId = kCustomRelayId;
    a.key = 7;
    CHECK(c.connectCode(encodeRoomCode(a)));
    CHECK(waitFor([&] { c.pump(); }, [&] { return c.state() == ClientState::Disconnected; }, 5000));
    CHECK(c.lastError().find("room not found") != std::string::npos);

    // No relay configured: relay codes are refused up front.
    SessionClient noRelay(GameTarget::GD2208, "X");
    CHECK(!noRelay.connectCode(encodeRoomCode(a)));
    // A relay id this build does not know (newer directory): clear message, no connection.
    RoomAddress future = a;
    future.relayId = 9;
    SessionClient old(GameTarget::GD2208, "Old");
    old.setRelayDirectory({relay::RelayEndpoint{1, "eu", "127.0.0.1", *rport}});
    CHECK(!old.connectCode(encodeRoomCode(future)));
    CHECK(old.lastError().find("unknown relay") != std::string::npos);

    // Latency probe: the live relay answers, a closed port does not.
    auto probe = relay::probeRelays({relay::RelayEndpoint{1, "live", "127.0.0.1", *rport}, relay::RelayEndpoint{2, "dead", "127.0.0.1", 1}},
                                    std::chrono::milliseconds(1500));
    CHECK(probe.size() == 2 && probe[0].has_value() && !probe[1].has_value());
    if (probe[0]) std::printf("  relay probe: %.2f ms\n", *probe[0]);

    // A "host" that opens a room but never answers: the player gets a timeout, not a hang.
    asio::io_context io;
    asio::ip::tcp::socket ctl(io);
    ctl.connect({asio::ip::make_address_v4("127.0.0.1"), *rport});
    asio::write(ctl, asio::buffer(relay::encode(relay::Message{relay::Kind::OpenRoom})));
    std::array<std::uint8_t, relay::kHeaderSize + 12> opened{};
    asio::read(ctl, asio::buffer(opened));
    auto kind = relay::decodeHeader(std::span(opened.data(), relay::kHeaderSize));
    CHECK(kind == relay::Kind::RoomOpened);
    auto msg = relay::decodeBody(relay::Kind::RoomOpened, std::span(opened.data() + relay::kHeaderSize, 12));
    CHECK(msg && msg->roomId != 0);
    if (msg) {
        SessionClient waiting(GameTarget::GD2208, "Waiting");
        waiting.setRelayServer("127.0.0.1", *rport);
        RoomAddress b;
        b.relayRoom = msg->roomId;
        b.relayId = kCustomRelayId;
        CHECK(waiting.connectCode(encodeRoomCode(b)));
        CHECK(waitFor([&] { waiting.pump(); }, [&] { return waiting.state() == ClientState::Disconnected; }, 5000));
        CHECK(waiting.lastError().find("did not answer") != std::string::npos);
    }

    // Garbage is dropped.
    asio::ip::tcp::socket junk(io);
    junk.connect({asio::ip::make_address_v4("127.0.0.1"), *rport});
    asio::write(junk, asio::buffer(std::string("GET / HTTP/1.1\r\n\r\n")));
    std::array<char, 16> buf{};
    std::error_code ec;
    junk.read_some(asio::buffer(buf), ec);
    CHECK(ec == asio::error::eof || ec == asio::error::connection_reset || ec == asio::error::connection_aborted);

    relayServer.stop();
}

} // namespace

// "Mod open" heartbeats: counted once per game, instance 0 only asks, capped per IP.
void testHeartbeat() {
    relay::RelayServer::Options opt;
    opt.maxInstancesPerIp = 3;
    relay::RelayServer server(opt);
    auto port = server.start(0, true);
    CHECK(port.has_value());
    if (!port) return;
    const relay::RelayEndpoint ep{3, "test", "127.0.0.1", *port};
    auto ask = relay::sendHeartbeat(ep, 0, std::chrono::milliseconds(1500));
    CHECK(ask && ask->online == 0);
    auto a = relay::sendHeartbeat(ep, 111, std::chrono::milliseconds(1500));
    CHECK(a && a->online == 1);
    auto again = relay::sendHeartbeat(ep, 111, std::chrono::milliseconds(1500));
    CHECK(again && again->online == 1);  // the same game is counted once
    relay::sendHeartbeat(ep, 222, std::chrono::milliseconds(1500));
    relay::sendHeartbeat(ep, 333, std::chrono::milliseconds(1500));
    auto capped = relay::sendHeartbeat(ep, 444, std::chrono::milliseconds(1500));
    CHECK(capped && capped->online == 3);  // at most 3 games from one IP
    CHECK(server.stats().online == 3);
    // Old clients still get the plain counters.
    auto counters = relay::queryRelayStats({ep}, std::chrono::milliseconds(1500));
    CHECK(counters.size() == 1 && counters[0].has_value());
    server.stop();
}

// A relay for official builds only. Before this runs no key is set: the same as an old or copied mod.
void testOfficialOnly() {
    using namespace std::chrono_literals;
    const auto good = *relay::parseBuildKey("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
    auto other = good;
    other[0] ^= 1;
    CHECK(!relay::parseBuildKey("xyz") && !relay::parseBuildKey(std::string(63, 'a')));
    relay::RelayServer::Options opt;
    opt.maxForgedPerIp = 1000;  // limits: testRelayLimits
    opt.maxNewConnectionsPerIpPerMinute = 1000000;
    opt.buildKeys = {other, good};  // two keys: the previous release still works
    relay::RelayServer server(opt);
    auto port = server.start(0, true);
    CHECK(port.has_value());
    if (!port) return;
    const relay::RelayEndpoint ep{3, "test", "127.0.0.1", *port};

    auto wrong = good;
    wrong[31] ^= 1;
    for (int round = 0; round < 2; ++round) {  // no key, then a wrong one
        if (round == 1) relay::setBuildKey(wrong);
        CHECK(!relay::sendHeartbeat(ep, 5, 1500ms));
        auto r = relay::requestJoin(ep, 1, "X", 0, 1500ms);
        CHECK(r.error.find("official") != std::string::npos);
        SessionHost host(GameTarget::GD2208, "Copy");
        CHECK(host.start(0, true));
        host.startRelay("127.0.0.1", *port, 3);
        CHECK(!waitFor([&] { host.pump(); }, [&] { return host.relayRoomId() != 0; }, 700));
        CHECK(server.stats().rooms == 0 && server.stats().online == 0);
    }

    relay::setBuildKey(good);
    auto hb = relay::sendHeartbeat(ep, 5, 1500ms);
    CHECK(hb && hb->online == 1);
    SessionHost host(GameTarget::GD2208, "Official");
    CHECK(host.start(0, true));
    host.startRelay("127.0.0.1", *port, 3);
    CHECK(waitFor([&] { host.pump(); }, [&] { return host.relayRoomId() != 0; }, 5000));
    host.setPublicListing(relay::encodeListing(true, 1, 8, host.roomKey(), "Official", "L", false, 11));
    std::vector<relay::PublicRoom> rooms;
    CHECK(waitFor([&] { host.pump(); rooms = relay::listPublicRooms(ep, 800ms); }, [&] { return rooms.size() == 1; }, 5000));
    SessionClient c(GameTarget::GD2208, "Friend");
    c.setRelayDirectory({ep});
    c.setRelayServer("127.0.0.1", *port);
    CHECK(c.connectCode(relayCode(host)));
    CHECK(waitFor([&] { host.pump(); c.pump(); }, [&] { return c.state() == ClientState::Joined; }, 5000));

    // A recorded answer is useless: the next question is different. An old mod just gets a question.
    asio::io_context io;
    std::array<std::uint8_t, relay::kHeaderSize + relay::kNonceSize> first{}, second{};
    std::vector<std::uint8_t> recorded;
    for (auto* q : {&first, &second}) {
        asio::ip::tcp::socket s(io);
        s.connect({asio::ip::make_address_v4("127.0.0.1"), *port});
        const auto request = relay::encode(relay::Message{relay::Kind::OpenRoom});
        asio::write(s, asio::buffer(request));
        asio::read(s, asio::buffer(*q));
        CHECK(relay::decodeHeader(std::span<const std::uint8_t>(*q).first(relay::kHeaderSize)) == relay::Kind::Challenge);
        if (recorded.empty()) {
            relay::Nonce n{};
            std::copy(q->begin() + relay::kHeaderSize, q->end(), n.begin());
            relay::Message a{relay::Kind::Prove};
            a.proof = relay::proveRelay(n, request);
            recorded = relay::encode(a);
        }
        asio::write(s, asio::buffer(recorded));
        std::array<std::uint8_t, relay::kHeaderSize> reply{};
        asio::read(s, asio::buffer(reply));
        CHECK(relay::decodeHeader(reply) == (q == &first ? relay::Kind::RoomOpened : relay::Kind::Error));
    }
    CHECK(first != second);
    // The same answer community/test_server.py expects from the Python side.
    CHECK(relay::proveLogin("00112233445566778899aabbccddeeff", "2:ok-2") == "4684b14492fd3c6681bcdefc5175ad87");
    c.disconnect();
    server.stop();
}

// Made-up keys and floods: the address is ignored for a while.
void testRelayLimits() {
    using namespace std::chrono_literals;
    const auto key = *relay::parseBuildKey(std::string(64, 'a'));
    auto wrong = key;
    wrong[0] ^= 1;
    relay::RelayServer::Options opt;
    opt.buildKeys = {key};
    opt.maxForgedPerIp = 3;
    opt.forgedWindow = 1s;
    relay::RelayServer server(opt);
    auto port = server.start(0, true);
    CHECK(port.has_value());
    if (!port) return;
    const relay::RelayEndpoint ep{3, "test", "127.0.0.1", *port};
    relay::setBuildKey(wrong);
    for (int i = 0; i < 3; ++i) relay::sendHeartbeat(ep, 7, 1000ms);
    relay::setBuildKey(key);
    CHECK(!relay::sendHeartbeat(ep, 7, 1000ms));  // ignored, even with the right key
    std::this_thread::sleep_for(1200ms);
    CHECK(relay::sendHeartbeat(ep, 7, 1000ms));  // over
    server.stop();

    relay::RelayServer::Options few;
    few.maxNewConnectionsPerIpPerMinute = 4;
    relay::RelayServer flooded(few);
    auto port2 = flooded.start(0, true);
    CHECK(port2.has_value());
    if (!port2) return;
    const relay::RelayEndpoint ep2{3, "test", "127.0.0.1", *port2};
    for (int i = 0; i < 4; ++i) CHECK(relay::sendHeartbeat(ep2, 7, 1000ms));
    CHECK(!relay::sendHeartbeat(ep2, 7, 1000ms));
    flooded.stop();
}

void runRelayTests() {
    testHeartbeat();
    testRelayCode();
    testRelaySession();
    testRelayErrors();
    testOfficialOnly();  // last: it sets this process's key
    testRelayLimits();
}
