# ME1-NX plan

*Mass Effect* (Xbox 360), statically recompiled for the Nintendo Switch, following the route of DAO-NX and DAO2-NX
(*Dragon Age: Origins* and *II*): ReXGlue codegen for the CPU, Renut (a Direct3D-level renderer) on deko3d for the GPU,
the SDK's Xbox 360 runtime for the rest.

## The game (2026-12-30, read from the disc's files)

| | |
| :--- | :--- |
| `default.xex` | title `4D5307E8`, media `38575660`, version 0.0.0.21, 5.6 MB; no title update is used |
| Image | base `0x82000000`, 16,515,072 bytes, entry `0x828121D0` |
| XDK | **2.0.4802**, Direct3D linked as `D3D9LTCG` (DAO: 8276, DA2: 11775) |
| Engine | **Unreal Engine 3** with BioWare's additions: 2,194 `.xxx` packages, LZO compressed |
| Audio | **ISACT** (604 `.isb` banks) |
| Video | **Bink** (53 files): decoded on the CPU by the game's own linked code |
| Physics | PhysX |
| Shaders | 403,801 compiled Xenos shaders in the packages' `ShaderCache` objects, **30,135 different** (227 vertex, 29,908 pixel); 30,830 with the two DLC's. DA2 had 737 |
| DLC | Bring Down the Sky (`PIRS`, 266 MB) and Pinnacle Station (`LIVE`, 258 MB), STFS type 2 |

## Targets

Locked 30 fps: handheld 540p -> 720p with FSR, docked 720p -> 1080p with FSR, with very small overclocks. The starting
point was the profile of the sister ports, CPU 1224 / GPU 460 MHz handheld; `config/sys-clk/config.ini` has had CPU 1326 /
GPU 537 MHz since run 20, what the sessions ran with and the user's choice. Docked: CPU 1785 / GPU 768; RAM 1600 MHz in both. DLC support and the options menu on L+R+Minus with the same options.

## Phases

1. **Base and codegen**: DAO2-NX's tree, ME1's manifest, overrides and options; the generator runs clean. Done.
2. **Direct3D map** for XDK 4802 (`tools/me2nx_d3d_map.py`), the device layout and the hooks. Written and compiled; all 30
   hooks replace the game's functions in the linked program, and no direct call goes past one.
3. **Milestone 1**: an NRO that builds, boots and logs. Done (2026-12-30).
4. **Shaders**: `tools/mac/build_shaders.sh` over all 30,830 (disc and DLC: `tools/me2nx_extract_shaders.py --dlc`). Done.
5. **Playable**: rendering faults, saves, sound, movies, the DLC, the options menu. The beginning of the game plays and
   saves; open: the water's ripple rings and a blue glow around lamps are too bright, the DLC's missions, docked play.
6. **Performance** to the targets, then the release (source, forwarder and clock profile only).

## Direct3D

`tools/me2nx_d3d_map.py` holds the functions and the two state tables, each pinned by patterns that match one function
only; it writes `me2nx_hook_map.h`, whose hashes the device creation hook checks at start-up.

- Device creation is a function of the engine's with the Direct3D code inlined (`sub_82234D98`: the device is static
  memory, given in `r3`), so its hook does what the original does without the GPU.
- The link-time optimisation folded and inlined many small functions: the state setters stay the game's own code and the
  renderer reads the device fields they write.
- **Predicated tiling** (`BeginTiling` `sub_827585F0`, `EndTiling` `sub_82758B88`): the engine draws its scene with 2x
  MSAA in two tiles, 1280x512 and 1280x208. As in DAO, the renderer draws it once, whole and single-sample.
- The engine asks for presentation interval 2: its own 30 fps lock.
- **High-precision blending** (`sub_82220CE0` and the three after it, one a target) rewrites the bound surface's own
  header: colour format 3 (7e3) becomes 12, 2 becomes 10, the same pixels blended with more bits. The game switches it on
  its HDR scene within a frame, and the render thread reads the header a little later, so either can be found there:
  `ColorInfoFormat` (`render/format.h`) makes them one.
