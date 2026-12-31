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
  the count by the samples a pixel.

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

A release writes no log (`log_to_file`, `switch_profile_report` and the diagnostics are off in the built-in settings;
`me2.toml` turns them on). The log has a `[gc]` line a collection and a `[glyphs]` line a font.

`tools/tests/native_cpu`: `native_test.py` runs the game's own code (in an interpreter) and the native file on the same
memory and compares; `planted.py` checks that it notices mistakes; `gc_threads.sh` is the collection's threads on a heap of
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
