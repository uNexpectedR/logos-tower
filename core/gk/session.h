#pragma once
// A live game in a player's core: the game key and beacon seed, the game loop at the rules'
// tick rate, the record, and the digestion workers that find each chunk's proof of work.
// The game runs only while the view keeps asking for frames (touch()); it pauses otherwise,
// and so does digestion (or pausing would grow you without the clock moving).
//
// After the game ends, the session checks it the way the gifter will (replay + proofs).
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <nlohmann/json.hpp>
#include "beacon.h"
#include "game.h"
#include "pow.h"
#include "record.h"

namespace gk {

struct SessionOptions {
    Spec spec;
    nlohmann::json params = nlohmann::json::object();
    Pow pow;
    unsigned threads = 1;
    int64_t pauseAfterMs = 400;
    std::string beacon;          // the beacon source (beacon.h); "" = practice (playable, not claimable)
    bool allowUnfinished = false;   // endless/score games: any ending is checked
};

class Session {
public:
    // Makes the key, reads the beacon (blocking, up to ~8 s) and starts the threads.
    static std::shared_ptr<Session> start(const SessionOptions& o, std::string& why);
    ~Session();

    const std::string& id() const { return id_; }
    const std::string& seedHex() const { return seedHex_; }
    bool claimable() const { return claimable_; }
    const std::string& practiceWhy() const { return practiceWhy_; }
    const Beacon& beacon() const { return beacon_; }
    const Limits& limits() const { return limits_; }
    const SessionOptions& options() const { return o_; }

    // The view is alive: keep running, with this input (-1 = keep the last).
    void touch(int input);
    // Read the game under the lock (for drawing).
    void read(const std::function<void(const Game&)>& f);
    // {"tick", "over", "won", "why", "proofs": {found, need, queued, hashRate}, "check": {state, result}, "claimable"}
    nlohmann::json status();
    // {"game", "seed", "params", "pow", "record", "claimable", "beacon", "gameKey"}
    nlohmann::json recordJson();
    // The signed claim payload for a won, checked game, or empty + why.
    std::vector<unsigned char> claimPayload(const std::string& domain, const unsigned char action[32],
                                            const std::string& audience, std::string& why);
    // The signed score message for this finished, checked game (score.h), or null + why.
    nlohmann::json scoreMessage(const std::string& name, int64_t whenMs, std::string& why);
    void stop();

private:
    Session() = default;
    struct Job { int64_t chunk; Queued q; uint32_t next = 0; bool done = false; uint32_t nonce = 0; };
    void digest();
    void syncJobsLocked();
    void tickLocked();
    void run();

    SessionOptions o_;
    Limits limits_;
    std::string id_, seedHex_, practiceWhy_;
    unsigned char seed_[32] = {0};
    bool claimable_ = false;
    Beacon beacon_;
    unsigned char pk_[32] = {0};
    unsigned char sk_[64] = {0};
    std::unique_ptr<Game> game_;
    Record rec_;

    std::mutex m_;
    std::condition_variable cv_;
    int input_ = -1;
    int64_t lastTouchMs_ = 0;
    std::vector<Job> jobs_;
    std::string checkState_;
    nlohmann::json checkResult_;
    int64_t rateMs_ = 0;
    uint64_t rateHashes_ = 0;
    double rate_ = 0;
    std::atomic<bool> stop_{false};
    std::atomic<uint64_t> hashes_{0};
    std::vector<std::thread> workers_;
    std::thread loop_;
};

int64_t monoMs();

}
