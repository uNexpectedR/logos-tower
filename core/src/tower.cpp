#include "tower.h"
#include <algorithm>

using nlohmann::json;

namespace tower {

namespace {

// Quarter-wave sin*256 for phase 0..64 (0..90°). Full turn via symmetry.
constexpr int16_t kSinQ[65] = {
    0, 6, 13, 19, 25, 31, 37, 44, 50, 56, 62, 68, 74, 80, 86, 92,
    98, 103, 109, 115, 120, 126, 131, 136, 142, 147, 152, 157, 162, 167, 171, 176,
    180, 185, 189, 193, 197, 201, 205, 208, 212, 215, 219, 222, 225, 228, 231, 233,
    236, 238, 240, 242, 244, 246, 247, 249, 250, 251, 252, 253, 254, 254, 255, 255, 256
};

int64_t iabs(int64_t v) { return v < 0 ? -v : v; }

int64_t isqrt(int64_t n) {
    if (n <= 0) return 0;
    int64_t x = n, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + n / x) / 2; }
    return x;
}

}

int64_t isin256(int64_t phase) {
    phase &= 255;
    if (phase <= 64) return kSinQ[phase];
    if (phase <= 128) return kSinQ[128 - phase];
    if (phase <= 192) return -kSinQ[phase - 128];
    return -kSinQ[256 - phase];
}

Params Params::endlessDefaults() {
    Params p;
    p.endless = true;
    p.goalLandings = 0;
    p.minTicks = 0;
    p.maxTicks = 20 * 60 * kTickHz;
    return p;
}

json Params::toJson() const {
    return {{"endless", endless}, {"goalLandings", goalLandings}, {"minTicks", minTicks}, {"maxTicks", maxTicks}};
}

bool Params::fromJson(const json& j, Params& o) {
    if (!j.is_object()) return false;
    if (j.contains("endless") && !j["endless"].is_boolean()) return false;
    o.endless = j.value("endless", false);
    auto get = [&](const char* k, int64_t& v, int64_t lo, int64_t hi) {
        if (!j.contains(k)) return true;
        if (!j[k].is_number_integer()) return false;
        v = j[k].get<int64_t>();
        return v >= lo && v <= hi;
    };
    if (o.endless) {
        o.goalLandings = 0;
        o.minTicks = 0;
        o.maxTicks = 20 * 60 * kTickHz;
    }
    return get("goalLandings", o.goalLandings, 0, 64)
        && get("minTicks", o.minTicks, 0, 1000000)
        && get("maxTicks", o.maxTicks, 1, 1000000);
}

Game::Game(const std::string& seedHex, const Params& params) : p(params) {
    rng.seed(seedHex);
    resetWorld();
    playing = true;
    vy = kJumpV;  // opening hop, like the QML startGame
}

int64_t Game::maxJumpHeightFrom(int64_t vJump) const {
    // (vJump^2) / (2*g); vJump negative
    const int64_t u = -vJump;
    return (u * u) / (2 * kGravity);
}

int64_t Game::edgeJumpV(int64_t comboBonus) const {
    const int64_t c = std::min<int64_t>(12, std::max<int64_t>(0, comboBonus));
    return edgeJumpV0() - c * (16 * kU) / 100;  // -0.16 per combo
}

int64_t Game::cruiseSpeed() const {
    // s = (moveA * friction) / (1 - friction)
    const int64_t num = kMoveA * kFrictionNum;
    const int64_t den = std::max<int64_t>(1, kFrictionDen - kFrictionNum);
    const int64_t s = num / den;
    return std::min(kMaxVx, s);
}

int64_t Game::airTimeForGap(int64_t gapY, int64_t vJump) const {
    const int64_t u0 = -vJump;
    const int64_t peak = maxJumpHeightFrom(vJump);
    const int64_t dy = std::max<int64_t>(0, std::min(gapY, peak * 96 / 100));
    const int64_t tPeak = u0 / kGravity;
    const int64_t tFall = isqrt(2 * std::max<int64_t>(0, peak - dy) / kGravity);
    return std::max<int64_t>(10, tPeak + tFall);
}

