#include "logos_tower_core_impl.h"
#include "delivery_scores.h"
#include "rln_claim.h"
#include "tower_host.h"

struct LogosTowerCorePrivate { std::unique_ptr<gk::Host> host; };

LogosTowerCoreImpl::LogosTowerCoreImpl() : d(new LogosTowerCorePrivate) {
    d->host = tower::makeHost([this] { return instancePersistencePath(); }, [] { return gk::deliveryTransport("logos_tower_core"); },
                              [] { return std::make_unique<gk::RlnClaim>("logos_tower_core", gk::ClaimTarget::fromEnv("TOWER")); });
}
LogosTowerCoreImpl::~LogosTowerCoreImpl() { delete d; }

std::string LogosTowerCoreImpl::snapshot() { return d->host->snapshot(); }
std::string LogosTowerCoreImpl::newGame(const std::string& optionsJson) { return d->host->newGame(optionsJson); }
std::string LogosTowerCoreImpl::frame(const std::string& gameId, const std::string& inputJson) { return d->host->frame(gameId, inputJson); }
std::string LogosTowerCoreImpl::abandon(const std::string& gameId) { return d->host->abandon(gameId); }
std::string LogosTowerCoreImpl::record(const std::string& gameId) { return d->host->record(gameId); }
std::string LogosTowerCoreImpl::checkRecord(const std::string& seedHex, const std::string& recordJson) { return d->host->checkRecord(seedHex, recordJson); }
std::string LogosTowerCoreImpl::postScore(const std::string& gameId) { return d->host->postScore(gameId); }
std::string LogosTowerCoreImpl::leaderboard() { return d->host->leaderboard(10); }
std::string LogosTowerCoreImpl::nickname() { return d->host->nickname(); }
std::string LogosTowerCoreImpl::setNickname(const std::string& name) { return d->host->setNickname(name); }
std::string LogosTowerCoreImpl::produce_auth(const std::string& requestJson) { return d->host->produceAuth(requestJson); }
std::string LogosTowerCoreImpl::verify_auth(const std::string& requestJson) { return d->host->verifyAuth(requestJson); }
std::string LogosTowerCoreImpl::claim(const std::string& gameId) { return d->host->claim(gameId); }
std::string LogosTowerCoreImpl::claimStatus(const std::string& gameId) { return d->host->claimStatus(gameId); }
