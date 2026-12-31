// banjo-nx (2026-10-17): Renut's renderer on plume's deko3d back end (renut_gpu_backend = "deko3d",
// docs/deko3d-renderer.md). The game shaders' GLSL package in the NRO (tools/deko3d_shader_package.py) and the DKSH
// cache of compiled variants on the SD card.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace plume {
struct RenderDevice;
struct RenderShader;
}  // namespace plume

namespace banjo::renut_gpu::deko3d {

// Whether the NRO carries the GLSL package (Switch builds made with one).
bool PackageAvailable();

// sa2-nx (2026-10-20, 1.0.3.1): whether the GLSL packages in use draw right above 1x (made without
// tools/deko3d_glsl_opt.py's pass scale1, as the installer page makes them from 1.0.3.1 on). Read once (logged when
// not); render/surfaces.cpp keeps 1280x720 otherwise.
bool PackageScales();

// The deko3d shader (plume::Deko3DShaderBlob) of a game shader by its container hash, or null (logged once).
std::unique_ptr<plume::RenderShader> CreateGameShader(plume::RenderDevice *device, uint64_t hash);

// The boolean specialization constants (ids 1000..1255) a game shader has, as ShaderBoolSpecMask gives them.
bool BoolSpecMask(uint64_t hash, uint32_t mask[8]);

// peggle2-nx (2026-10-20): how many game shaders of the shader table have no GLSL in any package (the NRO's, or
// deko3d_glsl.bin beside it): a build without translated game shaders before the installer's file is there.
size_t MissingGameShaders();

// The DKSH cache next to the NRO (deko3d_shaders.bin): what it holds is read at start; variants the console compiles
// are added to it (written by Save, and by a periodic save while the game runs). Installed into plume before the
// device is made.
void InstallShaderCache();

// mgr-nx-deko (2026-10-22): the startup preparation. Every game shader of the GLSL package with its default variant
// loaded on 'device' (a deko3d one), compiled first where the DKSH cache lacks it (and added to the cache), so no draw
// compiles a shader later. 'progress' after each shader. false on another back end (nothing done).
// ME1-NX (2026-12-30): with the shader pack (tools/deko3d_pack_cache.c) every compiled variant is read into memory
// instead, still compressed: some seconds for all 137,929; a draw then unpacks its own in microseconds.
struct PrewarmProgress {
  uint32_t done = 0, total = 0, compiled = 0, failed = 0;
};
bool PrewarmGameShaders(plume::RenderDevice *device, const std::function<void(const PrewarmProgress &)> &progress);
// ME2 (2026-10-27): any thread: a running PrewarmGameShaders stops after its current shader (the background
// preparation, me2_startup_prewarm_background, before the renderer shuts down).
void CancelPrewarm();
void SaveShaderCache();

// ME1-NX (2026-12-30): the generic variants of a pixel shader the game has just made (the ones a draw needs at once:
// depth writes on and off), read from the DKSH cache on a worker thread, so its first draw does not read the SD card.
// What the cache lacks is left to the draw. The number of variants loaded; 0 on another back end.
uint32_t PreloadGameShader(plume::RenderDevice *device, uint64_t hash);

// ME1-NX (2026-12-30): since the start, for the [spike] lines: variants unpacked from the pack, and compiled by uam.
struct ShaderReads {
  uint64_t unpacked = 0, compiled = 0;
};
ShaderReads ShaderReadTotals();

// One line for the renderer's report: compiles, cache hits, memory.
std::string Report();

// Dunwall (2026-11-12): the DKSH cache's reads since the last call (count, time reading, time waiting for its lock,
// the slowest), for the pipelines' 10 s report.
std::string DkshReadReport();

}  // namespace banjo::renut_gpu::deko3d
