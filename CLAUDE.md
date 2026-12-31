# ME2-NX

Static recompilation of *Mass Effect 2* (Xbox 360, title `454108CE`, two discs and eight DLC packages) for the Nintendo
Switch. The plan, the facts about the game and the status are in [docs/plan.md](docs/plan.md). Folders and addresses of this computer are in
`CLAUDE.local.md` (not committed).

## Rules

- **Nothing from the game is ever committed**: no game files, no generated C++, no converted shaders, no NRO.
  `.gitignore` covers them; never force-add. Before every commit: `git add ...`, then `python3 tools/check_commit.py`,
  which scans the staged content; before a push, `python3 tools/check_commit.py --all` (every commit, not only the
  newest) and `python3 tools/check_against_game.py` (the same files against your own copy of the game). The hooks in
  `tools/hooks` do both by themselves: `git config core.hooksPath tools/hooks`, once per clone.
- Nothing personal is committed either: no absolute home paths, e-mail or network addresses.
- The extracted game goes to `assets/game_root/` (ignored).
- The parent port is ME1-NX (*Mass Effect*), itself from DAO2-NX (*Dragon Age II*) and DAO-NX (*Dragon Age: Origins*).
  **Only these three are references** (the user's decision, 2026-12-31): no other port is read or copied from, and in
  particular not Lazarus. When code is taken from them, keep its GPL-3.0 and third-party notices.
- **Only this repository is ever written to.** ME1-NX, DAO-NX and DAO2-NX are read-only: read and copy from
  them, never change them or run tools inside them.
- **Every new piece of work starts on a new branch** off `main` (`git switch -c <topic>`); never commit straight to
  `main`. `main` only moves by merging a branch that builds. Merging and pushing are the user's decision.
- One build at a time on this Mac (codegen, shaders, NRO). The build host is macOS, Intel.
- Everything is built on the player's own computer; the Switch only runs the result. Nothing is compiled during play.

## Names

`me2nx_*` is this port's own code and settings. `sa2`, `mgr`, `me2` and `banjo` names come from the ports this one
descends from and are kept (the generated files' prefix is `sa2`). Comments marked "DAO-NX (date)" or "DA2-NX (date)"
describe the Dragon Age games and "ME1-NX (date)" *Mass Effect*: the addresses and numbers in them are not Mass Effect 2's
unless the comment says so.

## Tools

- `python3 tools/xex_libs.py assets/game_root/default.xex`: XDK and import library versions from the XEX header.
- `python3 tools/me2nx_extract_discs.py <disc 1.iso> <disc 2.iso>`: both discs into `assets/game_root`;
  `python3 tools/extract_iso.py <iso>` (`--list`, `--xex-only`, `--info`), `python3 tools/stfs_extract.py <package> <dir>`
- `bash tools/mac/codegen.sh`: the program to C++ (`POST_CODEGEN=0`: without the optimisation steps)
- `python3 tools/find_missed_entries.py --toml`: functions only a pointer reaches, as overrides
- `python3 tools/me2nx_extract_shaders.py [--dlc folder]`: the packages' shaders into `out/shaders/dump/`; then
  `bash tools/mac/build_shaders.sh` (hours: there are 36,000)
- `python3 tools/me2nx_dlc_store.py <folder with the DLC packages>`: the DLC as packs for the SD card
- `bash tools/mac/build_switch.sh`: the NRO
