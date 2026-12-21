#include "delivery_node.h"
#include "delivery_health.h"
#include "delivery_transport.hpp"
#include "rln_claim.h"
#include "record.h"
#include "score.h"
#include "logos_lp_client.h"
#include <sodium.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

using nlohmann::json;

namespace gk {

namespace {

json parseReply(const json& r) {
    if (r.is_string()) { json v = json::parse(r.get<std::string>(), nullptr, false); if (!v.is_discarded()) return v; }
    return r;
}

// A Delivery reply: {"success", "value", "error"} or a bare value.
bool ok(const json& r, std::string& error) {
    const json v = parseReply(r);
    if (v.is_object() && v.contains("success")) {
        error = v.contains("error") && v["error"].is_string() ? v["error"].get<std::string>() : (v.value("success", false) ? "" : v.dump());
        return v.value("success", false);
    }
    error = v.is_null() ? "no answer" : "";
    return !v.is_null();
}

// Delivery hands bytes over as {"_bytes": base64}, a byte array or a string.
bool bytesOf(const json& p, std::vector<unsigned char>& out) {
    out.clear();
    if (p.is_object() && p.contains("_bytes") && p["_bytes"].is_string()) return fromBase64(p["_bytes"].get<std::string>(), out);
    if (p.is_object() && p.contains("payload")) return bytesOf(p["payload"], out);
    if (p.is_array()) {
        for (const auto& v : p) { if (!v.is_number_integer()) return false; out.push_back((unsigned char)v.get<int>()); }
        return true;
    }
    if (p.is_string()) { const std::string& t = p.get_ref<const std::string&>(); out.assign(t.begin(), t.end()); return true; }
    return false;
}

// logos.test's fleet (keys rotated 2026-11-27): entry nodes, and the Store nodes we ask for history.
const json kFleet = json::array({
                "/dns4/node-01.do-ams3.logos.test.status.im/tcp/30303/p2p/16Uiu2HAmN2cCRGr3UWnuvrguHWGPbey2KjCwiCRHE1ELYiPob9uH",
                "/dns4/node-02.do-ams3.logos.test.status.im/tcp/30303/p2p/16Uiu2HAmPafWwkUdmfNmm9agyNaKhHPkwLKRJx2WzP4YxCtZpsGT",
                "/dns4/node-01.gc-us-central1-a.logos.test.status.im/tcp/30303/p2p/16Uiu2HAmF2zynDrd5N4C3feScpojZy7B7guRcqtVhvynTrmUWqcG",
                "/dns4/node-02.gc-us-central1-a.logos.test.status.im/tcp/30303/p2p/16Uiu2HAmNaXL7SXLyAyqAPxpBDayVnD9R9S5AyMZUhoK6C2L5uEc",
                "/dns4/node-01.ac-cn-hongkong-c.logos.test.status.im/tcp/30303/p2p/16Uiu2HAmLMrXFsmuf8vB9hffn9DuKmjeY1uTsCjZwDrVyBtcBB45",
                "/dns4/node-02.ac-cn-hongkong-c.logos.test.status.im/tcp/30303/p2p/16Uiu2HAmUZVardTBhqmmTK6wHUAm3SB66mEv5SdfoKwf2X77wTk9"});

// The pubsub topic Delivery's autosharding puts a content topic on (/app/version/name/encoding):
// shard = the last 8 bytes of sha256(app + version), big-endian, mod the network's 8 shards.
std::string pubsubTopicOf(const std::string& contentTopic) {
    std::vector<std::string> parts;
    size_t i = 1;
    while (i <= contentTopic.size()) { size_t j = contentTopic.find('/', i); if (j == std::string::npos) j = contentTopic.size(); parts.push_back(contentTopic.substr(i, j - i)); i = j + 1; }
    if (parts.size() < 2) return "";
    const std::string key = parts[0] + parts[1];
    unsigned char h[crypto_hash_sha256_BYTES];
    crypto_hash_sha256(h, (const unsigned char*)key.data(), key.size());
    uint64_t v = 0;
    for (int k = 24; k < 32; k++) v = (v << 8) | h[k];
    return "/waku/2/rs/2/" + std::to_string(v % 8);
}


int64_t steadyMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
int64_t unixMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
int secsSince(int64_t t) { return t ? (int)((steadyMs() - t) / 1000) : -1; }

using Transport = loam::delivery::DeliveryTransport<json>;

}

// One thread (worker) owns the transport and makes its calls, one at a time; events only leave work for
// it. Everybody else reads the facts under m. No lock is held during a call to another module.
struct DeliveryNode::Impl {
    std::string me;
    std::mutex m;
    std::condition_variable cv;
    std::deque<std::function<void()>> tasks;

