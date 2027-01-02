// Startup: logs the versions and checks the network.
#include <Geode/Geode.hpp>

#include <nexlevel/core/net/loopback_probe.hpp>
#include <nexlevel/core/relay/build_key.hpp>
#include <nexlevel/core/version.hpp>

#include <cstddef>
#include <cstdint>
#include <thread>

using namespace geode::prelude;

#if !defined(NEXLEVEL_TARGET) || !defined(NEXLEVEL_GEODE_MAJOR)
#error "NEXLEVEL_TARGET and NEXLEVEL_GEODE_MAJOR must be defined by the compat target's CMakeLists.txt"
#endif

#ifdef NEXLEVEL_HAS_BUILD_KEY
namespace {
#include "nexlevel_build_key.inc"  // written by CMake
}
#endif

$execute {
#ifdef NEXLEVEL_HAS_BUILD_KEY
    nexlevel::crypto::Key32 key{};
    static_assert(sizeof kPartA == sizeof key && sizeof kPartB == sizeof key);
    for (std::size_t i = 0; i < key.size(); ++i) key[i] = static_cast<std::uint8_t>(kPartA[i] ^ kPartB[i]);
    nexlevel::relay::setBuildKey(key);
#else
    log::warn("NexLevel: not an official build (no build key)");
#endif
    constexpr auto target = static_cast<nexlevel::GameTarget>(NEXLEVEL_TARGET);
    log::info("NexLevel loaded: target {}, Geode major {}, protocol v{}",
        nexlevel::toString(target), NEXLEVEL_GEODE_MAJOR, nexlevel::kProtocolVersion);

    // Network self-check, off the main thread (blocking by design, finishes in < 3 s).
    std::thread([] {
        auto r = nexlevel::net::runLoopbackProbe();
        if (r.ok) {
            log::info("NexLevel network probe OK: loopback TCP port {}, round trip {} us, {} bytes",
                r.port, r.roundTripMicros, r.bytesExchanged);
        } else {
            log::error("NexLevel network probe FAILED: {}", r.error);
        }
    }).detach();
}
