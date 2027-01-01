/**
 * @file    gpu/render/frame_dump.h
 *
 * ME1-NX (2026-12-30, run 3: a smearing title screen). A diagnostic: the colour targets of a traced frame
 * (banjo_renut_diag_resolve_trace) as files next to the NRO (me2nx_diag_frame_dump), one at every resolve and every change
 * of targets, named by the numbers the "[trace] image" lines of the log give. tools/frame_dump_png.py makes PNGs of them.
 */
#pragma once

#include <string>

namespace renut::gpu {

struct HostSurface;

// Records the copy of 'surface' (a colour target) as it is now; nothing when it was dumped since its last write, or when
// this frame is not dumped. True when a copy was recorded: the framebuffer has to be bound again.
bool FrameDumpSurfaceLocked(HostSurface *surface, const std::string &why);

// Before other targets are bound: dumps the target the last draws went to.
bool FrameDumpBeforeTargetsLocked(HostSurface *next);

// The end of a traced frame: waits for the GPU and writes the files.
void FrameDumpEndLocked();

} // namespace renut::gpu
