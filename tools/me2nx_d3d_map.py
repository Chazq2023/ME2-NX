"""Mass Effect's Direct3D map for Renut: where its (XDK 2.0.4802, default.xex 0.0.0.21) Direct3D functions and state
tables are, each pinned by instructions read in Mass Effect's own code. From DAO2-NX's map (Dragon Age II, XDK 11775).

  python3 tools/me2nx_d3d_map.py                  # checks every entry against the generated listings and the image
  python3 tools/me2nx_d3d_map.py --states         # also prints the render / sampler state tables
  python3 tools/me2nx_d3d_map.py --write-header   # then writes app/src/renut_engine/gpu/d3d/me2nx_hook_map.h (HOOKED)

Needs out/default_image.bin (the image tools/mac/codegen.sh dumps) and app/generated/.

The device (22144 bytes, DA2's 24320) has DA2's fields in DA2's order. Each offset moves by the step of its range:
  DA2's offset  < 0x1D4  0x1D4..  0x3B8..  0x480..  11344..  13408  13440..  13700..  15216..  21748..  23600  24200
  Mass Effect    0        -4       -8       -128     -456     -464   -576     -588     -592     -596     21320  21912
  except the vertex declaration, 11992 -> 11540. There are 100 render states (no Buffer2Frames). The constants start at
  0x400, the packets at 0x2800. VdGlobalDevice's import slot is 0x820008B4.
What differs from DA2's Direct3D for the hooks:
  - Direct3D_CreateDevice(device, presentation parameters) returns a BOOL; the engine's device setup sub_826E5960
    allocates and clears the device itself. There are no PM4 snippets and no counter markers.
  - No D3DDevice_IsFencePending: the engine compares its fences with the device's completion word (+10768) and
    submitted fence (+10780) in its own code. The hooks keep both current.
  - XGRegisterPixelShader is part of CreatePixelShader, and the vertex declaration's initialisation is part of
    CreateVertexDeclaration: both return the object. The vertex shaders have no separate bind function: the shader flush
    sub_8222F1C8 reads the declaration and the strides from the device at every draw.
  - D3DDevice_Resolve takes DAO's eleven arguments and has no wrapper in front of it.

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
# Direct3D, and its predicated tiling (linked apart from the rest).
D3D_BLOCKS = ((0x82217000, 0x8223C000), (0x82758000, 0x82759000))


def in_d3d(address):
    return any(lo <= address < hi for lo, hi in D3D_BLOCKS)


RENDER_STATE_TABLE, RENDER_STATES = 0x82E63B98, 100
SAMPLER_STATE_TABLE, SAMPLER_STATES = 0x82E64048, 20
# The getters of render states 70-75 return 0: the linker folded them with the game's own functions that do.
FOLDED_GETTERS = {0x824B25C8: ['li r3,0', 'blr']}

# (address, name, patterns). Order matters: a pattern may name an entry above it.
MAP = [
    # BOOL (device, presentation parameters): the callback list head +7636, the side buffer +16352, the frequency +21208.
    (0x82234D98, 'Direct3D_CreateDevice', [r'stw r\d+,7636\(r\d+\)', r'stw r\d+,16352\(r\d+\)',
                                            r'stfs f\d+,21208\(r\d+\)']),
    (0x8222C680, 'KickOff', [r'lwz r\d+,7636\(r\d+\)', r'addi r\d+,r\d+,13000', r'lwz r\d+,12944\(r\d+\)']),
    (0x8222C418, 'KickOffSegment', [r'lwz r\d+,13164\(r\d+\)', r'stw r\d+,13008\(r\d+\)']),
    (0x8222BD48, 'NewSegment', [r'addi r\d+,r\d+,4800', r'lwz r\d+,14564\(r\d+\)']),
    (0x8222B6D0, 'BeginRingBig', [r'rlwinm r30,r29,2,0,29', r'bl {KickOff}', r'bl {NewSegment}', r'#max 30']),
    (0x8222B9A8, 'RingBufferDeviceAllocate', [r'stw r\d+,14544\(r\d+\)', r'lwz r\d+,12948\(r\d+\)']),
    (0x8222CAC8, 'SetRingBufferParameters', [r'li r\d+,3330', r'sth r\d+,10798\(r\d+\)']),
    (0x82234000, 'D3DDevice_Swap', [r'lis r\d+,2048', r'addi r\d+,r\d+,13264', r'lwz r\d+,7656\(r\d+\)']),
    (0x8222C768, 'BlockOnFence', [r'lwz r\d+,12944\(r\d+\)', r'lwz r\d+,256\(r\d+\)', r'lwz r\d+,10780\(r\d+\)']),
    (0x8222FA98, 'CBlocker_Check', [r'lwz r\d+,10868\(r\d+\)', r'lwz r\d+,10760\(r\d+\)']),
    (0x82233AD8, 'SynchronizeToPresentationInterval', [r'li r\d+,1401', r'addi r\d+,r\d+,14656',
                                                        r'lwz r\d+,13220\(r\d+\)']),
    (0x8222C840, 'RingCallback', [r'li r\d+,1118', r'ori r\d+,r\d+,21505']),
    (0x82227760, 'D3DDevice_BeginVertices', [r'stw r\d+,13088\(r\d+\)', r'rlwinm r\d+,r\d+,0,26,23']),
    (0x82227C40, 'D3DDevice_BeginIndexedVertices', [r'stw r\d+,13092\(r\d+\)', r'stw r\d+,13084\(r\d+\)']),
    (0x8221F560, 'WindowScissor', [r'rlwinm r\d+,r\d+,16,1,15', r'addi r\d+,r\d+,12716']),
    # (shader, physical part): type 6, the physical part at +32, the container at +872.
    (0x822198F8, 'XGRegisterVertexShader', [r'li r\d+,872', r'addi r\d+,r\d+,896', r'stw r30,32\(r31\)', r'li r10,6']),
    # (function) -> the shader: type 7 (0x100007), the container at +40, the physical part at +24.
    (0x82219628, 'D3DDevice_CreatePixelShader', [r'lwz r\d+,-2708\(r\d+\)', r'stw r29,24\(r31\)', r'ori r9,r9,7']),
    # (elements) -> the declaration: type 5 (0x100005), the count +24, the highest stream +28, the elements at +52.
    (0x82219C08, 'D3DDevice_CreateVertexDeclaration', [r'lis r\d+,16', r'li r\d+,56', r'stw r29,24\(r31\)',
                                                        r'stw r27,28\(r31\)']),
    (0x82238C20, 'DeferredWorkQueue', [r'stw r\d+,10928\(r\d+\)', r'stw r\d+,10876\(r\d+\)']),
    (0x82231290, 'XenonGpu_Initialize', [r'stw r\d+,10476\(r\d+\)', r'stw r\d+,10300\(r\d+\)']),
    (0x8222BBB0, 'AllocateInlineData', [r'lwz r\d+,14556\(r\d+\)', r'lwz r\d+,14560\(r\d+\)',
                                        r'bl {RingBufferDeviceAllocate}']),
    (0x82228178, 'D3DDevice_DrawVertices', [r'addi r\d+,r\d+,1792', r'rlwinm r\d+,r\d+,0,26,23', r'bl {KickOff}',
                                            r'!lwz r\d+,12156\(r\d+\)', r'!stw r\d+,13088\(r\d+\)']),
    (0x82228568, 'D3DDevice_DrawIndexedVertices', [r'addi r\d+,r\d+,1792', r'lwz r\d+,12156\(r\d+\)', r'bl {KickOff}',
                                                   r'rlwinm r\d+,r\d+,1,0,1']),
    (0x82225B80, 'D3DDevice_ClearF', [r'lwz r\d+,12900\(r\d+\)', r'lwz r\d+,12904\(r\d+\)', r'#max 100']),
    # (device, flags, rect, texture, point, level, slice, colour, Z, stencil, parameters).
    (0x822261D0, 'D3DDevice_Resolve', [r'stw r\d+,10676\(r\d+\)', r'stw r\d+,10672\(r\d+\)',
                                       r'stw r\d+,10692\(r\d+\)']),
    (0x82227010, 'D3DResource_Destroy', [r'addi r\d+,r\d+,28776', r'addi r\d+,r\d+,11568', r'bl {BlockOnFence}']),
    (0x82234720, 'InitializeApiState', [r'stw r\d+,10808\(r\d+\)', r'stw r\d+,11916\(r\d+\)']),
    (0x82218B98, 'ShaderGprBuffers', [r'stw r\d+,13404\(r\d+\)', r'stw r\d+,13408\(r\d+\)', r'#max 100']),
    (0x822349A0, 'InitializePresentationParameters', [r'addi r\d+,r\d+,13168', r'li r\d+,124',
                                                      r'stw r\d+,13232\(r\d+\)']),
    (0x8221F3A0, 'DefaultViewport', [r'ori r\d+,r\d+,25344', r'bl {WindowScissor}', r'#max 80']),
    # The draws' shader flush: the declaration +11540, the shaders +12412 / +12416.
    (0x8222F1C8, 'ShaderFlush', [r'lwz r\d+,904\(r\d+\)', r'stw r\d+,12420\(r\d+\)', r'lwz r\d+,11540\(r\d+\)']),
    # (shader, flags, declaration, strides, pixel shader): patches each vertex fetch, then marks the container bound (64).
    (0x8222F850, 'D3DVertexShader_Bind', [r'addi r\d+,r\d+,416', r'ori r\d+,r\d+,64', r'stw r\d+,872\(r\d+\)',
                                          r'li r5,16']),
    # IDirect3DQuery9: GetData sums the GPU's ZPASS counts once the fence has passed; Issue writes D3D's -275 there.
    (0x82229158, 'D3DQuery_GetData', [r'rlwinm\. r\d+,r\d+,13,8,18', r'bl {KickOff}']),
    (0x82228F58, 'D3DQuery_Issue', [r'li r\d+,-275', r'stw r\d+,144\(r\d+\)', r'bl {KickOff}']),
    # The end of the tiled ring (chains the tiles' segments, submits them) and EndTiling's callback, which hands the tiles
    # to the deferred-work thread (its queue: +11232 + 56 * processor).
    (0x822389E0, 'EndTiledRing', [r'addi r\d+,r\d+,-30696', r'stw r30,12944\(r31\)', r'lwz r\d+,21156\(r\d+\)']),
    (0x82238818, 'TilingReplayCallback', [r'stw r3,10904\(r11\)', r'addi r3,r11,11232', r'#max 12']),
    # (device, flags, count, rects, colour, Z, stencil) and (device, ...): the engine resolves each tile itself.
    (0x827585F0, 'D3DDevice_BeginTiling', [r'stw r5,12468\(r31\)', r'stw r28,12900\(r31\)', r'bl {D3DDevice_ClearF}']),
    (0x82758B88, 'D3DDevice_EndTiling', [r'bl {RingCallback}', r'bl {KickOff}', r'bl {EndTiledRing}',
                                         r'lwz r\d+,12468\(r31\)']),
    # (block, attributes): Direct3D's physical free, what D3DResource_Destroy calls.
    (0x82217390, 'D3D_PhysicalFree', [r'lis r\d+,-22654', r'rlwinm r\d+,r\d+,3,0,28', r'#max 60']),
]

# The functions the Renut hooks replace or call: (map entry, guard name). The guard is an
# FNV-1a hash of the function's first bytes (at most 64) in the loaded image, checked once by the CreateDevice hook.
HOOKED = [(name, name) for name in (
    'Direct3D_CreateDevice', 'KickOff', 'KickOffSegment', 'NewSegment', 'BeginRingBig', 'RingBufferDeviceAllocate',
    'AllocateInlineData', 'SetRingBufferParameters', 'D3DDevice_Swap', 'BlockOnFence', 'CBlocker_Check',
    'SynchronizeToPresentationInterval', 'RingCallback', 'D3DDevice_DrawVertices', 'D3DDevice_DrawIndexedVertices',
    'D3DDevice_BeginVertices', 'D3DDevice_BeginIndexedVertices', 'WindowScissor', 'D3DDevice_ClearF',
    'D3DDevice_Resolve', 'XGRegisterVertexShader', 'D3DVertexShader_Bind', 'D3DDevice_CreatePixelShader', 'D3DDevice_CreateVertexDeclaration',
    'D3DResource_Destroy', 'D3DDevice_BeginTiling', 'D3DDevice_EndTiling', 'EndTiledRing', 'TilingReplayCallback',
    'D3DQuery_GetData', 'D3DQuery_Issue', 'D3D_PhysicalFree',
    # Called by the CreateDevice hook (the steps that only build device state).
    'DeferredWorkQueue', 'ShaderGprBuffers', 'XenonGpu_Initialize', 'InitializePresentationParameters',
    'InitializeApiState', 'DefaultViewport')]
# Outside the Direct3D block: the engine's device setup (Direct3D_CreateDevice's one caller), the game's allocator
# (size, attributes), the engine's occlusion result read, GetData's one caller, and its pixel shader resource, which makes
# the D3D object itself.
EXTRA_GUARDS = [(0x826E5960, 'EngineDeviceSetup'), (0x826EAD80, 'EnginePixelShaderResource'), (0x82811660, 'GameXMemAlloc'), (0x826E7C98, 'OcclusionResultRead')]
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
    lines = ['// Generated by tools/me2nx_d3d_map.py --write-header from Mass Effect\'s loaded image (default.xex 0.0.0.21, XDK',
             '// 2.0.4802): an FNV-1a hash of the first bytes (at most 64) of each function',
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
