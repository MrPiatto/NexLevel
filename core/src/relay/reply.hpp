#pragma once
// Client side: waits for the relay's reply to `request`, answering its Challenge first if it sends one
// (relays that only serve official builds do; the others reply straight away).
#include <nexlevel/core/relay/build_key.hpp>
#include <nexlevel/core/relay/protocol.hpp>

#include <asio.hpp>

#include <functional>
#include <memory>
#include <system_error>
#include <utility>
#include <vector>

namespace nexlevel::relay {

using ReplyHandler = std::function<void(std::error_code, std::optional<Kind>)>;  // the reply's header; its body is still to read

// The socket must live until `done` runs (let `done` own it).
inline void readReply(asio::ip::tcp::socket& sock, std::vector<std::uint8_t> request, ReplyHandler done) {
    struct State {
        std::vector<std::uint8_t> request, answer;
        ReplyHandler done;
        std::array<std::uint8_t, kHeaderSize> header{};
        Nonce nonce{};
    };
    auto st = std::make_shared<State>();
    st->request = std::move(request);
    st->done = std::move(done);
    asio::async_read(sock, asio::buffer(st->header), [&sock, st](std::error_code ec, std::size_t) {
        const auto kind = ec ? std::nullopt : decodeHeader(st->header);
        if (kind != Kind::Challenge) { st->done(ec, kind); return; }
        asio::async_read(sock, asio::buffer(st->nonce), [&sock, st](std::error_code nec, std::size_t) {
            if (nec) { st->done(nec, std::nullopt); return; }
            Message m{Kind::Prove};
            m.proof = proveRelay(st->nonce, st->request);
            st->answer = encode(m);
            asio::async_write(sock, asio::buffer(st->answer), [&sock, st](std::error_code wec, std::size_t) {
                if (wec) { st->done(wec, std::nullopt); return; }
                asio::async_read(sock, asio::buffer(st->header), [st](std::error_code rec, std::size_t) {
                    st->done(rec, rec ? std::nullopt : decodeHeader(st->header));
                });
            });
        });
    });
}

} // namespace nexlevel::relay
