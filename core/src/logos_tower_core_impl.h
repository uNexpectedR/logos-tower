#pragma once

#include <string>
#include "logos_module_context.h"

struct LogosTowerCorePrivate;

/**
 * LogosTowerCoreImpl — Logos Tower on gamekit.
 *
 * The view only draws and steers. This module runs the rules, records the run, proves each landing
 * with proof of work, checks a finished run by replaying it, and keeps the leaderboard (every score
 * is replayed before it is listed).
 */
class LogosTowerCoreImpl : public LogosModuleContext
{
public:
    LogosTowerCoreImpl();
    ~LogosTowerCoreImpl() override;

    std::string snapshot();
    std::string newGame(const std::string& optionsJson);
    std::string frame(const std::string& gameId, const std::string& inputJson);
    std::string abandon(const std::string& gameId);
    std::string record(const std::string& gameId);
    std::string checkRecord(const std::string& seedHex, const std::string& recordJson);
    std::string postScore(const std::string& gameId);
    std::string leaderboard();
    std::string nickname();
    std::string setNickname(const std::string& name);

    // The gifter calls these. produce_auth signs this climb's claim; verify_auth checks one.
    std::string produce_auth(const std::string& requestJson);
    std::string verify_auth(const std::string& requestJson);

    // Claim an RLN membership with this checked win, the same methods as the other gamekit games.
    // -> {"ok", "state": "asking" | "pending" | "active" | "failed", "message"?}
    std::string claim(const std::string& gameId);
    // -> {"ok", "available", "state", "message"?, "membership"?}
    std::string claimStatus(const std::string& gameId);

private:
    LogosTowerCorePrivate* d;
};
