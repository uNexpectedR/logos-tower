#pragma once
// The leaderboard's transport in a Basecamp module: this Basecamp's Logos Delivery node
// (delivery_module, called by name; declare it and rln_module as optional dependencies so Basecamp
// loads them). Joins the node that runs, or creates one on logos.test, with RLN on when this
// Basecamp has an active membership. Without Delivery the leaderboard says so and stays offline.
// Needs the Logos SDK (logos_lp_client.h): list this file only in the module's build.
#include <memory>
#include <string>
#include "board.h"

namespace gk {
std::unique_ptr<ScoreTransport> deliveryTransport(const std::string& callerModule);
}
