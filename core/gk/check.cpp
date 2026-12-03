#include "check.h"

using nlohmann::json;

namespace gk {

std::vector<Digest> finalProofs(const std::vector<Digest>& all, int64_t goal) {
    std::vector<Digest> out((size_t)(goal > 0 ? goal : 0));
    std::vector<bool> have(out.size(), false);
    for (const auto& d : all)
        if (d.chunk >= 0 && d.chunk < goal) { out[(size_t)d.chunk] = d; have[(size_t)d.chunk] = true; }
    for (bool h : have) if (!h) return {};
    return out;
}

json checkGame(const Spec& spec, const std::string& seedHex, const json& params, const Pow& pow, const Record& rec,
               bool allowUnfinished, bool allProofs) {
    unsigned char seed[32];
    if (!hex32(seedHex, seed)) return {{"ok", false}, {"reason", "bad seed"}};
    if (!pow.sane()) return {{"ok", false}, {"reason", "bad pow params"}};
    std::vector<Digest> all;
    json out = replay(spec, seedHex, params, rec, allowUnfinished, &all);
    if (!out.value("ok", false)) return out;
    std::vector<Digest> check = all;
    if (!allProofs) {
        Limits lim;
        std::string why;
        if (!spec.make(seedHex, params, lim, why)) return {{"ok", false}, {"reason", why}};
        check = finalProofs(all, lim.goalChunks);
        if (check.empty() && lim.goalChunks > 0) return {{"ok", false}, {"reason", "the win's proofs are missing"}};
    }
    for (const auto& d : check)
        if (!digestOk(spec.id, seed, (uint32_t)d.chunk, (uint32_t)d.tick, d.state, d.nonce, pow))
            return {{"ok", false}, {"reason", "chunk " + std::to_string(d.chunk) + " was not digested (proof of work fails)"}};
    out["proofsChecked"] = check.size();
    return out;
}

}
