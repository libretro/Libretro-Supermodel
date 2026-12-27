#!/usr/bin/env python3
"""The bytecode of the Direct3D 9 renderer, for shader models 3 and 2.

    d3d9.py <shaders directory> <output directory>
    d3d9.py --check <shaders directory>

makes d3dbc3.h and d3dbc2.h of hlsl/d3d9.hlsl, d3d9_lite.hlsl and d3d9_model2.hlsl with FXC:
fxc of the Windows SDK or, elsewhere, a script that starts it under Wine. It
fails where a shader is not within its model's limits. --check needs no compiler:
it holds the headers to the sources they name and to the limits.
"""
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile

FULL, LITE, MODEL2 = 'd3d9.hlsl', 'd3d9_lite.hlsl', 'd3d9_model2.hlsl'
# arithmetic and texture instructions, temporary registers. Shader model 3 has
# 512 slots for certain, 2_b what the GeForce FX (2_a) has too.
LIMITS = {'ps_3_0': (512, 512, 32), 'ps_2_b': (512, 32, 22), 'ps_2_0': (64, 32, 12),
          'vs_3_0': (512, 0, 32), 'vs_2_0': (256, 0, 12)}
VERSIONS = {'ps_3_0': 0xFFFF0300, 'ps_2_b': 0xFFFF0201, 'ps_2_0': 0xFFFF0200,
            'vs_3_0': 0xFFFE0300, 'vs_2_0': 0xFFFE0200}


def full(entry, profile, **macros):
    values = dict(SM2=0, FORMAT=0, MICRO=0, SMEAR=0, FILTER=0, SAMPLES=1, GAMMA=0)
    values.update(macros)
    if profile[3] == '2':
        values['SM2'] = 1
    return FULL, entry, profile, values


def lite(entry, profile='ps_2_0', **macros):
    values = dict(KIND=0, MICRO=0, LIGHT=0)
    values.update(macros)
    return LITE, entry, profile, values


def model2(entry, profile):
    return MODEL2, entry, profile, dict(SM2=int(profile[3] == '2'))


# What there is no room for is None: rhi_d3d9.c adds it with more_lite_ps
def scene_lite(kind, micro, light):
    if (kind in (0, 4) and micro) or (kind == 4 and light > 1) or (kind in (2, 3, 5, 6) and micro and light > 2):
        return None
    return lite('scene_lite_ps', KIND=kind, MICRO=micro, LIGHT=light)


# header: [(table, [shader])], in the order rhi_d3d9.c looks them up
TABLES = {
    'd3dbc3': [
        ('vs', [full(e, 'vs_3_0') for e in ('scene_vs', 'post_vs', 'ui_vs')]),
        # none, RGB5 and nibbles, each without and with a microtexture
        ('scene', [full('scene_ps', 'ps_3_0')]
            + [full('scene_ps', 'ps_3_0', FORMAT=f, MICRO=m) for f in (1, 2) for m in (0, 1)]),
        ('post', [full(e, 'ps_3_0') for e in ('fog_ps', 'composite_ps', 'los_ps', 'ui_ps', 'composite_edges_ps')]),
        ('tile', [full('tile_ps', 'ps_3_0', FILTER=f) for f in (0, 1, 0, 3)]),
        ('resolve', [full('resolve_ps', 'ps_3_0', SAMPLES=s) for s in range(1, 9)]),
        ('model2', [model2('model2_vs', 'vs_3_0'), model2('model2_ps', 'ps_3_0')]),
    ],
    'd3dbc2': [
        ('vs', [full(e, 'vs_2_0') for e in ('scene_vs', 'post_vs', 'ui_vs', 'resolve_vs')]
            + [lite('scene_lite_vs', 'vs_2_0')]),
        ('scene', [full('scene_ps', 'ps_2_b')]
            + [full('scene_ps', 'ps_2_b', FORMAT=f, MICRO=m, SMEAR=s) for f in (1, 2) for m in (0, 1) for s in (0, 1)]),
        ('post', [full(e, 'ps_2_0') for e in ('fog_ps', 'composite_ps', 'none_ps', 'ui_ps', 'los_scene_ps')]
            + [lite('los_lite_ps')]),
        ('tile', [full('tile_ps', 'ps_2_0', FILTER=f) for f in (0, 1, 0, 3)]),
        ('resolve', [full('resolve_ps', 'ps_2_0', SAMPLES=s, GAMMA=g) for g in range(3) for s in range(1, 9)]),
        ('lite', [scene_lite(k, m, l) for k in range(7) for m in (0, 1) for l in range(4)]),
        # flat and smooth specular reflection; the spotlight on fog alone, and by KIND
        ('more', [lite('more_lite_ps', MORE=2, LIGHT=1), lite('more_lite_ps', MORE=3, LIGHT=1), lite('more_lite_ps', MORE=1)]
            + [lite('more_lite_ps', MORE=1, LIGHT=1, KIND=k) for k in range(4)]),
        # with 512 instructions, and with 64
        ('model2', [model2('model2_vs', 'vs_2_0'), model2('model2_ps', 'ps_2_b'),
                    model2('model2_lite_vs', 'vs_2_0'), model2('model2_lite_ps', 'ps_2_0')]),
    ],
}


