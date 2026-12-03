#include "beacon.h"
#include "claim.h"

#include <curl/curl.h>
#include <sodium.h>
#include <nlohmann/json.hpp>
#include <cstring>
#include <map>
#include <mutex>

using nlohmann::json;

namespace gk {

namespace {

size_t collect(char* p, size_t s, size_t n, void* ud) {
    auto* out = static_cast<std::string*>(ud);
    if (out->size() + s * n > (8u << 20)) return 0;   // a block reply is far smaller
    out->append(p, s * n);
    return s * n;
}

// One JSON-RPC call; false + why when the node can't be reached or answers an error.
bool rpc(const std::string& url, const std::string& method, const json& params, json& result, std::string& why, bool& unreachable) {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
    CURL* c = curl_easy_init();
    if (!c) { why = "curl init failed"; unreachable = true; return false; }
    const std::string body = json{{"jsonrpc", "2.0"}, {"id", 1}, {"method", method}, {"params", params}}.dump();
    std::string reply;
    curl_slist* h = curl_slist_append(nullptr, "content-type: application/json");
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &reply);
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, 8000L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 4000L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    const CURLcode rc = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_slist_free_all(h);
    curl_easy_cleanup(c);
    if (rc != CURLE_OK) { why = curl_easy_strerror(rc); unreachable = true; return false; }
    if (code != 200) { why = "HTTP " + std::to_string(code); unreachable = true; return false; }
    json j = json::parse(reply, nullptr, false);
    if (!j.is_object()) { why = "the reply is not JSON"; unreachable = true; return false; }
    if (j.contains("error")) { why = j["error"].dump(); return false; }
    if (!j.contains("result")) { why = "no result"; unreachable = true; return false; }
    result = j["result"];
    return true;
}

bool fetchBlock(const std::string& url, uint64_t id, Beacon& out, std::string& why, bool& unreachable) {
    json r;
    if (!rpc(url, "getBlock", json::array({id}), r, why, unreachable)) return false;
    if (!r.is_string()) { why = "block " + std::to_string(id) + " not found"; return false; }
    const std::string b64 = r;
    std::vector<unsigned char> raw(b64.size());
    size_t len = 0;
    if (sodium_base642bin(raw.data(), raw.size(), b64.data(), b64.size(), nullptr, &len, nullptr, sodium_base64_VARIANT_ORIGINAL) != 0 || len < 80) {
        why = "block " + std::to_string(id) + " does not decode";
        unreachable = true;
        return false;
    }
    uint64_t bid = 0, ts = 0;
    for (int i = 0; i < 8; i++) { bid |= (uint64_t)raw[i] << (8 * i); ts |= (uint64_t)raw[72 + i] << (8 * i); }
    if (bid != id) { why = "the node returned block " + std::to_string(bid) + " for " + std::to_string(id); unreachable = true; return false; }
    out.id = id;
    memcpy(out.hash, &raw[40], 32);
    out.tsMs = (int64_t)ts;
    return true;
}

std::mutex cacheMu;
std::map<std::pair<std::string, uint64_t>, Beacon> cache;

// ── drand
bool httpGet(const std::string& url, json& out, std::string& why, bool& unreachable) {
    CURL* c = curl_easy_init();
    if (!c) { why = "curl"; unreachable = true; return false; }
    std::string reply;
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &reply);
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, 6000L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 3000L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    const CURLcode rc = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    if (rc != CURLE_OK) { why = curl_easy_strerror(rc); unreachable = true; return false; }
    if (code == 404) { why = "not found"; return false; }
    if (code != 200) { why = "HTTP " + std::to_string(code); unreachable = true; return false; }
    out = json::parse(reply, nullptr, false);
    if (!out.is_object()) { why = "the reply is not JSON"; unreachable = true; return false; }
    return true;
}

std::vector<std::string> mirrors(const std::string& source) {
    std::vector<std::string> out;
    std::string rest = source.substr(6);   // after "drand:"
    size_t at = 0;
    while (at <= rest.size()) {
        const size_t comma = rest.find(',', at);
        std::string u = rest.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
        while (!u.empty() && u.back() == '/') u.pop_back();
        if (!u.empty()) out.push_back(u);
        if (comma == std::string::npos) break;
        at = comma + 1;
    }
    return out;
}

struct ChainInfo { int64_t period = 0, genesis = 0; };
std::map<std::string, ChainInfo> chains;   // per mirror base URL (under cacheMu)

