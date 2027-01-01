"""Mass Effect 2's Direct3D map for Renut: where its (XDK 2.0.7978, linked with link-time code generation; default.xex
0.0.0.1) Direct3D functions and state tables are, each pinned by instructions read in Mass Effect 2's own code. From
ME1-NX's tool; most patterns are DAO-NX's.

  python3 tools/me2nx_d3d_map.py                  # checks every entry against the generated listings and the image
  python3 tools/me2nx_d3d_map.py --states         # also prints the render / sampler state tables
  python3 tools/me2nx_d3d_map.py --write-header   # then writes app/src/renut_engine/gpu/d3d/me2nx_hook_map.h (HOOKED)

Needs out/default_image.bin (the image tools/mac/codegen.sh dumps) and app/generated/.

The device (24192 bytes) has the fields of Dragon Age: Origins' device (XDK 8276, 24064 bytes) at DAO's offsets.
VdGlobalDevice's import slot is 0x82000800.
What differs from DAO's Direct3D for the hooks: the link-time code generation leaves out what every caller passes alike.
  - Direct3D_CreateDevice(presentation parameters) makes the one device and stores it in the engine's own global.
  - D3DDevice_ClearF has no stencil, D3DDevice_Resolve no level (its slice, colour, Z and stencil move up),
    D3DDevice_DrawIndexedVertices no base vertex index, D3DDevice_BeginTiling no colour and stencil.
  - D3DDevice_EndTiling does not resolve: the engine resolves each tile itself.

Every pattern is a regular expression matched against whole instructions of the listing (tools/me2nx_listing_index.py);
"{Name}" stands for the address of an entry already in the map ("bl {KickOff}"), "!pattern" must match no instruction,
and "#max N" limits the function to N instructions. An entry is accepted when its patterns match exactly one function
in the Direct3D block, and it is the address given.
"""
import argparse
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import me2nx_listing_index  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = 0x82000000
D3D_BLOCKS = ((0x82A7E000, 0x82AA2000),)


def in_d3d(address):
    return any(lo <= address < hi for lo, hi in D3D_BLOCKS)


RENDER_STATE_TABLE, RENDER_STATES = 0x83364A80, 101
SAMPLER_STATE_TABLE, SAMPLER_STATES = 0x83364F70, 20
FOLDED_GETTERS = {}  # getters the linker folded with functions of the game (none here)

