#include <nexlevel/core/relay/relay_server.hpp>

#include <nexlevel/core/crypto/secure_channel.hpp>
#include <nexlevel/core/relay/build_key.hpp>
#include <nexlevel/core/relay/protocol.hpp>

#include <asio.hpp>

#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <cstddef>
#include <system_error>
#include <utility>

namespace nexlevel::relay {

using asio::ip::tcp;
using Clock = std::chrono::steady_clock;
using SocketPtr = std::shared_ptr<tcp::socket>;

namespace {
void closeSocket(tcp::socket& s) {
    std::error_code ec;
    s.shutdown(tcp::socket::shutdown_both, ec);
    s.close(ec);
}
} // namespace

struct RelayServer::Impl : std::enable_shared_from_this<RelayServer::Impl> {
    // ---- declared before io: must outlive objects destroyed when io is destroyed ----
    Options opt;
    std::atomic<std::uint64_t> bytes{0};
    std::atomic<std::uint64_t> refused{0};
    std::atomic<std::size_t> roomCount{0};
    std::atomic<std::size_t> pipeCount{0};

    struct IpEntry {
        std::size_t conns = 0;
        std::deque<Clock::time_point> failures;
        std::deque<Clock::time_point> forged;  // made-up keys
        Clock::time_point minute{};            // new connections since then
        std::size_t recent = 0;
        bool quiet(Clock::time_point now) const { return failures.empty() && forged.empty() && now - minute > std::chrono::minutes(1); }
    };
    std::unordered_map<std::string, IpEntry> ips;  // io thread only

    // Counts one live connection for an address; released when the last owner lets go.
    struct IpSlot {
        std::weak_ptr<Impl> impl;
        std::string ip;
        ~IpSlot() {
            auto i = impl.lock();
            if (!i) return;
            auto it = i->ips.find(ip);
            if (it != i->ips.end() && it->second.conns > 0 && --it->second.conns == 0 && it->second.quiet(Clock::now())) i->ips.erase(it);
        }
    };
    using SlotPtr = std::shared_ptr<IpSlot>;

    struct Control;
    struct Pending {
        SocketPtr sock;
        SlotPtr slot;
        std::shared_ptr<asio::steady_timer> timer;
    };
    struct Room {
        std::uint32_t id = 0;
        std::uint64_t secret = 0;
        std::shared_ptr<Control> control;
        Clock::time_point lostAt{};
        std::uint32_t nextStream = 0;
        std::map<std::uint32_t, Pending> pending;
        std::shared_ptr<std::atomic<std::size_t>> live = std::make_shared<std::atomic<std::size_t>>(0);
        std::optional<std::array<std::uint8_t, kListingSize>> listing;  // listed room (host's choice)
        std::uint32_t nextRequest = 0;
        std::map<std::uint32_t, Pending> requests;  // players asking a private room's host to join
    };
    std::unordered_map<std::string, std::deque<Clock::time_point>> requestTimes;  // per ip, io thread only
    // Heartbeats: random instance id -> (last seen, ip). Nothing else is kept, and only in memory.
    struct Beat {
        Clock::time_point at;
        std::string ip;
    };
    std::unordered_map<std::uint64_t, Beat> beats;          // io thread only
    std::unordered_map<std::string, std::size_t> beatsPerIp;  // io thread only
    std::atomic<std::size_t> onlineCount{0};

    void heartbeat(std::uint64_t instance, const std::string& ip) {
        if (instance == 0) return;  // just asking
        const auto now = Clock::now();
        if (auto it = beats.find(instance); it != beats.end()) {
            it->second.at = now;
            return;
        }
        auto& n = beatsPerIp[ip];
        if (n >= opt.maxInstancesPerIp || beats.size() >= opt.maxInstances) return;
        ++n;
        beats.emplace(instance, Beat{now, ip});
        onlineCount = beats.size();
    }
    void pruneBeats(Clock::time_point now) {
        for (auto it = beats.begin(); it != beats.end();) {
            if (now - it->second.at > opt.onlineWindow) {
                if (auto p = beatsPerIp.find(it->second.ip); p != beatsPerIp.end() && --p->second == 0) beatsPerIp.erase(p);
                it = beats.erase(it);
            } else {
                ++it;
            }
        }
        onlineCount = beats.size();
    }
    std::unordered_map<std::uint32_t, Room> rooms;  // io thread only

