#include "tower_host.h"
#include "tower.h"
#include <algorithm>

using nlohmann::json;

namespace tower {

static const char* kindName(int k) {
    switch (k) {
    case kNarrow: return "narrow";
    case kSpring: return "spring";
    case kIce: return "ice";
    case kCrumb: return "crumb";
    case kMoving: return "moving";
    default: return "normal";
    }
}

static const char* shoutName(int code) {
    switch (code) {
    case 1: return "EDGE!";
    case 2: return "GOOD";
    case 3: return "SWEET";
    case 4: return "FANTASTIC";
    case 5: return "AWESOME";
    case 6: return "EXTREME";
    default: return "";
    }
}

std::unique_ptr<gk::Host> makeHost(std::function<std::string()> dataDir, std::function<std::unique_ptr<gk::ScoreTransport>()> transport, std::function<std::unique_ptr<gk::Claimer>()> claimer) {
    gk::HostConfig c;
    c.dataDir = std::move(dataDir);
    c.scoreTransport = std::move(transport);
    c.claimer = std::move(claimer);
    c.spec = spec();
    c.envPrefix = "TOWER";
    c.defaultParams = Params().toJson();
    c.scoreParams = Params::endlessDefaults().toJson();
    c.input = [](const json& in) {
        if (!in.is_object() || in.empty()) return -1;
        int v = 0;
        auto bit = [&](const char* k, int b) {
            if (in.contains(k) && in[k].is_boolean() && in[k].get<bool>()) v |= b;
        };
        bit("left", kLeft);
        bit("right", kRight);
        bit("stop", kStop);
        return v;
    };
    c.picture = [](const gk::Game& gg, json& out) {
        const Game& g = static_cast<const Game&>(gg);
        auto px = [](int64_t v) { return (double)v / (double)kU; };
        json plats = json::array();
        for (const Platform& p : g.platforms) {
            if (!p.alive) continue;
            const int64_t floor = g.platformFloor(p);
            plats.push_back({
                {"x", px(p.x)}, {"y", px(p.y)}, {"w", px(p.w)},
                {"kind", kindName(p.kind)}, {"alive", true},
                {"floor", floor}, {"mark", checkpointFloor(floor)}
            });
        }
        const char* phase = g.over() ? "over" : (g.playing ? "playing" : "ready");
        out["state"] = {
            {"phase", phase},
            {"px", px(g.px)}, {"py", px(g.py)},
            {"vx", px(g.vx)}, {"vy", px(g.vy)},
            {"cam", px(g.cam)},
            {"score", g.score()},
            {"combo", g.combo},
            {"bestCombo", g.bestCombo},
            {"shout", shoutName(g.shoutCode)},
            {"shoutFrames", g.shoutFrames},
            {"platforms", plats},
            {"playerSize", px(kPlayerSize)},
            {"platformH", px(kPlatformH)},
            {"worldW", px(kW)},
            {"worldH", px(kH)}
        };
        out["score"] = g.score();
        out["height"] = std::max<int64_t>(0, g.maxHeight);
        out["pending"] = g.pending();
        out["landings"] = g.chunks();
        out["why"] = g.why();
    };
    return std::make_unique<gk::Host>(std::move(c));
}

}
