#pragma once
// Scores, posted on Logos Delivery and checked by every copy of the game that receives one.
//
// A score message carries everything a stranger needs to check it without trusting the sender:
// the beacon block the game was seeded from, the game's own Ed25519 key, the whole record
// (Record::toBin, base64), the player's name, and a signature over all of it. A receiver rebuilds
// the seed from the block and the key, replays the record under the game's default rules with
// every proof of work, and lists the score only if the replay ends at exactly that score. The
// block is looked up on the chain, so a seed can't be made up either.
//
// What it can't prove: that a person played (a good bot makes valid records too). Sending on
// Delivery needs an RLN proof, so posting is rate-limited per membership, and anonymous.
//
//   {"t": "gk-score", "v": 1, "game", "rules", "beacon": {"id", "hash", "ts"}, "pub", "score",
//    "ticks", "when", "name", "rec": base64, "sig"}
//   sig = Ed25519 over sha256("gk1/" game "/score" || u64 rules || beacon id, hash, ts || pub
//                             || score, ticks, when (i64le) || sha256(rec) || u8 len(name) || name)
#include <cstdint>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>
#include "beacon.h"
#include "game.h"
#include "pow.h"
#include "record.h"
#include "claim.h"

namespace gk {

constexpr size_t kNameMaxChars = 24;
constexpr size_t kScoreMaxBytes = 120 * 1024;   // a message, base64 included (Delivery caps ~150 KiB)

// The Delivery content topic a game's scores go on.
std::string scoreTopic(const std::string& game);

// A player's name as it may be posted: valid UTF-8, no control characters or bidi overrides,
// spaces squashed, at most kNameMaxChars characters. A nickname, not an identity.
std::string cleanName(const std::string& raw);
// The same cleaning for any text, cut to maxChars characters.
std::string cleanText(const std::string& raw, size_t maxChars);

std::string toBase64(const std::vector<unsigned char>& b);
bool fromBase64(const std::string& s, std::vector<unsigned char>& out);

// The score of a finished game under the spec (replays it): {"ok", "reason", "score", "ticks"}.
nlohmann::json scoreOf(const Spec& spec, const std::string& seedHex, const nlohmann::json& params, const Record& rec);

// A signed score message. sk: the game key (Ed25519, 64 bytes).
nlohmann::json makeScore(const Spec& spec, const Beacon& beacon, const unsigned char pk[32], const unsigned char sk[64],
                         const Record& rec, int64_t score, int64_t ticks, int64_t whenMs, const std::string& name);

// Checks a received score message against the game's default params and default proof of work:
// {"ok", "reason", "score", "ticks", "when", "name", "id", "block"} (id: the game, stable across
// re-posts); "retry": true when the block couldn't be looked up (a later copy may pass).
nlohmann::json verifyScore(const Spec& spec, const nlohmann::json& params, const Pow& pow, const nlohmann::json& msg,
                           const BeaconLookup& lookup);

// The same check without the game's code: its verifier (a WASM one, claim.h Verifier) replays the
// record and reports the score; the proofs of work are checked here. For a leaderboard of many
// games (the Arcade).
nlohmann::json verifyScoreWith(const std::string& game, int rulesVersion, const Verifier& verifier, const nlohmann::json& params,
                               const Pow& pow, const nlohmann::json& msg, const BeaconLookup& lookup);

}