    // ---- network ----
    asio::io_context io;
    std::optional<tcp::acceptor> acceptor;
    std::optional<asio::steady_timer> cleanupTimer;
    std::thread thread;

    explicit Impl(Options o) : opt(std::move(o)) {}

    // Host control connection for one room.
    struct Control : std::enable_shared_from_this<Control> {
        Impl* impl;
        SocketPtr sock;
        SlotPtr slot;
        std::uint32_t roomId;
        std::deque<std::vector<std::uint8_t>> queue;
        asio::steady_timer idle;
        std::array<std::uint8_t, kHeaderSize> header{};
        std::array<std::uint8_t, kListingSize> listingBody{};
        std::array<std::uint8_t, 7> answerBody{};
        bool closed = false;

        Control(Impl* i, SocketPtr s, SlotPtr sl, std::uint32_t room)
            : impl(i), sock(std::move(s)), slot(std::move(sl)), roomId(room), idle(i->io) {}

        void start() {
            armIdle();
            readNext();
        }
        void armIdle() {
            idle.expires_after(impl->opt.controlIdleTimeout);
            idle.async_wait([self = shared_from_this()](std::error_code ec) {
                if (!ec) self->close();
            });
        }
        void send(const Message& m) {
            if (closed) return;
            queue.push_back(encode(m));
            if (queue.size() == 1) writeNext();
        }
        void writeNext() {
            asio::async_write(*sock, asio::buffer(queue.front()), [self = shared_from_this()](std::error_code ec, std::size_t) {
                if (ec) { self->close(); return; }
                self->queue.pop_front();
                if (!self->queue.empty() && !self->closed) self->writeNext();
            });
        }
        void readNext() {
            asio::async_read(*sock, asio::buffer(header), [self = shared_from_this()](std::error_code ec, std::size_t) {
                if (ec) { self->close(); return; }
                auto kind = decodeHeader(self->header);
                if (kind == Kind::Announce) {  // the host (un)lists its room
                    asio::async_read(*self->sock, asio::buffer(self->listingBody), [self](std::error_code bec, std::size_t) {
                        if (bec) { self->close(); return; }
                        auto it = self->impl->rooms.find(self->roomId);
                        if (it != self->impl->rooms.end() && it->second.control.get() == self.get()) {
                            if (self->listingBody[0] == 1 || self->listingBody[0] == 2) it->second.listing = self->listingBody;
                            else it->second.listing.reset();
                        }
                        self->armIdle();
                        self->readNext();
                    });
                    return;
                }
                if (kind == Kind::JoinAnswer) {  // the host lets a player in (or not)
                    asio::async_read(*self->sock, asio::buffer(self->answerBody), [self](std::error_code bec, std::size_t) {
                        if (bec) { self->close(); return; }
                        auto m = decodeBody(Kind::JoinAnswer, self->answerBody);
                        auto it = self->impl->rooms.find(self->roomId);
                        if (m && it != self->impl->rooms.end() && it->second.control.get() == self.get()) {
                            self->impl->answerJoin(it->second, *m);
                        }
                        self->armIdle();
                        self->readNext();
                    });
                    return;
                }
                if (!kind || *kind != Kind::Ping) { self->close(); return; }
                self->armIdle();
                self->send(Message{Kind::Pong});
                self->readNext();
            });
        }
        void close() {
            if (closed) return;
            closed = true;
            idle.cancel();
            closeSocket(*sock);
            auto it = impl->rooms.find(roomId);
            if (it != impl->rooms.end() && it->second.control.get() == this) {
                it->second.control.reset();
                it->second.lostAt = Clock::now();
                // Players waiting for this host will not be answered.
                for (auto& [stream, p] : it->second.pending) {
                    p.timer->cancel();
                    impl->sendError(p.sock, ErrorCode::NoRoom);
                }
                it->second.pending.clear();
                for (auto& [id, p] : it->second.requests) {
                    p.timer->cancel();
                    impl->sendError(p.sock, ErrorCode::NoRoom);
                }
                it->second.requests.clear();
            }
        }
    };

