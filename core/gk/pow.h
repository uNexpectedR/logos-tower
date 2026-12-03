#pragma once
// Digestion proof of work. Chunk k of a game, queued at tick t with state hash s, is digested
// by a nonce n with
//   h = argon2id(pw = "gk1/" game "/digest" || seed(32) || u32le k || u32le t || u32le s || u32le n,
//                salt = sha256("gk1/" game "/salt" || seed)[0..16], ops 1, mem memKiB, 1 lane)
// and at least `bits` leading zero bits in h. The game id in both strings keeps one game's
// proofs from counting in another. Needs sodium_init() first.
#include <cstddef>
#include <cstdint>
#include <string>
#include <nlohmann/json.hpp>

namespace gk {

struct Pow {
    int bits = 10;
    size_t memKiB = 8192;
    nlohmann::json toJson() const { return {{"bits", bits}, {"memKiB", memKiB}}; }
    static bool fromJson(const nlohmann::json& j, Pow& out, std::string& why);
    bool sane() const { return bits >= 0 && bits <= 24 && memKiB >= 64 && memKiB <= 262144; }
};

int leadingZeroBits(const unsigned char h[32]);
bool digestOk(const std::string& game, const unsigned char seed[32], uint32_t chunk, uint32_t tick, uint32_t state,
              uint32_t nonce, const Pow& pow);

}
