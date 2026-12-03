#include "record.h"

using nlohmann::json;

namespace gk {

namespace {
uint32_t rotl(uint32_t x, int k) { return (x << k) | (x >> (32 - k)); }
int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
json fail(const std::string& why) { return {{"ok", false}, {"reason", why}}; }

void putVar(std::vector<unsigned char>& b, uint64_t v) {
    while (v >= 0x80) { b.push_back((unsigned char)(v | 0x80)); v >>= 7; }
    b.push_back((unsigned char)v);
}
bool getVar(const std::vector<unsigned char>& b, size_t& at, uint64_t& v) {
    v = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (at >= b.size()) return false;
        const unsigned char c = b[at++];
        v |= (uint64_t)(c & 0x7f) << shift;
        if (!(c & 0x80)) return true;
    }
    return false;
}
}

bool hex32(const std::string& h, unsigned char out[32]) {
    if (h.size() != 64) return false;
    for (int i = 0; i < 32; i++) {
        const int a = hexv(h[2 * i]), b = hexv(h[2 * i + 1]);
        if (a < 0 || b < 0) return false;
        out[i] = (unsigned char)(a * 16 + b);
    }
    return true;
}

std::string toHex(const unsigned char* p, size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; i++) { s += d[p[i] >> 4]; s += d[p[i] & 15]; }
    return s;
}

void Rng::seed(const std::string& h) {
    for (int k = 0; k < 4; k++) {
        uint32_t v = 0;
        for (int i = 0; i < 8; i++) {
            const size_t at = (size_t)(k * 8 + i);
            const int x = at < h.size() ? hexv(h[at]) : 0;
            v = v * 16 + (uint32_t)(x < 0 ? 0 : x);
        }
        s[k] = v;
    }
    if (!(s[0] | s[1] | s[2] | s[3])) s[0] = 1;
}

uint32_t Rng::next() {
    const uint32_t result = rotl(s[1] * 5, 7) * 9;
    const uint32_t t = s[1] << 9;
    s[2] ^= s[0]; s[3] ^= s[1]; s[1] ^= s[2]; s[0] ^= s[3];
    s[2] ^= t; s[3] = rotl(s[3], 11);
    return result;
}

void Record::add(int64_t tick, int input, const std::vector<std::pair<int64_t, uint32_t>>& digested) {
    if (input >= 0 && input != lastInput) { inputs.emplace_back(tick, input); lastInput = input; }
    for (const auto& [c, n] : digested) digests.emplace_back(tick, c, n);
}

json Record::toJson(const Spec& spec, const std::string& seedHex) const {
    json in = json::array(), dg = json::array();
    for (const auto& [t, d] : inputs) in.push_back({t, d});
    for (const auto& [t, c, n] : digests) dg.push_back({t, c, n});
    return {{"game", spec.id}, {"v", spec.rulesVersion}, {"seed", seedHex}, {"inputs", in}, {"digests", dg}, {"end", end}};
}

bool Record::fromJson(const Spec& spec, const json& j, Record& o, std::string& why) {
    why = "bad record";
    if (!j.is_object()) return false;
    if (j.contains("game") && j["game"] != spec.id) { why = "the record is for another game"; return false; }
    if (!j.contains("v") || j["v"] != spec.rulesVersion) {
        why = "this game was played with other rules (record version " + (j.contains("v") ? j["v"].dump() : std::string("?"))
            + ", these rules are " + std::to_string(spec.rulesVersion) + ")";
        return false;
    }
    if (!j.contains("end") || !j["end"].is_number_integer()) return false;
    o = Record{};
    o.end = j["end"].get<int64_t>();
    const json in = j.value("inputs", json::array()), dg = j.value("digests", json::array());
    if (!in.is_array() || !dg.is_array() || in.size() > 1000000 || dg.size() > 100000) return false;
    for (const auto& e : in) {
        if (!e.is_array() || e.size() != 2 || !e[0].is_number_integer() || !e[1].is_number_integer()) return false;
        const int64_t v = e[1].get<int64_t>();
        if (v < 0 || v > 1000000) return false;
        o.inputs.emplace_back(e[0].get<int64_t>(), (int)v);
    }
    for (const auto& e : dg) {
        if (!e.is_array() || e.size() != 3 || !e[0].is_number_integer() || !e[1].is_number_integer() || !e[2].is_number_integer()) return false;
        const int64_t n = e[2].get<int64_t>();
        if (n < 0 || n > 0xffffffffll) return false;
        o.digests.emplace_back(e[0].get<int64_t>(), e[1].get<int64_t>(), (uint32_t)n);
    }
    return true;
}

