#pragma once
// The game's beacon: public randomness that didn't exist before the game, so no game can be
// played (or its proofs computed) in advance. The beacon source is a string:
//
//   "drand:URL[,URL...]"  a drand chain over its HTTP API, e.g. quicknet (a round every 3 s):
//                         drand:https://api.drand.sh/52db9ba7…e971. id = the round, hash = its
//                         randomness (checked to be sha256 of the round's signature), ts = the
//                         round's time (genesis + (round - 1) * period). The URLs are mirrors.
//   "https://…"           a LEZ sequencer's JSON-RPC (getLastBlockId, getBlock): id = the block,
//                         hash = its hash, ts = its timestamp. getBlock returns the block
//                         borsh-encoded in base64; its header starts with u64le block_id,
//                         prev_block_hash(32), hash(32), u64le timestamp (ms).
//
// The gifter checks a claim's beacon against its own source: player and gifter must agree on it.
#include <cstdint>
#include <functional>
#include <string>

namespace gk {

struct Beacon {
    uint64_t id = 0;
    unsigned char hash[32] = {0};
    int64_t tsMs = 0;
};

// drand quicknet on its public mirrors: what games use unless told otherwise.
extern const char* const kDefaultBeacon;

// The newest beacon. false + why on failure.
bool latestBeacon(const std::string& source, Beacon& out, std::string& why);
// Beacon `id`. unreachable = the source failed (vs. the beacon is unknown). Cached per source and id.
bool beaconById(const std::string& source, uint64_t id, Beacon& out, std::string& why, bool& unreachable);

using BeaconLookup = std::function<bool(uint64_t id, Beacon& out, std::string& why, bool& unreachable)>;

}
