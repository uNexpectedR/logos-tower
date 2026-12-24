// Logos Tower's tests: gamekit's test kit (replay, tamper, claim, scores) with a bot,
// plus a landing check and a smoke test of the module surface.
// usage: game_test [games] [--show]
#include "bot.h"
#include "tower.h"
#include "tower_host.h"
#include "testkit.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sodium.h>

using namespace tower;
using nlohmann::json;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void rulesLanding() {
    Game g(std::string(64, 'd'), Params());
    bool sawQueue = false;
    for (int i = 0; i < 600 && !g.over(); i++) {
        g.step((i / 20) % 2 ? kLeft : kRight, {});
        if (!g.queue().empty()) { sawQueue = true; break; }
    }
    CHECK(sawQueue || g.over(), "expected a landing or a fall");
    if (sawQueue) {
        CHECK(g.step(0, {0}).empty() && g.chunks() == 1, "landing proof not counted");
    }
}

// A fall below the start used to score the current height (HEIGHT -24). The board keeps the best.
static void bestHeight() {
    Game g(std::string(64, 'b'), Params::endlessDefaults());
    g.py = kH;
    CHECK(g.step(kStop, {}).empty() && g.over(), "stop did not end");
    CHECK(g.floors() < 0 && g.score() >= 0, "score %lld floors %lld", (long long)g.score(), (long long)g.floors());
    CHECK(!g.won(), "an endless stop is not a claim win");
}

static std::string seedOf(int k) {
    unsigned char h[32];
    char s[65];
    crypto_generichash(h, 32, (const unsigned char*)&k, sizeof k, nullptr, 0);
    sodium_bin2hex(s, sizeof s, h, 32);
    return s;
}

// A membership climb needs a player: without a key, with one held, or with keys swapped by a
// clock, no tower is won, however fast the proofs are.
static void noFreeWin() {
    int won = 0;
    for (int who = 0; who < 5; who++)
        for (int i = 0; i < 100; i++) {
            Game g(seedOf(i), Params());
            while (!g.over()) {
                std::vector<int64_t> d;
                if (!g.queue().empty()) d.push_back(g.chunks());
                const int in = who == 0 ? 0 : who == 1 ? kLeft : who == 2 ? kRight : (g.tick() / (who == 3 ? 30 : 60)) % 2 ? kLeft : kRight;
                if (!g.step(in, d).empty()) { CHECK(false, "a step failed"); return; }
            }
            won += g.won();
        }
    CHECK(won == 0, "%d of 500 membership games won without a player", won);
}

// The board: height past kMaxOwed unproven landings waits for its proofs.
static void unprovenHeight() {
    for (int i = 0; i < 4; i++) {
        Game g(seedOf(i), Params::endlessDefaults());
        int in = 0;
        while (!g.over() && g.tick() < 60 * kTickHz) {
            if (g.tick() % kBotEvery == 0) in = bot(g);
            g.step(in, {});
        }
        CHECK(g.over() || g.maxHeight > 400, "the bot only reached %lld", (long long)g.maxHeight);
        CHECK(g.score() < (kMaxOwed + 1) * (kProofFloors + 30), "%lld floors counted without a proof", (long long)g.score());
        if (g.over() || g.pending() <= kMaxOwed) continue;
        const int64_t before = g.score();
        g.step(in, {0});
        CHECK(g.score() > before && g.score() <= g.maxHeight, "a proof didn't count: %lld then %lld", (long long)before, (long long)g.score());
    }
}

static void smokeHost() {
    auto h = makeHost();
    json board = json::parse(h->newGame("{\"practice\":true,\"scored\":true}"));
    CHECK(board.value("ok", false) && board["params"].value("endless", false), "endless: %s", board.dump().substr(0, 180).c_str());
    const std::string id = board.value("gameId", "");
    json fr = json::parse(h->frame(id, "{\"left\":true}"));
    CHECK(fr.value("ok", false) && fr.contains("state"), "frame: %s", fr.dump().substr(0, 180).c_str());
    h->abandon(id);
    json claim = json::parse(h->newGame("{\"practice\":true}"));
    CHECK(claim.value("ok", false) && !claim["params"].value("endless", true)
          && claim.value("goal", (int64_t)0) == kClaimLandings, "claim: %s", claim.dump().substr(0, 220).c_str());
    printf("host: ok\n");
}

int main(int argc, char** argv) {
    if (sodium_init() < 0) return 2;
    gk::test::Options o;
    o.bot = bot;
    o.botEvery = kBotEvery;
    o.digestTicks = 60;
    o.games = 6;
    bool show = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--show")) show = true;
        else if (atoi(argv[i]) > 0) o.games = atoi(argv[i]);
    }
    o.show = show;
    o.params = Params().toJson();
    o.scoreParams = Params::endlessDefaults().toJson();
    if (const char* v = getenv("WRITE_VECTORS")) o.vectorsOut = v;
    const gk::Spec sp = spec();
    rulesLanding();
    bestHeight();
    noFreeWin();
    unprovenHeight();
    smokeHost();
    gk::test::report(sp, o, std::max(2, o.games / 3), "claim");
    fails += gk::test::run(sp, o);
    printf("%s (%d failures)\n", fails ? "FAILED" : "ok", fails);
    return fails ? 1 : 0;
}