def name_of(header, shader):
    _, entry, _, macros = shader
    used = [str(macros[m]) for m in ('FORMAT', 'KIND', 'MICRO', 'SMEAR', 'LIGHT', 'FILTER', 'SAMPLES', 'GAMMA', 'MORE')
            if m in macros and uses(entry, m, header)]
    return '_'.join([header, entry] + used)


def uses(entry, macro, header):
    return macro in {'scene_ps': ('FORMAT', 'MICRO') + (('SMEAR',) if header == 'd3dbc2' else ()),
                     'tile_ps': ('FILTER',),
                     'resolve_ps': ('SAMPLES',) + (('GAMMA',) if header == 'd3dbc2' else ()),
                     'scene_lite_ps': ('KIND', 'MICRO', 'LIGHT'),
                     'more_lite_ps': ('KIND', 'LIGHT', 'MORE')}.get(entry, ())


def count(words):
    """Arithmetic and texture instructions as the models count them, and temporaries."""
    alu = tex = 0
    temps = set()
    vertex = words[0] >> 16 == 0xFFFE
    slots = {4: 1, 18: 2, 20: 4, 21: 3, 22: 4, 23: 3, 24: 2, 32: 3, 33: 2, 36: 3, 37: 8, 90: 2}
    at = 1
    while words[at] & 0xFFFF != 0xFFFF:
        op, length = words[at] & 0xFFFF, words[at] >> 24 & 15
        if op == 0xFFFE:
            at += 1 + (words[at] >> 16 & 0x7FFF)
            continue
        if op == 66 or op == 95:                # texld, texldl
            tex += 1
        elif op not in (0, 31, 81):             # nop, dcl, def
            alu += slots.get(op, 1)
        if op not in (31, 81):
            for w in words[at + 1:at + 1 + length]:
                if w >> 28 & 7 == 0 and w & 0x1800 == 0 and w >> 31:
                    temps.add(w & 0x7FF)
        at += 1 + length
    return alu, (0 if vertex else tex), len(temps)


def hold(name, profile, words):
    alu, tex, temps = count(words)
    most = LIMITS[profile]
    if words[0] != VERSIONS[profile] or alu > most[0] or tex > most[1] or temps > most[2]:
        sys.exit('%s: version %08x, %d arithmetic and %d texture instructions, %d temporaries: not a %s'
                 % (name, words[0], alu, tex, temps, profile))
    return alu, tex, temps