    // ── under m
    struct Join { std::string topic; OnMessage on; };
    std::map<uint64_t, Join> joins;
    uint64_t nextJoin = 1;
    std::set<std::string> subscribed;
    std::string subscribeError, startError, storeSaid, phase = "starting", sendError, note, version, proofTrouble, registry, rlnState;
    int64_t phaseAt = steadyMs(), answeredAt = steadyMs(), peerlessAt = 0, sendErrorAt = 0, storeAt = 0, storeSilentAt = 0, proofAt = 0;
    bool stuck = false;
    bool storeTried = false, adopted = false;
    // What other people's messages did in the last 10 minutes: came live, or only from the Store. This is
    // measured; Delivery's own status isn't a sign of it (with an empty mesh it says "Disconnected" while
    // messages get in and out).
    std::map<std::string, int64_t> heard, missed;      // message hash -> when we learned it
    std::map<std::string, int64_t> subscribedAt;       // unix ms
    int peers = -1;
    std::deque<std::string> log;
    std::map<std::string, std::string> outcomes;       // Delivery's id -> what became of it
    std::deque<std::string> outcomeOrder;
    std::shared_ptr<logos::LpClient> calls;            // for send() and history(); replaced with the node

    // ── the worker's
    std::shared_ptr<logos::LpClient> c;
    logos::LpSubscription subMsg, subStarted, subStopped, subOk, subSent, subErr;
    std::unique_ptr<Transport> t;
    uint64_t generation = 0;                           // events of an older node are dropped
    std::string peerId;
    int refused = 0;                                   // "no node" answers in a row
    bool weStopped = false;                            // our stop, not started again yet: then starting it is up to us
    int64_t retryAt = 0;
    std::atomic<bool> stopped{false};
    std::set<std::string> topicsWanted;

    static std::string plainHash(std::string h) { if (h.rfind("0x", 0) == 0) h.erase(0, 2); for (char& ch : h) ch = (char)std::tolower((unsigned char)ch); return h; }
    void forgetOld() { for (auto* s : {&heard, &missed}) for (auto it = s->begin(); it != s->end();) it = steadyMs() - it->second > 600000 ? s->erase(it) : std::next(it); }

    int secsAnswered() { std::lock_guard<std::mutex> l(m); return secsSince(answeredAt); }
    // A Delivery that answers, but has no node (it was restarted).
    static bool isGone(const std::string& e) {
        std::string s; for (char ch : e) s.push_back((char)std::tolower((unsigned char)ch));
        return s.find("not initialized") != std::string::npos || s.find("not loaded") != std::string::npos || s.find("no node") != std::string::npos || s.find("context") != std::string::npos;
    }

    void say(const std::string& s) {
        std::fprintf(stderr, "gk delivery: %s\n", s.c_str());
        std::fflush(stderr);
        const std::time_t now = std::time(nullptr);
        char at[16];
        std::strftime(at, sizeof at, "%H:%M:%S ", std::localtime(&now));
        std::lock_guard<std::mutex> l(m);
        log.push_back(at + s);
        if (log.size() > 40) log.pop_front();
    }

    void post(std::function<void()> f) {
        std::lock_guard<std::mutex> l(m);
        tasks.push_back(std::move(f));
        cv.notify_all();
    }

    void outcomeIs(const std::string& id, const std::string& o) {
        if (id.empty()) return;
        std::lock_guard<std::mutex> l(m);
        if (!outcomes.count(id)) {
            outcomeOrder.push_back(id);
            if (outcomeOrder.size() > 400) { outcomes.erase(outcomeOrder.front()); outcomeOrder.pop_front(); }
        }
        std::string& cur = outcomes[id];
        if (cur == "sent") return;          // once it's on the network, "no Store node confirmed it" changes nothing here
        cur = o;
        sendError = o == "sent" ? "" : o;
        sendErrorAt = steadyMs();
    }

    // A call from the worker. Any answer, even a refusal, says Delivery is alive.
    bool call(const std::string& method, const json& args, json& value, std::string& e, int timeoutMs) {
        logos::CallError err;
        const json r = parseReply(c->invoke(method, args, &err, timeoutMs));
        const bool good = ok(r, e);
        if (!good && (e.empty() || e == "no answer") && !err.message.empty()) e = err.message;
        if (r.is_object() && r.contains("success")) { std::lock_guard<std::mutex> l(m); answeredAt = steadyMs(); }
        value = r.is_object() && r.contains("value") ? r["value"] : r;
        return good;
    }