int64_t Game::maxHorizTravel(int64_t gapY, int64_t vJump) const {
    return cruiseSpeed() * airTimeForGap(gapY, vJump) * kHorizBudgetFrac / 100;
}

int64_t Game::horizClearance(int64_t prevX, int64_t prevW, int64_t nextX, int64_t nextW) const {
    const int64_t pL = prevX;
    const int64_t pR = prevX + std::max<int64_t>(0, prevW - kPlayerSize);
    const int64_t nL = nextX;
    const int64_t nR = nextX + std::max<int64_t>(0, nextW - kPlayerSize);
    if (pR >= nL && pL <= nR) return 0;
    if (nL > pR) return nL - pR;
    return pL - nR;
}

int64_t Game::difficultyFromHeight(int64_t floors) const {
    if (floors < 20) return std::min<int64_t>(12, floors * 100 / 160);
    return std::min<int64_t>(100, 12 + (floors - 20) * 100 / 340);
}

void Game::clampPlatformInLane(int64_t& x, int64_t& w) const {
    const int64_t L = laneLeft(), R = laneRight();
    if (w > laneWidth()) w = laneWidth();
    if (x < L) x = L;
    if (x + w > R) x = R - w;
}

int64_t Game::platformSurfaceX(const Platform& p) const {
    if (p.kind == kMoving) {
        // Original: baseX + sin(phase + frame*speed) * amp
        // speed was ~0.028.. rad/frame → ~1.14 phase units of 256 per tick at 0.028*256/(2π)≈1.14
        // We store speed already as phase-steps/tick and phase as 0..255.
        const int64_t ph = (p.phase + runFrames * p.speed) & 255;
        return p.baseX + isin256(ph) * p.amp / 256;
    }
    return p.x;
}

void Game::syncMovingPlatforms() {
    for (Platform& p : platforms) {
        if (p.kind == kMoving) p.x = platformSurfaceX(p);
    }
}

int Game::pickKind(int64_t diff, int64_t index, bool stretch) {
    const int64_t r = rnd(100);
    if (index < 6 || diff < 22) {
        if (r < 8 && diff > 12) return kNarrow;
        return kNormal;
    }
    if (stretch) {
        if (r < 16) return kNarrow;
        if (r < 28) return kSpring;
        if (r < 38) return kIce;
        return kNormal;
    }
    if (r < 6 + diff * 12 / 100) return kMoving;
    if (r < 12 + diff * 10 / 100) return kCrumb;
    if (r < 22 + diff * 12 / 100) return kIce;
    if (r < 30 + diff * 10 / 100) return kSpring;
    if (r < 42 + diff * 18 / 100) return kNarrow;
    return kNormal;
}

void Game::makePlatform(Platform& out, int64_t x, int64_t y, int64_t w, int kind, int64_t amp, int64_t speed, int64_t phase) {
    out = {};
    out.x = x; out.y = y; out.w = w; out.kind = kind;
    out.baseX = x; out.phase = phase & 255; out.amp = amp; out.speed = speed; out.alive = true;
}

void Game::resetWorld() {
    px = kW / 2 - kPlayerSize / 2;
    py = kH - std::max(160 * kU, kH * 22 / 100);
    startPy = py;
    vx = 0; vy = 0; cam = 0;
    maxHeight = 0; maxHeightU = 0;
    runFrames = 0; iceFrames = 0; combo = 0; bestCombo = 0;
    shoutFrames = 0; shoutCode = 0;
    platforms.clear();
    int64_t groundW = std::min(laneWidth() * 50 / 100, 220 * kU);
    int64_t gx = kW / 2 - groundW / 2;
    clampPlatformInLane(gx, groundW);
    Platform ground;
    makePlatform(ground, gx, kH - std::max(48 * kU, kH * 8 / 100), groundW, kNormal, 0, 0, 0);
    platforms.push_back(ground);
    Platform prev = platforms[0];
    for (int64_t i = 0; i < 22; i++) {
        const int64_t d = std::min<int64_t>(55, 4 + i * 18 / 10);  // 0.04 + i*0.018 → percent
        Platform next = nextReachablePlatform(prev, d, i);
        platforms.push_back(next);
        prev = next;
    }
}

