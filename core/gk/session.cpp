#include "session.h"
#include "check.h"
#include "claim.h"
#include "score.h"

#include <sodium.h>
#include <algorithm>
#include <chrono>
#include <cstring>

using nlohmann::json;

namespace gk {

int64_t monoMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::shared_ptr<Session> Session::start(const SessionOptions& o, std::string& why) {
    if (sodium_init() < 0) { why = "libsodium failed to start"; return nullptr; }
    if (!o.pow.sane()) { why = "bad pow params"; return nullptr; }
    std::shared_ptr<Session> s(new Session());
    s->o_ = o;
    unsigned char idb[8];
    randombytes_buf(idb, sizeof idb);
    s->id_ = toHex(idb, sizeof idb);
    crypto_sign_keypair(s->pk_, s->sk_);
    std::string bw;
    if (!o.beacon.empty() && latestBeacon(o.beacon, s->beacon_, bw)) {
        s->claimable_ = true;
        s->seedHex_ = gameSeed(o.spec.id, s->beacon_, s->pk_);
        hex32(s->seedHex_, s->seed_);
    } else {
        s->practiceWhy_ = o.beacon.empty() ? "practice game" : "practice game: no beacon (" + bw + ")";
        randombytes_buf(s->seed_, 32);
        s->seedHex_ = toHex(s->seed_, 32);
    }
    s->game_ = o.spec.make(s->seedHex_, o.params, s->limits_, why);
    if (!s->game_) return nullptr;
    const unsigned n = std::max(1u, o.threads);
    for (unsigned i = 0; i < n; i++) s->workers_.emplace_back([p = s.get()] { p->digest(); });
    s->loop_ = std::thread([p = s.get()] { p->run(); });
    return s;
}

Session::~Session() { stop(); sodium_memzero(sk_, sizeof sk_); }

void Session::stop() {
    { std::lock_guard<std::mutex> l(m_); stop_ = true; }
    cv_.notify_all();
    for (auto& t : workers_) if (t.joinable()) t.join();
    workers_.clear();
    if (loop_.joinable()) loop_.join();
}

void Session::touch(int input) {
    std::lock_guard<std::mutex> l(m_);
    lastTouchMs_ = monoMs();
    if (input >= 0 && !game_->over()) input_ = input;
}

void Session::read(const std::function<void(const Game&)>& f) {
    std::lock_guard<std::mutex> l(m_);
    f(*game_);
}

static bool same(int64_t chunk, const Queued& q, int64_t c2, const Queued& q2) { return chunk == c2 && q.tick == q2.tick && q.hash == q2.hash; }

// Every thread works on the oldest chunk still without a proof, so the stomach empties in order.
void Session::digest() {
    std::unique_lock<std::mutex> l(m_);
    while (!stop_) {
        Job* j = nullptr;
        for (auto& x : jobs_) if (!x.done) { j = &x; break; }
        if (!j || monoMs() - lastTouchMs_ > o_.pauseAfterMs) { cv_.wait_for(l, std::chrono::milliseconds(100)); continue; }
        const int64_t chunk = j->chunk;
        const Queued q = j->q;
        const uint32_t n = j->next++;
        l.unlock();
        hashes_++;
        const bool ok = digestOk(o_.spec.id, seed_, (uint32_t)chunk, (uint32_t)q.tick, q.hash, n, o_.pow);
        l.lock();
        if (!ok) continue;
        for (auto& x : jobs_) if (same(x.chunk, x.q, chunk, q) && !x.done) { x.done = true; x.nonce = n; }
    }
}

// After a tick the jobs follow the game's queue: digested ones leave, new ones come, and on a
// death the stomach's work is lost.
void Session::syncJobsLocked() {
    const auto& q = game_->queue();
    const int64_t first = game_->chunks();
    std::vector<Job> nj;
    bool added = false;
    for (size_t i = 0; i < q.size(); i++) {
        const int64_t chunk = first + (int64_t)i;
        auto it = std::find_if(jobs_.begin(), jobs_.end(), [&](const Job& x) { return same(x.chunk, x.q, chunk, q[i]); });
        if (it != jobs_.end()) nj.push_back(*it);
        else { nj.push_back(Job{chunk, q[i]}); added = true; }
    }
    jobs_.swap(nj);
    if (added) cv_.notify_all();
}

void Session::tickLocked() {
    std::vector<std::pair<int64_t, uint32_t>> dig;
    std::vector<int64_t> ds;
    for (const auto& j : jobs_) {
        if (!j.done) break;
        dig.push_back({j.chunk, j.nonce});
        ds.push_back(j.chunk);
    }
    const int64_t t = game_->tick();
    const int in = input_;
    rec_.add(t, in, dig);
    const std::string err = game_->step(in, ds);
    if (!err.empty()) { rec_.end = game_->tick(); jobs_.clear(); checkState_ = "done"; checkResult_ = {{"ok", false}, {"reason", "error: " + err}}; return; }
    if (game_->over() || game_->tick() >= limits_.maxTicks) { rec_.end = game_->tick(); jobs_.clear(); }
    else syncJobsLocked();
}

void Session::run() {
    const double tickMs = 1000.0 / std::max(1, limits_.tickHz);
    double due = 0;
    int64_t last = monoMs();
    while (!stop_) {
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        const int64_t now = monoMs();
        bool ended = false;
        {
            std::lock_guard<std::mutex> l(m_);
            if (now - lastTouchMs_ > o_.pauseAfterMs) { last = now; due = 0; continue; }
            due += (double)(now - last);
            last = now;
            for (int i = 0; i < 3 && due >= tickMs && rec_.end == 0; i++) { tickLocked(); due -= tickMs; }
            if (due > tickMs * 3) due = 0;   // fell far behind: don't sprint
            ended = rec_.end != 0;
            if (ended && checkState_.empty()) checkState_ = "running";
            else if (ended) return;
        }
        if (!ended) continue;
        const bool check = game_->won() || o_.allowUnfinished;
        json r;
        if (check) {
            Record rec;
            { std::lock_guard<std::mutex> l(m_); rec = rec_; }
            try { r = checkGame(o_.spec, seedHex_, o_.params, o_.pow, rec, o_.allowUnfinished, true); }
            catch (const std::exception& e) { r = {{"ok", false}, {"reason", std::string("check failed: ") + e.what()}}; }
        } else r = {{"ok", false}, {"reason", "not won"}};
        std::lock_guard<std::mutex> l(m_);
        checkState_ = "done";
        checkResult_ = r;
        return;
    }
}

json Session::status() {
    std::lock_guard<std::mutex> l(m_);
    const int64_t now = monoMs();
    if (now - rateMs_ >= 1000) {
        const uint64_t hs = hashes_.load();
        if (rateMs_) rate_ = (double)(hs - rateHashes_) * 1000.0 / (double)(now - rateMs_);
        rateMs_ = now;
        rateHashes_ = hs;
    }
    int64_t ready = 0;
    for (const auto& j : jobs_) ready += j.done ? 1 : 0;
    const bool over = rec_.end != 0;
    // How big the claim would be now (the record grows with every input change): a view can warn
    // before a game gets too long to claim.
    Claim c;
    c.game = o_.spec.id;
    c.record = rec_.toBin();
    const int64_t claimBytes = (int64_t)encodeClaim(c, true).size();
    return {{"claimBytes", claimBytes}, {"maxClaimBytes", (int64_t)kMaxClaimBytes},{"tick", game_->tick()}, {"seconds", game_->tick() / std::max(1, limits_.tickHz)}, {"over", over},
            {"won", game_->won()}, {"why", over && game_->why().empty() ? "time is up" : game_->why()},
            {"proofs", {{"found", game_->chunks() + ready}, {"need", limits_.goalChunks}, {"queued", (int64_t)jobs_.size()},
                        {"digesting", !jobs_.empty() && !jobs_.front().done}, {"hashRate", rate_}}},
            {"check", {{"state", checkState_}, {"result", checkResult_}}}, {"claimable", claimable_},
            {"practice", practiceWhy_}};
}

json Session::recordJson() {
    std::lock_guard<std::mutex> l(m_);
    Record r = rec_;
    if (!r.end) r.end = game_->tick();
    json beacon = claimable_ ? json{{"id", beacon_.id}, {"hash", toHex(beacon_.hash, 32)}, {"ts", beacon_.tsMs}} : json();
    return {{"game", o_.spec.id}, {"seed", seedHex_}, {"params", o_.params}, {"pow", o_.pow.toJson()},
            {"record", r.toJson(o_.spec, seedHex_)}, {"claimable", claimable_}, {"beacon", beacon}, {"gameKey", toHex(pk_, 32)}};
}

std::vector<unsigned char> Session::claimPayload(const std::string& domain, const unsigned char action[32],
                                                 const std::string& audience, std::string& why) {
    std::lock_guard<std::mutex> l(m_);
    if (!claimable_) { why = practiceWhy_.empty() ? "a practice game can't be claimed" : practiceWhy_; return {}; }
    if (checkState_ != "done" || !checkResult_.value("ok", false) || !game_->won()) { why = "the game is not a checked win"; return {}; }
    Claim c;
    c.game = o_.spec.id;
    c.rulesVersion = o_.spec.rulesVersion;
    c.beaconId = beacon_.id;
    memcpy(c.pub, pk_, 32);
    c.record = rec_.toBin();
    if (c.record.size() > 65535 || encodeClaim(c, true).size() > kMaxClaimBytes) {
        why = "this game is too long to claim (its record is " + std::to_string(c.record.size()) + " bytes; a claim holds about 15 minutes of play)";
        return {};
    }
    return signClaim(c, sk_, domain, action, audience);
}

json Session::scoreMessage(const std::string& name, int64_t whenMs, std::string& why) {
    std::lock_guard<std::mutex> l(m_);
    if (!o_.spec.score) { why = "this game keeps no scores"; return nullptr; }
    if (!claimable_) { why = "a practice game isn't seeded from a block, so its score can't be checked by others"; return nullptr; }
    if (!rec_.end || checkState_ != "done" || !checkResult_.value("ok", false)) { why = "the game isn't over and checked yet"; return nullptr; }
    int64_t score = 0;
    if (!o_.spec.score(*game_, score)) { why = "this game has no score (it wasn't won)"; return nullptr; }
    return makeScore(o_.spec, beacon_, pk_, sk_, rec_, score, game_->tick(), whenMs, name);
}

}