- **Greyscale textures have a gamma curve too**: the game sets the Xenos gamma sign on every texture whose `SRGB` is on
  (`sub_826F1CB8`), and `PF_G8` ones (`Fmt8`) are such: the masks of the effects, the specular powers. No host has a
  one-component sRGB format, so they are converted to R16 (`TexelConversion::Gamma8`, `ApplyGamma` in
  `render/textures.cpp`). Read as they are, their dark borders were 13 times too bright: red squares around a glow.
- **What a target can hold**: the HDR scene's 7e3 format keeps 0 to 31.875 and an alpha of 0 to 1, and the Xenos brings
  a pixel shader's colour into that range before it blends. The host target is 16-bit float, so the pixel shaders do it
  themselves as their last step (`rtclamp` in `tools/deko3d_glsl_opt.py`, `OutputBounds` in `render/draw.cpp`): without it
  negative glows took light away and left black spots around the lamps. The program and the shader files belong together
  from here on: shaders with the step need a program that fills the bounds.
- **The motion blur's velocity target** (16_16) keeps 0 to 1 with 0.5 for "still", resolved without an exponent bias
  (`me2_renut_fixed16_resolve_range` is off here; ME2's port multiplied it by 32, and every moving mesh was blurred at
  the greatest speed).
- Occlusion queries: Unreal's reader (`sub_826E7C98`) loops up to 100,000 times until the answer is there, then divides
  the count by the samples a pixel (2, as the console draws; the renderer draws one, so the count is given times 2).
- **Lens flares take the count itself** (`sub_82393998` keeps it for a light; `sub_82714FA8` and `sub_82714120` make it a
  brightness: the visible pixels against 1 % of the screen times the flare's size). The answer for culling when the GPU is
  late, "visible", was a flare at full strength: blue streaks flashing over the walls of the Citadel. A flare keeps its
  last count now (`me2nx_flare_counts.h`).

## Threads

The XEX's main thread starts the game thread, names it "Main Thread" and then only sleeps. "RenderingThread" makes the
Direct3D calls, "AsyncIOSystem" reads the files.

## Shaders

Unreal Engine 3 compiles a pixel shader for each material with each kind of light and vertex format, and every package
carries the ones it needs. All of them are compiled on the computer, 137,929 variants
(394 MB), and go to the console as one compressed file of 90 MB (`deko3d_shaders.bin`, `tools/deko3d_pack_cache.c`), which
is read into memory behind the preparation screen at every start (`me2nx_startup_prewarm`), as memory is lost when the game
closes; then the pipelines earlier sessions drew with are built (`pipeline_list.bin`). Before that (runs 1-8) each variant
was read from the SD card when first needed: 3 ms, up to 47 ms, 30 s of the card's time for one level.
The variants: `every_shader_pipelines` in `tools/deko3d_variant_cache.py`. When the game makes a pixel shader (at
a level's load), a worker unpacks its generic variants ahead (`me2nx_shader_preload`).

The engine works around Direct3D in two places, both hooked (`d3d/hooks/shader.cpp`): it makes the D3D object of a
package's pixel shader itself (`sub_826EAD80`), and for each bound shader state it copies the vertex shader, binds the copy
to the vertex declaration and strides (`D3DVertexShader_Bind`, `sub_8222F850`) and draws with no declaration set.

## Stutters

The game's own thread has ~18 ms of work in a frame of 33, so a one-off of more than ~12 ms shows. `rex_hitches.log` (test
builds: `switch_profile_stacks`, `switch_profile_hitches_only`) has the call stacks of every frame over 45 ms;
`python3 tools/hitch_report.py rex_hitches.log --elf out/deployments/<id>/me2.elf` names the functions. The recorder itself
costs a pause of 80 to 90 ms every 10 s (run 12): it is off unless a stutter is being looked for.

What it found is native now (`app/me2nx_src/me2nx_native_cpu.cpp`; times on the console, CPU 1326 MHz):

- Unreal's garbage collection (`sub_82302CF0`), every 30 s and whenever a fight asks for it: 55 to 60 ms. Run 12's version
  had prefetches (the recompiler drops `dcbt`), still on one core, and was a quarter faster. Run 14's shares the marking
  between the game's thread and three helpers, one a core (`me2nx_native_gc`, `me2nx_native_gc_helpers`): 15 to 20 ms with
  65,000 objects, 350,000 references. The one every 30 s no longer makes a long frame.
- Scaleform's glyph packer (`sub_82B5FE38`), ~80 ms for each movie opened for the first time; 4 to 6 ms in run 14
  (`me2nx_native_glyph_packer`).
- The next object of a class (`sub_82210970`), 30 ms when a script asks, and the number of a name (`sub_82389648`), 27 ms in
  one frame of a dialogue (`me2nx_native_lookups`).

Busy fights (run 14, and the user at 1785 MHz: gone there) had stretches of up to a second at 18 to 25 fps: the game's
thread with ~48 ms of work a frame, the GPU not late, most of them beginning at a collection and with the SD card busy. What
is done about it:

- Where a frame of that thread goes is measured (`app/me2nx_src/me2nx_tick.h`, `.cpp`): `[tick]` lines in a test build
  (`LOG=1 bash tools/mac/build_switch.sh`), the longest frame of each second and the average of every 10 s.
- Loading in play (`UObject::ProcessAsyncLoading`, `sub_8231BAD0`) has fixed times in the game: 5 ms a frame, 3 more while a
  map is prepared, 20 more when that is urgent. It gets what the rest of the frame leaves, at least 3 ms
  (`me2nx_loading_budget`).
- The deletion after a collection (`sub_823029B8`) stops after 2 ms, but the game looks at the clock only every 100 places:
  now after every object, and with 1 ms when the frame is full.
- A profile-guided build (`tools/mac/pgo_merge.sh` has the steps; README, step 8), recorded in run 16.
- The game's memcpy, memmove and memset are the host's (the first was the most executed function of the profile).
- A save's commit to the console's storage is done by a thread of its own (`me2nx_switch_save.cpp`), 1 s after the last write.
- `tools/fetch_ahead.py`: the game walks through some 750 actors and their components several times a frame, and a quarter
  of its thread's busy time was single instructions waiting for the memory of the next one (run 19's samples). Nine of those
  loops ask for it early.