Platform Game::nextReachablePlatform(const Platform& prev, int64_t diff, int64_t index) {
    const int64_t stretchChance = std::max<int64_t>(0, diff - 15) * 55 / 100;
    const bool stretch = rnd(100) < stretchChance;
    const int64_t vJump = stretch ? edgeJumpV0() : kJumpV;
    const int64_t peak = maxJumpHeightFrom(vJump);
    const int64_t peakFrac = stretch ? kGapPeakFracEdge : kGapPeakFracBase;
    int64_t maxGapY = peak * (stretch ? peakFrac : (55 + 23 * diff / 100)) / 100;
    int64_t minGapY = peak * (stretch ? (48 + 10 * diff / 100) : (28 + 14 * diff / 100)) / 100;
    if (minGapY > maxGapY - 12 * kU) minGapY = maxGapY - 12 * kU;

    int kind = pickKind(diff, index, stretch);
    Platform placed;
    bool have = false;
    int64_t gapY = minGapY;
    int64_t w = 80 * kU;

    for (int attempt = 0; attempt < 14; attempt++) {
        const int64_t span = std::max<int64_t>(1, maxGapY - minGapY);
        gapY = minGapY + rnd(span);
        if (stretch) {
            const int64_t a = rnd(45);
            gapY = minGapY + (55 + a) * span / 100;
        }
        const int64_t budget = maxHorizTravel(gapY, vJump);
        const int64_t wideBonus = std::max<int64_t>(0, 22 - diff) * laneWidth() / 100;
        if (kind == kNarrow) {
            w = std::max(48 * kU, laneWidth() * (10 - 2 * diff / 100) / 100) + rnd(std::max(8 * kU, laneWidth() * 4 / 100));
        } else if (kind == kSpring) {
            w = std::max(64 * kU, laneWidth() * (14 - 2 * diff / 100) / 100) + rnd(std::max(10 * kU, laneWidth() * 6 / 100)) + wideBonus * 35 / 100;
        } else {
            w = std::max(70 * kU, laneWidth() * (16 - 4 * diff / 100) / 100) + rnd(std::max(12 * kU, laneWidth() * 9 / 100)) + wideBonus;
        }
        const int64_t side = rnd(2) == 0 ? -1 : 1;
        const int64_t targetClear = budget * ((18 + 20 * diff / 100) + rnd(35 + 20 * diff / 100)) / 100;
        const int64_t prevCx = prev.x + prev.w / 2;
        int64_t cx = prevCx + side * (targetClear + w / 2);
        int64_t candX = cx - w / 2;
        int64_t candW = w;
        clampPlatformInLane(candX, candW);
        int64_t clear = horizClearance(prev.x, prev.w, candX, candW);

        int64_t amp = 0, speed = 0, phase = rnd(256);
        int useKind = kind;
        if (useKind == kMoving) {
            const int64_t slack = std::max<int64_t>(0, budget - clear);
            amp = std::min(14 * kU + diff * kU / 10, slack * 45 / 100);
            const int64_t maxAmp = std::max<int64_t>(0, std::min(candX - laneLeft(), laneRight() - (candX + candW)));
            amp = std::min(amp, maxAmp);
            if (amp < 6 * kU) {
                useKind = kNormal; amp = 0;
            } else {
                // Original speed 0.028 + rand*0.03 + diff*0.015 rad/frame
                // → phase/tick ≈ rad * 256 / (2π) ≈ rad * 40.7
                const int64_t spd = 1 + rnd(2) + diff / 50;  // ~1..3
                speed = std::max<int64_t>(1, spd);
                const int64_t leftX = candX - amp, rightX = candX + amp;
                const int64_t cL = horizClearance(prev.x, prev.w, leftX, candW);
                const int64_t cR = horizClearance(prev.x, prev.w, rightX, candW);
                if (std::max(cL, cR) > budget) {
                    amp = 0; useKind = kNormal; speed = 0;
                } else {
                    clear = std::max(cL, cR);
                }
            }
        }

        if (gapY <= peak * 92 / 100 && clear <= budget) {
            makePlatform(placed, candX, prev.y - gapY, candW, useKind, amp, speed, phase);
            have = true;
            break;
        }
    }

    if (!have) {
        gapY = maxJumpHeightFrom(kJumpV) * 48 / 100;
        w = std::max(72 * kU, laneWidth() * 16 / 100);
        int64_t safeCx = prev.x + prev.w / 2;
        int64_t sx = safeCx - w / 2;
        clampPlatformInLane(sx, w);
        if (horizClearance(prev.x, prev.w, sx, w) > maxHorizTravel(gapY, kJumpV)) {
            sx = prev.x + (prev.w - w) / 2;
            clampPlatformInLane(sx, w);
        }
        makePlatform(placed, sx, prev.y - gapY, w, kNormal, 0, 0, 0);
    }
    return placed;
}