# (address, name, patterns). Order matters: a pattern may name an entry above it.
MAP = [
    (0x82A7FAD8, 'Direct3D_CreateDevice', [r'stw r\d+,10888\(r\d+\)', r'std r\d+,10880\(r\d+\)']),
    (0x82A90A68, 'KickOff', [r'lwz r11,13232\(r31\)', r'lwz r3,48\(r31\)']),
    (0x82A90810, 'KickOffSegment', [r'lwz r30,14928\(r3\)', r'lwz r\d+,13540\(r\d+\)']),
    (0x82A90020, 'NewSegment', [r'lwz r\d+,13516\(r\d+\)', r'lwz r\d+,23980\(r\d+\)', r'lwz r\d+,14940\(r\d+\)']),
    (0x82A8F8A8, 'BeginRingBig', ['rlwinm r30,r4,2,0,29', 'bl {KickOff}', 'bl {NewSegment}']),
    (0x82A8FC50, 'RingBufferDeviceAllocate', [r'lwz r11,0\(r5\)', r'stw r11,0\(r29\)']),
    (0x82A91028, 'SetRingBufferParameters', [r'lwz r11,14904\(r31\)', r'stw r\d+,14836\(r\d+\)']),
    (0x82A950F8, 'D3DDevice_Swap', [r'stw r\d+,16560\(r\d+\)', r'stw r\d+,10928\(r\d+\)']),
    (0x82A90B68, 'BlockOnFence', [r'lwz r11,10896\(r3\)', r'lwz r10,10908\(r3\)', r'lwz r11,13232\(r3\)']),
    (0x82A7F888, 'CBlocker_Check', [r'lwz r11,10896\(r29\)', 'cmplwi cr6,r11,5000']),
    (0x82A94BC0, 'SynchronizeToPresentationInterval', ['ori r11,r11,16', r'stb r11,10941\(r31\)',
                                                       r'lwz r11,13596\(r31\)']),
    (0x82A90C60, 'RingCallback', [r'ori r\d+,r\d+,21504']),
    (0x82A8E498, 'D3DDevice_BeginVertices', ['mullw r9,r5,r6', r'stb r10,12536\(r3\)']),
    (0x82A8E978, 'D3DDevice_BeginIndexedVertices', ['mullw r11,r6,r9', r'stb r10,12536\(r31\)',
                                                    r'stw r11,13444\(r31\)']),
    (0x82A8B168, 'WindowScissor', ['mr r25,r4', 'mr r22,r7', r'lwz r11,12448\(r31\)']),
    (0x82A83158, 'XGRegisterVertexShader', ['li r5,872', r'stw r30,32\(r31\)', r'lwz r11,872\(r31\)']),
    (0x82A82E70, 'XGRegisterPixelShader', ['li r10,7', r'stw r4,24\(r3\)']),
    (0x82A83510, 'VertexDeclaration_Init', ['cmplwi cr6,r11,255', 'mulli r11,r30,12']),
    (0x82A7F960, 'HardwarePM4Snippets', [r'stw r3,23988\(r31\)', r'stw r3,23996\(r31\)']),
    (0x82A9AC50, 'DeferredWorkQueue', [r'stw r3,11808\(r30\)', r'stw r\d+,11016\(r\d+\)']),
    (0x82A82980, 'ShaderGprBuffers', [r'stw r\d+,13780\(r\d+\)', '#max 100', r'stw r\d+,13780\(r\d+\)']),
    (0x82A9AFA0, 'XenonGpu_Initialize', [r'std r9,11832\(r3\)', r'stw r8,10428\(r31\)']),
    (0x82A8FE80, 'AllocateInlineData', [r'lwz r\d+,13516\(r\d+\)', 'bl {RingBufferDeviceAllocate}',
                                        r'!lwz r\d+,14940\(r\d+\)']),
    (0x82A90F98, 'IsFencePending', [r'lwz r11,10908\(r31\)', 'bl {KickOff}', r'lwz r\d+,10896\(r\d+\)',
                                    r'lwz r\d+,2052\(r\d+\)']),
    (0x82A8EE90, 'D3DDevice_DrawVertices', ['addi r6,r3,1920', 'bl {KickOff}', r'!lwz r\d+,12444\(r\d+\)']),
    (0x82A8F280, 'D3DDevice_DrawIndexedVertices', ['addi r6,r3,1920', r'lwz r\d+,12444\(r31\)', 'bl {KickOff}']),
    (0x82A929F0, 'D3DDevice_ClearF', [r'lwz r\d+,12448\(r3\)', r'lwz r\d+,12464\(r3\)', r'lwz r\d+,13192\(r\d+\)',
                                      r'lwz r\d+,13188\(r\d+\)', r'stwu r1,-112\(r1\)']),
    (0x82A930B8, 'D3DDevice_Resolve', [',8984$', r'stw r\d+,10776\(r\d+\)']),
    (0x82A7E660, 'D3DResource_Destroy', ['clrlwi r10,r11,28', 'bl {BlockOnFence}']),
    (0x82A98488, 'InitializePresentationParameters', [r'stw r\d+,14824\(r\d+\)', r'stw r\d+,14832\(r\d+\)',
                                                      r'stwu r\d+,-1760\(r\d+\)']),
    (0x82A981A8, 'InitializeApiState', [r'stw r\d+,12716\(r\d+\)', r'stw r\d+,12224\(r\d+\)']),
    (0x82A8AFB0, 'DefaultViewport', ['bl {WindowScissor}', 'bl {KickOff}', '#max 80']),
    (0x82A988E0, 'InitializeHardwareDevice', ['bl {SetRingBufferParameters}', 'bl {HardwarePM4Snippets}',
                                              'bl {ShaderGprBuffers}', 'bl {InitializeApiState}',
                                              'bl {DefaultViewport}']),
    (0x82A97C38, 'D3DVertexShader_Bind', [r'lwz r\d+,28\(r4\)', r'stw r\d+,872\(r\d+\)']),
    (0x82A805A0, 'D3DQuery_GetData', ['cmpwi cr6,r11,9', 'cmpwi cr6,r11,10', 'cmpwi cr6,r10,-275',
                                      r'lbz r\d+,10941\(r3\)', 'bl {KickOff}']),
    (0x82A80318, 'D3DQuery_Issue', [r'li r\d+,-275', 'bl {KickOff}']),
    (0x82A9AA48, 'EndTiledRing', [r'lwz r\d+,13412\(r\d+\)', r'lwz r\d+,13416\(r\d+\)']),
    (0x82A9A7C0, 'TilingReplayCallback', [r'stw r\d+,11384\(r\d+\)', r'lwz r\d+,11384\(r\d+\)']),
    (0x82A94258, 'D3DDevice_BeginTiling', [r'stw r5,12756\(r3\)', r'stw r6,13188\(r31\)']),
    (0x82A945B0, 'D3DDevice_EndTiling', [r',12756\(', 'bl {KickOff}', r'lwz r\d+,13348\(r\d+\)']),
    (0x82A90F18, 'BlockUntilIdle', ['bl {BlockOnFence}', r'lwz r11,11012\(r31\)']),
]