- The guest's clock is read without a lock (`sdk/src/core/clock.cpp`; ~3,000 reads a frame), and names asked for with the
  program's own texts are kept by the text's address (`me2nx_object_names.h`).

The game thread's work in the slowest 10 s of play, handheld at 1326 / 537 MHz (not the same fight each time):

| Run | Build | Work a frame | Frames a second |
| :--- | :--- | ---: | ---: |
| 14 | before all this | ~48 ms (a second at a time) | 18 to 25 |
| 18 | profile-guided, native copies | 36.9 ms | 27.5 |
| 19 | the same, with the stack recorder on | 38.8 ms | 25.8 |
| 20 | memory fetched ahead, clock, names | 33.8 ms | 29.4 |

What is left there is spread thin: actors 15 ms, the world's tick 12, the HUD 4.5, no function above 4 %.

Threads on the console: its C library has no detach (`std::thread::detach()` throws and ends the game: run 13's first build,
at the first collection; `build_switch.sh` refuses it now, `StartLongLivedThread` is the way), and its system never takes a
core from a thread for one of a lower priority, so nothing may wait for another thread without sleeping in between.

Still there: ~150 ms when some menus open, single frames of 40 to 60 ms in fights (many actors at once, level scripts), an
autosave's own packing, and a full collection with its deletions (28 to 110 ms, at loads).

The Citadel's Presidium was the other way round: the GPU's 28 to 32 ms a frame at 537 MHz (853x480), the CPU not late
(run 22; dynamic resolution was at its floor). What that log led to, and what it gave (run 23: the GPU 25 to 28 ms, mostly
at 960x540; the cutscene into the Citadel 29.8 to 29.9 fps at 853x480):

- **The bushes, 9.4 ms.** The game draws leaves twice, a depth pass with the leaves' shape cut out, then colour with the
  same cut and depth writes on; a draw that discards and writes depth has its depth test after the pixel shader, so every
  hidden leaf was shaded. The colour draw of a mesh the depth pass has drawn goes without the depth write now and is tested
  first (`me2nx_renut_masked_early_z`, `render/masked_depth.h`; test: `tools/tests/masked_depth`). The match is exact: index
  range, vertex buffer, the object's matrix (vertex constants 1 to 4), the depth target since its last clear. Both passes'
  vertex shaders have the same position arithmetic, so the depths are equal bit for bit.
