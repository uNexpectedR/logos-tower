#pragma once
// Claiming an RLN membership with a won game, in a Basecamp module: asks this Basecamp's
// rln_module (by name; delivery_module 0.4 requires it, so it's there whenever Delivery is) to
// register a membership DELEGATED to a gifter: rln_module makes the identity (the secret stays
// in its keystore), the membership allocation client asks the gifter, and the gifter calls this
// module's produce_auth for the claim (auth vector "gk-play"). The membership then backs this
// Basecamp's Delivery node (on its next start).
// Needs the Logos SDK (logos_lp_client.h): list this file only in the module's build.
#include <memory>
#include <string>
#include <nlohmann/json.hpp>
#include "claimer.h"

namespace gk {

// logos.test's relay registry (devnet-0.4). In the header: a module with a leaderboard and no claims
// needs it without rln_claim.cpp.
constexpr const char* kLogosTestRegistry = "logos:testnet:e72240617cdefc92c4f7ec302bbc0127e74ea426ec5680fcea4ba3058071c834";
constexpr const char* kLogosRlnIdentifier = "5e269b6a19fce081f5808b13442dcbc3522197638dd38df5a28bc4e55236b977";   // Logos Delivery

// Where to claim: the registry Delivery uses, Delivery's RLN identifier, and the gifter.
struct ClaimTarget {
    std::string registryId;      // "logos:testnet:<config account hex>"
    std::string rlnIdentifier;   // the application's RLN identifier (hex)
    std::string gifterPeerId;    // the allocator's libp2p peer id
    std::string gifterAddr;      // and its multiaddr
    int rate = 100;              // messages per epoch (the registry's minimum is the cheapest)
    static ClaimTarget defaults();   // the logos.test relay registry, Delivery's identifier, gamekit's gifter
    static ClaimTarget fromEnv(const std::string& prefix);   // defaults, PREFIX_GIFTER_PEER / _ADDR / _REGISTRY overriding
};

// One claim at a time per game. start() returns at once; status() says where it is:
// {"state": "" | "asking" | "pending" | "active" | "failed", "message"?, "membership"?}
class RlnClaim : public Claimer {
public:
    RlnClaim(std::string callerModule, ClaimTarget target);
    ~RlnClaim();
    bool start(const std::string& gameId, std::string& why) override;
    nlohmann::json status() override;
private:
    struct Impl;
    std::shared_ptr<Impl> d;
};

}
