#include "rln_claim.h"
#include "logos_lp_client.h"
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <thread>

using nlohmann::json;

namespace gk {

ClaimTarget ClaimTarget::defaults() {
    ClaimTarget t;
    t.registryId = kLogosTestRegistry;   // devnet-0.4 relay
    t.rlnIdentifier = kLogosRlnIdentifier;               // Logos Delivery
    t.gifterPeerId = "16Uiu2HAkx4HRjCAN4HCWZyqXn7ZxnDGhxQhcpDuBhANBhx3VXP88";                          // gamekit's gifter
    t.gifterAddr = "/ip4/128.140.55.128/tcp/9101";
    return t;
}

ClaimTarget ClaimTarget::fromEnv(const std::string& prefix) {
    ClaimTarget t = defaults();
    auto env = [&](const char* k, std::string& v) { if (const char* e = std::getenv((prefix + "_" + k).c_str())) v = e; };
    env("GIFTER_PEER", t.gifterPeerId);
    env("GIFTER_ADDR", t.gifterAddr);
    env("REGISTRY", t.registryId);
    return t;
}

struct RlnClaim::Impl {
    std::string me;
    ClaimTarget t;
    std::mutex m;
    json st = {{"state", ""}};
    std::thread worker;
    bool busy = false;
    void set(const std::string& state, const std::string& message, const json& membership = json()) {
        std::lock_guard<std::mutex> l(m);
        st = {{"state", state}};
        if (!message.empty()) st["message"] = message;
        if (!membership.is_null()) st["membership"] = membership;
    }
};

namespace {
json parse(const json& r) {
    if (r.is_string()) { json v = json::parse(r.get<std::string>(), nullptr, false); if (!v.is_discarded()) return v; }
    return r;
}
}

RlnClaim::RlnClaim(std::string callerModule, ClaimTarget target) : d(std::make_shared<Impl>()) {
    d->me = std::move(callerModule);
    d->t = std::move(target);
}

RlnClaim::~RlnClaim() {
    if (d->worker.joinable()) d->worker.detach();   // it holds its own reference to d
}

bool RlnClaim::start(const std::string& gameId, std::string& why) {
    {
        std::lock_guard<std::mutex> l(d->m);
        if (d->busy) { why = "a claim is already on its way"; return false; }
        if (d->st.value("state", "") == "active") { why = "this game's membership is already active"; return false; }
        d->busy = true;
        d->st = {{"state", "asking"}};
    }
    if (d->worker.joinable()) d->worker.join();
    auto dd = d;
    d->worker = std::thread([dd, gameId] {
        // An options list as rln_module takes it: [{"key", "value"}], every value a string.
        json opts = json::array();
        auto kv = [&](const char* k, const std::string& v) { opts.push_back({{"key", k}, {"value", v}}); };
        kv("delegated", "true");
        kv("discover", "false");
        kv("allocator_peer_id", dd->t.gifterPeerId);
        kv("allocator_multiaddr", dd->t.gifterAddr);
        kv("auth_type", "gk-play");
        kv("auth_provider", dd->me);
        kv("auth_args", json{{"gameId", gameId}}.dump());
        kv("rate_limit", std::to_string(dd->t.rate));
        logos::LpClient rln("rln_module", dd->me);
        logos::CallError err;
        // The allocator answers once the registry shows the membership: allow minutes.
        json r = parse(rln.invoke("register_membership", json::array({dd->t.registryId, dd->t.rlnIdentifier, opts.dump()}), &err, 10 * 60 * 1000));
        auto failed = [&](const std::string& why) { dd->set("failed", why); std::lock_guard<std::mutex> l(dd->m); dd->busy = false; };
        if (r.is_null()) { failed("RLN module: " + (err.message.empty() ? std::string("no answer (is Logos Delivery installed? it brings rln_module)") : err.message)); return; }
        if (r.is_object() && r.contains("error")) {
            const json& e = r["error"];
            failed(e.is_object() ? e.value("message", e.dump()) : e.is_string() ? e.get<std::string>() : e.dump());
            return;
        }
        std::string state = r.is_object() ? r.value("state", std::string()) : std::string();
        dd->set(state == "active" ? "active" : "pending", "", r);
        // Follow it until it's active (or gone wrong), for up to 15 minutes.
        for (int i = 0; i < 90 && state != "active"; i++) {
            std::this_thread::sleep_for(std::chrono::seconds(10));
            json s = parse(rln.invoke("get_membership_state", json::array({dd->t.registryId, dd->t.rlnIdentifier}), &err, 30000));
            if (!s.is_object()) continue;
            state = s.value("state", std::string());
            if (state == "active") { dd->set("active", "", s); break; }
            if (state == "failed" || state == "expired" || state == "revoked") { failed("membership " + state + ": " + s.dump()); return; }
            dd->set("pending", "", s);
        }
        std::lock_guard<std::mutex> l(dd->m);
        dd->busy = false;
        if (state != "active") dd->st = {{"state", "pending"}, {"message", "still pending after 15 minutes; it may yet go active"}};
    });
    return true;
}

json RlnClaim::status() {
    std::lock_guard<std::mutex> l(d->m);
    return d->st;
}

}