    // Byte pipe between a player and the host's data connection.
    struct Pipe : std::enable_shared_from_this<Pipe> {
        Impl* impl;
        SocketPtr a, b;
        SlotPtr sa, sb;
        std::shared_ptr<std::atomic<std::size_t>> roomLive;
        std::array<std::uint8_t, 16384> ab{}, ba{};

        Pipe(Impl* i, SocketPtr x, SocketPtr y, SlotPtr sx, SlotPtr sy, std::shared_ptr<std::atomic<std::size_t>> live)
            : impl(i), a(std::move(x)), b(std::move(y)), sa(std::move(sx)), sb(std::move(sy)), roomLive(std::move(live)) {
            ++impl->pipeCount;
            ++*roomLive;
        }
        ~Pipe() {
            --impl->pipeCount;
            --*roomLive;
        }
        void start() {
            std::error_code ec;
            a->set_option(tcp::no_delay(true), ec);
            b->set_option(tcp::no_delay(true), ec);
            pump(a, b, ab);
            pump(b, a, ba);
        }
        void pump(const SocketPtr& from, const SocketPtr& to, std::array<std::uint8_t, 16384>& buf) {
            from->async_read_some(asio::buffer(buf), [self = shared_from_this(), from, to, &buf](std::error_code ec, std::size_t n) {
                if (ec) { self->shutdown(); return; }
                asio::async_write(*to, asio::buffer(buf.data(), n), [self, from, to, &buf, n](std::error_code ec2, std::size_t) {
                    if (ec2) { self->shutdown(); return; }
                    self->impl->bytes += n;
                    self->pump(from, to, buf);
                });
            });
        }
        void shutdown() {
            closeSocket(*a);
            closeSocket(*b);
        }
    };

    void sendError(const SocketPtr& sock, ErrorCode code) {
        auto bytesOut = std::make_shared<std::vector<std::uint8_t>>(encode(Message{Kind::Error, 0, 0, 0, code}));
        asio::async_write(*sock, asio::buffer(*bytesOut), [sock, bytesOut](std::error_code, std::size_t) { closeSocket(*sock); });
    }

    bool tooManyFailures(const std::string& ip) {
        auto it = ips.find(ip);
        if (it == ips.end()) return false;
        auto& f = it->second.failures;
        const auto cutoff = Clock::now() - std::chrono::minutes(1);
        while (!f.empty() && f.front() < cutoff) f.pop_front();
        return f.size() >= opt.maxFailedJoinsPerIpPerMinute;
    }
    void recordFailure(const std::string& ip) {
        ++refused;
        auto it = ips.find(ip);
        if (it != ips.end()) it->second.failures.push_back(Clock::now());
    }

    // Official builds only (opt.buildKeys): asks the other side to prove it has a key, then goes on with
    // `then`. The caller's handshake timer keeps running meanwhile, so nobody can hold the line.
    void gate(const SocketPtr& sock, const SlotPtr& slot, std::vector<std::uint8_t> request, std::function<void()> then) {
        if (opt.buildKeys.empty()) { then(); return; }
        struct Ask {
            std::vector<std::uint8_t> request, question;
            Nonce nonce{};
            std::array<std::uint8_t, kHeaderSize + kProofSize> answer{};
            std::function<void()> then;
        };
        auto ask = std::make_shared<Ask>();
        ask->request = std::move(request);
        ask->then = std::move(then);
        if (!crypto::secureRandom(ask->nonce)) { closeSocket(*sock); return; }
        Message q{Kind::Challenge};
        q.proof = ask->nonce;
        ask->question = encode(q);
        asio::async_write(*sock, asio::buffer(ask->question), [this, sock, slot, ask](std::error_code ec, std::size_t) {
            if (ec) return;
            asio::async_read(*sock, asio::buffer(ask->answer), [this, sock, slot, ask](std::error_code rec, std::size_t) {
                if (rec) { ++refused; return; }  // an older or copied mod hangs up here
                std::span<const std::uint8_t> all(ask->answer);
                auto m = decodeHeader(all.first(kHeaderSize)) == Kind::Prove ? decodeBody(Kind::Prove, all.subspan(kHeaderSize)) : std::nullopt;
                if (!m || !checkProof(opt.buildKeys, kRelayPurpose, ask->nonce, ask->request, m->proof)) {
                    ++refused;
                    // A build without a key answers all zeros: only an invented key counts here.
                    if (auto it = ips.find(slot->ip); m && m->proof != Proof{} && it != ips.end()) it->second.forged.push_back(Clock::now());
                    sendError(sock, ErrorCode::NotOfficial);
                    return;
                }
                ask->then();
            });
        });
    }

