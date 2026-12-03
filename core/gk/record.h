#pragma once
// The record of a game (the input changes and the digestions, tick by tick) and its replay.
// No libsodium and no I/O: the WASM verifier is built from this plus the game's rules.

#include <cstdint>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include <functional>
#include <nlohmann/json.hpp>
#include "game.h"

namespace gk {

struct Record {
    std::vector<std::pair<int64_t, int>> inputs;                    // (tick, input), changes only
    std::vector<std::tuple<int64_t, int64_t, uint32_t>> digests;    // (tick, chunk, nonce)
    int64_t end = 0;
    int lastInput = -2;
    void add(int64_t tick, int input, const std::vector<std::pair<int64_t, uint32_t>>& digested);
    // {"game", "v", "seed", "inputs": [[t, in]...], "digests": [[t, chunk, nonce]...], "end"}
    nlohmann::json toJson(const Spec& spec, const std::string& seedHex) const;
    static bool fromJson(const Spec& spec, const nlohmann::json& j, Record& out, std::string& why);
    // Compact binary (varints, deltas): for scores and claims that carry the whole game.
    std::vector<unsigned char> toBin() const;
    static bool fromBin(const std::vector<unsigned char>& b, Record& out, std::string& why);
};

// One digestion the record claims, with what the game queued it as: the gifter (or the core)
// checks its proof of work as digestOk(seed, chunk, tick, state, nonce).
struct Digest { int64_t chunk; int64_t tick; uint32_t state; uint32_t nonce; };

// Replays a record under the rules: {"ok", "reason", "ticks", "won", "over", "why", "chunks",
// "hash", "summary"}. A win is required unless allowUnfinished (endless/score games).
// digests (if given) gets every digestion in record order with its queued tick and state.
// Proofs of work are NOT checked here. each (if given) sees the game before every tick and at the
// end: for traces that find where two builds of the rules part ways.
nlohmann::json replay(const Spec& spec, const std::string& seedHex, const nlohmann::json& params, const Record& rec,
                      bool allowUnfinished, std::vector<Digest>* digests,
                      const std::function<void(const Game&)>& each = nullptr);

}
