#pragma once
// The module surface every game core shares: start a game, step it from the view's frames,
// record it, check it, claim with it, and verify claims (the gifter's side). A game gives its
// Spec, how the view's input becomes the game's input, and what a frame shows; anything else it
// needs (a level, a map, a puzzle's board) is its own method, run on the live game with withGame().
//
// Plain C++ (no Logos SDK): a game's Basecamp module forwards its methods here, one line each,
// and tests and harnesses call the same Host directly (call() dispatches by name).
//
// Environment overrides, for tests (PREFIX is the game's, e.g. SKYWAY):
//   PREFIX_BEACON       the beacon source (beacon.h; default drand quicknet; "" = practice games only)
//   PREFIX_LEZ_URL      the same, older name
//   PREFIX_POW_BITS     the proof-of-work difficulty
//   PREFIX_PARAMS       JSON merged into the default params, e.g. {"goal": 3}
//   PREFIX_GOAL, PREFIX_MIN_TICKS   shortcuts for params "goal" and "minTicks" (if the game has them)

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>
#include "game.h"
#include "pow.h"
#include "session.h"
#include "board.h"
#include "claim.h"
#include "claimer.h"

namespace gk {

struct HostConfig {
    Spec spec;
    std::string envPrefix;                         // e.g. "SKYWAY"
    nlohmann::json defaultParams = nlohmann::json::object();   // the rules' defaults (Params().toJson())
    // The view's input object -> the game's input (>= 0), or -1 = keep the last one.
    // Default: {"input": n} -> n.
    std::function<int(const nlohmann::json& in)> input;
    // What a frame shows besides the session's status (tick, over, won, proofs, check, claimBytes):
    // called under the game's lock.
    std::function<void(const Game& g, nlohmann::json& out)> picture;
    // The same with the view's input object, for a picture that depends on the view (its size, a
    // zoom); used instead of picture when set.
    std::function<void(const Game& g, const nlohmann::json& in, nlohmann::json& out)> pictureView;
    // The leaderboard (games with Spec::score): how scores travel (deliveryTransport() in a
    // Basecamp module; none = no leaderboard) and where the board and the nickname are kept.
    std::function<std::unique_ptr<ScoreTransport>()> scoreTransport;
    // The rules scored games are played (and every score checked) under, when they differ from
    // defaultParams: newGame({"scored": true}) plays them. Bubble: endless mode, where the score is
    // the size you reach. Empty = defaultParams.
    nlohmann::json scoreParams;
    std::function<std::string()> dataDir;
    // Claiming a membership with a won game (RlnClaim in a Basecamp module; none = no claiming).
    std::function<std::unique_ptr<Claimer>()> claimer;
};

class Host {
public:
    explicit Host(HostConfig cfg);
    ~Host();

    nlohmann::json params() const;      // the defaults with the environment's overrides
    nlohmann::json scoreParams() const; // the rules scored games are played and checked under
    Pow pow() const;
    std::string beaconSource() const;

    // The module methods (each returns a JSON string, as module methods must).
    std::string snapshot();                                              // rules, params, pow, threads, current game
    std::string newGame(const std::string& optionsJson);                 // {"practice"?: bool, "scored"?: bool, "beacon"?: source}
    std::string frame(const std::string& gameId, const std::string& inputJson);
    std::string abandon(const std::string& gameId);
    std::string record(const std::string& gameId);
    std::string checkRecord(const std::string& seedHex, const std::string& recordJson);
    std::string produceAuth(const std::string& requestJson);             // the player's side of "gk-play"
    std::string verifyAuth(const std::string& requestJson);              // the gifter's side (this game, native)
    // The leaderboard: post this finished game's score (signed, with its record), the board
    // (top n, this player's best, its status), and the name scores are posted under.
    std::string postScore(const std::string& gameId);
    std::string leaderboard(int64_t top);
    std::string nickname();
    std::string setNickname(const std::string& name);
    // Claim an RLN membership with this checked win (through the gifter), and where that stands.
    std::string claim(const std::string& gameId);
    std::string claimStatus(const std::string& gameId);

    // Run f on the live game under its lock (for a game's own methods): f's object, or an error.
    std::string withGame(const std::string& gameId, const std::function<nlohmann::json(const Game&)>& f);

    // Name-based dispatch: the methods above plus the ones a game adds with on().
    using Method = std::function<std::string(const std::vector<std::string>& args)>;
    void on(const std::string& name, Method m);
    std::string call(const std::string& method, const std::vector<std::string>& args);

    std::shared_ptr<Session> live();     // the current game (or nullptr)
    unsigned threads() const { return threads_; }

private:
    std::shared_ptr<Session> current(const std::string& id);
    HostConfig cfg_;
    std::shared_ptr<Session> live_;
    std::mutex mu_;
    unsigned threads_ = 1;
    ClaimCaps caps_;
    std::map<std::string, Method> methods_;
    Board* board();                      // started on first use
    std::unique_ptr<Board> board_;
    std::mutex boardMu_;
    std::string nick_;
    bool nickLoaded_ = false;
    std::mutex claimMu_;
    std::map<std::string, std::unique_ptr<Claimer>> claims_;   // per game id
};

}