    void acceptNext() {
        acceptor->async_accept([this](std::error_code ec, tcp::socket s) {
            if (!acceptor || !acceptor->is_open()) return;
            if (!ec) handleNew(std::make_shared<tcp::socket>(std::move(s)));
            acceptNext();
        });
    }

    void handleNew(SocketPtr sock) {
        std::error_code ec;
        auto remote = sock->remote_endpoint(ec);
        if (ec) { closeSocket(*sock); return; }
        const auto ip = remote.address().to_string();
        auto& entry = ips[ip];
        const auto now = Clock::now();
        if (now - entry.minute > std::chrono::minutes(1)) { entry.minute = now; entry.recent = 0; }
        while (!entry.forged.empty() && now - entry.forged.front() > opt.forgedWindow) entry.forged.pop_front();
        if (++entry.recent > opt.maxNewConnectionsPerIpPerMinute || entry.forged.size() >= opt.maxForgedPerIp) {
            ++refused;
            closeSocket(*sock);
            return;
        }
        if (entry.conns >= opt.maxConnectionsPerIp) { closeSocket(*sock); return; }
        ++entry.conns;
        auto slot = std::make_shared<IpSlot>(IpSlot{weak_from_this(), ip});

        struct Handshake {
            std::array<std::uint8_t, kHeaderSize> header{};
            std::array<std::uint8_t, 8 + kJoinNameSize> body{};  // largest handshake body
            asio::steady_timer timer;
            explicit Handshake(asio::io_context& io) : timer(io) {}
        };
        auto hs = std::make_shared<Handshake>(io);
        hs->timer.expires_after(opt.handshakeTimeout);
        hs->timer.async_wait([sock](std::error_code tec) { if (!tec) closeSocket(*sock); });
        asio::async_read(*sock, asio::buffer(hs->header), [this, sock, slot, hs](std::error_code rec, std::size_t) {
            if (rec) { hs->timer.cancel(); return; }
            auto kind = decodeHeader(hs->header);
            if (kind == Kind::ListRooms) {  // public rooms for the mod's main menu
                gate(sock, slot, encode(Message{Kind::ListRooms}), [this, sock, hs] {
                hs->timer.cancel();
                std::vector<std::uint8_t> records;
                std::uint16_t count = 0;
                for (auto& [id, room] : rooms) {
                    if (!room.listing || !room.control || count >= 100) continue;
                    for (int b = 0; b < 4; ++b) records.push_back(static_cast<std::uint8_t>(id >> (8 * b)));
                    records.insert(records.end(), room.listing->begin(), room.listing->end());
                    ++count;
                }
                Message head{Kind::RoomList};
                head.count = count;
                auto reply = std::make_shared<std::vector<std::uint8_t>>(encode(head));
                reply->insert(reply->end(), records.begin(), records.end());
                asio::async_write(*sock, asio::buffer(*reply), [sock, reply](std::error_code, std::size_t) { closeSocket(*sock); });
                });
                return;
            }
            if (kind == Kind::StatsRequest) {  // public counters for the mod's main menu
                hs->timer.cancel();
                Message st{Kind::Stats};
                st.statRooms = static_cast<std::uint32_t>(roomCount.load());
                st.statPlayers = static_cast<std::uint32_t>(roomCount.load() + pipeCount.load());
                auto reply = std::make_shared<std::vector<std::uint8_t>>(encode(st));
                asio::async_write(*sock, asio::buffer(*reply), [sock, reply](std::error_code, std::size_t) { closeSocket(*sock); });
                return;
            }
            if (kind == Kind::Heartbeat) {  // "the mod is open" (anonymous, random id per game start)
                const std::string ip = slot->ip;
                asio::async_read(*sock, asio::buffer(hs->body.data(), 8), [this, sock, slot, hs, ip](std::error_code bec, std::size_t) {
                    if (bec) { hs->timer.cancel(); return; }
                    auto msg = decodeBody(Kind::Heartbeat, std::span(hs->body.data(), 8));
                    if (!msg) { hs->timer.cancel(); closeSocket(*sock); return; }
                    gate(sock, slot, encode(*msg), [this, sock, hs, ip, msg] {
                    hs->timer.cancel();
                    heartbeat(msg->instance, ip);
                    Message st{Kind::OnlineStats};
                    st.statRooms = static_cast<std::uint32_t>(roomCount.load());
                    st.statPlayers = static_cast<std::uint32_t>(roomCount.load() + pipeCount.load());
                    st.statOnline = static_cast<std::uint32_t>(onlineCount.load());
                    auto reply = std::make_shared<std::vector<std::uint8_t>>(encode(st));
                    asio::async_write(*sock, asio::buffer(*reply), [sock, reply](std::error_code, std::size_t) { closeSocket(*sock); });
                    });
                });
                return;
            }
            if (kind == Kind::Probe) {  // latency check from a host choosing the nearest relay
                hs->timer.cancel();
                auto pong = std::make_shared<std::vector<std::uint8_t>>(encode(Message{Kind::Pong}));
                asio::async_write(*sock, asio::buffer(*pong), [sock, pong](std::error_code, std::size_t) { closeSocket(*sock); });
                return;
            }
            if (!kind || (*kind != Kind::OpenRoom && *kind != Kind::Accept && *kind != Kind::Join && *kind != Kind::JoinRequest)) {
                hs->timer.cancel();
                closeSocket(*sock);
                return;
            }
            const auto size = *bodySize(*kind);
            asio::async_read(*sock, asio::buffer(hs->body.data(), size), [this, sock, slot, hs, kind, size](std::error_code bec, std::size_t) {
                auto msg = bec ? std::nullopt : decodeBody(*kind, std::span(hs->body.data(), size));
                if (!msg) { hs->timer.cancel(); closeSocket(*sock); return; }
                if (*kind == Kind::Accept) {  // carries its room's secret: only a host already let in has it
                    hs->timer.cancel();
                    accept(sock, slot, *msg);
                    return;
                }
                std::vector<std::uint8_t> request(hs->header.begin(), hs->header.end());
                request.insert(request.end(), hs->body.begin(), hs->body.begin() + static_cast<std::ptrdiff_t>(size));
                gate(sock, slot, std::move(request), [this, sock, slot, hs, msg] {
                    hs->timer.cancel();
                    switch (msg->kind) {
                        case Kind::OpenRoom: openRoom(sock, slot, *msg); break;
                        case Kind::Join: join(sock, slot, *msg); break;
                        case Kind::JoinRequest: joinRequest(sock, slot, *msg); break;
                        default: closeSocket(*sock); break;
                    }
                });
            });
        });
    }

