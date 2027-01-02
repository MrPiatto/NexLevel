#pragma once
// Official builds only: the relay and the community server can ask whoever connects to prove that it is
// an official NexLevel build. Each official build carries a secret key (32 bytes, never in the repository:
// see keys/ in .gitignore). The server sends a random nonce and the mod answers with a keyed BLAKE2b of it
// and of the request, so the key never travels and a recorded answer is useless the next time.
//
// Limitation: the key is inside the published mod, so someone skilled can dig it out. Then a new key goes
// in the next release and the old one is taken off the servers.
#include <nexlevel/core/crypto/secure_channel.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nexlevel::relay {

inline constexpr std::size_t kNonceSize = 16;
inline constexpr std::size_t kProofSize = 16;
using Nonce = std::array<std::uint8_t, kNonceSize>;
using Proof = std::array<std::uint8_t, kProofSize>;

// 64 hex digits; nullopt for anything else.
std::optional<crypto::Key32> parseBuildKey(std::string_view hex);
// A server's key file: one key per line, empty lines and lines starting with # skipped.
// nullopt if the file can't be read or a line is wrong. No keys at all: everyone may connect.
std::optional<std::vector<crypto::Key32>> loadBuildKeys(const std::string& path, std::string* error = nullptr);

// This build's own key: set once at startup, before any connection.
void setBuildKey(const crypto::Key32& key);

Proof makeProof(const crypto::Key32& key, std::string_view purpose, std::span<const std::uint8_t> nonce, std::span<const std::uint8_t> data);
// Made with one of these keys? (constant time)
bool checkProof(const std::vector<crypto::Key32>& keys, std::string_view purpose, std::span<const std::uint8_t> nonce,
                std::span<const std::uint8_t> data, const Proof& proof);

// The relay's question about `request` (the exact bytes sent). All zero in a build without a key.
Proof proveRelay(const Nonce& nonce, std::span<const std::uint8_t> request);
// The community server's question at login, in hex. Empty in a build without a key or for a bad nonce.
std::string proveLogin(std::string_view nonceHex, std::string_view data);

inline constexpr std::string_view kRelayPurpose = "nexlevel-relay-1";
inline constexpr std::string_view kLoginPurpose = "nexlevel-login-1";

} // namespace nexlevel::relay