void Game::scrollWorld(int64_t amount) {
    if (amount <= 0) return;
    py += amount;
    for (Platform& p : platforms) p.y += amount;
    cam -= amount;
}

int64_t Game::altitudePx() const {
    return (-cam) + (startPy - py);
}

void Game::noteHeight() {
    const int64_t a = altitudePx();
    if (a > maxHeightU) maxHeightU = a;
    maxHeight = maxHeightU / (10 * kU);
    const bool all = !p.endless || (int64_t)queueFloors_.size() < kMaxOwed;
    counted = std::max(counted, all ? maxHeight : queueFloors_[kMaxOwed - 1]);
}

void Game::followPlayerUp() {
    const int64_t followLine = kH * 30 / 100;
    if (py < followLine) scrollWorld(followLine - py);
    const int64_t topLimit = std::max(28 * kU, kH * 6 / 100);
    if (py < topLimit) scrollWorld(topLimit - py);
}

int64_t Game::floorRiseSpeed() const {
    // The membership climb is done once its last landing is made: hold the floor for the
    // proofs still due and the clock, so a slow computer doesn't make the climb harder.
    if (!p.endless && p.goalLandings > 0 && chunks_ + (int64_t)queue_.size() >= p.goalLandings) return 0;
    const int64_t d = difficultyFromHeight(maxHeight);  // 0..100
    const int64_t t = std::min<int64_t>(100, std::max<int64_t>(0, (runFrames - 60 * 10) * 100 / (60 * 100)));
    // Open ~0.20–0.35, mid ~1.3–2.0, late cap ~3.7 (in px/tick)
    const int64_t rise = 20 * kU / 100 + d * 185 * kU / 10000 + t * 115 * kU / 10000 + maxHeight * kU / 480;
    return std::min(37 * kU / 10, rise);
}

Platform* Game::highestPlatform() {
    Platform* best = nullptr;
    for (Platform& p : platforms) {
        if (!p.alive) continue;
        if (!best || p.y < best->y) best = &p;
    }
    return best;
}

void Game::flashShout(int code) {
    if (!code) return;
    shoutCode = code;
    shoutFrames = 48;
}

int64_t Game::platformFloor(const Platform& plat) const {
    const int64_t alt = -cam + (startPy - plat.y + kPlayerSize);
    if (alt <= 0) return 0;
    return alt / (10 * kU);
}

void Game::end(const std::string& w) {
    over_ = true;
    why_ = w;
    playing = false;
    vx = 0;
}

void Game::bounceLaneWalls() {
    const int64_t L = laneLeft(), R = laneRight();
    bool bounced = false;
    if (px < L) {
        px = L;
        if (vx < 0) vx = -vx * kWallRestitutionNum / 100;
        if (vx < (25 * kU) / 10) vx = (25 * kU) / 10;
        bounced = true;
    } else if (px + kPlayerSize > R) {
        px = R - kPlayerSize;
        if (vx > 0) vx = -vx * kWallRestitutionNum / 100;
        if (vx > -(25 * kU) / 10) vx = -(25 * kU) / 10;
        bounced = true;
    }
    if (bounced && vy > -2 * kU && iabs(vx) > 4 * kU) vy -= (11 * kU) / 10;
}