    bool hasMembership();                // asks rln_module; sets note
    std::string nodeConfig();
    void build();                        // a fresh client and transport; creates or joins the node
    void check();                        // every few seconds
    void run();
};

// Does this Basecamp's rln_module hold an active membership for logos.test's relay? Its own records
// first, then the live registry: a record can still say "pending" when the membership is active.
bool DeliveryNode::Impl::hasMembership() {
    logos::LpClient rln("rln_module", me);
    logos::CallError err;
    auto setNote = [&](const std::string& s) { std::lock_guard<std::mutex> l(m); note = s; };
    auto ask = [&](const char* method, const json& args) {
        json r = parseReply(rln.invoke(method, args, &err, 15000));
        if (r.is_object() && r.contains("value") && !r.contains("memberships") && !r.contains("state")) r = parseReply(r["value"]);
        return r;
    };
    auto state = [](const json& x) { return x.is_object() && x.contains("state") && x["state"].is_string() ? x["state"].get<std::string>() : std::string(); };
    const json all = ask("get_memberships", json::array({kLogosTestRegistry}));
    if (all.is_null()) { setNote("rln_module didn't answer" + (err.message.empty() ? std::string() : ": " + err.message)); return false; }
    std::string seen;
    if (all.is_object() && all.contains("memberships") && all["memberships"].is_array())
        for (const auto& x : all["memberships"]) {
            if (state(x) == "active") { setNote("active membership"); return true; }
            seen += (seen.empty() ? "" : ", ") + state(x);
        }
    const std::string live = state(ask("get_membership_state", json::array({kLogosTestRegistry, kLogosRlnIdentifier})));
    if (live == "active") { setNote("active membership"); return true; }
    setNote(seen.empty() && (live.empty() || live == "unknown") ? "no membership on this Basecamp" : "membership not active: " + (live.empty() ? seen : live));
    return false;
}

// With an active membership, the network's preset: RLN on, every message carries its proof. Without one,
// the same network spelled out with RLN off (Loam's nodeConfig): it doesn't require proofs yet. Our own
// addresses either way: a preset's go stale. Mix stays off: it needs the LEZ chain just to start. A node
// keeps the config it was made with, so a new membership counts from Basecamp's next start.
std::string DeliveryNode::Impl::nodeConfig() {
    const int64_t from = steadyMs();
    const bool rln = std::getenv("GK_FORCE_RLN") || hasMembership();
    std::string n;
    { std::lock_guard<std::mutex> l(m); n = note; }
    say("looked for an RLN membership, " + std::to_string(steadyMs() - from) + " ms: " + (n.empty() ? "not asked" : n) + (rln ? "; RLN on" : "; RLN off"));
    json j = {{"logLevel", "ERROR"}, {"entryNodes", kFleet}};
    // Edge (a client of the fleet's nodes) with RLN off: measured 2026-12-02 between two sites, everything came
    // in 0.1-0.5 s and Delivery's status was right. In Core the fleet's full relay meshes keep dropping us, and
    // messages come by gossip, 0.4-3.2 s. Edge with RLN on isn't tried yet.
    if (rln) j["mix"] = false; else j["mode"] = "Edge";
    return loam::delivery::nodeConfig<json>(j, rln).dump();
}

void DeliveryNode::Impl::build() {
    const uint64_t g = ++generation;
    subMsg = {}; subStarted = {}; subStopped = {}; subOk = {}; subSent = {}; subErr = {};
    t.reset();
    c = std::make_shared<logos::LpClient>("delivery_module", me);
    peerId.clear();
    refused = 0;
    {
        std::lock_guard<std::mutex> l(m);
        calls = std::make_shared<logos::LpClient>("delivery_module", me);
        subscribed.clear(); subscribeError.clear(); peers = -1; peerlessAt = 0; heard.clear(); missed.clear(); subscribedAt.clear(); adopted = false; storeAt = 0; storeTried = false;
    }
    auto now = [this, g](std::function<void()> f) { post([this, g, f] { if (g == generation) f(); }); };
    using Cb = Transport::Cb;
    Transport::Ops ops;
    ops.createNode = [this](const std::string& cfg, Cb cb) {
        json v; std::string e;
        const bool good = call("createNode", json::array({cfg}), v, e, 30000);
        if (good) say("created the node");
        cb(good, e.empty() && !good ? "no answer" : e);
    };
    ops.start = [this](Cb cb) { json v; std::string e; const bool good = call("start", json::array(), v, e, 30000); cb(good, e); };
    ops.stop = [this](Cb cb) {
        { std::lock_guard<std::mutex> l(m); phase = "reconnecting"; phaseAt = steadyMs(); }
        // stop() only dispatches: a start() before nodeStopped is refused, or leaves the node wedged. A busy
        // node was seen to need over 30 s for it.
        json v; std::string e;
        stopped = false;
        weStopped = true;
        const int64_t from = steadyMs();
        const bool good = call("stop", json::array(), v, e, 30000);
        { std::lock_guard<std::mutex> l(m); stuck = false; }
        while (good && !stopped && steadyMs() - from < 90000) std::this_thread::sleep_for(std::chrono::milliseconds(200));
        { std::lock_guard<std::mutex> l(m); stuck = good && !stopped; }
        say(good ? (stopped ? "stopped the node, " : "no word that the node stopped, ") + std::to_string(steadyMs() - from) + " ms" : "stop: " + e);
        cb(good, e);
    };
    ops.subscribe = [this](const std::string& topic, Cb cb) {
        json v; std::string e;
        const bool good = call("subscribe", json::array({topic}), v, e, 30000);
        { std::lock_guard<std::mutex> l(m); if (good) { subscribed.insert(topic); subscribedAt[topic] = unixMs(); missed.clear(); } else { subscribed.erase(topic); subscribeError = e.empty() ? "no answer" : e; } if (good && subscribed.size()) subscribeError.clear(); }
        cb(good, e);
    };
    ops.sendRaw = [](const std::string&, const json&, Cb cb) { cb(false, "send() goes round the transport"); };
    // The raw event, handed straight to whoever listens on the topic (they only queue it).
    ops.onMessage = [this](Transport::RecvCb) {
        subMsg = c->subscribe("messageReceived", [this](json a) {
            // 0.3.x/0.4: [hash, topic, payload, ...]; other shapes: an object with contentTopic/payload.
            std::string hash, topic;
            json payload;
            if (a.is_array() && a.size() == 1 && a[0].is_object()) a = a[0];
            std::lock_guard<std::mutex> l(m);
            if (a.is_array()) {
                for (size_t i = 0; i < a.size() && topic.empty(); i++) {
                    if (!a[i].is_string()) continue;
                    for (const auto& [id, j] : joins)
                        if (j.topic == a[i].get_ref<const std::string&>()) { topic = j.topic; if (i + 1 < a.size()) payload = a[i + 1]; if (i > 0 && a[0].is_string()) hash = a[0]; break; }
                }
            } else if (a.is_object()) {
                topic = a.value("contentTopic", a.value("topic", std::string()));
                payload = a.contains("payload") ? a["payload"] : a;
                hash = a.value("messageHash", a.value("hash", std::string()));
            }
            std::vector<unsigned char> bytes;
            if (topic.empty() || !bytesOf(payload, bytes)) return;
            answeredAt = steadyMs();
            if (!hash.empty()) { heard[plainHash(hash)] = answeredAt; missed.erase(plainHash(hash)); forgetOld(); }
            for (const auto& [id, j] : joins) if (j.topic == topic) j.on(hash, bytes);
        });
        auto str = [](const json& a, size_t i) { return a.is_array() && a.size() > i && a[i].is_string() ? a[i].get<std::string>() : std::string(); };
        subOk = c->subscribe("messagePropagated", [this, str](json a) { outcomeIs(str(a, 0), "sent"); });
        subSent = c->subscribe("messageSent", [this, str](json a) { outcomeIs(str(a, 0), "sent"); });
        // 0.4: [hash, kind, error]; 0.3: [request, hash, error]
        subErr = c->subscribe("messageError", [this, str](json a) { outcomeIs(str(a, 0), str(a, 1).rfind("0x", 0) == 0 ? str(a, 2) : str(a, 1) + ": " + str(a, 2)); });
        subStopped = c->subscribe("nodeStopped", [this](json) { stopped = true; std::lock_guard<std::mutex> l(m); stuck = false; });
    };
    ops.onNodeStarted = [this, now](std::function<void(bool, const std::string&)> cb) {
        subStarted = c->subscribe("nodeStarted", [now, cb](json a) {
            const bool good = a.is_array() && a.size() > 0 && a[0].is_boolean() && a[0].get<bool>();
            const std::string msg = a.is_array() && a.size() > 1 && a[1].is_string() ? a[1].get<std::string>() : std::string();
            now([cb, good, msg] { cb(good, msg); });
        });
    };
    ops.metrics = [this](std::function<void(bool, const std::string&)> cb) {
        json v; std::string e;
        const bool good = call("getNodeInfo", json::array({"Metrics"}), v, e, 10000);
        cb(good, v.is_string() ? v.get<std::string>() : v.dump());
    };
    // Is a node we joined running? Its status and peer count can't tell: Delivery 0.4 says "Disconnected" for
    // a running node that nobody meshes with, and a stopped one keeps its last peer count. Subscribing can: a
    // node that isn't started refuses. (Starting a running node wedges it, so this must be right.)
    ops.connectionStatus = [this](std::function<void(bool, const std::string&)> cb) {
        json v; std::string e;
        std::string topic;
        { std::lock_guard<std::mutex> l(m); if (!joins.empty()) topic = joins.begin()->second.topic; }
        if (topic.empty() && !topicsWanted.empty()) topic = *topicsWanted.begin();
        if (!topic.empty()) { const bool good = call("subscribe", json::array({topic}), v, e, 30000); cb(good, good ? "Connected" : e); return; }
        if (!call("getConnectionStatus", json::array(), v, e, 10000)) { cb(false, e); return; }
        cb(true, v.is_string() ? v.get<std::string>() : "");
    };
    Transport::Config cfg;
    cfg.nodeConfigJson = nodeConfig();
    cfg.pollMetrics = false;             // check() measures and tells the watchdog
    cfg.adoptStartAfterSeconds = weStopped ? 5 : 45;   // its owner may be starting it: two starts at once crash Delivery
    t = std::make_unique<Transport>(std::move(ops), cfg);
    t->onWarning = [this](const std::string& s) { say(s); };
    t->onError = [this](const std::string& s) { say(s); retryAt = steadyMs() + 15000; std::lock_guard<std::mutex> l(m); startError = s; };
    t->onReady = [this] { weStopped = false; { std::lock_guard<std::mutex> l(m); startError.clear(); stuck = false; storeSilentAt = 0; } say(t->adopted() ? "joined the running node" : "the node runs"); };
    {
        std::lock_guard<std::mutex> l(m);
        for (const auto& [id, j] : joins) topicsWanted.insert(j.topic);
    }
    for (const auto& topic : topicsWanted) t->join(topic);
    t->start();
}

void DeliveryNode::Impl::check() {
    const int64_t at = steadyMs();
    if (!t) { build(); return; }
    t->tick(at);
    const std::string st = t->status();
    int inPhase;
    {
        std::lock_guard<std::mutex> l(m);
        if (st != phase) { phase = st; phaseAt = at; }
        adopted = t->adopted();
        inPhase = (int)((at - phaseAt) / 1000);
    }
    if (!t->ready()) {
        // Failed: again, with a fresh client (one made before delivery_module was loaded never recovers).
        // Started long ago and no word (its event got lost): look again, createNode then says it exists.
        if ((st.rfind("error", 0) == 0 && at >= retryAt) || (st == "starting" && inPhase > 90) || (st == "reconnecting" && inPhase > 90)) {
            say("trying again (" + st + " for " + std::to_string(inPhase) + " s)");
            build();
            std::lock_guard<std::mutex> l(m);
            if (t->status() == "starting" && st != "starting") { phase = "starting"; phaseAt = at; }
            else if (st == "starting") phaseAt = at - 60000;
        }
        return;
    }
    json v; std::string e;
    // The same node? A Delivery that was restarted or updated has none of our subscriptions.
    // Delivery 0.4.2 (logos-delivery master 7c44233) renamed the item MyPeerId to PeerId: ask by the name that works.
    static std::atomic<int> peerIdName{0};
    bool gotId = call("getNodeInfo", json::array({peerIdName ? "PeerId" : "MyPeerId"}), v, e, 10000) && v.is_string();
    if (!gotId && e.find("Invalid node info id") != std::string::npos) {
        peerIdName = !peerIdName;
        gotId = call("getNodeInfo", json::array({peerIdName ? "PeerId" : "MyPeerId"}), v, e, 10000) && v.is_string();
    }
    if (gotId) {
        refused = 0;
        if (peerId.empty()) peerId = v.get<std::string>();
        else if (peerId != v.get<std::string>()) { say("Delivery runs another node now: joining it"); build(); return; }
    } else if (secsAnswered() < 5 || isGone(e)) {
        if (++refused >= 2) { say("Delivery lost its node (" + e + "): starting over"); build(); return; }
        return;
    } else {
        // No answer at all. Restarting it from here never helped Loam; a fresh client finds it if it was replaced.
        if (secsAnswered() >= 60 && at >= retryAt) { retryAt = at + 60000; say("Delivery hasn't answered for " + std::to_string(secsAnswered()) + " s: looking for it again"); build(); }
        return;
    }
    if (call("getNodeInfo", json::array({"Metrics"}), v, e, 10000)) {
        std::string text = v.is_string() ? v.get<std::string>() : v.dump();
        if (text.find('\n') == std::string::npos) for (size_t i = 0; (i = text.find("\\n", i)) != std::string::npos;) text.replace(i, 2, "\n");
        const long n = Transport::peersFromMetrics(text);
        {
            std::lock_guard<std::mutex> l(m);
            if (n >= 0) { peers = (int)n; if (n > 0) peerlessAt = 0; else if (!peerlessAt) peerlessAt = at; }
        }
        t->notePeers(n, at);              // 0 for long enough: stop and start it, to dial the entry nodes again
        if (!t->ready()) return;
    }
    if (version.empty() && call("getNodeInfo", json::array({"Version"}), v, e, 10000) && v.is_string()) { std::lock_guard<std::mutex> l(m); version = v.get<std::string>(); }
    if (call("rlnState", json::array(), v, e, 10000)) {
        const json r = parseReply(v);
        auto s = [&](const char* k) { return r.is_object() && r.contains(k) && r[k].is_string() ? r[k].get<std::string>() : std::string(); };
        std::lock_guard<std::mutex> l(m);
        rlnState = s("state");
        registry = s("registryId");
    }
    // Stopped under us (by another app, or its start failed): join it again, which starts it if nobody does.
    {
        std::string se;
        { std::lock_guard<std::mutex> l(m); se = subscribeError; }
        if (se.find("not started") != std::string::npos) { say("the node isn't running (" + se + ")"); build(); return; }
    }
    // Topics whose subscribe failed, or that came since.
    std::set<std::string> missing;
    { std::lock_guard<std::mutex> l(m); for (const auto& [id, j] : joins) if (!subscribed.count(j.topic)) missing.insert(j.topic); }
    for (const auto& topic : missing) t->join(topic);
}

void DeliveryNode::Impl::run() {
    int64_t next = 0;
    for (;;) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> l(m);
            if (tasks.empty()) cv.wait_for(l, std::chrono::milliseconds(std::max<int64_t>(50, std::min<int64_t>(3000, next - steadyMs()))));
            if (!tasks.empty()) { task = std::move(tasks.front()); tasks.pop_front(); }
        }
        if (task) { task(); continue; }
        if (steadyMs() < next) continue;
        check();
        // Often while it comes up (people are waiting for the light), then every 5 seconds.
        bool settled;
        { std::lock_guard<std::mutex> l(m); settled = peers > 0; }
        next = steadyMs() + (!t || !t->ready() ? 2000 : settled ? 5000 : 1000);
    }
}

