#include "bot.h"
#include "tower.h"
#include <cstdlib>
#include <climits>
#include <cstdint>

namespace tower {

int bot(const gk::Game& gg) {
    const Game& g = static_cast<const Game&>(gg);
    static const int moves[] = {kLeft, kRight, kLeft | kRight, 0, kLeft, kRight};
    int best = 0;
    int64_t bestV = INT64_MIN;
    for (int m : moves) {
        Game c = g;
        for (int i = 0; i < 48 && !c.over(); i++) {
            if (!c.step(m, {}).empty()) break;
        }
        // Current height, not the best: the best does not fall when you do, so it
        // cannot tell the bot that a line ends in a fall.
        int64_t v = c.floors() * 100 + c.combo * 3;
        if (c.over() && c.why() == "fell") v -= 100000;
        // Prefer staying above the floor and toward center.
        v += (int64_t)((kH - c.py) / kU);
        v -= llabs((c.px + kPlayerSize / 2) - kW / 2) / kU;
        if (v > bestV) { bestV = v; best = m; }
    }
    return best;
}

}