- **FSR's upscale, 4 ms in every scene.** A pixel whose 12 neighbours differ by 8 of 255 at most takes the bilinear sample:
  half of the pixels, the picture changed by 0.34 of 255 (`tools/tests/easu`, a model on the computer).
- **FXAA, 0.9 ms with "Anti-aliasing" off.** The pass did not ask the setting.

  In run 23: the leaves' colour 6.3 -> 4.1 ms, the upscale 4.0 -> 2.4 to 3.0 ms, FXAA 0.9 -> 0.

With the GPU on time, run 23's Citadel still had 30 to 47 of 300 frames over 34 ms, by the game's own thread: 12.7 to 14.9 ms
of actors and 7 to 8.4 of the world a frame, a collection of 14 to 20 ms every 3 to 10 s, streaming. What that led to
(2026-12-31):

- **One frame in hand** (`me2nx_frame_in_hand`, `me2nx_frame_pacing.cpp`, `me2nx_frame_queue.h`). The 30 fps cap was a timer of its
  own, not the screen's refresh (`banjo_display_sync` never started with `me2_fps_limit` on), and an image was shown as soon
  as it was there, so each late frame stayed for three refreshes. Now each image has a place two refreshes after the one
  before it (swap interval 2), and the game may go on 2.5 refreshes before that place: a frame of 40 to 48 ms between
  shorter ones is not seen. `tools/tests/frame_queue` has the model it was sized with; the price is 7 to 15 ms of input lag.
  `[display]` in the log has how many images were shown for 2, 3, 4 refreshes; the frame counter counts those images.
  Run 24, the Presidium's walkway at 960x540: every image for two refreshes where the game keeps up, and 5 to 20 of 290 for
  three (29.0 to 29.8 fps) where 67 to 112 of the game's own frames were over 33.3 ms.
- **Characters out of sight** (`me2nx_unseen_pose_every`, `me2nx_skeletons.cpp`, `me2nx_pose_rate.h`). Every skeletal mesh has
  Unreal's `bUpdateSkelWhenNotRendered` on, so everyone in the loaded levels got new bones every frame: a quarter of the
  thread's work in run 19's stacks. A mesh not rendered for a second, farther than 15 m, without root motion or physics
  takes a new pose every third frame (every fourth since run 26); its animations' time and notifies go on. `[skeletons]` counts them.

Run 24 on what is left there: the game's thread needs 32 to 33 ms a frame on average (actors 15 to 17, of which ~120
skeletons 8; the world 7 to 10; the HUD 4), so any burst shows. A third of the skeletons are out of sight; only 19 to 28 of
them kept their pose. Then (2026-12-31):

- **Not for characters in view.** One build gave small ones (a person 20 m away) a pose every second frame. The size was
  taken from the camera of play, and in a cutscene the picture is not that camera's: people close up moved at half the rate
  (run 25). Everyone rendered in the last second has a pose in every frame now. The
  turn of the others is the actor's, for all of its skeletons: a head hangs on its body's bones.
- **The bones natively** (`me2nx_native_bones`, `me2nx_bones.h`): ComposeSkeleton and the matrices for the GPU, the same bits.
- **Memory asked for ahead**, as for the actors (`tools/fetch_ahead.py`): the next skeleton's component, mesh, bones and
  animation nodes while one ticks (`Ahead` in `me2nx_skeletons.cpp`; in run 19's stacks 29 % of the tick's own samples were on
  its first look at the mesh), a physics asset's bodies, the display list of a HUD movie, the next run of free blocks.

Run 25: the first view over the Presidium after the ship has docked, 3.5 seconds at 19 fps, all three late. The engine's
drawing thread took 52 ms a frame for ~4,000 draws, the GPU up to 56 at 853x480, the game's thread 22. What it led to
(2026-12-31; run 26: every answer in time, the view far smoother):

- **Late occlusion answers.** An answer the GPU had not written yet was "visible", so a slow frame drew ~250 objects of ~600
  that are behind something, which made the next one slow too; and 3 ms of every such frame were spent waiting for answers
  that could not come. An object found hidden ten times in a row now stays hidden for a late answer; it can appear one frame
  late at most. The history is the object's (`me2nx_occlusion_history.h`, test: `tools/tests/occlusion_history`): the engine's
  queries come from a pool and one stands for up to eight hidden objects.
