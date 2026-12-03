#pragma once
// The claim a won game sends to the gifter (an auth vector of the RLN membership allocator,
// auth_type "gk-play"), and the gifter's check of it. See docs/game-sdk-plan.md.
//
// The seed:  seed = sha256("gk1/" game "/seed" || u64le beacon id || beacon hash || game pubkey)
// The game key is an Ed25519 key made at the game's start: it signs the claim, so a claim can't
// be re-aimed at another membership. The nullifier is the seed: one claim per game.
//
// The payload (binary; the allocator takes at most 4096 bytes per request, so a claim may be at
// most kMaxClaimBytes: about 15 minutes of play at human input rates):
//   "GKC1" | u8 len | game id | u16le rules version | u64le beacon id | pubkey(32)
//   | u16le record length | record (Record::toBin) | sig(64)
// sig = Ed25519 over the auth-vector binding digest
//   sha256("logos/auth/" domain "/" auth_type || action(32) || u8 len(aud) || aud || sha256(payload before sig))
//
// The gifter replays the record with the game's verifier (native for our own games, the
// allowlisted WASM for others), then checks the win's proofs of work with ITS OWN pow
// parameters, the beacon, the signature and the caps. A verifier can at most lie that a game
// was won; it can't skip the price.

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>
#include "beacon.h"
#include "pow.h"
#include "record.h"

namespace gk {

constexpr const char* kAuthType = "gk-play";
constexpr size_t kMaxClaimBytes = 3584;   // the rest of the 4096-byte request: identity, ids, envelope

std::string gameSeed(const std::string& game, const Beacon& b, const unsigned char pub[32]);

struct Claim {
    std::string game;
    int rulesVersion = 0;
    uint64_t beaconId = 0;
    unsigned char pub[32] = {0};
    std::vector<unsigned char> record;   // Record::toBin
    unsigned char sig[64] = {0};
};

std::vector<unsigned char> encodeClaim(const Claim& c, bool withSig);
bool decodeClaim(const std::vector<unsigned char>& bytes, Claim& out, std::string& why);

void bindingDigest(const std::string& domain, const std::string& authType, const unsigned char action[32],
                   const std::string& audience, const std::vector<unsigned char>& unsignedPayload, unsigned char out[32]);

// Signs a claim for this request (the player's produce_auth). sk: Ed25519 secret key (64).
std::vector<unsigned char> signClaim(Claim c, const unsigned char sk[64], const std::string& domain,
                                     const unsigned char action[32], const std::string& audience);

// One allowlist entry: a game the gifter pays for, and the price it asks.
struct Allowed {
    std::string game;
    int rulesVersion = 0;
    std::string verifierSha256;    // the WASM's hash (empty: a native verifier, our own games)
    nlohmann::json params;         // the rules' params the game must be played under ({} = defaults)
    Pow pow;                       // the gifter's price, not the game's
    int64_t minChunks = 1;         // the win must carry at least this many proofs
    int64_t minTicks = 0;          // and last at least this long
    int64_t perHour = 0, total = 0;   // caps (0 = none); enforced by the caller
    static bool fromJson(const nlohmann::json& j, Allowed& out, std::string& why);
};

// What a verifier (native or WASM) says about a record: {"ok", "reason", "ticks", "chunks", ...}
// and the digestions it saw (chunk, queued tick, state, nonce).
using Verifier = std::function<nlohmann::json(const std::string& seedHex, const nlohmann::json& params,
                                              const std::vector<unsigned char>& recordBin, std::vector<Digest>& digests)>;

// A native verifier from a game's rules (replay.h): what the WASM build computes, in-process.
Verifier nativeVerifier(const Spec& spec);

struct GifterConfig {
    std::vector<Allowed> games;
    int64_t maxBeaconAgeS = 3600;
    std::string audience;
    static bool fromJson(const nlohmann::json& j, GifterConfig& out, std::string& why);
};

// The allowlist's caps on accepted claims (perHour, total): the hard bound on what bots can
// take. apply() turns an accepting verdict into a refusal when a cap is reached, and counts it
// otherwise. In memory: a gifter restart forgets the counts (the allocator's nullifiers don't).
struct ClaimCaps {
    std::mutex m;
    std::map<std::string, std::vector<int64_t>> accepted;   // per game: when claims were accepted
    std::map<std::string, int64_t> total;
    nlohmann::json apply(nlohmann::json verdict, const GifterConfig& cfg, int64_t nowMs);
};

// verify_auth for one request ({"auth_type", "payload_hex", "domain", "action_hex"}) ->
// {"ok", "reason"?, "nullifier"?, "identity"?, "scheme"?, "game"?} or {"error"}.
// verifierFor: the verifier of an allowlisted game (nullptr = not available). Caps are the caller's.
nlohmann::json verifyClaim(const nlohmann::json& request, const GifterConfig& cfg,
                           const std::function<Verifier(const Allowed&)>& verifierFor,
                           const BeaconLookup& lookup, int64_t nowMs);

bool fromHex(std::string h, std::vector<unsigned char>& out);

}