    void openRoom(const SocketPtr& sock, const SlotPtr& slot, const Message& m) {
        Room* room = nullptr;
        if (m.roomId != 0) {
            auto it = rooms.find(m.roomId);
            if (it != rooms.end() && it->second.secret == m.secret) {
                room = &it->second;
                if (room->control) room->control->close();  // the old control connection is stale
            }
        }
        if (!room) {
            if (rooms.size() >= opt.maxRooms) { sendError(sock, ErrorCode::RelayBusy); return; }
            std::uint32_t id = 0;
            // 30 bits: the room code carries 30 bits of room id.
            do { id = static_cast<std::uint32_t>(crypto::secureRandomU64()) & 0x3FFFFFFFu; } while (id == 0 || rooms.contains(id));
            Room r;
            r.id = id;
            r.secret = crypto::secureRandomU64();
            room = &rooms.emplace(id, std::move(r)).first->second;
            roomCount = rooms.size();
        }
        auto c = std::make_shared<Control>(this, sock, slot, room->id);
        room->control = c;
        c->start();
        c->send(Message{Kind::RoomOpened, room->id, room->secret});
    }

    void join(const SocketPtr& sock, const SlotPtr& slot, const Message& m) {
        if (tooManyFailures(slot->ip)) { ++refused; sendError(sock, ErrorCode::RelayBusy); return; }
        auto it = rooms.find(m.roomId);
        if (it == rooms.end() || !it->second.control) {
            recordFailure(slot->ip);
            sendError(sock, ErrorCode::NoRoom);
            return;
        }
        Room& room = it->second;
        if (room.live->load() + room.pending.size() >= opt.maxStreamsPerRoom) {
            ++refused;
            sendError(sock, ErrorCode::RoomFull);
            return;
        }
        if (++room.nextStream == 0) ++room.nextStream;
        const auto stream = room.nextStream;
        auto timer = std::make_shared<asio::steady_timer>(io);
        timer->expires_after(opt.pairTimeout);
        const auto roomId = room.id;
        timer->async_wait([this, roomId, stream](std::error_code ec) {
            if (ec) return;
            auto r = rooms.find(roomId);
            if (r == rooms.end()) return;
            auto p = r->second.pending.find(stream);
            if (p == r->second.pending.end()) return;
            auto s = p->second.sock;
            r->second.pending.erase(p);
            sendError(s, ErrorCode::Timeout);
        });
        room.pending.emplace(stream, Pending{sock, slot, timer});
        room.control->send(Message{Kind::Incoming, 0, 0, stream});
    }

