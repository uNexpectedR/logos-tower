#pragma once
// gamekit: what a game gives the SDK. A game is its rules: a deterministic step function over
// integers, seeded from the game seed, that turns the player's inputs into a state, and that
// queues "chunks" of earned work which only count once their proof of work arrives.
//
// The SDK does the rest: the game key and beacon seed, the digestion workers, the record, the
// replay check, the claim and its verification. The same rules source builds natively (play)
// and to wasm32 (the gifter's verifier), so it must not read clocks, files, threads or floats.
//
// Chunk numbering: the chunks digested in the current life are 0..chunks()-1; the stomach's
// queue() holds the next ones, chunk = chunks() + i. A digestion arrives as a chunk number in
// step(), and must be queue()[0]'s chunk (the stomach empties in order).

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace gk {

// A chunk waiting for its proof: bound to the tick it was earned at and the game state then,
// so no proof can be searched for before the work exists.
struct Queued { int64_t tick; uint32_t hash; };

// xoshiro128**, seeded from the first 32 hex digits of the seed.
struct Rng {
    uint32_t s[4] = {1, 2, 3, 4};
    void seed(const std::string& seedHex);
    uint32_t next();
    int64_t below(int64_t n) { return n <= 1 ? 0 : (int64_t)(next() % (uint32_t)n); }
};

// 64 hex digits -> 32 bytes. No libsodium, so the WASM verifier can use it.
bool hex32(const std::string& hex, unsigned char out[32]);
std::string toHex(const unsigned char* p, size_t n);

class Game {
public:
    virtual ~Game() = default;
    // One tick. input: the game's own encoding (>= 0), or -1 = keep the last one. digests: the
    // chunk numbers whose proofs arrive at this tick. Returns "" or why the step is invalid.
    virtual std::string step(int input, const std::vector<int64_t>& digests) = 0;
    virtual int64_t tick() const = 0;
    virtual bool over() const = 0;
    virtual bool won() const = 0;
    virtual std::string why() const = 0;                 // why it is over ("" while playing)
    virtual int64_t chunks() const = 0;                  // digested in this life
    virtual const std::vector<Queued>& queue() const = 0;  // waiting for proofs, in order
    virtual uint32_t stateHash32() const = 0;
    virtual nlohmann::json summary() const = 0;          // what a finished game shows (score, deaths, ...)
};

// Rules a game is played (and checked) under. Each game parses its own; these fields every
// game has, because the SDK and the gifter use them.
struct Limits {
    int64_t goalChunks = 0;   // the chunks a win needs (the claim carries exactly this many proofs)
    int64_t minTicks = 0;     // a win before this is refused
    int64_t maxTicks = 0;     // the game ends here
    int tickHz = 30;
};

struct Spec {
    std::string id;           // [a-z0-9-], 1..32: the game's name in seeds, proofs, claims and the allowlist
    int rulesVersion = 1;     // a record names the version it was played under
    // A game for this seed (64 hex) and params (the game's own JSON; {} = its defaults), or
    // nullptr + why. limits gets the params' goal/minTicks/maxTicks.
    std::function<std::unique_ptr<Game>(const std::string& seedHex, const nlohmann::json& params, Limits& limits, std::string& why)> make;

    // Scores (optional; leave score empty for a game without a leaderboard). score() says whether
    // a finished game has a score and what it is (a time in ticks, points, a level reached...);
    // the leaderboard ranks by it, lowest first if lowerIsBetter. scoreUnit tells a view how to
    // show it: "ticks" (a time: shown in seconds), or any word ("points", "m").
    std::function<bool(const Game& g, int64_t& score)> score;
    bool lowerIsBetter = false;
    std::string scoreUnit = "points";
};

}
