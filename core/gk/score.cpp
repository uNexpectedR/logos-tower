#include "score.h"
#include "check.h"
#include "claim.h"
#include <sodium.h>
#include <cstring>

using nlohmann::json;

namespace gk {

namespace {
void putU64(std::vector<unsigned char>& m, uint64_t v) { for (int i = 0; i < 8; i++) m.push_back((unsigned char)(v >> (8 * i))); }

void scoreDigest(const std::string& game, int rules, const Beacon& bc, const unsigned char pub[32], int64_t score, int64_t ticks,
                 int64_t whenMs, const unsigned char recHash[32], const std::string& name, unsigned char out[32]) {
    std::vector<unsigned char> m;
    const std::string dom = "gk1/" + game + "/score";
    m.insert(m.end(), dom.begin(), dom.end());
    putU64(m, (uint64_t)rules);
    putU64(m, bc.id);
    m.insert(m.end(), bc.hash, bc.hash + 32);
    putU64(m, (uint64_t)bc.tsMs);
    m.insert(m.end(), pub, pub + 32);
    for (int64_t v : {score, ticks, whenMs}) putU64(m, (uint64_t)v);
    m.insert(m.end(), recHash, recHash + 32);
    m.push_back((unsigned char)std::min<size_t>(name.size(), 255));
    m.insert(m.end(), name.begin(), name.begin() + (long)std::min<size_t>(name.size(), 255));
    crypto_hash_sha256(out, m.data(), m.size());
}

bool unhexN(const std::string& h, unsigned char* out, size_t n) {
    std::vector<unsigned char> v;
    if (!fromHex(h, v) || v.size() != n) return false;
    std::memcpy(out, v.data(), n);
    return true;
}
}

std::string scoreTopic(const std::string& game) { return "/gk-" + game + "/1/scores/json"; }

std::string cleanName(const std::string& raw) { return cleanText(raw, kNameMaxChars); }

std::string cleanText(const std::string& raw, size_t maxChars) {
    std::vector<uint32_t> cps;
    size_t i = 0;
    while (i < raw.size()) {
        const unsigned char c = (unsigned char)raw[i];
        uint32_t cp; int len;
        if (c < 0x80) { cp = c; len = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
        else { i++; continue; }
        if (i + (size_t)len > raw.size()) break;
        bool ok = true;
        for (int k = 1; k < len; k++) { const unsigned char cc = (unsigned char)raw[i + (size_t)k]; if ((cc & 0xC0) != 0x80) { ok = false; break; } cp = (cp << 6) | (cc & 0x3F); }
        if (!ok) { i++; continue; }
        i += (size_t)len;
        static const uint32_t minFor[5] = {0, 0, 0x80, 0x800, 0x10000};
        if (cp < minFor[len] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) continue;   // overlong / surrogate
        if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) cp = ' ';
        if ((cp >= 0x200B && cp <= 0x200F) || (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069) || cp == 0xFEFF) continue;
        if (cp == ' ' && (cps.empty() || cps.back() == ' ')) continue;
        cps.push_back(cp);
    }
    while (!cps.empty() && cps.back() == ' ') cps.pop_back();
    if (cps.size() > maxChars) { cps.resize(maxChars); while (!cps.empty() && cps.back() == ' ') cps.pop_back(); }
    std::string out;
    for (uint32_t cp : cps) {
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
        else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
    }
    return out;
}

std::string toBase64(const std::vector<unsigned char>& b) {
    std::string s(sodium_base64_encoded_len(b.size(), sodium_base64_VARIANT_ORIGINAL), '\0');
    sodium_bin2base64(s.data(), s.size(), b.data(), b.size(), sodium_base64_VARIANT_ORIGINAL);
    s.resize(std::strlen(s.c_str()));
    return s;
}

bool fromBase64(const std::string& s, std::vector<unsigned char>& out) {
    for (int variant : {sodium_base64_VARIANT_ORIGINAL, sodium_base64_VARIANT_ORIGINAL_NO_PADDING,
                        sodium_base64_VARIANT_URLSAFE, sodium_base64_VARIANT_URLSAFE_NO_PADDING}) {
        out.assign(s.size(), 0);
        size_t len = 0;
        if (sodium_base642bin(out.data(), out.size(), s.c_str(), s.size(), nullptr, &len, nullptr, variant) == 0) { out.resize(len); return true; }
    }
    out.clear();
    return false;
}

json scoreOf(const Spec& spec, const std::string& seedHex, const json& params, const Record& rec) {
    if (!spec.score) return {{"ok", false}, {"reason", "this game keeps no scores"}};
    int64_t score = 0, ticks = 0;
    bool has = false;
    json r = replay(spec, seedHex, params, rec, true, nullptr, [&](const Game& g) {
        ticks = g.tick();
        has = g.over() && spec.score(g, score);
    });
    if (!r.value("ok", false)) return r;
    if (!has) return {{"ok", false}, {"reason", "this game has no score (it isn't over, or it wasn't won)"}};
    return {{"ok", true}, {"reason", ""}, {"score", score}, {"ticks", ticks}};
}

json makeScore(const Spec& spec, const Beacon& beacon, const unsigned char pk[32], const unsigned char sk[64],
               const Record& rec, int64_t score, int64_t ticks, int64_t whenMs, const std::string& rawName) {
    const std::string name = cleanName(rawName);
    const std::vector<unsigned char> bin = rec.toBin();
    unsigned char rh[32], dg[32], sig[64];
    crypto_hash_sha256(rh, bin.data(), bin.size());
    scoreDigest(spec.id, spec.rulesVersion, beacon, pk, score, ticks, whenMs, rh, name, dg);
    crypto_sign_detached(sig, nullptr, dg, 32, sk);
    return {{"t", "gk-score"}, {"v", 1}, {"game", spec.id}, {"rules", spec.rulesVersion},
            {"beacon", {{"id", beacon.id}, {"hash", toHex(beacon.hash, 32)}, {"ts", beacon.tsMs}}},
            {"pub", toHex(pk, 32)}, {"score", score}, {"ticks", ticks}, {"when", whenMs}, {"name", name},
            {"rec", toBase64(bin)}, {"sig", toHex(sig, 64)}};
}

namespace {
// What every score check starts with: the message's shape, the signature, and the beacon (it must
// be the chain's). On success: the seed, the record, and what the message claims.
struct Posted {
    std::string seed, name;
    std::vector<unsigned char> bin, pub;
    unsigned char rh[32];
    int64_t score = 0, ticks = 0, when = 0;
    uint64_t block = 0;
};

json checkPosted(const std::string& game, int rules, const json& m, const BeaconLookup& lookup, Posted& p) {
    auto refuse = [](const std::string& why) { return json{{"ok", false}, {"reason", why}}; };
    if (!m.is_object() || m.value("t", std::string()) != "gk-score" || m.value("v", 0) != 1) return refuse("not a score message");
    if (m.value("game", std::string()) != game) return refuse("another game's score");
    if (m.value("rules", 0) != rules) return refuse("played with other rules (" + std::to_string(m.value("rules", 0)) + ")");
    if (!m.contains("name") || !m["name"].is_string() || cleanName(m["name"].get<std::string>()) != m["name"].get<std::string>()) return refuse("bad name");
    p.name = m["name"].get<std::string>();
    const json& bj = m.value("beacon", json());
    if (!bj.is_object() || !bj.contains("id") || !bj["id"].is_number_unsigned() || !bj.contains("ts") || !bj["ts"].is_number_integer())
        return refuse("bad block");
    for (const char* k : {"score", "ticks", "when"}) if (!m.contains(k) || !m[k].is_number_integer()) return refuse(std::string("bad ") + k);
    Beacon claimed;
    claimed.id = bj["id"].get<uint64_t>();
    claimed.tsMs = bj["ts"].get<int64_t>();
    unsigned char pub[32], sig[64];
    if (!unhexN(bj.value("hash", std::string()), claimed.hash, 32)) return refuse("bad block hash");
    if (!unhexN(m.value("pub", std::string()), pub, 32)) return refuse("bad key");
    if (!unhexN(m.value("sig", std::string()), sig, 64)) return refuse("bad signature");
    p.score = m["score"].get<int64_t>(); p.ticks = m["ticks"].get<int64_t>(); p.when = m["when"].get<int64_t>();
    if (!m.contains("rec") || !m["rec"].is_string() || m["rec"].get_ref<const std::string&>().size() > kScoreMaxBytes || !fromBase64(m["rec"], p.bin))
        return refuse("bad record");
    unsigned char dg[32];
    crypto_hash_sha256(p.rh, p.bin.data(), p.bin.size());
    scoreDigest(game, rules, claimed, pub, p.score, p.ticks, p.when, p.rh, p.name, dg);
    if (crypto_sign_verify_detached(sig, dg, 32, pub) != 0) return refuse("signature verification failed");
    // The block must be the chain's, so the seed can't be chosen.
    Beacon chain;
    std::string why;
    bool unreachable = false;
    if (!lookup(claimed.id, chain, why, unreachable)) return json{{"ok", false}, {"reason", "block: " + why}, {"retry", unreachable}};
    if (std::memcmp(chain.hash, claimed.hash, 32) != 0 || chain.tsMs != claimed.tsMs) return refuse("the block isn't the chain's");
    p.seed = gameSeed(game, chain, pub);
    p.pub.assign(pub, pub + 32);
    p.block = claimed.id;
    return nullptr;
}

json accepted(const Posted& p) {
    unsigned char idh[32];
    std::vector<unsigned char> idIn(p.pub);
    idIn.insert(idIn.end(), p.rh, p.rh + 32);
    crypto_hash_sha256(idh, idIn.data(), idIn.size());
    return {{"ok", true}, {"reason", ""}, {"score", p.score}, {"ticks", p.ticks}, {"when", p.when}, {"name", p.name},
            {"id", toHex(idh, 8)}, {"block", p.block}};
}
}

json verifyScore(const Spec& spec, const json& params, const Pow& pow, const json& m, const BeaconLookup& lookup) {
    auto refuse = [](const std::string& why) { return json{{"ok", false}, {"reason", why}}; };
    if (!spec.score) return refuse("this game keeps no scores");
    Posted p;
    json bad = checkPosted(spec.id, spec.rulesVersion, m, lookup, p);
    if (!bad.is_null()) return bad;
    Record rec;
    std::string why;
    if (!Record::fromBin(p.bin, rec, why)) return refuse(why);
    json c;
    try { c = checkGame(spec, p.seed, params, pow, rec, true, true); }
    catch (const std::exception& e) { return refuse(std::string("check failed: ") + e.what()); }
    if (!c.value("ok", false)) return refuse("the game doesn't check: " + c.value("reason", std::string()));
    json s = scoreOf(spec, p.seed, params, rec);
    if (!s.value("ok", false) || s.value("score", (int64_t)-1) != p.score || s.value("ticks", (int64_t)-1) != p.ticks)
        return refuse("the record doesn't end at that score");
    return accepted(p);
}

json verifyScoreWith(const std::string& game, int rulesVersion, const Verifier& verifier, const json& params, const Pow& pow,
                     const json& m, const BeaconLookup& lookup) {
    auto refuse = [](const std::string& why) { return json{{"ok", false}, {"reason", why}}; };
    Posted p;
    json bad = checkPosted(game, rulesVersion, m, lookup, p);
    if (!bad.is_null()) return bad;
    std::vector<Digest> digests;
    json r;
    try { r = verifier(p.seed, params, p.bin, digests); }
    catch (const std::exception& e) { return refuse(std::string("verifier: ") + e.what()); }
    if (!r.is_object() || !r.value("ok", false)) return refuse("the game doesn't check: " + (r.is_object() ? r.value("reason", std::string("?")) : std::string("?")));
    if (!r.contains("score") || r.value("score", (int64_t)-1) != p.score || r.value("ticks", (int64_t)-1) != p.ticks)
        return refuse("the record doesn't end at that score");
    // Every proof of work, at the game's price.
    unsigned char seed[32];
    hex32(p.seed, seed);
    for (const auto& d : digests)
        if (!digestOk(game, seed, (uint32_t)d.chunk, (uint32_t)d.tick, d.state, d.nonce, pow)) return refuse("a proof of work doesn't check");
    return accepted(p);
}

}
