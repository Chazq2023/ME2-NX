# ME2-NX plan

*Mass Effect 2* (Xbox 360), statically recompiled for the Nintendo Switch, following the route of ME1-NX (*Mass Effect*),
DAO-NX and DAO2-NX (*Dragon Age: Origins* and *II*): ReXGlue codegen for the CPU, Renut (a Direct3D-level renderer) on deko3d
for the GPU, the SDK's Xbox 360 runtime for the rest. The tree is ME1-NX's, with its main up to v0.1.2; what ME1-NX measured
and why each of its fixes exists is in its own `docs/plan.md`.

## The game (2026-12-31, read from the discs' files)

| | |
| :--- | :--- |
| `default.xex` | title `454108CE`, media `6EE5A52F` (disc 1) and `027D8AAF` (disc 2), version 0.0.0.1; no title update is used |
| Two discs | the programs are the same but for one byte (the resource `DiscNum`, `0x83506600`); both go into one game folder (`tools/me2nx_extract_discs.py`) |
| Image | base `0x82000000`, 22,085,632 bytes, entry `0x82C3BDF8` |
| XDK | **2.0.7978**, Direct3D linked as `D3D9LTCG` (ME1: 4802, DAO: 8276) |
| Engine | **Unreal Engine 3** (package version 512, BioWare's 130; ME1: 391 / 92): 1,730 `.xxx` packages, LZO compressed |
| Audio | **Wwise** (1,155 `.afc` files; ME1 had ISACT) |
| Video | **Bink** (162 files), decoded on the CPU by the game's own linked code |
| Shaders | in the packages' `ShaderCache` objects and two loose files (`GlobalShaders-Xbox360.bin`, `SimpleShaders.fxobj`): **36,154 different** with the DLC (767 vertex, 35,387 pixel) |
| DLC | eight STFS packages (`LIVE`, type 2), 5 GB: Zaeed, Normandy Crash Site, Firewalker, Kasumi, Overlord, Lair of the Shadow Broker, Arrival, Genesis |

## Targets

ME1-NX's: a locked 30 fps, handheld 540p -> 720p with FSR, docked 720p -> 1080p with FSR; CPU 1326 / GPU 537 MHz handheld, CPU
1785 / GPU 768 docked, RAM 1600 (`config/sys-clk/config.ini`). All eight DLC packs, both discs as one game, and the options
menu on L+R+Minus with the same options.

## Phases

1. **Base and codegen**: ME1-NX's tree, ME2's manifest, overrides and options. Done.
2. **Direct3D map** for XDK 7978 (`tools/me2nx_d3d_map.py`), the device layout and the hooks. Written.
3. **The game's own functions** that ME1-NX's fixes hook: found again in ME2. Done, see below.
4. **Shaders**: `tools/me2nx_extract_shaders.py --dlc`, `tools/mac/build_shaders.sh`.
5. **Milestone 1**: an NRO that builds, boots and logs.
6. **Playable**: rendering faults, saves, sound, films, the disc change, the DLC, the options menu.
7. **Performance** to the targets with a recorded profile, then the release (source, forwarder and clock profile only).

## Direct3D

`tools/me2nx_d3d_map.py` holds the functions and the two state tables, each pinned by patterns that match one function
only; it writes `me2nx_hook_map.h`, whose hashes the device creation hook checks at start-up.

- The device has DAO's layout (XDK 8276), not ME1's.
- **Link-time code generation dropped arguments** that are the same in every call: `D3DDevice_ClearF` has no stencil,
  `D3DDevice_Resolve` no level (the arguments after it move up), and so on. A parameter's register has to be read off ME2's own
  code, never copied from ME1-NX or DAO-NX.
- `D3DDevice_EndTiling` does not resolve: the engine resolves each tile itself.
- **Exponent bias**: only the HDR scene's 7e3 target has one (3, given at its creation in `sub_827CFBB0`; its resolves take
  it back, `sub_827D0258`). The 16_16 targets have none, so `me2_renut_fixed16_resolve_range` is off as in ME1-NX.
- **Vertex constants**: c0-c3 the view and projection, c4 the camera, c5-c8 the object's matrix in every mesh shader (ME1:
  c1-c4). The containers carry their constants' names: `HLSL=1 bash tools/mac/build_shaders.sh` writes readable text.

## The two discs

