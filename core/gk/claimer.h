#pragma once
// How a won game claims its RLN membership (rln_claim.h in a Basecamp module; a fake in tests).
#include <string>
#include <nlohmann/json.hpp>

namespace gk {
struct Claimer {
    virtual ~Claimer() = default;
    // Start claiming with this game (returns at once), or false + why.
    virtual bool start(const std::string& gameId, std::string& why) = 0;
    // {"state": "" | "asking" | "pending" | "active" | "failed", "message"?, "membership"?}
    virtual nlohmann::json status() = 0;
};
}
