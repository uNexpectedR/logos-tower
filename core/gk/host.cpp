#include "host.h"
#include "beacon.h"
#include "check.h"
#include "claim.h"
#include "score.h"
#include <filesystem>
#include <fstream>

#include <sodium.h>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <thread>

using nlohmann::json;

namespace gk {

namespace {
std::string env(const std::string& prefix, const char* name, bool& set) {
    const char* e = std::getenv((prefix + "_" + name).c_str());
    set = e != nullptr;
    return e ? e : "";
}
int64_t wallMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
std::string err(const std::string& e) { return json{{"ok", false}, {"error", e}}.dump(); }
}

Host::Host(HostConfig cfg) : cfg_(std::move(cfg)) {
    if (sodium_init() < 0) std::abort();
    const unsigned hw = std::thread::hardware_concurrency();
    threads_ = hw > 2 ? hw - 2 : 1;   // leave room for Basecamp and the game loop
    if (!cfg_.input) cfg_.input = [](const json& in) { return in.is_object() && in.contains("input") && in["input"].is_number_integer() ? in["input"].get<int>() : -1; };
    using A = const std::vector<std::string>&;
    auto a = [](A v, size_t i) { return i < v.size() ? v[i] : std::string(); };
    methods_["snapshot"] = [this](A) { return snapshot(); };
    methods_["newGame"] = [this, a](A v) { return newGame(a(v, 0)); };
    methods_["frame"] = [this, a](A v) { return frame(a(v, 0), a(v, 1)); };
    methods_["abandon"] = [this, a](A v) { return abandon(a(v, 0)); };
    methods_["record"] = [this, a](A v) { return record(a(v, 0)); };
    methods_["checkRecord"] = [this, a](A v) { return checkRecord(a(v, 0), a(v, 1)); };
    methods_["produce_auth"] = [this, a](A v) { return produceAuth(a(v, 0)); };
    methods_["verify_auth"] = [this, a](A v) { return verifyAuth(a(v, 0)); };
    methods_["postScore"] = [this, a](A v) { return postScore(a(v, 0)); };
    methods_["leaderboard"] = [this, a](A v) { return leaderboard(std::atoll(a(v, 0).c_str())); };
    methods_["nickname"] = [this](A) { return nickname(); };
    methods_["setNickname"] = [this, a](A v) { return setNickname(a(v, 0)); };
    methods_["claim"] = [this, a](A v) { return claim(a(v, 0)); };
    methods_["claimStatus"] = [this, a](A v) { return claimStatus(a(v, 0)); };
}

Host::~Host() {
    if (live_) live_->stop();
    std::lock_guard<std::mutex> l(boardMu_);
    board_.reset();
}

Board* Host::board() {
    std::lock_guard<std::mutex> l(boardMu_);
    if (board_ || !cfg_.spec.score || !cfg_.scoreTransport) return board_.get();
    const std::string dir = cfg_.dataDir ? cfg_.dataDir() : std::string();
    const std::string url = beaconSource();
    // Every score is checked against the game's score params: its defaults (or scoreParams), unless
    // a test environment overrides them (PREFIX_PARAMS: then everyone on that test network uses the same ones).
    board_ = std::make_unique<Board>(cfg_.spec, scoreParams(), pow(), [url](uint64_t id, Beacon& out, std::string& why, bool& un) {
        return beaconById(url, id, out, why, un);
    }, cfg_.scoreTransport(), dir.empty() ? dir : (std::filesystem::path(dir) / "scores").string());
    return board_.get();
}

std::string Host::nickname() {
    std::lock_guard<std::mutex> l(boardMu_);
    if (!nickLoaded_) {
        nickLoaded_ = true;
        const std::string dir = cfg_.dataDir ? cfg_.dataDir() : std::string();
        if (!dir.empty()) {
            std::ifstream in(std::filesystem::path(dir) / "scores" / "profile.json");
            json j = json::parse(in, nullptr, false);
            if (j.is_object() && j.contains("name") && j["name"].is_string()) nick_ = cleanName(j["name"].get<std::string>());
        }
    }
    return json{{"ok", true}, {"name", nick_}}.dump();
}

std::string Host::setNickname(const std::string& name) {
    nickname();   // loaded first, so a later read doesn't overwrite it
    std::lock_guard<std::mutex> l(boardMu_);
    nick_ = cleanName(name);
    const std::string dir = cfg_.dataDir ? cfg_.dataDir() : std::string();
    if (!dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(dir) / "scores", ec);
        std::ofstream(std::filesystem::path(dir) / "scores" / "profile.json") << json{{"name", nick_}}.dump();
    }
    return json{{"ok", true}, {"name", nick_}}.dump();
}