# The functions the Renut hooks replace or call: (map entry, guard name). The guard is an
# FNV-1a hash of the function's first bytes (at most 64) in the loaded image, checked once by the CreateDevice hook.
HOOKED = [(name, name) for name in (
    'Direct3D_CreateDevice', 'KickOff', 'KickOffSegment', 'NewSegment', 'BeginRingBig',
    'RingBufferDeviceAllocate', 'SetRingBufferParameters', 'D3DDevice_Swap', 'BlockOnFence', 'CBlocker_Check',
    'SynchronizeToPresentationInterval', 'RingCallback', 'D3DDevice_BeginVertices',
    'D3DDevice_BeginIndexedVertices', 'WindowScissor', 'XGRegisterVertexShader', 'XGRegisterPixelShader',
    'VertexDeclaration_Init', 'AllocateInlineData', 'IsFencePending', 'D3DDevice_DrawVertices',
    'D3DDevice_DrawIndexedVertices', 'D3DDevice_ClearF', 'D3DDevice_Resolve', 'D3DResource_Destroy',
    'D3DVertexShader_Bind', 'D3DQuery_GetData', 'D3DQuery_Issue', 'EndTiledRing', 'TilingReplayCallback',
    'D3DDevice_BeginTiling', 'D3DDevice_EndTiling',
    # Called by the CreateDevice hook (the steps that only build device state), and the function it stands in for.
    'HardwarePM4Snippets', 'DeferredWorkQueue', 'ShaderGprBuffers', 'XenonGpu_Initialize',
    'InitializePresentationParameters', 'InitializeApiState', 'DefaultViewport', 'InitializeHardwareDevice')]
# Outside the Direct3D block: the engine's device setup (Direct3D_CreateDevice's one caller), the game's allocator
# (size, attributes) and its free (block, attributes), and the engine's occlusion result read, GetData's one caller.
EXTRA_GUARDS = [(0x827CEFB8, 'EngineDeviceSetup'), (0x82C3B108, 'GameXMemAlloc'), (0x82C3B1A0, 'GameXMemFree'),
                (0x827CEEA0, 'OcclusionResultRead')]
HEADER = os.path.join(ROOT, 'app', 'src', 'renut_engine', 'gpu', 'd3d', 'me2nx_hook_map.h')


def resolve(patterns, names):
    """[(regex, must_match)] and the instruction limit."""
    out, limit = [], None
    for p in patterns:
        if p.startswith('#max '):
            limit = int(p[5:])
            continue
        want = not p.startswith('!')
        p = p.lstrip('!')
        for name, addr in names.items():
            p = p.replace('{' + name + '}', f'0x{addr:08x}')
        if re.search(r'\{[A-Za-z_]', p):
            raise KeyError(f'pattern {p!r} names an entry not yet in the map')
        out.append((re.compile('^' + p + '$' if not p.startswith(',') else p), want))
    return out, limit


def matches(ins, rx, limit):
    if limit is not None and len(ins) > limit:
        return False
    return all(any(r.search(t) for t in ins) == want for r, want in rx)


