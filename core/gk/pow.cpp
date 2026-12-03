#include "pow.h"
#include <sodium.h>
#include <cstring>
#include <vector>

namespace gk {

bool Pow::fromJson(const nlohmann::json& j, Pow& o, std::string& why) {
    if (!j.is_object() || !j.contains("bits") || !j["bits"].is_number_integer() || !j.contains("memKiB") || !j["memKiB"].is_number_integer()) {
        why = "pow needs integer bits and memKiB";
        return false;
    }
    const int64_t b = j["bits"].get<int64_t>(), m = j["memKiB"].get<int64_t>();
    if (b < 0 || b > 24 || m < 64 || m > 262144) { why = "pow out of range (bits 0..24, memKiB 64..262144)"; return false; }
    o.bits = (int)b;
    o.memKiB = (size_t)m;
    return true;
}

int leadingZeroBits(const unsigned char h[32]) {
    int n = 0;
    for (int i = 0; i < 32; i++) {
        if (!h[i]) { n += 8; continue; }
        for (int b = 7; b >= 0 && !(h[i] >> b & 1); b--) n++;
        break;
    }
    return n;
}

bool digestOk(const std::string& game, const unsigned char seed[32], uint32_t chunk, uint32_t tick, uint32_t state,
              uint32_t nonce, const Pow& pow) {
    if (!pow.sane()) return false;
    const std::string dp = "gk1/" + game + "/digest", sp = "gk1/" + game + "/salt";
    std::vector<unsigned char> pw(dp.begin(), dp.end());
    pw.insert(pw.end(), seed, seed + 32);
    const uint32_t v[4] = {chunk, tick, state, nonce};
    for (uint32_t x : v)
        for (int i = 0; i < 4; i++) pw.push_back((unsigned char)(x >> (8 * i)));
    std::vector<unsigned char> sb(sp.begin(), sp.end());
    sb.insert(sb.end(), seed, seed + 32);
    unsigned char salt[crypto_hash_sha256_BYTES];
    crypto_hash_sha256(salt, sb.data(), sb.size());
    unsigned char h[32];
    if (crypto_pwhash(h, sizeof h, reinterpret_cast<const char*>(pw.data()), pw.size(), salt, 1, pow.memKiB * 1024,
                      crypto_pwhash_ALG_ARGON2ID13) != 0)
        return false;
    return leadingZeroBits(h) >= pow.bits;
}

}