std::string Host::postScore(const std::string& gameId) {
    auto s = current(gameId);
    if (!s) return err("no such game");
    Board* b = board();
    if (!b) return err(cfg_.spec.score ? "no leaderboard here (no transport)" : "this game keeps no scores");
    const std::string name = json::parse(nickname()).value("name", std::string());
    std::string why;
    json msg = s->scoreMessage(name, wallMs(), why);
    if (msg.is_null()) return err(why);
    b->post(msg);
    return json{{"ok", true}, {"score", msg["score"]}, {"ticks", msg["ticks"]}, {"name", name}}.dump();
}

std::string Host::claim(const std::string& gameId) {
    auto s = current(gameId);
    if (!s) return err("no such game");
    if (!cfg_.claimer) return err("claiming isn't available here");
    if (!s->claimable()) return err(s->practiceWhy().empty() ? "a practice game can't be claimed" : s->practiceWhy());
    const json st = s->status();
    if (!st.value("won", false) || st["check"].value("state", std::string()) != "done" || !st["check"]["result"].value("ok", false))
        return err("the game is not a checked win");
    std::lock_guard<std::mutex> l(claimMu_);
    auto& c = claims_[gameId];
    if (!c) c = cfg_.claimer();
    std::string why;
    if (!c->start(gameId, why)) return err(why);
    json out = c->status();
    out["ok"] = true;
    return out.dump();
}

std::string Host::claimStatus(const std::string& gameId) {
    std::lock_guard<std::mutex> l(claimMu_);
    auto it = claims_.find(gameId);
    json out = it == claims_.end() ? json{{"state", ""}} : it->second->status();
    out["ok"] = true;
    out["available"] = (bool)cfg_.claimer;
    return out.dump();
}

std::string Host::leaderboard(int64_t top) {
    Board* b = board();
    if (!b) return json{{"ok", true}, {"status", cfg_.spec.score ? "error: no leaderboard here" : "none"}, {"entries", json::array()}}.dump();
    json l = b->list((int)std::clamp<int64_t>(top <= 0 ? 10 : top, 1, 100));
    l["ok"] = true;
    l["net"] = b->net();
    l["net"].erase("log");
    l["nickname"] = json::parse(nickname()).value("name", std::string());
    return l.dump();
}

json Host::params() const {
    json p = cfg_.defaultParams.is_object() ? cfg_.defaultParams : json::object();
    bool set = false;
    const std::string extra = env(cfg_.envPrefix, "PARAMS", set);
    if (set) { json e = json::parse(extra, nullptr, false); if (e.is_object()) p.merge_patch(e); }
    const std::string goal = env(cfg_.envPrefix, "GOAL", set);
    if (set && p.contains("goal")) p["goal"] = std::clamp(std::atoi(goal.c_str()), 1, 255);
    const std::string minT = env(cfg_.envPrefix, "MIN_TICKS", set);
    if (set && p.contains("minTicks")) p["minTicks"] = std::max(0, std::atoi(minT.c_str()));
    return p;
}

json Host::scoreParams() const {
    if (!cfg_.scoreParams.is_object() || cfg_.scoreParams.empty()) return params();
    json p = cfg_.scoreParams;
    bool set = false;
    const std::string extra = env(cfg_.envPrefix, "PARAMS", set);
    if (set) { json e = json::parse(extra, nullptr, false); if (e.is_object()) p.merge_patch(e); }
    return p;
}