def compiled(directory, shader, tmp):
    source, entry, profile, macros = shader
    out = os.path.join(tmp, 'out')
    command = [os.environ.get('FXC', 'fxc'), '/nologo', '/T', profile, '/E', entry, '/O3', '/Fo', 'out']
    command += ['/D%s=%d' % m for m in sorted(macros.items())] + [source]
    if os.path.exists(out):
        os.remove(out)
    done = subprocess.run(command, cwd=tmp, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if done.returncode or not os.path.exists(out):
        sys.exit('%s failed:\n%s' % (' '.join(command), done.stdout.decode('latin-1')))
    with open(out, 'rb') as f:
        data = f.read()
    words = struct.unpack('<%dI' % (len(data) // 4), data)
    kept, at = [], 0
    while at < len(words):                      # comments: the names of the constants
        if words[at] & 0xFFFF == 0xFFFE:
            at += 1 + (words[at] >> 16 & 0x7FFF)
        else:
            kept.append(words[at])
            at += 1
            # an instruction's operands may look like anything
            if at > 1 and kept[-1] & 0xFFFF != 0xFFFF:
                length = kept[-1] >> 24 & 15
                kept += words[at:at + length]
                at += length
    return kept


def digest(directory):
    text = b''
    for source in (FULL, LITE, MODEL2):
        with open(os.path.join(directory, 'hlsl', source), 'rb') as f:
            text += f.read().replace(b'\r\n', b'\n')
    return hashlib.sha256(text).hexdigest()


def make(directory, output):
    with tempfile.TemporaryDirectory() as tmp:
        for source in (FULL, LITE, MODEL2):
            with open(os.path.join(directory, 'hlsl', source), 'rb') as f, open(os.path.join(tmp, source), 'wb') as t:
                t.write(f.read())
        for header, tables in TABLES.items():
            text = ['/* Generated by Tools/shaders/d3d9.py from shaders/hlsl. Do not edit.\n'
                    ' * source-sha256: %s */\n' % digest(directory)]
            made, tail = {}, []
            for table, shaders in tables:
                names = []
                for shader in shaders:
                    name = name_of(header, shader) if shader else None
                    if name and name not in made:
                        words = compiled(directory, shader, tmp)
                        made[name] = hold(name, shader[2], words)
                        if os.environ.get('VERBOSE'):
                            print('%s %s: %d arithmetic, %d texture, %d temporaries' % ((shader[2], name) + made[name]))
                        text.append('static const uint32_t %s[%d] =\n{' % (name, len(words)))
                        for i in range(0, len(words), 8):
                            text.append('   ' + ' '.join('0x%08x,' % w for w in words[i:i + 8]))
                        text.append('};\n')
                    names.append(name or 'NULL')
                tail.append('static const uint32_t *const %s_%s[%d] =\n{\n   %s\n};\n'
                            % (header, table, len(names), ',\n   '.join(names)))
            with open(os.path.join(output, header + '.h'), 'w', newline='\n') as f:
                f.write('\n'.join(text + tail).rstrip('\n') + '\n')


def check(directory):
    for header, tables in TABLES.items():
        with open(os.path.join(directory, header + '.h')) as f:
            text = f.read()
        if 'source-sha256: %s ' % digest(directory) not in text:
            sys.exit('%s.h is not of these sources: run Tools/shaders/regen.sh with FXC' % header)
        found = {n: [int(w, 16) for w in re.findall(r'0x([0-9a-f]{8})', body)]
                 for n, body in re.findall(r'static const uint32_t (\w+)\[\d+\] =\n\{(.*?)\};', text, re.S)}
        for table, shaders in tables:
            for shader in shaders:
                if shader:
                    name = name_of(header, shader)
                    if name not in found:
                        sys.exit('%s.h has no %s' % (header, name))
                    hold(name, shader[2], found[name])
        print('%s.h: %d shaders within their limits' % (header, len(found)))


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    if sys.argv[1] == '--check':
        check(sys.argv[2])
    else:
        make(sys.argv[1], sys.argv[2])
