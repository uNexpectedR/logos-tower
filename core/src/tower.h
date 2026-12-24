#pragma once
// Logos Tower's rules on gamekit: a vertical climb in integers, so a recorded run replays to the
// same height on every machine and in the WebAssembly verifier.
//
// Units: a position is in 1/256 px (kU). Velocities are in the same units per tick. At 60 ticks a
// second, gravity is 0.60 px/tick (154/256). The tower is 720×900 for everyone; the view scales it.
#include <cstdint>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>
#include "game.h"

namespace tower {

constexpr int kRulesVersion = 3;
constexpr int kTickHz = 60;
constexpr int64_t kU = 256;                 // one px, as a position
constexpr int64_t kW = 720 * kU;
constexpr int64_t kH = 900 * kU;

// ── Feel knobs. Change any and bump kRulesVersion: old recordings stop replaying.
constexpr int64_t kGravity = (60 * kU) / 100;          // 0.60 px/tick
constexpr int64_t kJumpV = -13 * kU;
constexpr int64_t kEdgeJumpExtra = (-34 * kU) / 10;    // -3.4
constexpr int64_t kSpringJumpExtra = -4 * kU;
constexpr int64_t kMoveA = (120 * kU) / 100;           // 1.20
constexpr int64_t kFrictionNum = 86;                   // *0.86 / 100
constexpr int64_t kFrictionDen = 100;
constexpr int64_t kIceFrictionNum = 90;
constexpr int64_t kMaxVx = (115 * kU) / 10;            // 11.5
constexpr int64_t kWallRestitutionNum = 94;            // *0.94 / 100
constexpr int64_t kPlayerSize = 44 * kU;
constexpr int64_t kPlatformH = 14 * kU;
constexpr int64_t kLandSlopY = 5 * kU;
constexpr int64_t kLandSlopX = 3 * kU;
constexpr int64_t kEdgeZoneFracNum = 24;               // 0.24 of width
constexpr int64_t kGapPeakFracBase = 78;               // /100
constexpr int64_t kGapPeakFracEdge = 86;
constexpr int64_t kHorizBudgetFrac = 78;

// Inputs
constexpr int kLeft = 1, kRight = 2, kStop = 4;
constexpr int kInputMax = 7;

// Floors drawn on the tower as you pass them: 10 and 50, then every 100 from 100 up.
// A membership is a separate game: a fixed number of proven landings, and it cannot end
// before kClaimMinSeconds. The board is the endless climb; its score is the best proven height.

inline bool checkpointFloor(int64_t floor) {
    if (floor == 10 || floor == 50) return true;
    return floor >= 100 && floor % 100 == 0;
}

enum Kind : int { kNormal = 0, kNarrow = 1, kSpring = 2, kIce = 3, kCrumb = 4, kMoving = 5 };

// A landing asks for a proof only this many floors above the last one that asked, so bouncing in
// place earns nothing.
constexpr int64_t kProofFloors = 40;

// A claim win: this many proven landings, and at least this long, then the game ends.
constexpr int64_t kClaimLandings = 12;
constexpr int64_t kClaimMinSeconds = 60;

// The board counts height up to this many landings past the last proven one.
constexpr int64_t kMaxOwed = 3;

struct Params {
    bool endless = false;   // the board: no landing goal, any ending can score
    int64_t goalLandings = kClaimLandings;
    int64_t minTicks = kClaimMinSeconds * kTickHz;
    int64_t maxTicks = 10 * 60 * kTickHz;
    static Params endlessDefaults();
    nlohmann::json toJson() const;
    static bool fromJson(const nlohmann::json& j, Params& out);
};

struct Platform {
    int64_t x = 0, y = 0, w = 0;
    int kind = kNormal;
    int64_t baseX = 0;
    int64_t phase = 0;   // 0..255 of a turn (for movers)
    int64_t amp = 0;     // px units
    int64_t speed = 0;   // phase steps per tick (0..255 scale)
    bool alive = true;
};

class Game : public gk::Game {
public:
    Game(const std::string& seedHex, const Params& p);
    std::string step(int input, const std::vector<int64_t>& digests) override;
    int64_t tick() const override { return t_; }
    bool over() const override { return over_; }
    bool won() const override { return won_; }
    std::string why() const override { return why_; }
    int64_t chunks() const override { return chunks_; }
    const std::vector<gk::Queued>& queue() const override { return queue_; }
    uint32_t stateHash32() const override;
    nlohmann::json summary() const override;

