#include "board.h"
#include "score.h"
#include "claim.h"
#include <sodium.h>
#include <chrono>
#include <filesystem>
#include <fstream>

using nlohmann::json;

namespace gk {

namespace {
int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
}

Board::Board(Spec spec, json params, Pow pow, BeaconLookup lookup, std::unique_ptr<ScoreTransport> transport, std::string dir)
    : Board(spec.id, spec.lowerIsBetter, spec.scoreUnit,
            [spec, params, pow, lookup](const json& msg) { return verifyScore(spec, params, pow, msg, lookup); },
            std::move(transport), std::move(dir)) {}

Board::Board(std::string game, bool lowerIsBetter, std::string unit, Verify verify, std::unique_ptr<ScoreTransport> transport, std::string dir)
    : game_(std::move(game)), lower_(lowerIsBetter), unit_(std::move(unit)), verify_(std::move(verify)), transport_(std::move(transport)),
      dir_(std::move(dir)), topic_(scoreTopic(game_)) {
    {
        std::lock_guard<std::mutex> l(m_);
        load();
    }
    worker_ = std::thread([this] { run(); });
}

Board::~Board() {
    stop_ = true;
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

bool Board::better(const json& a, const json& b) const {
    const int64_t sa = a.value("score", (int64_t)0), sb = b.value("score", (int64_t)0);
    if (sa != sb) return lower_ ? sa < sb : sa > sb;
    const int64_t ta = a.value("ticks", (int64_t)0), tb = b.value("ticks", (int64_t)0);
    if (ta != tb) return ta < tb;
    return a.value("when", (int64_t)0) < b.value("when", (int64_t)0);
}

void Board::trim() {
    while (entries_.size() > 200) {
        auto worst = entries_.begin();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) if (better(worst->second, it->second)) worst = it;
        if (worst->second.value("mine", false)) break;
        entries_.erase(worst);
    }
}

void Board::add(const json& v, bool mine) {
    const std::string id = v["id"];
    json e = {{"id", id}, {"score", v["score"]}, {"ticks", v["ticks"]}, {"when", v["when"]}, {"name", v.value("name", std::string())},
              {"mine", mine || mine_.count(id) > 0}};
    auto it = entries_.find(id);
    if (it == entries_.end()) { entries_[id] = e; trim(); }
    else if (v.value("when", (int64_t)0) > it->second.value("when", (int64_t)0)) {
        // The same game posted again (only its key can sign that): the newer name wins.
        it->second["name"] = e["name"]; it->second["when"] = e["when"];
    }
    dirty_ = true;
}

void Board::post(const json& msg) {
    std::lock_guard<std::mutex> l(m_);
    // List it at once (it was checked before it was signed), and send it when the transport is up.
    std::vector<unsigned char> bin, pub;
    unsigned char idh[32], rh[32];
    if (fromBase64(msg.value("rec", std::string()), bin) && fromHex(msg.value("pub", std::string()), pub) && pub.size() == 32) {
        crypto_hash_sha256(rh, bin.data(), bin.size());
        std::vector<unsigned char> idIn(pub);
        idIn.insert(idIn.end(), rh, rh + 32);
        crypto_hash_sha256(idh, idIn.data(), idIn.size());
        const std::string id = toHex(idh, 8);
        mine_[id] = {{"msg", msg}, {"score", msg["score"]}, {"ticks", msg["ticks"]}, {"when", msg["when"]}};
        add({{"id", id}, {"score", msg["score"]}, {"ticks", msg["ticks"]}, {"when", msg["when"]}, {"name", msg.value("name", std::string())}}, true);
    }
    outbox_.push_back(msg);
    cv_.notify_all();
}

json Board::list(int n) {
    std::lock_guard<std::mutex> l(m_);
    std::vector<json> all;
    for (const auto& [id, e] : entries_) all.push_back(e);
    std::sort(all.begin(), all.end(), [&](const json& a, const json& b) { return better(a, b); });
    json out = json::array();
    json myBest;
    for (size_t i = 0; i < all.size(); i++) {
        json e = all[i];
        e["rank"] = (int64_t)i + 1;
        if (e.value("mine", false) && myBest.is_null()) myBest = e;
        if ((int)i < n) out.push_back(e);
    }
    return {{"status", status_}, {"entries", out}, {"count", (int64_t)all.size()}, {"myBest", myBest}, {"checked", checked_},
            {"refused", refused_}, {"refusedWhy", refusedWhy_}, {"pending", (int64_t)(inbox_.size() + outbox_.size())}, {"lowerIsBetter", lower_},
            {"unit", unit_}, {"game", game_}};
}

void Board::load() {
    if (dir_.empty()) return;
    namespace fs = std::filesystem;
    auto read = [&](const char* name) { std::ifstream in(fs::path(dir_) / name); return json::parse(in, nullptr, false); };
    json e = read("leaderboard.json"), m = read("my-scores.json");
    if (e.is_array()) for (const auto& v : e) if (v.is_object() && v.contains("id")) entries_[v["id"].get<std::string>()] = v;
    if (m.is_array()) for (const auto& v : m) if (v.is_object() && v.contains("id")) mine_[v["id"].get<std::string>()] = v;
}

void Board::save() {
    if (dir_.empty()) return;
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(dir_, ec);
    json e = json::array(), m = json::array();
    for (const auto& [id, v] : entries_) e.push_back(v);
    for (const auto& [id, v] : mine_) { json x = v; x["id"] = id; m.push_back(x); }
    for (auto& [name, data] : std::vector<std::pair<std::string, json>>{{"leaderboard.json", e}, {"my-scores.json", m}}) {
        const fs::path tmp = fs::path(dir_) / (name + ".tmp");
        { std::ofstream o(tmp); o << data.dump(); }
        fs::rename(tmp, fs::path(dir_) / name, ec);
    }
}

void Board::run() {
    int64_t nextUpMs = 0;
    auto onMessage = [this](const std::string& hash, std::vector<unsigned char> bytes) {
        std::lock_guard<std::mutex> l(m_);
        if (inbox_.size() < 500) inbox_.emplace_back(hash, std::move(bytes));
        cv_.notify_all();
    };
    while (!stop_) {
        bool up;
        { std::lock_guard<std::mutex> l(m_); up = up_; }
        if (!up && nowMs() >= nextUpMs) {
            std::string status;
            const bool ok = transport_ && transport_->up(topic_, onMessage, status);
            {
                std::lock_guard<std::mutex> l(m_);
                if (ok) { up_ = true; status_ = "online"; lastRepostMs_ = 0; }
                else { status_ = transport_ ? status : "error: no transport"; nextUpMs = nowMs() + 1000; }
            }
            up = ok;
        }
        // A score Delivery accepted can still fail (an RLN proof, no peers): say so.
        if (up && !lastSent_.empty()) {
            const std::string o = transport_->outcome(lastSent_);
            if (!o.empty()) {
                lastSent_.clear();
                std::lock_guard<std::mutex> l(m_);
                status_ = o == "sent" ? "online" : "error: a score wasn't delivered (" + o + ")";
                if (o != "sent") lastRepostMs_ = nowMs() - 28 * 60 * 1000;   // the best one goes out again in 2 minutes
            }
        }
        // With nothing waiting to be checked or sent: what the Store has that we haven't seen.
        bool idle;
        { std::lock_guard<std::mutex> l(m_); idle = inbox_.empty() && outbox_.empty(); }
        if (up && idle && nowMs() >= historyNextMs_) {
            const int64_t from = historySinceMs_, now = nowMs();
            historySinceMs_ = now - 10 * 60 * 1000;   // the next query overlaps this one (seen_ drops the copies)
            const bool answered = transport_->history(topic_, from, onMessage);
            if (!answered) historySinceMs_ = from;
            historyNextMs_ = nowMs() + (answered ? transport_->historyEveryMs() : 10000);
        }
        std::pair<std::string, std::vector<unsigned char>> item;
        bool have = false;
        {
            std::unique_lock<std::mutex> l(m_);
            if (inbox_.empty() && (outbox_.empty() || !up_)) cv_.wait_for(l, std::chrono::seconds(up_ ? 5 : 1));
            if (stop_) break;
            while (!inbox_.empty()) {
                item = std::move(inbox_.front());
                inbox_.pop_front();
                if (!item.first.empty() && !seen_.insert(item.first).second) continue;   // a duplicate delivery
                have = true;
                break;
            }
        }
        if (have) {
            json msg = json::parse(item.second.begin(), item.second.end(), nullptr, false);
            json v;
            try { v = verify_(msg); } catch (const std::exception& e) { v = {{"ok", false}, {"reason", e.what()}}; }
            std::lock_guard<std::mutex> l(m_);
            if (v.value("ok", false)) { add(v, false); checked_++; }
            else {
                refused_++;
                const std::string why = v.value("reason", std::string("?"));
                if (refusedWhy_.size() < 20 || refusedWhy_.count(why)) refusedWhy_[why]++;
                if (v.value("retry", false) && !item.first.empty()) { seen_.erase(item.first); historySinceMs_ = 0; }   // the block lookup failed: ask for it again
            }
            continue;
        }
        // The outbox, and the re-post of this player's best every 30 minutes.
        std::deque<json> send;
        {
            std::lock_guard<std::mutex> l(m_);
            if (!up_) continue;
            send.swap(outbox_);
            if (!mine_.empty() && nowMs() - lastRepostMs_ > 30 * 60 * 1000) {
                const json* best = nullptr;
                for (const auto& [id, mm] : mine_) if (!best || better(mm, *best)) best = &mm;
                if (best && best->contains("msg") && (send.empty() || send.back() != (*best)["msg"])) send.push_back((*best)["msg"]);
                lastRepostMs_ = nowMs();
            }
        }
        for (size_t i = 0; i < send.size(); i++) {
            const std::string body = send[i].dump();
            std::string why;
            if (transport_->send(topic_, std::vector<unsigned char>(body.begin(), body.end()), why)) lastSent_ = why;
            else {
                std::lock_guard<std::mutex> l(m_);
                status_ = "error: sending a score failed (" + why + ")";
                for (size_t k = i; k < send.size(); k++) outbox_.push_back(send[k]);
                up_ = false;   // bring the transport up again before the next try
                nextUpMs = nowMs() + 15000;
                break;
            }
        }
        std::lock_guard<std::mutex> l(m_);
        if (dirty_) { save(); dirty_ = false; }
    }
    std::lock_guard<std::mutex> l(m_);
    save();
}

namespace {
struct Loopback : ScoreTransport {
    std::shared_ptr<LoopbackBus> bus;
    bool up(const std::string& topic, OnMessage on, std::string&) override {
        std::vector<std::vector<unsigned char>> history;
        {
            std::lock_guard<std::mutex> l(bus->m);
            bus->listeners.emplace_back(topic, on);
            history = bus->sent;
        }
        int n = 0;
        for (auto& b : history) on("h" + std::to_string(n++), b);
        return true;
    }
    bool send(const std::string& topic, const std::vector<unsigned char>& bytes, std::string&) override {
        std::vector<OnMessage> to;
        size_t n;
        {
            std::lock_guard<std::mutex> l(bus->m);
            bus->sent.push_back(bytes);
            n = bus->sent.size();
            for (auto& [t, f] : bus->listeners) if (t == topic) to.push_back(f);
        }
        for (auto& f : to) f("h" + std::to_string(n - 1), bytes);
        return true;
    }
};
}

std::unique_ptr<ScoreTransport> loopback(std::shared_ptr<LoopbackBus> bus) {
    auto t = std::make_unique<Loopback>();
    t->bus = std::move(bus);
    return t;
}

}