DeliveryNode::DeliveryNode(std::string me) : d(new Impl) {
    d->me = std::move(me);
    std::thread([this] { d->run(); }).detach();
}

DeliveryNode& DeliveryNode::get(const std::string& me) {
    static DeliveryNode* n = new DeliveryNode(me);      // never destroyed: its thread may be inside a call at exit
    return *n;
}

uint64_t DeliveryNode::join(const std::string& topic, OnMessage on) {
    uint64_t id;
    { std::lock_guard<std::mutex> l(d->m); id = d->nextJoin++; d->joins[id] = {topic, std::move(on)}; }
    d->post([this, topic] { if (d->t) d->t->join(topic); });
    return id;
}
void DeliveryNode::leave(uint64_t h) { std::lock_guard<std::mutex> l(d->m); d->joins.erase(h); }

bool DeliveryNode::up(const std::string& topic, std::string& status) {
    std::lock_guard<std::mutex> l(d->m);
    if (d->phase == "ready" && d->subscribed.count(topic)) return true;
    status = d->phase == "ready" ? (d->subscribeError.empty() ? "joining" : "error: can't subscribe (" + d->subscribeError + ")") : d->phase;
    return false;
}

bool DeliveryNode::send(const std::string& topic, const std::vector<unsigned char>& bytes, std::string& why) {
    std::shared_ptr<logos::LpClient> c;
    { std::lock_guard<std::mutex> l(d->m); if (d->phase != "ready") { why = d->phase; return false; } c = d->calls; }
    logos::CallError err;
    const json r = c->invoke("send", json::array({topic, json{{"_bytes", toBase64(bytes)}}}), &err, 30000);
    const bool good = ok(r, why);
    if (!good && (why.empty() || why == "no answer") && !err.message.empty()) why = err.message;
    if (good) { const json v = parseReply(r); why = v.is_object() && v.contains("value") && v["value"].is_string() ? v["value"].get<std::string>() : v.is_string() ? v.get<std::string>() : std::string(); }
    else { std::lock_guard<std::mutex> l(d->m); d->sendError = why; d->sendErrorAt = steadyMs(); }
    return good;
}

