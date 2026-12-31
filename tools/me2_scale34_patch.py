"""me2_scale34_patch.py LIST [CONV]: (LIST = the conversion GLSL files containing ">> 26u) & 7u", one per line) the deko3d GLSL of the shaders that read the render-scale code (bits 26-28 of a descriptor word):
code 4 = 3/4 (540p) instead of 3x (2160p, never used on the Switch). Backs up glsl + dksh, patches, recompiles the
default variant's DKSH with uam (as tools/deko3d_shaders.py does).
DAO-NX: CONV, the conversion folder (glsl/, dksh/), defaults to ME2's; the backup goes beside it.
ME1-NX (2026-12-30): a third argument --no-uam: the GLSL only, no backup and one line for all (30,000 shaders, which
package_shaders.sh compiles after the optimiser anyway)."""
import os
import re
import shutil
import subprocess
import sys

ROOT = __import__('os').path.dirname(__import__('os').path.dirname(__import__('os').path.abspath(__file__)))
CONV = sys.argv[2] if len(sys.argv) > 2 else ROOT + '/out/me2-deko-shaders/conversion'
UAM = ROOT + '/out/deko3d_tools/uam-build/uam' + ('.exe' if os.name == 'nt' else '')
BACKUP = (os.path.dirname(os.path.abspath(CONV)) + '/scale34_backup') if len(sys.argv) > 2 else ROOT + '/out/me2-deko-shaders/scale34_backup'
PAT = re.compile(r'\((_\d+) == 4u\) \? 3\.0 :')

names = [os.path.basename(l.strip()) for l in open(sys.argv[1]) if l.strip()]
if '--no-uam' in sys.argv[3:]:
    done = kept = 0
    for n in names:
        g = f'{CONV}/glsl/{n}'
        text = open(g, encoding='utf-8', newline='').read()
        new, k = PAT.subn(lambda m: f'({m.group(1)} == 4u) ? 0.75 :', text)
        if k:
            open(g, 'w', encoding='utf-8', newline='').write(new)
            done += 1
        elif '== 4u) ? 0.75 :' in text:
            kept += 1
        else:
            sys.exit(f'{n}: reads the scale code in a form this tool does not know')
    print(f'{len(names)} shaders read the scale code: {done} patched, {kept} already were')
    sys.exit(0)
os.makedirs(BACKUP + '/glsl', exist_ok=True)
os.makedirs(BACKUP + '/dksh', exist_ok=True)
for n in names:
    stem = n[:-5]
    g = f'{CONV}/glsl/{n}'
    d = f'{CONV}/dksh/{stem}.dksh'
    text = open(g, encoding='utf-8', newline='').read()
    codes = len(re.findall(r'>> 26u\) & 7u', text))
    new, k = PAT.subn(lambda m: f'({m.group(1)} == 4u) ? 0.75 :', text)
    if k == 0:
        print(stem, 'already patched' if '== 4u) ? 0.75 :' in text else 'NO MATCH', codes)
        continue
    if not os.path.exists(f'{BACKUP}/glsl/{n}'):
        shutil.copy2(g, f'{BACKUP}/glsl/{n}')
        if os.path.exists(d):
            shutil.copy2(d, f'{BACKUP}/dksh/{stem}.dksh')
    open(g, 'w', encoding='utf-8', newline='').write(new)
    stage = 'frag' if stem.startswith('ps_') else 'vert'
    r = subprocess.run([UAM, '-s', stage, '-o', d, g], capture_output=True, text=True, timeout=300)
    print(stem, f'{k} of {codes} scale reads patched;', 'uam ok' if r.returncode == 0 and os.path.exists(d)
          else 'uam FAILED ' + (r.stdout + r.stderr)[:300], os.path.getsize(d) if os.path.exists(d) else 0)