Pow Host::pow() const {
    Pow p;
    bool set = false;
    const std::string bits = env(cfg_.envPrefix, "POW_BITS", set);
    if (set) p.bits = std::clamp(std::atoi(bits.c_str()), 0, 24);
    return p;
}

std::string Host::beaconSource() const {
    bool set = false;
    std::string u = env(cfg_.envPrefix, "BEACON", set);
    if (set) return u;
    u = env(cfg_.envPrefix, "LEZ_URL", set);
    return set ? u : kDefaultBeacon;
}

std::shared_ptr<Session> Host::current(const std::string& id) {
    std::lock_guard<std::mutex> l(mu_);
    return live_ && live_->id() == id ? live_ : nullptr;
}

std::shared_ptr<Session> Host::live() {
    std::lock_guard<std::mutex> l(mu_);
    return live_;
}

std::string Host::snapshot() {
    std::lock_guard<std::mutex> l(mu_);
    json j = {{"ok", true}, {"game", cfg_.spec.id}, {"rulesVersion", cfg_.spec.rulesVersion}, {"params", params()},
              {"scoreParams", scoreParams()}, {"pow", pow().toJson()}, {"threads", threads_}, {"beacon", beaconSource()}};
    if (live_) j["gameId"] = live_->id();
    return j.dump();
}

std::string Host::newGame(const std::string& optionsJson) {
    json opts = json::parse(optionsJson, nullptr, false);
    if (!opts.is_object()) opts = json::object();
    {
        std::lock_guard<std::mutex> l(mu_);
        if (live_) { live_->stop(); live_.reset(); }
    }
    SessionOptions o;
    o.spec = cfg_.spec;
    const bool scored = opts.value("scored", false);
    o.params = scored ? scoreParams() : params();
    o.allowUnfinished = scored;   // a scored game counts however it ends (the rules' score() decides)
    o.pow = pow();
    o.threads = threads_;
    const char* key = opts.contains("beacon") ? "beacon" : "lezUrl";
    o.beacon = opts.value("practice", false) ? "" : (opts.contains(key) && opts[key].is_string() ? opts[key].get<std::string>() : beaconSource());
    std::string why;
    auto s = Session::start(o, why);
    if (!s) return err(why);
    {
        std::lock_guard<std::mutex> l(mu_);
        live_ = s;
    }
    json beacon = s->claimable() ? json{{"id", s->beacon().id}, {"hash", toHex(s->beacon().hash, 32)}, {"ts", s->beacon().tsMs}} : json();
    return json{{"ok", true}, {"gameId", s->id()}, {"params", o.params}, {"pow", o.pow.toJson()}, {"goal", s->limits().goalChunks},
                {"tickHz", s->limits().tickHz}, {"scored", scored}, {"claimable", s->claimable()}, {"practice", s->practiceWhy()}, {"beacon", beacon},
                {"threads", threads_}}.dump();
}

std::string Host::frame(const std::string& gameId, const std::string& inputJson) {
    auto s = current(gameId);
    if (!s) return err("no such game");
    const json in = json::parse(inputJson, nullptr, false);
    s->touch(cfg_.input(in));
    json out = s->status();
    if (cfg_.pictureView) s->read([&](const Game& g) { cfg_.pictureView(g, in, out); });
    else if (cfg_.picture) s->read([&](const Game& g) { cfg_.picture(g, out); });
    out["ok"] = true;
    return out.dump();
}

std::string Host::withGame(const std::string& gameId, const std::function<json(const Game&)>& f) {
    auto s = current(gameId);
    if (!s) return err("no such game");
    json out;
    s->read([&](const Game& g) { out = f(g); });
    if (out.is_object() && !out.contains("ok")) out["ok"] = true;
    return out.dump();
}