std::string DeliveryNode::outcome(const std::string& id) {
    bool askRln;
    {
        std::lock_guard<std::mutex> l(d->m);
        auto it = d->outcomes.find(id);
        if (it == d->outcomes.end()) return "";
        if (it->second == "sent" || it->second.find(" | RLN ") != std::string::npos) return it->second;
        // Delivery only says it wasn't propagated. With RLN on, a proof may be what's missing. "active" doesn't
        // say: that is read without the keystore; a proof needs it unlocked, the Merkle path and some of the
        // epoch's messages left. So make one that goes nowhere (it uses one message), at most every 10 minutes.
        askRln = !d->rlnState.empty() && d->rlnState != "Disabled" && (!d->proofAt || steadyMs() - d->proofAt > 600000);
        if (askRln) d->proofAt = steadyMs();
    }
    if (askRln) {
        logos::LpClient rln("rln_module", d->me);
        logos::CallError err;
        std::string e;
        const std::string now = std::to_string(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
        const json r = rln.invoke("generate_proof", json::array({kLogosTestRegistry, kLogosRlnIdentifier, "67616d656b69742070726f6265", now}), &err, 60000);
        std::string trouble;
        if (!ok(r, e)) {
            if (e.empty() || e == "no answer") e = err.message.empty() ? "no answer" : err.message;
            const json j = json::parse(e, nullptr, false);   // the module's error is JSON text: {"class","kind","message"}
            if (j.is_object() && j.contains("message") && j["message"].is_string()) e = (j.contains("kind") && j["kind"].is_string() ? j["kind"].get<std::string>() + ": " : "") + j["message"].get<std::string>();
            trouble = "can't make a proof: " + e.substr(0, 300);
        }
        std::lock_guard<std::mutex> l(d->m);
        d->proofTrouble = trouble;
    }
    std::lock_guard<std::mutex> l(d->m);
    std::string& o = d->outcomes[id];
    if (o != "sent" && o.find(" | RLN ") == std::string::npos)
        o += " | RLN " + (d->rlnState.empty() ? std::string("unknown") : d->rlnState == "Disabled" ? std::string("is off") : d->proofTrouble.empty() ? std::string("proofs work here") : d->proofTrouble);
    return o;
}

// From a fleet Store node (the first that answers; some refuse dials at times), at most 14 days back,
// newest first, up to 450 messages.
bool DeliveryNode::history(const std::string& topic, int64_t sinceMs, const OnMessage& on) {
    std::shared_ptr<logos::LpClient> c;
    { std::lock_guard<std::mutex> l(d->m); if (d->phase != "ready") return false; c = d->calls; d->storeTried = true; }
    const std::string pubsub = pubsubTopicOf(topic);
    if (pubsub.empty()) return true;
    const int64_t oldest = (int64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count() - (int64_t)14 * 86400 * 1000000000LL;
    const int64_t since = std::max(oldest, sinceMs * 1000000);
    std::string cursor;
    static std::atomic<size_t> first{0};             // the Store node that answered last
    for (int page = 0, got = 0; page < 10 && got < 450; page++) {
        json q = {{"requestId", "gk-history-" + std::to_string(page)}, {"includeData", true}, {"paginationForward", false},
                  {"pubsubTopic", pubsub}, {"contentTopics", json::array({topic})}, {"timeStart", since}, {"paginationLimit", 100}};
        if (!cursor.empty()) q["paginationCursor"] = cursor;
        json resp;
        std::string refusals;
        const int64_t began = steadyMs();
        for (size_t k = 0, n = kFleet.size(), from = first; k < n; k++) {
            const size_t i = (from + k) % n;
            logos::CallError err;
            const json r = parseReply(c->invoke("storeQuery", json::array({q.dump(), kFleet[i], 8000}), &err, 12000));
            if (!r.is_object() || !r.contains("success")) return false;      // Delivery itself doesn't answer: not six times
            { std::lock_guard<std::mutex> l(d->m); d->answeredAt = steadyMs(); }
            if (!r.value("success", false)) {
                std::string why = r.contains("error") && r["error"].is_string() ? r["error"].get<std::string>() : "no reason";
                if (const size_t at = why.find("storeQuery failed: "); at != std::string::npos) why.erase(0, at + 19);
                refusals += (refusals.empty() ? "" : "; ") + why.substr(0, 60);
                continue;
            }
            resp = r.contains("value") ? parseReply(r["value"]) : json();
            if (resp.is_object()) { first = i; break; }
        }
        {   // For "copy details": how the Store answers, when that changes.
            const bool good = resp.is_object();
            bool changed;
            { std::lock_guard<std::mutex> l(d->m); changed = d->storeSaid != (good ? "ok" : refusals); if (good) d->storeSilentAt = 0; else if (!d->storeSilentAt) d->storeSilentAt = began; d->storeSaid = good ? "ok" : refusals; }
            if (changed) d->say("history servers: " + std::string(good ? "answered" : "none answered") + " in " + std::to_string(steadyMs() - began) + " ms" + (refusals.empty() ? "" : " (" + refusals + ")"));
        }
        if (!resp.is_object() || !resp.contains("messages") || !resp["messages"].is_array()) return false;
        { std::lock_guard<std::mutex> l(d->m); d->storeAt = d->answeredAt = steadyMs(); }
        for (const auto& x : resp["messages"]) {
            if (!x.is_object() || !x.contains("message") || !x["message"].is_object()) continue;
            const json& msg = x["message"];
            {   // Sent while we were subscribed, long enough ago to be here, and live delivery never brought it?
                const int64_t sent = msg.contains("timestamp") && msg["timestamp"].is_number() ? msg["timestamp"].get<int64_t>() / 1000000 : 0;
                const std::string h = Impl::plainHash(x.value("messageHash", std::string()));
                std::lock_guard<std::mutex> l(d->m);
                const auto at = d->subscribedAt.find(topic);
                if (!h.empty() && at != d->subscribedAt.end() && sent > at->second + 10000 && unixMs() - sent > 10000 && unixMs() - sent < 600000 && !d->heard.count(h)) d->missed.emplace(h, steadyMs());
            }
            std::vector<unsigned char> bytes;
            if (msg.contains("payload") && msg["payload"].is_string() && fromBase64(msg["payload"].get<std::string>(), bytes)) {
                on(x.value("messageHash", std::string()), std::move(bytes));
                got++;
            }
        }
        cursor = resp.value("paginationCursor", std::string());
        if (cursor.empty()) return true;
    }
    return true;
}

std::string DeliveryNode::rln() {
    std::lock_guard<std::mutex> l(d->m);
    if (d->rlnState.empty()) return "";
    if (d->rlnState == "Disabled" && d->adopted) return "Disabled (another app started Delivery)";
    // A membership counts only in the registry this Delivery proves on (0.3 and 0.4 use different ones).
    if (!d->registry.empty() && d->registry != kLogosTestRegistry) return d->rlnState + " (this Delivery checks another membership registry: update Delivery Module to 0.4)";
    return d->rlnState + (d->note.empty() ? "" : " (" + d->note + ")");
}

json DeliveryNode::health() {
    std::lock_guard<std::mutex> l(d->m);
    DeliveryFacts f;
    f.phase = d->phase;
    f.phaseSecs = secsSince(d->phaseAt);
    f.silentSecs = d->phase == "ready" ? secsSince(d->answeredAt) : 0;
    f.peers = d->peers;
    f.peerlessSecs = d->peerlessAt ? secsSince(d->peerlessAt) : 0;
    d->forgetOld();
    // Not our own: an Edge node hears those back, a Core node doesn't, and neither says anything.
    auto others = [&](const std::map<std::string, int64_t>& s) { int n = 0; for (const auto& [h, at] : s) if (!d->outcomes.count(h) && !d->outcomes.count("0x" + h)) n++; return n; };
    f.heard = others(d->heard);
    f.late = others(d->missed);
    f.storeSecs = secsSince(d->storeAt);
    f.storeTried = d->storeTried;
    if (secsSince(d->sendErrorAt) < 600) f.sendError = d->sendError;     // an old failure says little about now
    f.subscribeError = d->subscribeError;
    f.startError = d->startError;
    f.stuck = d->stuck;
    f.storeSilentSecs = d->storeSilentAt ? secsSince(d->storeSilentAt) : 0;
    if (!d->registry.empty() && d->registry != kLogosTestRegistry) f.rlnTrouble = "this Delivery checks another membership registry; update Delivery Module to 0.4";
    else f.rlnTrouble = d->proofTrouble;
    json h = deliveryHealth(f);
    h["peers"] = std::max(0, d->peers);
    h["node"] = d->adopted ? "another app's" : "ours";
    h["version"] = d->version;
    h["heardLive"] = f.heard;
    h["late"] = f.late;
    h["storeSecs"] = f.storeSecs;
    h["log"] = d->log;
    return h;
}

void DeliveryNode::reconnect() {
    {   // Shown at once: the worker is busy stopping the node for a while.
        std::lock_guard<std::mutex> l(d->m);
        d->phase = "reconnecting";
        d->phaseAt = steadyMs();
        d->storeAt = 0;
    }
    d->post([this] {
        d->say("reconnecting, asked by the user");
        if (d->t && d->t->ready()) d->t->reconnect();
        else d->build();
    });
}

}