    int64_t altitudePx() const;          // climbed distance in kU
    int64_t floors() const { return altitudePx() / (10 * kU); }
    int64_t score() const { return counted < 0 ? 0 : counted; }  // best floors that count, never the fall
    int64_t pending() const { return (int64_t)queue_.size(); }  // landings still proving
    int64_t platformFloor(const Platform& plat) const;

    Params p;
    gk::Rng rng;
    int64_t px = 0, py = 0, vx = 0, vy = 0;
    int64_t cam = 0, startPy = 0, maxHeight = 0;  // maxHeight in floor units * kU/10 stored as floors* kU? see noteHeight
    int64_t maxHeightU = 0;  // max altitude in kU
    int64_t counted = 0;     // the part of maxHeight the score takes: in the endless climb, see kMaxOwed
    int64_t nextProof = 1;   // the floor a landing must reach to ask for the next proof
    int64_t runFrames = 0, iceFrames = 0, combo = 0, bestCombo = 0;
    int64_t shoutFrames = 0;
    int shoutCode = 0;  // 0 none, else enum for view
    std::vector<Platform> platforms;
    int input = 0, lastInput = 0;
    bool playing = false;

private:
    int64_t t_ = 0, chunks_ = 0;
    bool over_ = false, won_ = false;
    std::string why_;
    std::vector<gk::Queued> queue_;
    std::vector<int64_t> queueFloors_;   // the floor each queued landing was made at

    int64_t rnd(int64_t n) { return rng.below(n); }
    bool chance(int64_t percent) { return rng.below(100) < percent; }

    static int64_t laneLeft() { return kW * 20 / 100; }
    static int64_t laneRight() { return kW * 80 / 100; }
    static int64_t laneWidth() { return kW * 60 / 100; }

    int64_t maxJumpHeightFrom(int64_t vJump) const;
    int64_t edgeJumpV0() const { return kJumpV + kEdgeJumpExtra; }
    int64_t edgeJumpV(int64_t comboBonus) const;
    int64_t cruiseSpeed() const;
    int64_t airTimeForGap(int64_t gapY, int64_t vJump) const;
    int64_t maxHorizTravel(int64_t gapY, int64_t vJump) const;
    int64_t horizClearance(int64_t prevX, int64_t prevW, int64_t nextX, int64_t nextW) const;
    int64_t difficultyFromHeight(int64_t floors) const;  // 0..100
    void clampPlatformInLane(int64_t& x, int64_t& w) const;
    int64_t platformSurfaceX(const Platform& p) const;
    void syncMovingPlatforms();
    int pickKind(int64_t diff, int64_t index, bool stretch);
    void makePlatform(Platform& out, int64_t x, int64_t y, int64_t w, int kind, int64_t amp, int64_t speed, int64_t phase);
    void resetWorld();
    Platform nextReachablePlatform(const Platform& prev, int64_t diff, int64_t index);
    void bounceLaneWalls();
    bool isEdgeLand(const Platform& p, int64_t surfX) const;
    bool tryLand();
    void followPlayerUp();
    void scrollWorld(int64_t amount);
    void noteHeight();
    int64_t floorRiseSpeed() const;
    Platform* highestPlatform();
    void flashShout(int code);
    void end(const std::string& why);
};

gk::Spec spec();

// Integer sin: phase 0..255 of a turn → -256..256 (≈ 256*sin).
int64_t isin256(int64_t phase);

}