std::string Host::abandon(const std::string& gameId) {
    std::shared_ptr<Session> s;
    {
        std::lock_guard<std::mutex> l(mu_);
        if (live_ && live_->id() == gameId) { s = live_; live_.reset(); }
    }
    if (s) s->stop();
    return json{{"ok", true}}.dump();
}

std::string Host::record(const std::string& gameId) {
    auto s = current(gameId);
    if (!s) return err("no such game");
    json r = s->recordJson();
    r["ok"] = true;
    return r.dump();
}

std::string Host::checkRecord(const std::string& seedHex, const std::string& recordJson) {
    json rj = json::parse(recordJson, nullptr, false);
    Record rec;
    std::string why;
    if (!Record::fromJson(cfg_.spec, rj, rec, why)) return json{{"ok", false}, {"reason", why}}.dump();
    try { return checkGame(cfg_.spec, seedHex, params(), pow(), rec, false, true).dump(); }
    catch (const std::exception& e) { return json{{"ok", false}, {"reason", e.what()}}.dump(); }
}

std::string Host::produceAuth(const std::string& requestJson) {
    json req = json::parse(requestJson, nullptr, false);
    if (!req.is_object() || !req.contains("action_hex") || !req["action_hex"].is_string() || !req.contains("domain")
        || !req["domain"].is_string() || req.value("auth_type", std::string()) != kAuthType)
        return json{{"error", std::string("produce_auth args: need auth_type \"") + kAuthType + "\", domain, action_hex"}}.dump();
    json args = req.value("args", json::object());
    if (args.is_string()) args = json::parse(args.get<std::string>(), nullptr, false);
    if (!args.is_object()) args = json::object();
    std::vector<unsigned char> act;
    if (!fromHex(req["action_hex"], act) || act.size() != 32) return json{{"error", "action_hex: expected 32 bytes of hex"}}.dump();
    auto s = live();
    if (!s || (args.contains("gameId") && args["gameId"] != s->id())) return json{{"error", "no such game"}}.dump();
    const std::string audience = args.contains("audience") && args["audience"].is_string() ? args["audience"].get<std::string>() : "";
    std::string why;
    const auto bytes = s->claimPayload(req["domain"], act.data(), audience, why);
    if (bytes.empty()) return json{{"error", why}}.dump();
    return json{{"payload_hex", toHex(bytes.data(), bytes.size())}}.dump();
}

std::string Host::verifyAuth(const std::string& requestJson) {
    json req = json::parse(requestJson, nullptr, false);
    json cfgJson = req.is_object() ? req.value("config", json()) : json();
    if (cfgJson.is_string()) cfgJson = json::parse(cfgJson.get<std::string>(), nullptr, false);
    GifterConfig cfg;
    std::string why;
    if (!GifterConfig::fromJson(cfgJson, cfg, why)) return json{{"error", why}}.dump();
    // The gifter's own beacon source (the player's must be the same).
    const std::string url = !cfgJson.is_object() ? beaconSource()
        : cfgJson.contains("beacon") ? cfgJson.value("beacon", beaconSource()) : cfgJson.value("lezUrl", beaconSource());
    const Spec ours = cfg_.spec;
    // A game's core verifies its own game natively. Other games need their WASM verifier (the gifter module).
    auto verifierFor = [&](const Allowed& a) -> Verifier { return a.game == ours.id ? nativeVerifier(ours) : Verifier(); };
    json verdict;
    try {
        verdict = verifyClaim(req, cfg, verifierFor, [&](uint64_t id, Beacon& out, std::string& w, bool& unreachable) {
            return beaconById(url, id, out, w, unreachable);
        }, wallMs());
    } catch (const std::exception& e) {
        return json{{"error", std::string("verify_auth: ") + e.what()}}.dump();
    }
    return caps_.apply(verdict, cfg, wallMs()).dump();
}

void Host::on(const std::string& name, Method m) { methods_[name] = std::move(m); }

std::string Host::call(const std::string& method, const std::vector<std::string>& args) {
    auto it = methods_.find(method);
    if (it == methods_.end()) return err("no method " + method);
    return it->second(args);
}

}