def check(funcs):
    block = {a: [t for _, t in ins] for a, ins in funcs.items() if in_d3d(a)}
    names, bad = {}, 0
    for addr, name, patterns in MAP:
        rx, limit = resolve(patterns, names)
        hits = [a for a, ins in block.items() if matches(ins, rx, limit)]
        ok = hits == [addr]
        bad += not ok
        print(f'{"ok " if ok else "BAD"} {addr:08X} {name:36} {len(patterns)} patterns'
              + ('' if ok else f' -> {[hex(h) for h in hits]}'))
        names[name] = addr
    return bad


def state_tables(funcs, show):
    image = open(os.path.join(ROOT, 'out', 'default_image.bin'), 'rb').read()
    word = lambda a: struct.unpack_from('>I', image, a - BASE)[0]
    bad = 0
    for table, count, kind in ((RENDER_STATE_TABLE, RENDER_STATES, 'render'),
                               (SAMPLER_STATE_TABLE, SAMPLER_STATES, 'sampler')):
        rows = [(word(table + 12 * i), word(table + 12 * i + 4), word(table + 12 * i + 8)) for i in range(count)]
        first = 10 if kind == 'render' else 0
        for i, (getter, setter, default) in enumerate(rows):
            if i < first:
                continue
            for fn in (getter, setter):
                if fn == getter and FOLDED_GETTERS.get(fn) and [t.strip() for _, t in funcs.get(fn, [])] == FOLDED_GETTERS[fn]:
                    continue
                if not (in_d3d(fn) and fn in funcs):
                    bad += 1
                    print(f'BAD {kind} state {i}: {fn:08X} is not a function of the Direct3D block')
            if show:
                print(f'  {kind}[{i:3}] get {getter:08X} set {setter:08X} default {default:08X}')
        print(f'{"ok " if not bad else "BAD"} {table:08X} {kind} state table, {count} entries')
    return bad


def fnv32(data):
    value = 2166136261
    for byte in data:
        value = ((value ^ byte) * 16777619) & 0xFFFFFFFF
    return value


def write_header(funcs):
    """me2nx_hook_map.h: the guard of every function in HOOKED and EXTRA_GUARDS."""
    image = open(os.path.join(ROOT, 'out', 'default_image.bin'), 'rb').read()
    where = {name: addr for addr, name, _ in MAP}
    rows = [(where[entry], guard) for entry, guard in HOOKED] + EXTRA_GUARDS
    lines = ['// Generated by tools/me2nx_d3d_map.py --write-header from Mass Effect 2\'s loaded image (default.xex 0.0.0.1, XDK',
             '// 2.0.7978): an FNV-1a hash of the first bytes (at most 64) of each function',
             '// the Renut hooks replace or call, checked once by the Direct3D_CreateDevice hook (hooks/device.cpp).',
             '#pragma once', '#include <cstdint>', 'namespace renut::gpu::me2nx {',
             'struct GuestCodeGuard { uint32_t address, bytes, fnv32; const char* name; };',
             'inline constexpr GuestCodeGuard kGuestCodeGuards[] = {']
    for addr, guard in rows:
        ins = funcs.get(addr)
        if not ins:
            sys.exit(f'{guard} {addr:08X}: not a function in the listings')
        size = min(64, (max(pc for pc, _ in ins) - addr + 4))
        lines.append(f'  {{0x{addr:08X}u, {size}u, 0x{fnv32(image[addr - BASE:addr - BASE + size]):08X}u, "{guard}"}},')
    lines += ['};', '}  // namespace renut::gpu::me2nx', '']
    with open(HEADER, 'w', newline='\n') as f:
        f.write('\n'.join(lines))
    print(f'wrote {os.path.relpath(HEADER, ROOT)}: {len(rows)} guards')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--states', action='store_true', help='print the state tables')
    ap.add_argument('--write-header', action='store_true', help='write app/src/renut_engine/gpu/d3d/me2nx_hook_map.h')
    args = ap.parse_args()
    funcs = me2nx_listing_index.load()
    bad = check(funcs) + state_tables(funcs, args.states)
    print(f'{len(MAP)} functions, {2 * (RENDER_STATES - 10 + SAMPLER_STATES)} state accessors; '
          f'{"all checks pass" if not bad else f"{bad} problems"}')
    if args.write_header and not bad:
        write_header(funcs)
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
