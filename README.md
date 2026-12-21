# Logos Tower

A vertical jumper for Logos Basecamp. Climb rising platforms as the Logos λ. Edge landings and combos beat the late tower; the floor rushes as you go higher.

## Install in Basecamp

1. Settings → Package Repositories → Add a repository.
2. Paste this catalog URL:

```
https://github.com/uNexpectedR/logos-tower/releases/download/index/logos-repo.json
```

   (Same file also lives on `main` as [`logos-repo.json`](./logos-repo.json) if you prefer the raw GitHub link.)

3. In Package Manager / Package Monitor → **Game** → install **Logos Tower** `2.0.6`. It pulls **`logos_tower_core`** with it.
4. Open it from the sidebar / Apps Inspector.
5. To update, refresh that repository and install the newest version. The paste link stays the same.

The leaderboard lists a name and a height for everyone who plays. A saved score travels on Logos Delivery together with the recorded climb, and every install replays that climb before listing it, so a score can't be made up. A run that isn't seeded from public randomness (no internet) can be played but not saved. Storage is not required.

| | |
| --- | --- |
| Packages | `logos_tower` (view) + `logos_tower_core` (rules) |
| Version | `2.0.6` |
| Platforms | `darwin-arm64`, `linux-amd64` |
| Category | Game |

## Controls

- Left / Right (or A / D) — move
- Space / Up / W — climb for the leaderboard (or restart)
- **Play for a membership** — a separate game: 12 proven landings. After they are proven the floor holds, and the game cannot end before two minutes. **Claim RLN membership** then asks the gifter, the same way the other gamekit games do
- R — end the climb. The board keeps your best height, so you do not need R to bank it. In a membership game, R gives up
- Click the tower if the keys do not respond

Each landing asks your computer for a small proof of work. The leaderboard score is the best height you reached. Landings still proving when you fall stay pending in the summary.

Floors 10 and 50, then every 100th floor, are marked on the platform.

## How it is built

The game is on [gamekit](https://github.com/vpavlin/gamekit), the Logos game SDK — same shape as [Logos Ski](https://github.com/uNexpectedR/logos-ski).

- `core/` — the rules (`src/tower.cpp`), the module, and `gk/` (vendored SDK)
- `qml/` — the view: draws what the core sends, and steers
- `verifier/` — the same rules as WebAssembly, so others can check a score

Rules version 2 verifier:

```
sha256  9c0baee20c4266e1be444c6c99c3ed4e69719c40909bef18dd8cff3b7b4d37b2
https://github.com/uNexpectedR/logos-tower/releases/download/logos_tower_core-v2.0.5/logos-tower-verifier.wasm
```

`core/test/run.sh` runs the tests; it needs a gamekit checkout next to this repository (`GAMEKIT=…`). `sdk/check-game.sh` is gamekit's full check: tests (including `WRITE_VECTORS`), the vendored SDK, and the native verifier against the wasm one.

### Making it easier or harder

The numbers that matter are named at the top of `core/src/tower.h`. After a change, raise `kRulesVersion` by one (old recordings stop replaying), run the tests, and rebuild the verifier (`verifier/build.sh`).

## Run locally

```bash
nix run
```

That launches this module in the Logos Basecamp standalone app. Build packages with `nix build .#lgx-portable` in `core/` and at the repo root.