// "GKR1" | var end | var n_in | n_in x (var dtick | var input) | var n_dg | n_dg x (var dtick | var chunk | var nonce)
std::vector<unsigned char> Record::toBin() const {
    std::vector<unsigned char> b = {'G', 'K', 'R', '1'};
    putVar(b, (uint64_t)end);
    putVar(b, inputs.size());
    int64_t t = 0;
    for (const auto& [ti, in] : inputs) { putVar(b, (uint64_t)(ti - t)); putVar(b, (uint64_t)in); t = ti; }
    putVar(b, digests.size());
    t = 0;
    for (const auto& [ti, c, n] : digests) { putVar(b, (uint64_t)(ti - t)); putVar(b, (uint64_t)c); putVar(b, n); t = ti; }
    return b;
}

bool Record::fromBin(const std::vector<unsigned char>& b, Record& o, std::string& why) {
    why = "bad binary record";
    if (b.size() < 4 || b[0] != 'G' || b[1] != 'K' || b[2] != 'R' || b[3] != '1') return false;
    o = Record{};
    size_t at = 4;
    uint64_t v, n, t = 0;
    if (!getVar(b, at, v) || v > 100000000) return false;
    o.end = (int64_t)v;
    if (!getVar(b, at, n) || n > 1000000) return false;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t dt, in;
        if (!getVar(b, at, dt) || !getVar(b, at, in) || in > 1000000 || dt > 100000000) return false;
        t += dt;
        o.inputs.emplace_back((int64_t)t, (int)in);
    }
    if (!getVar(b, at, n) || n > 100000) return false;
    t = 0;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t dt, c, nonce;
        if (!getVar(b, at, dt) || !getVar(b, at, c) || !getVar(b, at, nonce) || dt > 100000000 || c > 0xffffffffull || nonce > 0xffffffffull) return false;
        t += dt;
        o.digests.emplace_back((int64_t)t, (int64_t)c, (uint32_t)nonce);
    }
    return at == b.size();
}

json replay(const Spec& spec, const std::string& seedHex, const json& params, const Record& rec, bool allowUnfinished,
            std::vector<Digest>* digests, const std::function<void(const Game&)>& each) {
    unsigned char seed[32];
    if (!hex32(seedHex, seed)) return fail("bad seed");
    Limits lim;
    std::string why;
    std::unique_ptr<Game> g = spec.make(seedHex, params, lim, why);
    if (!g) return fail("bad params: " + why);
    if (rec.end < 1 || rec.end > lim.maxTicks) return fail("bad end tick");
    for (size_t i = 1; i < rec.inputs.size(); i++)
        if (rec.inputs[i].first <= rec.inputs[i - 1].first) return fail("inputs out of order");
    for (size_t i = 1; i < rec.digests.size(); i++)
        if (std::get<0>(rec.digests[i]) < std::get<0>(rec.digests[i - 1])) return fail("digestions out of order");
    size_t ii = 0, di = 0;
    std::vector<int64_t> ds;
    if (digests) digests->clear();
    while (g->tick() < rec.end && !g->over()) {
        if (each) each(*g);
        const int64_t t = g->tick();
        int input = -1;
        if (ii < rec.inputs.size() && rec.inputs[ii].first == t) { input = rec.inputs[ii].second; ii++; }
        ds.clear();
        // What each digestion digests: the stomach's chunks in order, as they are queued now.
        const auto& q = g->queue();
        const int64_t first = g->chunks();
        while (di < rec.digests.size() && std::get<0>(rec.digests[di]) == t) {
            const auto& [dt, chunk, nonce] = rec.digests[di];
            (void)dt;
            const int64_t k = chunk - first;
            if (k != (int64_t)ds.size() || k >= (int64_t)q.size()) return fail("digestion of chunk " + std::to_string(chunk) + " out of order at tick " + std::to_string(t));
            if (digests) digests->push_back({chunk, q[(size_t)k].tick, q[(size_t)k].hash, nonce});
            ds.push_back(chunk);
            di++;
        }
        const std::string err = g->step(input, ds);
        if (!err.empty()) return fail(err);
        if (g->tick() != t + 1) return fail("the rules did not advance the clock");
    }
    if (each) each(*g);
    if (ii != rec.inputs.size() || di != rec.digests.size()) return fail("entries after the end");
    json out = {{"ok", true}, {"reason", ""}, {"ticks", g->tick()}, {"won", g->won()}, {"over", g->over()}, {"why", g->why()},
                {"chunks", g->chunks()}, {"hash", g->stateHash32()}, {"summary", g->summary()},
                {"tickHz", lim.tickHz}, {"goalChunks", lim.goalChunks}};
    if (!allowUnfinished) {
        if (!g->won()) { out["ok"] = false; out["reason"] = g->over() ? "lost: " + g->why() : "goal not reached"; return out; }
        if (g->tick() < lim.minTicks) { out["ok"] = false; out["reason"] = "won faster than the rules allow"; return out; }
        if (g->chunks() != lim.goalChunks) { out["ok"] = false; out["reason"] = "a win must hold exactly the goal's chunks"; return out; }
    }
    return out;
}

}