The game keeps the number of the disc in a global. A map of the other disc makes `sub_829EF350` call `XamSwapDisc`, wait for its
event, sleep a second and record the new number. The SDK sets the event at once (`sdk/src/kernel/xam/xam_info.cpp`), as every
disc's files are in the one folder, so nobody is asked for a disc. Not played yet: it needs a save near the change.

## The game's own functions

| What (ME1-NX's file) | In ME2 |
| :--- | :--- |
| Occlusion queries (`me2nx_occlusion.cpp`) | issue `82A80318`, result `82A805A0`, the engine's reader `827CEEA0` (its fifth argument says whether to wait), the scene's check of an object `82697138`, lens flares `82696C08` |
| Skeletons (`me2nx_skeletons.cpp`, `me2nx_native_bones.cpp`) | the same rules; only `Pawn`s may go without a pose until ME2's cameras are counted |
| Object and name lookups, the purge, the copies (`me2nx_native_cpu.cpp`) | found; tested against the game's own code |
| Memory fetched ahead (`tools/fetch_ahead.py`) | 27 places; streaming after the first profile |
| Shadows of characters (`me2nx_native_shadows.cpp`), new in Mass Effect 2 | shadow volumes made by the drawing thread for each light and character: `8254C078`, the mesh bent by the processor `8255BDE8` (now once a frame, not once a light), which triangles face the light `8255BC98` |
| Umbra's questions (`me2nx_umbra_history.h`, `me2nx_occlusion.cpp`), new in Mass Effect 2 | a view `8274AF88`, the walk `82DE8DF8`, the oldest answer `82DE3AE0`, the engine's callbacks `82748C08` |
| Threads | the game's thread `82857148` ("Main Thread", started by `828573B0`), rendering and pool threads `827BD330` |
| Garbage collection's marking, Scaleform's glyph packer, property names | not taken over: ME2's are other code; to be looked at if a profile shows them |

`tools/tests/native_cpu`: `native_test.py` runs the game's own code (in an interpreter) and the native file on the same memory
and compares; `planted.py` checks that it notices mistakes. Both pass (2026-12-31). The other tests are in `tools/tests`.

## Speed

Handheld at 1326 / 537 MHz; the GPU has 21 to 26 ms of work in the slow places, the drawing thread is what is late.

| Run | Build | The Illusive Man's room, three times 10 s |
| :--- | :--- | :--- |
| 3 | without link-time optimisation | 25.4, 27.8, 28.2 frames a second |
| 6 | with it; shadow volumes in native code | 23.8, 28.5, 27.1 |
| 7 | no sleep inside Umbra; the first try with its late answers | 25.8, 28.9 |
| 8 | late answers in Umbra's memory; the mirror at half rate while slow | 28.8 (while it loads), 30.1, 30.0 |

What run 6's stack samples ("Logging": Full, `tools/stack_tree.py`) say about its slow places (2027-01-01):

- **The drawing thread slept 2 to 6 ms of each frame.** Umbra tells the engine when it has nothing to do but wait for
  answers, and the engine calls `Sleep(0)`. The console goes on at once; here a thread of that priority sleeps 0.1 ms. Left
  out inside Umbra.
- **Late answers drew what is behind walls.** Umbra wants the GPU's answers in the same frame; here every one comes after
  Umbra has gone on, and was "visible". Umbra asks about hidden objects in each frame, but only about a ninth of the
  visible ones: with "visible" for an answer nothing was ever hidden in the main picture (run 7: 41 questions a frame for
  some 360 objects, `[occlusion]`: "late (visible) 41.0"). A first try (run 7) kept each object's last answers and
  waited for eight "hidden" in a row; asked every ninth frame, no object ever got there. Now a late answer is written
  into Umbra's own memory before it goes through the scene again (`me2nx_umbra_history.h`, `sub_82DE8DF8`), so Umbra asks
  about that object in each frame from then on, and after three "hidden" in a row late answers are "hidden". What comes
  into view is a frame late, two at most. Run 8: of some 470 objects in view at the first fights 313 hidden. `tools/tests/umbra_history` has the rules and a model of Umbra's schedule.
- **The mirror in the floor** goes through the room once more: 14.5 of the 39 ms. While frames with such a picture take more
  than 31.5 ms it is drawn in every second frame (`me2nx_capture_half_rate`, `me2nx_capture_rate.h`, `[captures]`).

**Run 9 (the recording build), the crash after the prologue's logo film:** the game takes the prologue's area out of its world
[`sub_82599068`], and one component's list of places in the collision tree held 69 entries of which the 25th was no address
(`43B1CFC2`): something had written into the list's memory. What it was is not known. `me2nx_collision_tree.cpp` looks at a list
before it is used and takes the component out of the whole tree when it is wrong (`me2nx_repair_collision_lists`); while a log is
written it watches the large lists between the parts of a frame, and the copies and file reads that go to them (`[tree]` in the
log). The drop in the open wreck of run 9 was the recording build: run 8 had 30 frames a second there (22 to 27 ms a frame).

**Run 10 (profile of run 9, link-time optimisation), the first long fights:** no crash, and the list was never found overwritten
(`[tree]`: 0 wrong), so the cause of run 9's crash is still unknown. The fights drop to 45 to 57 ms a frame in places, with the GPU
at 24 to 27 ms: three of the four cores are full (in a frame of 48 ms the render thread works 43, the sound engine 36, the drawing
thread 32 and the XMA decoder 12), while the game's thread works 20 to 25. What was changed (not measured on the console yet):

- **Garbage collections every 2 to 5 seconds**, 33 to 68 ms each, that delete nothing: the GUI manager [`sub_8273A090`] asks for one
  each time it takes away a closed screen (the small ones of the HUD too). With 64 MB or more free the game's regular one, every
  30 seconds, does it (`me2nx_levels.cpp`, `[screens]` in the log).
- **A collection's helpers may use the game thread's core** while that thread only waits for them (`me2nx_gc_all_cores`).
- **The sound engine (Wwise, thread `82E12D80`) mixed six channels** that were then folded to two. The game is told that the
  speakers are stereo (`audio_speaker_config = 2`), and the mixing [`sub_82E40AD0`] and the resampling [`sub_82E4A188`, `sub_82E4A510`]
  are native (`me2nx_sound.h`, `me2nx_native_sound`; the same samples as the game's code in `tools/tests/native_cpu`).

**Run 11 (that build, with stacks):** mostly 29.4 to 30 frames a second; no crash; collections every 30 seconds only. The sound was
worse: voices as if through a tin. In stereo Wwise uses another reverb [`sub_82E82CF8`, `sub_82E85E28`: fewer lines, and the front
speakers' share of it is missing] and another limiter [`sub_82E7F240`], which held everything at 1.8 where six channels go to 2.6.

- **Six channels again**; what is long in them is native: the reverb's lines [`sub_82E86220`], its first echoes [`sub_82E85600`], its sum
  [`sub_82E86A78`] and the limiter [`sub_82E7FF00`] (`me2nx_reverb.h`, 3 to 7 times as fast on a computer). `tools/tests/native_ref`
  runs them beside the game's own, as the converter made them.

**Wide areas** (11:06:44, up to 2,784 draws a frame, 43 to 50 ms): the thread that draws is the limit, with 37 to 43 ms; the GPU has 24
to 27, the game thread 16 to 20, and the render thread waits 13 ms. Of a frame's 37 ms: Umbra's walk with the scene in colour and
its depth pass 19, the lights 11; seen across both, the draws' capture 7, materials 5.7. Changed (not measured on the console yet):

- **It waited 3 to 7 ms for its turn** on core 2, which it shared with sound, physics and loading at the same priority: it goes first
  now (`me2nx_draw_priority`, 0x3A), and sound and physics begin on core 3 (`switch_guest_thread_cores`).
- **Waking the render thread cost it 2 ms**, 27 times a frame: that thread looks for work itself, every 0.1 ms
  (`me2_renut_ring_nap_us`, `[ring-nap]`).
- **The depth pass leaves out what is small** (`me2nx_depth_pass.cpp`, `[me2nx-depth]`): a radius under 5 % of the distance.
- For the next build: materials in native code (`me2nx_material.h`, the same bits as the game's; `tools/tests/native_ref/material.py`).
  And a draw's state is compared only where Direct3D marked a change, 6 to 30 parts of 39 (`me2nx_delta_tags`; every 16th draw
  compares all, and says so in the log when a mark was missing: `[watch] unmarked`).
- For the next build, against single long frames: the next 64 MB block for textures is made ahead, on another thread
  (`makeSpareImageChunk`; 23 to 31 ms, four or five times a session), and the regular collection comes every 120 seconds while
  128 MB are free (`me2nx_collect_seconds`).

**Run 12 (six channels, the wide areas' changes, logging off):** the game crashed in the comic after the prologue, while it deleted
the objects of the level before [`sub_827AF930` ← `sub_8247FD68`]: an object's text was "at" 0x4400FD25, which is a number (516.0). Run
9's crash was of the same kind (a number in a list of addresses, and that list longer than the allocator's blocks there). So memory
had two owners both times. Checked and ruled out: the native shadow volumes, skeletons, copies and late answers, the locks, lost
vector registers. **The cause is not known.** One that fits: the allocator [`sub_82852700`] keeps, in a free block, the next free one and
how many follow; whoever still counts there after the block was freed makes it give out the neighbour, which is in use.

- **The memory guard** (`me2nx_memory_guard.{h,cpp}`, always on, `tools/tests/memory_guard`): a bit for each block in use. What is not in
  use is not freed, what is in use is not given out again, and the first twelve cases are written to `logs/rex/rex_memory.log`, with
  logging off too: who did it, and who had and freed the blocks beside it. A crash report (`rex_crash.log`) now has the game's
  memory around the registers and the same facts about it.

**Run 13 (recording version with the guard, logging off):** the whole prologue and the laboratory, 20 minutes: no crash, the sound is
right, and the guard never had to act (no `rex_memory.log`). So the cause of runs 9 and 12 is still open. Two things to repair:

- **The bypass minigame's cursor went on after the stick was let go.** The game tells its menus where a stick is only while it is not
  exactly 0 [the script `BioPlayerInput.PreProcessInput`], which an Xbox 360 stick at rest never is and the Switch's always is. A
  stick at rest is 1 of 32,768 now (`me2nx_controller.cpp`); the smallest dead zone is 0.1.
- **The orange panels before the Illusive Man flickered** (new; the first run with `me2nx_delta_tags`). Found in that: a draw with its
  own vertices (`Begin*Vertices`, Umbra's boxes) cleared Direct3D's marks of what had changed, and the next draw never heard of it, up
  to the next full check. The marks now go on to that draw (`KeepDeltaTags`, `ClearPending`). Whether it was this is for the next run.

**Single long frames** of run 11, 50 to 90 ms, some ten in five minutes: a panel of the HUD is opened, and the game makes its Flash
movie anew and runs its scripts [`sub_82738190`, `sub_827387D8`, `sub_82B15FC8`]: 15 to 30 ms each. No short cut found; a profile with
fights and panels in it should make the interpreter faster. Others: a collection (34 to 64 ms), textures made when an area is seen
for the first time (`createTexture`: 31 ms in one frame).

**Run 14 (that build, logging on, no stacks):** no crash, nothing from the memory guard, the sound and the minigame are right. Left: **fights
in wide areas, 24 to 27 frames a second** (the shuttle bay, 13:24:07 to :26). 3,058 draws a frame; the thread that draws runs 33 to 42 ms in
the slow frames, which take 45 to 60; the GPU 25, the render thread 26 and up to 55. The panels' flicker was not the lost marks: the log
has none. Found, and changed for the next run (not measured on the console yet):

- A test whether a lamp's ball and cone really reach an object's box, and the next meshes' memory asked for ahead. **Neither helped
  (run 15) and both are gone:** the first left out 0 to 3 objects a frame; the second made a mesh 0.6 to 1.7 us cheaper in the depth and
  colour passes, 2.7 dearer for the lamps, and cost 3.4 ms a frame itself.
- **The physics waited behind the sound.** A mistake of run 11's changes: both were put on core 3 at one priority, and the main thread
  waits for the physics [`sub_8302CFD0`]. They went first there for run 15, which was not enough (below).
- New in the log: `[threads]` and `[spike]` say of the main thread and the one that draws how long they ran, waited for locks and events,
  slept, and were ready without a core.

**Run 15 (that build, logging Full):** mostly 30 frames a second, no crash, nothing from the memory guard. Two things are left, with
different causes (changed for the next run, not measured on the console yet):

- **Explosions of canisters: some 50 frames in a row of 45 to 65 ms.** The main thread ran 16 to 20 ms of them and waited 25 to 30 for the
  physics [`825DA470`]; the thread that draws (21) and the GPU (24 to 27) were in time. The physics shared core 3 with the sound's decoder,
  which goes before them, and the system, while the main thread's core had nothing to do: now they go first on core 0
  (`me2nx_physics_first`). And a late frame made itself late again: the game makes a step for each 20 ms, two at 30 fps and three from 41 ms
  [`sub_825D9FD0`]. Now a frame up to 67 ms has two (`me2nx_physics_steps`).
- **Wide fights: 27 to 29 frames a second, the worst frames 46 to 57 ms.** The thread that draws has 2,430 draws to make, 40 to 52 ms, and the
  renderer's thread 33 to 45 behind it; no single function stands out. So less has to be drawn, and only then:
  `me2nx_overload.h` measures both threads' work at each Swap, and while it does not fit into a frame a level rises from 0 to at most 1. By it
  the depth pass leaves out more (the picture stays the same), a lamp does not light objects it shows least on, and objects of some
  two pixels' radius are not drawn. With time to spare everything is drawn. `[overload]` says the level and what was left out,
  `[overload-sizes]` how many objects there are of each size, to set the limits by (`me2nx_overload_lamp_size`,
  `me2nx_overload_object_size`, `me2nx_depth_pass_overload_size`). `tools/tests/overload` tests it.
- A Full recording had only the five busiest threads and so not the physics: six more now (`switch_profile_stacks_top`).

**Run 16 (that build, logging Full):** "fps seems to have improved massively". No crash, nothing from the memory guard. The same fights: 29.4
to 30 frames a second; of 7,176 frames in play 282 (3.9 %) took more than 34 ms and 18 more than 50 (run 15, its last fight only: 354 of 2,925 and
34).

- The heaviest fight: level 0.94 to 0.97, so at its end; 264 to 394 of some 930 lamp draws left out, both threads' work 30 to 31 ms. The
  objects of a few pixels are one a frame: that rule does next to nothing.
- Explosions: late frames still, 45 to 49 ms at most and not in a row any more. The physics run 14 to 17 ms in them, after 29 to 31 of the
  main thread.
- **Left: single frames, 46 turns of the main thread over 40 ms.** By their largest part: level scripts 15 (32 ms on average; they make
  characters and look up what belongs to them), screens 11 (61 ms; Flash panels made anew), levels 6 (32 ms; a section is shown or hidden), the
  rest one to five each.

**Run 19 (the released build; a clip: "the lighting is acting really weird as I approach objects"):** a fault of run 16's rule for the lamps.
In the shuttle bay's dark hall crates and people turned black and were lit at once when one came near: 626 of some 1,180 lamp draws a
frame were left out, the level at its end, and the rule went by an object's size and the lamp's light alone, so that the only, dim
lamp on a crate five steps away was among them. Changed (not measured on the console yet):

- **What counts is how much of an object's own light a lamp is**, times the object's size (`Shows`, `LightOn` in `me2nx_overload.h`): what the
  other lamps give it is remembered from the frame before (`Lit`). Those count for six times the lamp at most, so what is near
  (a radius of some 170 pixels of the 540 and more, unless the lamp is next to dark) keeps every lamp. The limit is 40 thousandths instead of 70.
- **A lamp goes and comes in steps** (`Parts`): a third of a second, in thirds of its colour, by drawing those meshes in a call of their own.
- To pay for the lamps that stay: the fixed meshes' materials are set from a memo for the second and later lamps of a frame
  (`me2nx_material_memo.h`; 2 of the lamps' 8 ms were the same numbers worked out again); the depth pass leaves out more, and first
  (15 % of the distance at half the level); the rule for objects of two pixels is gone, which cost some 0.2 ms and did nothing.
- `[overload]` has new numbers: meshes looked at, left out, in part; `[overload-sizes]`: what the lamps show, and how large the objects are that
  lack one.

**Run 20 (that build, logging on):** "this lowered the fps quite badly". The widest view of the shuttle bay: 28 frames a second, slow ones of 42 to 47 ms;
only 185 of 1,242 lamp draws a frame were left out. But in those frames **the thread that draws ran 36 to 39 ms and was ready without a core
for 8 to 9 more.** Not new: 10 % of its time in runs 15 and 16, 15 % here. It goes with the sound's decoder in all three logs: 0.5 to 2 ms lost in
frames in which that ran less than 3 ms, 4 to 8 in the others. The decoder has core 3 and goes before everything. The thread that draws
was allowed on cores 1 to 3, with 2 preferred, and Horizon moves a thread to whichever is idle for a moment and leaves it there.
Changed (not measured on the console yet):

- **The thread that draws runs on core 2 only** (`me2nx_draw_core`, `RexPinCurrentGuestThread`), and the SDK's sound thread, which goes before it, on core
  1 only. `[threads]` now says on which core it was.
- **The physics are on the main thread's core now.** Run 16's change never took place: the log said "goes first" without the core, because
  core 0 was not in those threads' mask. What made explosions better was the number of steps.
- What other lamps give an object is their light at its middle now, not the least that it must have (`Light::usual`): that was so careful
  that nearly nothing counted as lit already. The limit is 50 thousandths.

**Run 21 (that build, logging Full, three clips):** "fps is still really bad and lighting is worse". The shuttle bay: 26.8 to 29.4 frames a second.
The thread that draws was never ready without a core any more and was no longer the slowest: in the worst seconds **the renderer's
thread** had no moment to spare (27 ms of work, 4 in the system, 6 of waiting: 37.3 ms, which is the 26.8). Two causes:

- **The upload ring's cleaner stood behind the thread that draws.** A mistake of run 20's changes: it is on core 2 at the priority of the
  background work, and since the thread that draws no longer leaves that core, it came to its turn only when that one slept. The renderer's
  thread waits for it at each hand-over to the GPU: `armDCacheClean` took 128 to 141 ms of a second, in run 20 3 to 6. An image was done
  40 to 47 ms after the game's Swap and not 30, so one late frame could no longer hide. Now on core 0 and before the main thread
  (`OnCleanerThreadStart`). The SDK's sound thread is there too now, not on the renderer's core (`switch_audio_core_mask`).
- **3.4 ms of each frame for reading textures that do not change.** Not new: as long as there are runs of ME2. DAO-NX reads textures of one byte a
  texel whole in each frame, because Dragon Age's letters are in one. Here the shadows of the levels' lamps are: 14 MB a frame,
  and through the cache the four cores share. In all logs one such texture ever changed (128x256). `still_texture.h`: whole until 60
  checks found it the same, then by its lines; `[tex-still]` says how much is left. The checks of vertices and textures by their lines ask for
  all of them at once.

And the lamps: the second rule's fading showed as well (walls and crates got their light while one turned to them). **No lamp is left out
any more** (`me2nx_light_pass.cpp` says what was tried). That is up to 430 draws a frame more, on both threads; the two changes above have to pay for
them. They do: run 22.

**Shepard turning black on leaving the corridor is not from this:** run 14's clip, before any rule for lamps, has it at the same step and in the
same three to four frames. Either the game's own light for characters, or an older fault; not looked into.

**Run 22 (that build, logging on):** "performance is excellent now with no visible issues! The only issue I think I'm getting is the sound can get a
little bit laggy?" The shuttle bay's fight with every lamp: 30.00 frames a second. The renderer's thread 17.9 ms a frame (26.6), an image shown 1 ms
after it is done and not 12 to 20, 0.1 to 1.7 MB of still textures read a frame (14).

The sound: 67 gaps of 5 to 20 ms in seven minutes, in run 20 one, and 109 times the output was four or more requests behind (20, then 42). **The same mistake
a third time: the sound's threads have no order among the game's others, and the thread that draws stays on core 2 now.**

- Each 5.3 ms the SDK's sound thread calls the game [`sub_82FDB028`], which wakes XAudio2's thread `82FD7FD0` and waits for it. That one needs 0.1 ms, and stood
  on core 2 behind the thread that draws. It goes first on core 0 now.
- Wwise (`82E12D80`) makes a block of 21 ms at a time and needs 23 to 36 % of a core for that. Beside two threads that load it got a third of core 3, 10 ms at a time. It
  goes before the game's others there now (`switch_guest_thread_priority`), and what holds a lock it waits for does too.
- And when a block is late all the same, XAudio2 made silence although the output still had sound. Now the output waits for the block and plays what it has, and it has 53 ms and not
  24 (`me2nx_sound_queue.cpp`, from DAO-NX; `audio_switch_refill_frames`; `tools/tests/sound_queue`).

Not measured on the console yet.

## Looking into a problem

As in ME1-NX: the options menu's "Logging", `LOG=1 bash tools/mac/build_switch.sh` for a test build,
`banjo_renut_diag_resolve_trace` with `me2nx_diag_trace_scene_frames = "2,90,91"`, `me2nx_diag_frame_dump`
(`tools/frame_dump_png.py` makes PNGs), `tools/hitch_report.py`, `tools/stack_tree.py`.

Threads on the console: its C library has no detach (`std::thread::detach()` throws and ends the game; `build_switch.sh`
refuses it, `StartLongLivedThread` is the way), and its system never takes a core from a thread for one of a lower priority,
so nothing may wait for another thread without sleeping in between.
