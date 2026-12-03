#pragma once
// The full check of a played game: replay the record under the rules (record.h), then check
// proofs of work (pow.h). Used by the player's core before it claims or posts a score.
#include <string>
#include <vector>
#include <nlohmann/json.hpp>
#include "pow.h"
#include "record.h"

namespace gk {

// The proofs a win holds: for chunk 0..goal-1, the last digestion of that chunk (a death keeps
// the first chunks with their proofs, the rest are earned again). Empty if any is missing.
std::vector<Digest> finalProofs(const std::vector<Digest>& all, int64_t goalChunks);

// {"ok", "reason", ...replay's fields}. allProofs: check every digestion (the core's own check);
// otherwise only the win's final proofs (what the gifter pays for).
nlohmann::json checkGame(const Spec& spec, const std::string& seedHex, const nlohmann::json& params, const Pow& pow,
                         const Record& rec, bool allowUnfinished, bool allProofs);

}