- **The scene stays in its target across a shadowed light** (`me2nx_renut_scene_keep`, `render/draw.cpp`): UE3 copies the
  scene out of EDRAM, draws the light's shadows there and copies it back, five passes over the picture a light here, 7 to
  9 ms of the GPU's time. Both copies are left out, and made after all when anything else touches either side. `[scene-keep]`
  counts them.
- **The engine's lists of meshes and its loops over the primitives** (`tools/fetch_ahead.py`; `tools/tests/fetch_ahead`):
  their next entries are asked for early; single first looks at them were 10 of the 52 ms.
- **Draws are handed over without needless copies** (`gpu/backend/queued.cpp`): 8 of the 52 ms. What a draw changes of the
  device's state is found first, then stored in exactly that much memory that nobody clears; the frame with 4,000 draws no
  longer asks the system for memory.

Run 26: firing on the Presidium, 25 to 29 fps, the GPU in time (28 ms at 480p). The game's own thread takes 39 to 45 ms a
frame there, 30 when nobody fires. What it led to (2026-12-31; played since and much smoother by eye, without a log, so
without figures):

- **Characters out of sight** (`me2nx_skeletons.cpp`): 88 of 118 skeletons had not been seen for a second and 67 of those took
  every pose, because someone in view was within 15 m. What counts now is the distance from where the picture is taken (10 m;
  the rendering thread's own view, handed on with the occlusion queries, so it is right in cutscenes too). The others take a
  pose every fourth frame, every second one within 8 m of someone in view, whose shadow and theirs may be in the picture.
- **The names of a class's properties** (`me2nx_property_names.h`): the weapon's visual effect asks for them in every frame it
  lives, 2 ms. Made once a class; now and then compared with the game's own.
- **Areas stay loaded** (`me2nx_keep_levels`, `me2nx_levels.cpp`): two areas took turns being loaded and collected every two
  seconds, 15 to 25 ms each time. With 64 MB of the console's memory free, what is not needed waits for the next collection
  there is anyway, and is still there when it is needed again. `[levels]` names each area that comes and goes, with the free
  memory.
- **The collection's lists are kept**: a new one each time had its helpers wait for the memory allocator's lock, 3 of 17 ms.
- The first line of an actor's components is asked for ahead too (`tools/fetch_ahead.py`).

Run 27, a new game on v0.1.1: in the opening on the Normandy the background moved every second frame only, while Shepard
moved in every one. The cutscene's camera hangs on a bone of a skeleton that is never rendered, so it counted as out of
sight, and with it more than 10 m away its pose waited. In the 1,768 level packages 427 `CameraActor`s are attached to a
`SkeletalMeshActor` (423 to a bone) and none to a character or a `BioInert`; a conversation's cameras are the bones of its
`BioStage`. So only `Pawn`s and `BioInert`s may go without a pose now (`me2nx::MayWait`, test: `tools/tests/pose_rate`);
`[skeletons]` counts the others. (Changed after run 28, below.)

Run 28, the fix played: the picture moves in every frame (mean change from frame to frame 5.4 to 6.9 in the docking scene;
v0.1.1 had 0.3, 2.1, 0.3, 2.5 on the Normandy). 27.5 to 30 fps in all 49 stretches of 10 s, 27.9 to 30 on the Presidium.
What it costs: nearly all the skeletons that went without a pose were such rigs. The levels' `BioPawn`s have
`bUpdateSkelWhenNotRendered` off (252 of 260 on the Citadel), so the engine leaves theirs out by itself. On the Presidium 1 to
2 skeletons a frame wait now, 20 before, with 22 to 26 rigs there. The same view of space with 65 rigs took 5.3 ms instead
of 3.5: 0.03 ms a rig, so about 0.5 ms a frame on the Presidium.

So the rule after run 28 (`me2nx::MayWait`):

- `SkeletalMeshActor`s and everything unknown take every pose.
- `Pawn`s and all `BioArtPlaceable`s (`BioInert`, `BioDoor`, `BioUseable`, `BioContainer`) may wait: no camera and nothing on
  a bone hangs on the last three in any level.
- A `BioStage` may wait while it is more than 80 m from the picture and from the game's camera. The Citadel's rigs are these: 20
  to 27 stages were loaded where the log counted 22 to 26 rigs, 16 to 18 of them that far away. A conversation reads its
  cameras in one function, `sub_82736CF8`, from the bones of the stage's own skeleton, and in the 435 stages of the levels
  no camera is more than 34 m from its stage before an animation moves it. Whether the picture is taken by the player's
  camera does not tell a conversation from play: it is in both.

Run 29, played with that rule: on the Citadel 9 to 13 stages wait and 11 to 34 skeletons a frame go without a pose in play (1
to 2 before), cutscenes and conversations right by eye. 26.4 to 30 fps in stretches of 10 s, 30 in most.

The Council's holograms flash in a steady rhythm. The game's hologram material has a flicker of its own (`hFlicker`, a sine
of the time far faster than the frame rate), so this is taken as the game's look and left alone. Not traced: whether the
Council's red overlay uses that material.

Their orange glow shines through whoever stands in front of it, and stays for a moment when they are gone. The glow is a
`BioSunActor`: its sprites are in the foreground group, over everything, and are dimmed by how much of a small sprite is
visible; it has a fade of its own of 2 s. That test (`sub_827E2D10`) is asked at the end of the depth pass (`sub_824F6890`),
before the picture is drawn, and the depth pass (`sub_824F6DB0`) can leave out an object whose matrix is not the one of the
frame before. So the game's own code lets it shine through people who move. Left alone; not compared with an Xbox 360, and
not traced on the console whether the person in the picture was left out.

The GPU profile's lines have the indices a frame beside the draws, to tell what costs pixels from what costs triangles, and
`[masked-depth]` says how many leaves' draws go the new way.

A release writes no log until "Logging" is turned on in the options menu (`me2nx_logging`, `me2nx_logging.cpp`: the log, `[tick]`,
`[spike]`, `[input]` and the GPU's time by pass and pixel shader, also of the slowest frame alone, from that moment on, no
restart). "Full" is that and the stack sampler, whole stacks of the game's thread, the engine's drawing and the
renderer's into `logs/rex/`, until the game ends: `rex_trees.bin` (a tree of calls every 5 s: `tools/stack_tree.py`; test:
`tools/tests/stack_tree`) and `rex_hitches.log` (the long frames sample by sample: `tools/hitch_report.py`). They are written
by a thread of the lowest priority; until run 26 the report was made by the sampler itself, which held the game for 80 to
140 ms every 10 s. The other diagnostics are only in `me2.toml`. The log has a `[gc]` line a collection and a `[glyphs]` line a font.

