// Logos Tower's tests: gamekit's test kit with a bot, plus tower-specific smoke.
#include "bot.h"
#include "check.h"
#include "score.h"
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

static void runs(int n) {
    const gk::Spec sp = spec();
    gk::test::Options o;
    o.bot = bot; o.botEvery = kBotEvery; o.digestTicks = 60; o.params = Params().toJson();
    for (int i = 0; i < n; i++) {
        const std::string seed = gk::test::randomSeed();
        gk::test::Played pl = gk::test::play(sp, seed, o);
        json c = gk::checkGame(sp, seed, o.params, o.pow, pl.rec, true, true);
        CHECK(c.value("ok", false) && c.value("over", false), "run %d: %s", i, c.dump().c_str());
        printf("run %d: %s after %lld s, %s, record %zu B\n", i, c.value("why", "").c_str(),
               (long long)(pl.ticks / kTickHz), pl.summary.dump().c_str(), pl.rec.toBin().size());
    }
}

static void rulesLanding() {
    // Play until we either land (chunks or queue) or fall.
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

static void smokeHost() {
    auto h = makeHost();
    json ng = json::parse(h->newGame("{\"scored\":true}"));
    CHECK(ng.value("ok", false), "newGame: %s", ng.dump().c_str());
    const std::string id = ng.value("gameId", "");
    json fr = json::parse(h->frame(id, "{\"left\":true}"));
    CHECK(fr.value("ok", false), "frame: %s", fr.dump().c_str());
    CHECK(fr.contains("state"), "frame missing state");
}

int main(int argc, char** argv) {
    if (sodium_init() < 0) { puts("sodium"); return 1; }
    int n = 3;
    bool show = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--show")) show = true;
        else n = atoi(argv[i]);
    }
    (void)show;
    rulesLanding();
    smokeHost();
    runs(n);
    if (fails) { printf("%d FAIL\n", fails); return 1; }
    puts("ok");
    return 0;
}
