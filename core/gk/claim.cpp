#include "claim.h"
#include "check.h"

#include <sodium.h>
#include <algorithm>
#include <cstring>
#include <numeric>

using nlohmann::json;

namespace gk {

namespace {

void putU16(std::vector<unsigned char>& b, uint32_t v) { b.push_back((unsigned char)v); b.push_back((unsigned char)(v >> 8)); }
void putU64(std::vector<unsigned char>& b, uint64_t v) { for (int i = 0; i < 8; i++) b.push_back((unsigned char)(v >> (8 * i))); }
uint32_t getU16(const unsigned char* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
uint64_t getU64(const unsigned char* p) { uint64_t v = 0; for (int i = 0; i < 8; i++) v |= (uint64_t)p[i] << (8 * i); return v; }

json refuse(const std::string& why) { return {{"ok", false}, {"reason", why}}; }
json error(const std::string& why) { return {{"error", why}}; }

bool validName(const std::string& d, size_t max) {
    if (d.empty() || d.size() > max) return false;
    for (char c : d) if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    return true;
}

}

bool fromHex(std::string h, std::vector<unsigned char>& out) {
    if (h.rfind("0x", 0) == 0 || h.rfind("0X", 0) == 0) h = h.substr(2);
    if (h.size() % 2) return false;
    out.assign(h.size() / 2, 0);
    size_t len = 0;
    return sodium_hex2bin(out.data(), out.size(), h.data(), h.size(), nullptr, &len, nullptr) == 0 && len == out.size();
}

std::string gameSeed(const std::string& game, const Beacon& b, const unsigned char pub[32]) {
    const std::string tag = "gk1/" + game + "/seed";
    crypto_hash_sha256_state st;
    crypto_hash_sha256_init(&st);
    crypto_hash_sha256_update(&st, (const unsigned char*)tag.data(), tag.size());
    unsigned char id[8];
    for (int i = 0; i < 8; i++) id[i] = (unsigned char)(b.id >> (8 * i));
    crypto_hash_sha256_update(&st, id, 8);
    crypto_hash_sha256_update(&st, b.hash, 32);
    crypto_hash_sha256_update(&st, pub, 32);
    unsigned char out[32];
    crypto_hash_sha256_final(&st, out);
    return toHex(out, 32);
}

std::vector<unsigned char> encodeClaim(const Claim& c, bool withSig) {
    std::vector<unsigned char> b = {'G', 'K', 'C', '1'};
    b.push_back((unsigned char)c.game.size());
    b.insert(b.end(), c.game.begin(), c.game.end());
    putU16(b, (uint32_t)c.rulesVersion);
    putU64(b, c.beaconId);
    b.insert(b.end(), c.pub, c.pub + 32);
    putU16(b, (uint32_t)c.record.size());
    b.insert(b.end(), c.record.begin(), c.record.end());
    if (withSig) b.insert(b.end(), c.sig, c.sig + 64);
    return b;
}

bool decodeClaim(const std::vector<unsigned char>& b, Claim& c, std::string& why) {
    why = "not a gamekit claim";
    if (b.size() < 5 || memcmp(b.data(), "GKC1", 4) != 0) return false;
    const size_t n = b[4];
    size_t at = 5;
    if (b.size() < at + n + 2 + 8 + 32 + 2 + 64) { why = "claim too short"; return false; }
    c.game.assign((const char*)&b[at], n);
    at += n;
    if (!validName(c.game, 32)) { why = "bad game id"; return false; }
    c.rulesVersion = (int)getU16(&b[at]); at += 2;
    c.beaconId = getU64(&b[at]); at += 8;
    memcpy(c.pub, &b[at], 32); at += 32;
    const size_t rl = getU16(&b[at]); at += 2;
    if (b.size() != at + rl + 64) { why = "claim has the wrong length"; return false; }
    c.record.assign(b.begin() + (long)at, b.begin() + (long)(at + rl));
    at += rl;
    memcpy(c.sig, &b[at], 64);
    return true;
}

void bindingDigest(const std::string& domain, const std::string& authType, const unsigned char action[32],
                   const std::string& audience, const std::vector<unsigned char>& unsignedPayload, unsigned char out[32]) {
    unsigned char extra[32];
    crypto_hash_sha256(extra, unsignedPayload.data(), unsignedPayload.size());
    const std::string d = "logos/auth/" + domain + "/" + authType;
    crypto_hash_sha256_state st;
    crypto_hash_sha256_init(&st);
    crypto_hash_sha256_update(&st, (const unsigned char*)d.data(), d.size());
    crypto_hash_sha256_update(&st, action, 32);
    const unsigned char len = (unsigned char)audience.size();
    crypto_hash_sha256_update(&st, &len, 1);
    crypto_hash_sha256_update(&st, (const unsigned char*)audience.data(), audience.size());
    crypto_hash_sha256_update(&st, extra, 32);
    crypto_hash_sha256_final(&st, out);
}

std::vector<unsigned char> signClaim(Claim c, const unsigned char sk[64], const std::string& domain,
                                     const unsigned char action[32], const std::string& audience) {
    unsigned char digest[32];
    bindingDigest(domain, kAuthType, action, audience, encodeClaim(c, false), digest);
    crypto_sign_detached(c.sig, nullptr, digest, 32, sk);
    return encodeClaim(c, true);
}

bool Allowed::fromJson(const json& j, Allowed& o, std::string& why) {
    if (!j.is_object()) { why = "an allowlist entry must be an object"; return false; }
    if (!j.contains("game") || !j["game"].is_string() || !validName(j["game"].get<std::string>(), 32)) { why = "entry.game: 1..32 of [a-z0-9-]"; return false; }
    o.game = j["game"];
    if (!j.contains("rulesVersion") || !j["rulesVersion"].is_number_integer()) { why = "entry.rulesVersion missing"; return false; }
    o.rulesVersion = j["rulesVersion"].get<int>();
    o.verifierSha256 = j.value("verifierSha256", std::string());
    o.params = j.value("params", json::object());
    if (!j.contains("pow") || !Pow::fromJson(j["pow"], o.pow, why)) { why = o.game + ": " + why; return false; }
    o.minChunks = j.value("minChunks", (int64_t)1);
    o.minTicks = j.value("minTicks", (int64_t)0);
    o.perHour = j.value("perHour", (int64_t)0);
    o.total = j.value("total", (int64_t)0);
    if (o.minChunks < 1 || o.minChunks > 255 || o.minTicks < 0 || o.perHour < 0 || o.total < 0) { why = o.game + ": limits out of range"; return false; }
    return true;
}

bool GifterConfig::fromJson(const json& j, GifterConfig& o, std::string& why) {
    if (!j.is_object() || !j.contains("games") || !j["games"].is_array()) { why = "config needs games: [...]"; return false; }
    o.games.clear();
    for (const auto& e : j["games"]) {
        Allowed a;
        if (!Allowed::fromJson(e, a, why)) return false;
        o.games.push_back(a);
    }
    o.maxBeaconAgeS = j.value("maxBeaconAgeS", (int64_t)3600);
    o.audience = j.value("audience", std::string());
    if (o.maxBeaconAgeS < 60 || o.maxBeaconAgeS > 86400 || o.audience.size() > 255) { why = "config: maxBeaconAgeS 60..86400, audience <= 255 bytes"; return false; }
    return true;
}

Verifier nativeVerifier(const Spec& spec) {
    return [spec](const std::string& seedHex, const json& params, const std::vector<unsigned char>& bin, std::vector<Digest>& digests) {
        Record rec;
        std::string why;
        if (!Record::fromBin(bin, rec, why)) return json{{"ok", false}, {"reason", why}};
        return replay(spec, seedHex, params, rec, false, &digests);
    };
}

json verifyClaim(const json& req, const GifterConfig& cfg, const std::function<Verifier(const Allowed&)>& verifierFor,
                 const BeaconLookup& lookup, int64_t nowMs) {
    if (!req.is_object() || !req.contains("auth_type") || !req["auth_type"].is_string() || !req.contains("domain")
        || !req["domain"].is_string() || !req.contains("action_hex") || !req["action_hex"].is_string()
        || !req.contains("payload_hex") || !req["payload_hex"].is_string())
        return error("verify_auth args: need auth_type, domain, action_hex, payload_hex");
    const std::string authType = req["auth_type"], domain = req["domain"];
    if (authType != kAuthType) return error("unknown auth_type '" + authType + "': this verifies " + kAuthType);
    if (!validName(domain, 64)) return error("domain: expected 1 to 64 bytes of [a-z0-9-]");

    std::vector<unsigned char> action, payload;
    if (!fromHex(req["action_hex"], action) || action.size() != 32) return refuse("action must be 32 bytes of hex");
    if (!fromHex(req["payload_hex"], payload)) return refuse("payload hex: not hex");
    if (payload.size() > kMaxClaimBytes) return refuse("the claim is larger than " + std::to_string(kMaxClaimBytes) + " bytes");
    Claim c;
    std::string why;
    if (!decodeClaim(payload, c, why)) return refuse(why);

    // 1. The game is allowlisted at this rules version.
    const Allowed* a = nullptr;
    for (const auto& g : cfg.games) if (g.game == c.game && g.rulesVersion == c.rulesVersion) a = &g;
    if (!a) return refuse("game " + c.game + " v" + std::to_string(c.rulesVersion) + " is not on this gifter's allowlist");

    // 2. The game key's signature over this membership request (cheap).
    unsigned char digest[32];
    bindingDigest(domain, authType, action.data(), cfg.audience, encodeClaim(c, false), digest);
    if (crypto_sign_verify_detached(c.sig, digest, 32, c.pub) != 0) return refuse("signature verification failed");

    // 3. The beacon: a real LEZ block, recent.
    Beacon b;
    bool unreachable = false;
    if (!lookup(c.beaconId, b, why, unreachable)) return unreachable ? error("beacon node unreachable: " + why) : refuse("beacon: " + why);
    const int64_t ageMs = nowMs - b.tsMs;
    if (ageMs > cfg.maxBeaconAgeS * 1000) return refuse("the game is too old (its beacon block is " + std::to_string(ageMs / 1000) + " s old)");

    // 4. The verifier replays the record: a win, and the digestions it holds.
    Verifier v = verifierFor(*a);
    if (!v) return error("no verifier for " + c.game);
    const std::string seedHex = gameSeed(c.game, b, c.pub);
    std::vector<Digest> all;
    json r;
    try { r = v(seedHex, a->params, c.record, all); }
    catch (const std::exception& e) { return refuse(std::string("verifier: ") + e.what()); }
    if (!r.is_object() || !r.value("ok", false)) return refuse("the game does not check out: " + (r.is_object() ? r.value("reason", std::string("?")) : std::string("?")));
    const int64_t ticks = r.value("ticks", (int64_t)0), hz = r.value("tickHz", (int64_t)30), goal = r.value("goalChunks", (int64_t)0);
    if (ticks < a->minTicks) return refuse("the game is shorter than this gifter asks");
    if (hz < 1 || ageMs < ticks * 1000 / hz) return refuse("the game claims to be longer than the time since its beacon block");
    if (goal < a->minChunks) return refuse("the win holds fewer proofs than this gifter asks");

    // 5. The win's proofs of work, with the gifter's price, in a random order so a partly computed claim fails early.
    std::vector<Digest> proofs = finalProofs(all, goal);
    if (proofs.empty()) return refuse("the win's proofs are missing");
    unsigned char seed[32];
    hex32(seedHex, seed);
    std::vector<size_t> order(proofs.size());
    std::iota(order.begin(), order.end(), 0);
    for (size_t i = order.size(); i > 1; i--) std::swap(order[i - 1], order[randombytes_uniform((uint32_t)i)]);
    for (size_t i : order) {
        const Digest& d = proofs[i];
        if (!digestOk(c.game, seed, (uint32_t)d.chunk, (uint32_t)d.tick, d.state, d.nonce, a->pow))
            return refuse("proof of work " + std::to_string(i) + " fails");
    }
    return {{"ok", true}, {"identity", toHex(c.pub, 32)}, {"scheme", "gk-" + c.game}, {"nullifier", seedHex}, {"game", c.game}};
}

json ClaimCaps::apply(json verdict, const GifterConfig& cfg, int64_t now) {
    if (!verdict.value("ok", false)) return verdict;
    const std::string game = verdict.value("game", std::string());
    const Allowed* a = nullptr;
    for (const auto& g : cfg.games) if (g.game == game) a = &g;
    std::lock_guard<std::mutex> l(m);
    auto& q = accepted[game];
    q.erase(std::remove_if(q.begin(), q.end(), [&](int64_t t) { return now - t > 3600 * 1000; }), q.end());
    if (a && a->perHour > 0 && (int64_t)q.size() >= a->perHour)
        return {{"ok", false}, {"reason", "this gifter has given its " + std::to_string(a->perHour) + " " + game + " memberships for this hour; try again later"}};
    if (a && a->total > 0 && total[game] >= a->total)
        return {{"ok", false}, {"reason", "this gifter has given all its " + game + " memberships"}};
    q.push_back(now);
    total[game]++;
    return verdict;
}

}