    // A player asks a private (listed) room's host to let them in. Answered by JoinReply when the
    // host decides, or by an error (no such room, too many requests, host too slow).
    void joinRequest(const SocketPtr& sock, const SlotPtr& slot, const Message& m) {
        auto& times = requestTimes[slot->ip];
        const auto now = Clock::now();
        while (!times.empty() && times.front() < now - std::chrono::minutes(1)) times.pop_front();
        if (times.size() >= opt.maxJoinRequestsPerIpPerMinute) { ++refused; sendError(sock, ErrorCode::RelayBusy); return; }
        times.push_back(now);
        auto it = rooms.find(m.roomId);
        if (it == rooms.end() || !it->second.control || !it->second.listing || (*it->second.listing)[0] != 2) {
            sendError(sock, ErrorCode::NoRoom);
            return;
        }
        Room& room = it->second;
        if (room.requests.size() >= opt.maxJoinRequestsPerRoom) { ++refused; sendError(sock, ErrorCode::RelayBusy); return; }
        if (++room.nextRequest == 0) ++room.nextRequest;
        const auto id = room.nextRequest;
        auto timer = std::make_shared<asio::steady_timer>(io);
        timer->expires_after(opt.joinRequestTimeout);
        const auto roomId = room.id;
        timer->async_wait([this, roomId, id](std::error_code ec) {
            if (ec) return;
            auto r = rooms.find(roomId);
            if (r == rooms.end()) return;
            auto p = r->second.requests.find(id);
            if (p == r->second.requests.end()) return;
            auto s = p->second.sock;
            r->second.requests.erase(p);
            sendError(s, ErrorCode::Timeout);
        });
        room.requests.emplace(id, Pending{sock, slot, timer});
        Message ask{Kind::JoinAsk};
        ask.stream = id;
        ask.accountId = m.accountId;
        ask.name = m.name;
        room.control->send(ask);
    }

    void answerJoin(Room& room, const Message& m) {
        auto p = room.requests.find(m.stream);
        if (p == room.requests.end()) return;  // already timed out
        Pending pending = std::move(p->second);
        room.requests.erase(p);
        pending.timer->cancel();
        Message reply{Kind::JoinReply};
        reply.accepted = m.accepted;
        reply.roomKey = m.roomKey;
        auto out = std::make_shared<std::vector<std::uint8_t>>(encode(reply));
        auto sock = pending.sock;
        asio::async_write(*sock, asio::buffer(*out), [sock, out](std::error_code, std::size_t) { closeSocket(*sock); });
    }