bool Game::isEdgeLand(const Platform& p, int64_t surfX) const {
    const int64_t feetCx = px + kPlayerSize / 2;
    const int64_t zone = std::max(10 * kU, p.w * kEdgeZoneFracNum / 100);
    const bool onLeft = feetCx <= surfX + zone;
    const bool onRight = feetCx >= surfX + p.w - zone;
    if (!onLeft && !onRight) return false;
    if (onLeft && vx <= -2 * kU) return true;
    if (onRight && vx >= 2 * kU) return true;
    return iabs(vx) >= (72 * kU) / 10 && (onLeft || onRight);
}

bool Game::tryLand() {
    if (vy <= 0) return false;
    const int64_t feet = py + kPlayerSize;
    const int64_t prevFeet = feet - vy;
    for (Platform& p : platforms) {
        if (!p.alive) continue;
        int64_t surfX = (p.kind == kMoving) ? platformSurfaceX(p) : p.x;
        if (p.kind == kMoving) p.x = surfX;
        if (prevFeet <= p.y + kLandSlopY && feet >= p.y
                && px + kPlayerSize > surfX - kLandSlopX
                && px < surfX + p.w + kLandSlopX) {
            py = p.y - kPlayerSize;
            const bool edged = isEdgeLand(p, surfX);
            combo += edged ? 2 : 1;
            if (combo > bestCombo) bestCombo = combo;

            int64_t jump = kJumpV;
            if (p.kind == kSpring)
                jump = kJumpV + kSpringJumpExtra - std::min<int64_t>(5, combo) * kU / 10;
            else if (edged)
                jump = edgeJumpV(combo);
            else if (combo >= 6)
                jump = kJumpV - std::min<int64_t>(2 * kU, (combo - 5) * 18 * kU / 100);

            if (edged) {
                const int64_t boost = 112 + std::min<int64_t>(220, combo * 7);  // /100
                if (vx >= 0)
                    vx = std::min(kMaxVx * 112 / 100, std::max(vx, 4 * kU) * boost / 140 + 1 * kU);
                else
                    vx = std::max(-kMaxVx * 112 / 100, std::min(vx, -4 * kU) * boost / 140 - 1 * kU);
            }

            if (p.kind == kIce) iceFrames = 50;
            if (p.kind == kCrumb) p.alive = false;

            vy = jump;

            // Shout codes: 1 EDGE!, 2 GOOD, 3 SWEET, 4 FANTASTIC, 5 AWESOME, 6 EXTREME
            int code = 0;
            if (edged && combo >= 8) code = 6;
            else if (edged && combo >= 5) code = 5;
            else if (edged) code = 1;
            else if (combo >= 12) code = 4;
            else if (combo >= 8) code = 3;
            else if (combo >= 4) code = 2;
            if (p.kind == kSpring && !code) code = 1;
            flashShout(code);

            // A landing kProofFloors above the last one that asked queues a PoW chunk. A claim
            // game stops at its goal, so the win carries exactly that many proofs.
            if (floors() >= nextProof && (this->p.endless || chunks_ + (int64_t)queue_.size() < this->p.goalLandings)) {
                nextProof = floors() + kProofFloors;
                queue_.push_back({t_, stateHash32()});
                queueFloors_.push_back(floors());
            }
            return true;
        }
    }
    return false;
}