`tools/tests/native_cpu`: `native_test.py` runs the game's own code (in an interpreter) and the native file on the same
memory and compares (`--only bones`: the skeletons, `--only properties`: the property names); `planted.py` checks that it notices mistakes; `gc_threads.sh` is the collection's threads on a heap of
the game's size, with ThreadSanitizer too.

## Looking into a frame

`banjo_renut_diag_resolve_trace` with `me2nx_diag_trace_scene_frames = "2,90,91"` (the frames counted from the first tiled
scene) logs a frame's clears, resolves and target changes; with `banjo_renut_diag_draw_log_s = 1` and
`me2nx_diag_draw_log_trace` every draw; with `me2nx_diag_frame_dump` each target as an image in `frame_dump/` beside the NRO,
which `tools/frame_dump_png.py` makes PNGs of.

## Codegen notes

- 921 functions in `app/me2nx_overrides.toml`, each reached only through a pointer or a table, with its evidence.
- Register audits (`tools/read_before_write.py`, `tools/non_argument_audit.py`): what is left is explained in
  `app/me2nx_codegen_flavor.toml` (the stack probe and two C++ exception dispatchers keep a register in the context). On the
  final code: 23 hand-over reports, all calls of `sub_826710B0` and `sub_827F6558`, whose jump tables are read past their
  end; the extra cases never run.
- `setjmp` (`sub_82ACA670`) and `longjmp` (`sub_82ACA550`) are the host's. The seven callers of `setjmp` keep their
  registers in the context, so `longjmp` brings them back.
