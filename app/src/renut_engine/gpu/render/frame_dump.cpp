/**
 * @file    gpu/render/frame_dump.cpp
 */
#include "renut_engine/gpu/render/frame_dump.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <unordered_map>
#include <vector>

#include <rex/cvar.h>

#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/backend/video_internal.h"
#include "renut_engine/gpu/banjo_renut_tuning.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/render/surfaces.h"
#include "renut_engine/gpu/render/textures.h"

REXCVAR_DEFINE_BOOL(me2nx_diag_frame_dump, false, "ME2/Diagnostics",
                    "The colour targets of the traced frames (banjo_renut_diag_resolve_trace) as files in frame_dump/ "
                    "next to the NRO. Each such frame takes some seconds")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace renut::gpu {
namespace {

struct Image {
  std::unique_ptr<plume::RenderBuffer> buffer;
  std::string name;
  uint32_t width = 0, height = 0, row_texels = 0, texel_bytes = 0;
};
std::vector<Image> g_images;
// The last writes each target was dumped at, by its generation.
std::unordered_map<uint64_t, uint64_t> g_dumped;
uint64_t g_last_generation = 0;  // the target the last draws went to
constexpr size_t kMostImages = 48;  // ~4 MB each

bool On() {
  static const bool on = REXCVAR_GET(me2nx_diag_frame_dump);
  return on && banjo::renut_gpu::ResolveTraceOn();
}

} // namespace

bool FrameDumpSurfaceLocked(HostSurface *surface, const std::string &why) {
  if (!On() || !surface || surface->depth || !surface->texture ||
      surface->samples != plume::RenderSampleCount::COUNT_1 || g_images.size() >= kMostImages ||
      !Video::EnsureCommandListLocked())
    return false;
  if (const auto it = g_dumped.find(surface->generation); it != g_dumped.end() && it->second == surface->writes)
    return false;
  g_dumped[surface->generation] = surface->writes;
  auto &s = State();
  Image image;
  image.width = surface->scale.Size(surface->width);
  image.height = surface->scale.Size(surface->height);
  image.row_texels = (image.width + 63) & ~63u;
  image.texel_bytes = plume::RenderFormatSize(surface->format);
  image.buffer = s.device->createBuffer(
      plume::RenderBufferDesc::ReadbackBuffer(uint64_t(image.row_texels) * image.height * image.texel_bytes));
  if (!image.buffer)
    return false;
  image.name = fmt::format("f{:05}_{:02}_{:08X}_{}x{}_fmt{}.raw", TextureFrameLocked(), g_images.size(),
                           surface->guest_va, image.width, image.height, int(surface->format));
  RGPU_INFO("[trace] image {}: {}", image.name, why);
  TransitionSurfaceLocked(surface, plume::RenderTextureLayout::COPY_SOURCE);
  const plume::RenderBox box(0, 0, int32_t(image.width), int32_t(image.height));
  s.command_list->copyTextureRegion(
      plume::RenderTextureCopyLocation::PlacedFootprint(image.buffer.get(), surface->format, image.width, image.height, 1,
                                                        image.row_texels),
      plume::RenderTextureCopyLocation::Subresource(surface->texture.get()), 0, 0, 0, &box);
  g_images.push_back(std::move(image));
  return true;
}

bool FrameDumpBeforeTargetsLocked(HostSurface *next) {
  if (!On())
    return false;
  const uint64_t generation = next ? next->generation : 0;
  if (generation == g_last_generation)
    return false;
  HostSurface *last = g_last_generation ? SurfaceByGenerationLocked(g_last_generation) : nullptr;
  g_last_generation = generation;
  return FrameDumpSurfaceLocked(last, "the draws go to other targets");
}

void FrameDumpEndLocked() {
  g_dumped.clear();
  g_last_generation = 0;
  if (g_images.empty())
    return;
  if (Video::EnsureCommandListLocked())
    detail::SubmitAndWaitLocked(State());
  const std::filesystem::path dir = banjo::renut_gpu::NextToExecutable("frame_dump");
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  size_t written = 0;
  std::vector<char> rows;
  for (Image &image : g_images) {
    const auto *data = static_cast<const char *>(image.buffer->map());
    if (!data)
      continue;
    const size_t row = size_t(image.width) * image.texel_bytes, pitch = size_t(image.row_texels) * image.texel_bytes;
    rows.resize(row * image.height);
    for (uint32_t y = 0; y < image.height; ++y)
      std::copy_n(data + y * pitch, row, rows.data() + y * row);
    image.buffer->unmap();
    std::ofstream out(dir / image.name, std::ios::binary);
    if (out)
      out.write(rows.data(), std::streamsize(rows.size()));
    written += out ? 1 : 0;
  }
  RGPU_INFO("[trace] {} of {} images written to {}", written, g_images.size(), dir.string());
  g_images.clear();
}

} // namespace renut::gpu
