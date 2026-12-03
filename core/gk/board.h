#pragma once
// A game's leaderboard: scores (score.h) arrive over a transport (Logos Delivery in a Basecamp
// module, a loopback in tests), each is checked by replaying its game before it's listed. One
// background thread brings the transport up, checks what arrives, keeps the board on disk, sends
// this player's posts, and re-posts their best every 30 minutes (Delivery's Store hands old
// posts to a node that subscribes later; the re-posts keep them there).
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include <nlohmann/json.hpp>
#include "beacon.h"
#include "game.h"
#include "pow.h"

namespace gk {

// How scores travel. up() is called (from the board's thread) until it returns true; messages
// then go to onMessage from any thread (queue them; don't call back into the transport there).
struct ScoreTransport {
    using OnMessage = std::function<void(const std::string& hash, std::vector<unsigned char> bytes)>;
    virtual ~ScoreTransport() = default;
    virtual bool up(const std::string& topic, OnMessage onMessage, std::string& status) = 0;
    // True = accepted, which isn't delivered: why is then the message's id for outcome(). False: why not.
    virtual bool send(const std::string& topic, const std::vector<unsigned char>& bytes, std::string& why) = 0;
    // What became of an accepted message: "" = not known yet, "sent" = it reached the network, else what went wrong.
    virtual std::string outcome(const std::string& id) { (void)id; return "sent"; }
    // Scores from Delivery's Store since sinceMs (0 = as far back as it goes), handed to onMessage like
    // live ones; false if no Store answered. Called from the board's thread after up() and again every
    // historyEveryMs(), not only once: a node doesn't hand a message it sent back to the modules on
    // it, so this is how the Arcade sees a score a game on the same machine posted. May block.
    virtual bool history(const std::string& topic, int64_t sinceMs, OnMessage onMessage) { (void)topic; (void)sinceMs; (void)onMessage; return true; }
    // The node's RLN state as it names it ("" = unknown).
    virtual std::string rln() { return ""; }
    // Does the transport work? delivery_health.h's answer: {"light", "text", "fix", ...}. The transport keeps
    // itself connected; nobody has to call up() again after it said true.
    virtual nlohmann::json health() { return {{"light", "green"}, {"text", "connected"}, {"fix", ""}, {"peers", 1}}; }
    virtual void reconnect() {}
    virtual int64_t historyEveryMs() const { return 2 * 60 * 1000; }
};

class Board {
public:
    // params, pow: what every score is checked against (the game's defaults, the same for everyone).
    // dir: where the board and this player's posts are kept ("" = memory only).
    Board(Spec spec, nlohmann::json params, Pow pow, BeaconLookup lookup, std::unique_ptr<ScoreTransport> transport, std::string dir);
    // A board for a game whose code isn't here (the Arcade): verify checks a received score
    // message (score.h verifyScoreWith with the game's WASM verifier) and answers like verifyScore.
    using Verify = std::function<nlohmann::json(const nlohmann::json& msg)>;
    Board(std::string game, bool lowerIsBetter, std::string unit, Verify verify, std::unique_ptr<ScoreTransport> transport, std::string dir);
    ~Board();

    // Post one of this player's scores (a makeScore message): listed at once, sent when up.
    void post(const nlohmann::json& msg);
    // {"status": starting | online | "error: …", "entries": [{"rank", "score", "ticks", "name",
    //  "when", "mine"}] (best first, top n), "count", "myBest", "checked", "refused", "pending",
    //  "lowerIsBetter", "unit"}
    nlohmann::json list(int n);
    // The transport's health (delivery_health.h), asked now: {"light", "text", "fix", ...}.
    nlohmann::json net() { return transport_ ? transport_->health() : nlohmann::json{{"light", "red"}, {"text", "no Delivery"}, {"fix", "Restart Basecamp."}}; }

private:
    void run();
    void load();
    void save();
    void trim();
    bool better(const nlohmann::json& a, const nlohmann::json& b) const;
    void add(const nlohmann::json& verdict, bool mine);

    std::string game_;
    bool lower_ = false;
    std::string unit_;
    Verify verify_;
    std::unique_ptr<ScoreTransport> transport_;
    std::string dir_, topic_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::pair<std::string, std::vector<unsigned char>>> inbox_;
    std::set<std::string> seen_;
    std::map<std::string, nlohmann::json> entries_;   // game id -> entry
    std::map<std::string, nlohmann::json> mine_;      // game id -> {"msg", "score"}
    std::deque<nlohmann::json> outbox_;
    std::string status_ = "starting";
    int64_t lastRepostMs_ = 0, checked_ = 0, refused_ = 0;
    std::map<std::string, int64_t> refusedWhy_;   // why scores were refused (list() shows it)
    std::string lastSent_;         // the last accepted score's id, until its outcome is known
    int64_t historyNextMs_ = 0, historySinceMs_ = 0;   // the next Store query, and from when (0 = everything)
    bool up_ = false, dirty_ = false;
    std::atomic<bool> stop_{false};
    std::thread worker_;
};

// A transport that hands every sent message to every board on the same bus (tests, harnesses).
struct LoopbackBus {
    std::mutex m;
    std::vector<std::pair<std::string, ScoreTransport::OnMessage>> listeners;
    std::vector<std::vector<unsigned char>> sent;   // everything sent (a late joiner gets it: like Delivery's Store)
};
std::unique_ptr<ScoreTransport> loopback(std::shared_ptr<LoopbackBus> bus);

}
