#include <nexlevel/core/relay/build_key.hpp>

#include <monocypher.h>

#include <fstream>

namespace nexlevel::relay {

namespace {
std::optional<crypto::Key32> g_key;  // written once at startup, then only read

int digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

template <std::size_t N>
bool fromHex(std::string_view hex, std::array<std::uint8_t, N>& out) {
    if (hex.size() != N * 2) return false;
    for (std::size_t i = 0; i < N; ++i) {
        const int hi = digit(hex[i * 2]), lo = digit(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<std::uint8_t>(hi * 16 + lo);
    }
    return true;
}

std::span<const std::uint8_t> bytesOf(std::string_view s) {
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};
}
} // namespace

std::optional<crypto::Key32> parseBuildKey(std::string_view hex) {
    crypto::Key32 k{};
    if (!fromHex(hex, k)) return std::nullopt;
    return k;
}

std::optional<std::vector<crypto::Key32>> loadBuildKeys(const std::string& path, std::string* error) {
    std::ifstream in(path);
    if (!in) {
        if (error) *error = "cannot read the key file";
        return std::nullopt;
    }
    std::vector<crypto::Key32> keys;
    std::string line;
    for (int n = 1; std::getline(in, line); ++n) {
        const auto first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos || line[first] == '#') continue;
        const auto last = line.find_last_not_of(" \t\r");
        auto key = parseBuildKey(std::string_view(line).substr(first, last - first + 1));
        if (!key) {  // never print the line: it may be a key with a typo
            if (error) *error = "line " + std::to_string(n) + " of the key file is not a key (64 hex digits)";
            return std::nullopt;
        }
        keys.push_back(*key);
    }
    return keys;
}

void setBuildKey(const crypto::Key32& key) { g_key = key; }

Proof makeProof(const crypto::Key32& key, std::string_view purpose, std::span<const std::uint8_t> nonce, std::span<const std::uint8_t> data) {
    Proof out{};
    const std::uint8_t zero = 0;
    crypto_blake2b_ctx ctx;
    crypto_blake2b_keyed_init(&ctx, out.size(), key.data(), key.size());
    crypto_blake2b_update(&ctx, bytesOf(purpose).data(), purpose.size());
    crypto_blake2b_update(&ctx, &zero, 1);
    crypto_blake2b_update(&ctx, nonce.data(), nonce.size());
    crypto_blake2b_update(&ctx, data.data(), data.size());
    crypto_blake2b_final(&ctx, out.data());
    return out;
}

bool checkProof(const std::vector<crypto::Key32>& keys, std::string_view purpose, std::span<const std::uint8_t> nonce,
                std::span<const std::uint8_t> data, const Proof& proof) {
    bool ok = false;
    for (const auto& k : keys) ok |= crypto_verify16(makeProof(k, purpose, nonce, data).data(), proof.data()) == 0;
    return ok;
}

Proof proveRelay(const Nonce& nonce, std::span<const std::uint8_t> request) {
    return g_key ? makeProof(*g_key, kRelayPurpose, nonce, request) : Proof{};
}

std::string proveLogin(std::string_view nonceHex, std::string_view data) {
    Nonce nonce{};
    if (!g_key || !fromHex(nonceHex, nonce)) return {};
    std::string out;
    for (auto b : makeProof(*g_key, kLoginPurpose, nonce, bytesOf(data))) {
        out += "0123456789abcdef"[b >> 4];
        out += "0123456789abcdef"[b & 15];
    }
    return out;
}

} // namespace nexlevel::relay