    void accept(const SocketPtr& hostSock, const SlotPtr& hostSlot, const Message& m) {
        auto it = rooms.find(m.roomId);
        if (it == rooms.end() || it->second.secret != m.secret) { closeSocket(*hostSock); return; }
        auto p = it->second.pending.find(m.stream);
        if (p == it->second.pending.end()) { closeSocket(*hostSock); return; }
        Pending pending = std::move(p->second);
        it->second.pending.erase(p);
        pending.timer->cancel();
        auto pipe = std::make_shared<Pipe>(this, pending.sock, hostSock, pending.slot, hostSlot, it->second.live);
        auto paired = std::make_shared<std::vector<std::uint8_t>>(encode(Message{Kind::Paired}));
        asio::async_write(*pending.sock, asio::buffer(*paired), [pipe, paired](std::error_code ec, std::size_t) {
            if (ec) { pipe->shutdown(); return; }
            pipe->start();
        });
    }

    void scheduleCleanup() {
        cleanupTimer->expires_after(std::chrono::seconds(5));
        cleanupTimer->async_wait([this](std::error_code ec) {
            if (ec) return;
            const auto now = Clock::now();
            for (auto it = rooms.begin(); it != rooms.end();) {
                if (!it->second.control && now - it->second.lostAt > opt.reclaimWindow) it = rooms.erase(it);
                else ++it;
            }
            roomCount = rooms.size();
            pruneBeats(now);
            const auto cutoff = now - std::chrono::minutes(1);
            for (auto it = requestTimes.begin(); it != requestTimes.end();) {
                while (!it->second.empty() && it->second.front() < cutoff) it->second.pop_front();
                if (it->second.empty()) it = requestTimes.erase(it);
                else ++it;
            }
            for (auto it = ips.begin(); it != ips.end();) {
                auto& f = it->second.failures;
                while (!f.empty() && f.front() < cutoff) f.pop_front();
                auto& g = it->second.forged;
                while (!g.empty() && now - g.front() > opt.forgedWindow) g.pop_front();
                if (it->second.conns == 0 && it->second.quiet(now)) it = ips.erase(it);
                else ++it;
            }
            scheduleCleanup();
        });
    }
};

RelayServer::RelayServer() : RelayServer(Options{}) {}
RelayServer::RelayServer(Options opts) : m(std::make_shared<Impl>(std::move(opts))) {}
RelayServer::~RelayServer() { stop(); }

std::optional<std::uint16_t> RelayServer::start(std::uint16_t port, bool loopbackOnly, std::string* error) {
    try {
        auto addr = loopbackOnly ? asio::ip::address(asio::ip::address_v4::loopback()) : asio::ip::address(asio::ip::address_v4::any());
        m->acceptor.emplace(m->io);
        tcp::endpoint ep(addr, port);
        m->acceptor->open(ep.protocol());
        m->acceptor->set_option(tcp::acceptor::reuse_address(true));
        m->acceptor->bind(ep);
        m->acceptor->listen();
        const auto bound = m->acceptor->local_endpoint().port();
        m->cleanupTimer.emplace(m->io);
        m->acceptNext();
        m->scheduleCleanup();
        m->thread = std::thread([impl = m.get()] { impl->io.run(); });
        return bound;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        m->acceptor.reset();
        return std::nullopt;
    }
}

void RelayServer::stop() {
    if (!m->thread.joinable()) return;
    m->io.stop();
    m->thread.join();
    // Close everything while the io_context still exists.
    for (auto& [id, room] : m->rooms) {
        if (room.control) closeSocket(*room.control->sock);
        for (auto& [s, p] : room.pending) closeSocket(*p.sock);
        for (auto& [s, p] : room.requests) closeSocket(*p.sock);
    }
    m->rooms.clear();
    m->cleanupTimer.reset();
    m->acceptor.reset();
}

RelayStats RelayServer::stats() const {
    return RelayStats{m->roomCount.load(), m->pipeCount.load(), m->bytes.load(), m->refused.load(), m->onlineCount.load()};
}

} // namespace nexlevel::relay