// GET base/path from the first mirror that answers.
bool drandGet(const std::string& source, const std::string& path, json& out, std::string& base, std::string& why, bool& unreachable) {
    const auto ms = mirrors(source);
    if (ms.empty()) { why = "no drand URL"; return false; }
    std::string lastWhy;
    bool allDown = true;
    for (const auto& m : ms) {
        bool un = false;
        if (httpGet(m + path, out, lastWhy, un)) { base = m; return true; }
        if (!un) allDown = false;
    }
    why = "drand: " + lastWhy;
    unreachable = allDown;
    return false;
}

bool drandInfo(const std::string& base, ChainInfo& ci, std::string& why) {
    {
        std::lock_guard<std::mutex> l(cacheMu);
        auto it = chains.find(base);
        if (it != chains.end()) { ci = it->second; return true; }
    }
    json j;
    bool un = false;
    if (!httpGet(base + "/info", j, why, un)) return false;
    if (!j.contains("period") || !j["period"].is_number_integer() || !j.contains("genesis_time") || !j["genesis_time"].is_number_integer()) {
        why = "drand: bad chain info";
        return false;
    }
    ci = {j["period"].get<int64_t>(), j["genesis_time"].get<int64_t>()};
    std::lock_guard<std::mutex> l(cacheMu);
    chains[base] = ci;
    return true;
}

// A round's beacon from its JSON: randomness must be sha256(signature).
bool drandRound(const std::string& base, const json& j, Beacon& out, std::string& why) {
    if (!j.contains("round") || !j["round"].is_number_unsigned() || !j.contains("randomness") || !j["randomness"].is_string()
        || !j.contains("signature") || !j["signature"].is_string()) { why = "drand: bad round"; return false; }
    std::vector<unsigned char> rnd, sig;
    if (!fromHex(j["randomness"].get<std::string>(), rnd) || rnd.size() != 32 || !fromHex(j["signature"].get<std::string>(), sig) || sig.empty()) {
        why = "drand: bad round";
        return false;
    }
    unsigned char h[32];
    crypto_hash_sha256(h, sig.data(), sig.size());
    if (memcmp(h, rnd.data(), 32) != 0) { why = "drand: the randomness isn't the signature's hash"; return false; }
    ChainInfo ci;
    if (!drandInfo(base, ci, why)) return false;
    out.id = j["round"].get<uint64_t>();
    memcpy(out.hash, rnd.data(), 32);
    out.tsMs = (ci.genesis + ((int64_t)out.id - 1) * ci.period) * 1000;
    return true;
}

bool isDrand(const std::string& source) { return source.rfind("drand:", 0) == 0; }

}

const char* const kDefaultBeacon =
    "drand:https://api.drand.sh/52db9ba70e0cc0f6eaf7803dd07447a1f5477735fd3f661792ba94600c84e971,"
    "https://api2.drand.sh/52db9ba70e0cc0f6eaf7803dd07447a1f5477735fd3f661792ba94600c84e971,"
    "https://drand.cloudflare.com/52db9ba70e0cc0f6eaf7803dd07447a1f5477735fd3f661792ba94600c84e971";

bool latestBeacon(const std::string& url, Beacon& out, std::string& why) {
    json r;
    bool unreachable = false;
    if (isDrand(url)) {
        std::string base;
        if (!drandGet(url, "/public/latest", r, base, why, unreachable) || !drandRound(base, r, out, why)) return false;
        std::lock_guard<std::mutex> l(cacheMu);
        cache[{url, out.id}] = out;
        return true;
    }
    if (!rpc(url, "getLastBlockId", json::array(), r, why, unreachable)) return false;
    if (!r.is_number_unsigned()) { why = "getLastBlockId: not a block id"; return false; }
    return beaconById(url, r.get<uint64_t>(), out, why, unreachable);
}

bool beaconById(const std::string& url, uint64_t id, Beacon& out, std::string& why, bool& unreachable) {
    {
        std::lock_guard<std::mutex> l(cacheMu);
        auto it = cache.find({url, id});
        if (it != cache.end()) { out = it->second; return true; }
    }
    if (isDrand(url)) {
        json r;
        std::string base;
        if (!drandGet(url, "/public/" + std::to_string(id), r, base, why, unreachable) || !drandRound(base, r, out, why)) return false;
        if (out.id != id) { why = "drand returned round " + std::to_string(out.id) + " for " + std::to_string(id); unreachable = true; return false; }
    } else if (!fetchBlock(url, id, out, why, unreachable)) return false;
    std::lock_guard<std::mutex> l(cacheMu);
    if (cache.size() > 4096) cache.clear();
    cache[{url, id}] = out;
    return true;
}

}