std::string Game::step(int inputIn, const std::vector<int64_t>& digests) {
    if (over_) return "";
    if (inputIn >= 0) input = inputIn;

    for (int64_t c : digests) {
        if (!p.endless && c >= p.goalLandings)
            return "proof of landing " + std::to_string(c) + " beyond the goal at tick " + std::to_string(t_);
        if (c != chunks_ || queue_.empty())
            return "proof of landing " + std::to_string(c) + " out of order at tick " + std::to_string(t_);
        queue_.erase(queue_.begin());
        queueFloors_.erase(queueFloors_.begin());
        chunks_++;
    }

    if (input & kStop) {
        noteHeight();   // a proof that arrived with the stop still counts
        end("stopped");
        t_++;
        return "";
    }

    if (shoutFrames > 0) {
        shoutFrames--;
        if (shoutFrames <= 0) shoutCode = 0;
    }
    if (iceFrames > 0) iceFrames--;

    const int64_t a = iceFrames > 0 ? kMoveA * 115 / 100 : kMoveA;
    const int64_t fNum = iceFrames > 0 ? kIceFrictionNum : kFrictionNum;
    const int64_t cap = iceFrames > 0 ? kMaxVx * 112 / 100 : kMaxVx;
    if (input & kLeft) vx -= a;
    if (input & kRight) vx += a;
    vx = vx * fNum / kFrictionDen;
    if (vx > cap) vx = cap;
    if (vx < -cap) vx = -cap;

    runFrames++;
    vy += kGravity;
    px += vx;
    py += vy;
    bounceLaneWalls();
    syncMovingPlatforms();
    tryLand();

    if (!over_) {
        followPlayerUp();
        noteHeight();
        scrollWorld(floorRiseSpeed());
        followPlayerUp();
        noteHeight();

        platforms.erase(std::remove_if(platforms.begin(), platforms.end(),
            [&](const Platform& p) { return !p.alive || p.y >= kH + 80 * kU; }), platforms.end());

        const int64_t minCount = std::max<int64_t>(22, kH / (44 * kU));
        const int64_t diff = difficultyFromHeight(maxHeight);
        while ((int64_t)platforms.size() < minCount) {
            Platform* prev = highestPlatform();
            if (!prev) break;
            platforms.push_back(nextReachablePlatform(*prev, diff, (int64_t)platforms.size()));
        }

        if (py > kH + 60 * kU) {
            noteHeight();
            end("fell");
        }
    }

    lastInput = input;
    t_++;
    if (!over_ && !p.endless && p.goalLandings > 0 && chunks_ >= p.goalLandings && t_ >= p.minTicks) {
        won_ = true;
        end("goal");
    }
    if (!over_ && t_ >= p.maxTicks) end("time");
    return "";
}

uint32_t Game::stateHash32() const {
    uint32_t h = 0x811c9dc5u;
    auto mix = [&](int64_t v) {
        h = (h ^ (uint32_t)v) * 16777619u;
        h = (h ^ (uint32_t)((uint64_t)v >> 32)) * 16777619u;
    };
    for (int64_t v : {t_, px, py, vx, vy, cam, startPy, maxHeightU, counted, nextProof, runFrames, iceFrames, combo, bestCombo,
                      chunks_, (int64_t)queue_.size(), (int64_t)input, (int64_t)lastInput, shoutFrames, (int64_t)shoutCode})
        mix(v);
    for (int64_t f : queueFloors_) mix(f);
    for (uint32_t s : rng.s) mix(s);
    for (const Platform& p : platforms) {
        mix(p.x); mix(p.y); mix(p.w); mix(p.kind); mix(p.baseX); mix(p.phase); mix(p.amp); mix(p.speed); mix(p.alive);
    }
    return h;
}

json Game::summary() const {
    return {{"score", score()}, {"height", std::max<int64_t>(0, maxHeight)}, {"floors", floors()}, {"landings", chunks_}, {"pending", pending()}, {"bestCombo", bestCombo}};
}

gk::Spec spec() {
    gk::Spec s;
    s.id = "logos-tower";
    s.rulesVersion = kRulesVersion;
    s.make = [](const std::string& seedHex, const json& params, gk::Limits& lim, std::string& why) -> std::unique_ptr<gk::Game> {
        Params p;
        if (!Params::fromJson(params, p)) { why = "bad params"; return nullptr; }
        lim.goalChunks = p.endless ? 0 : p.goalLandings;
        lim.minTicks = p.endless ? 0 : p.minTicks;
        lim.maxTicks = p.maxTicks;
        lim.tickHz = kTickHz;
        return std::make_unique<Game>(seedHex, p);
    };
    // The board is the endless climb only: best proven height, however it ends. A claim game is a
    // membership, not a score.
    s.score = [](const gk::Game& gg, int64_t& out) {
        const Game& g = static_cast<const Game&>(gg);
        if (!g.p.endless || !g.over()) return false;
        out = g.score();
        return true;
    };
    s.scoreUnit = "floors";
    return s;
}

}
