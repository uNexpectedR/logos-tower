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

private:
    LogosTowerCorePrivate* d;
};
