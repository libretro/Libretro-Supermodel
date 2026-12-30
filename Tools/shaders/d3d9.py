#!/usr/bin/env python3
"""The bytecode of the Direct3D 9 renderer, for shader models 3 and 2.

    d3d9.py <shaders directory> <output directory>
    d3d9.py --check <shaders directory>
    d3d9.py --arb <shaders directory>

makes d3dbc3.h and d3dbc2.h of hlsl/d3d9.hlsl, d3d9_lite.hlsl, d3d9_model2.hlsl and
float_namco22.hlsl with FXC: fxc of the Windows SDK or, elsewhere, a script that starts
it under Wine. It fails where a shader is not within its model's limits. The last of
these is for the ARB2 renderer too: arb_namco22.h has its bytecode as the text of
ARB_vertex_program and ARB_fragment_program. --check needs no compiler: it holds the
headers to the sources they name and to the limits, and the text to the bytecode.
--arb writes that text again, of the bytecode that is there.
"""
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile

FULL, LITE, MODEL2, NAMCO = 'd3d9.hlsl', 'd3d9_lite.hlsl', 'd3d9_model2.hlsl', 'float_namco22.hlsl'
SOURCES = FULL, LITE, MODEL2, NAMCO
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


def namco(entry, profile, system=22, part=0):
    return NAMCO, entry, profile, dict(SYSTEM=system, PART=part)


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
        # of a System 21 and of the others
        ('namco_vs', [namco('namco22_vs', 'vs_3_0', s) for s in (21, 22)]),
        # polygons, sprites, the background and the text, of a System 21, 22 and 23
        ('namco', [namco('namco22_ps', 'ps_3_0', 21), None, None, namco('namco22_mix_ps', 'ps_3_0', 21)]
            + [f for s in (22, 23) for f in [namco('namco22_ps', 'ps_3_0', s, 0), namco('namco22_ps', 'ps_3_0', s, 1),
                                             namco('namco22_ps', 'ps_3_0', 22, 2), namco('namco22_mix_ps', 'ps_3_0', 22)]]),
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
    used = [str(macros[m]) for m in ('FORMAT', 'KIND', 'MICRO', 'SMEAR', 'LIGHT', 'FILTER', 'SAMPLES', 'GAMMA', 'MORE', 'SYSTEM', 'PART')
            if m in macros and uses(entry, m, header)]
    return '_'.join([header, entry] + used)


def uses(entry, macro, header):
    return macro in {'scene_ps': ('FORMAT', 'MICRO') + (('SMEAR',) if header == 'd3dbc2' else ()),
                     'tile_ps': ('FILTER',),
                     'resolve_ps': ('SAMPLES',) + (('GAMMA',) if header == 'd3dbc2' else ()),
                     'scene_lite_ps': ('KIND', 'MICRO', 'LIGHT'),
                     'namco22_vs': ('SYSTEM',), 'namco22_ps': ('SYSTEM', 'PART'), 'namco22_mix_ps': ('SYSTEM',),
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
    if source == NAMCO:                         # an assembly program has none
        command.append('/Gfa')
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


# The bytecode as assembly. Without flow control its instructions are those of the ARB
# programs, but for a few.
USAGES = {(0, 0): 0, (3, 0): 1, (5, 0): 2, (5, 1): 3, (5, 2): 4, (10, 0): 5, (5, 3): 6}   # rhi_arb2.c's attributes
SIMPLE = {1: 'MOV', 2: 'ADD', 4: 'MAD', 5: 'MUL', 8: 'DP3', 9: 'DP4', 10: 'MIN', 11: 'MAX', 12: 'SLT', 13: 'SGE',
          18: 'LRP', 19: 'FRC'}
SCALAR = {6: 'RCP', 7: 'RSQ', 14: 'EX2', 15: 'LG2'}


def assembly(name, words):
    vertex = words[0] >> 16 == 0xFFFE
    lines, declared, temps, attribs, outputs, bias = [], [], set(), {}, {}, {}
    at = 1

    def kind(w):
        return (w >> 28 & 7) | (w >> 8 & 0x18), w & 0x7FF

    def put(text):
        lines.append(text + ';')

    def source(w, scalar=False):
        which, number = kind(w)
        swizzle = [w >> 16 + 2 * i & 3 for i in range(4)]
        modifier = w >> 24 & 15
        if which == 0:
            temps.add(number)
            text = 'r%d' % number
        elif which == 2:
            text = 'c%d' % number
            if text not in declared and text not in constants:
                declared.append(text)
        elif which == 1:
            text = attribs[number]
            if text == 'vertex.attrib[5]':      # Direct3D reads a colour blue first
                swizzle = [(2, 1, 0, 3)[s] for s in swizzle]
        elif which == 17 and number == 0:       # vPos
            text = 'fragment.position'
        else:
            sys.exit('%s: no register of type %d' % (name, which))
        if scalar:
            swizzle = swizzle[:1]
        elif swizzle[0] == swizzle[1] == swizzle[2] == swizzle[3]:
            swizzle = swizzle[:1]
        if swizzle != [0, 1, 2, 3]:
            text += '.' + ''.join('xyzw'[s] for s in swizzle)
        if modifier in (11, 12):                # abs and -abs
            put('ABS t%d, %s' % (len(spare), text))
            text = 't%d' % len(spare)
            spare.append(text)
            most[0] = max(most[0], len(spare))
        elif modifier not in (0, 1):
            sys.exit('%s: source modifier %d' % (name, modifier))
        return ('-' if modifier in (1, 12) else '') + text

    def target(w):
        which, number = kind(w)
        mask = w >> 16 & 15
        if which == 0:
            temps.add(number)
            text = 'r%d' % number
        elif which == 8 and number == 0 and not vertex:
            text = 'result.color'
        elif which == 6 and vertex:
            text = outputs[number]
        else:
            sys.exit('%s: nothing is written to type %d' % (name, which))
        return text + ('' if mask == 15 else '.' + ''.join('xyzw'[i] for i in range(4) if mask >> i & 1)), w >> 20 & 1

    constants, spare, most = {}, [], [0]
    while words[at] & 0xFFFF != 0xFFFF:
        op, length = words[at] & 0xFFFF, words[at] >> 24 & 15
        args = words[at + 1:at + 1 + length]
        at += 1 + length
        del spare[:]
        if op == 81:                            # def
            constants['c%d' % (args[0] & 0x7FF)] = struct.unpack('<4f', struct.pack('<4I', *args[1:]))
        elif op == 31:                          # dcl
            which, number = kind(args[1])
            usage = args[0] & 15, args[0] >> 16 & 15
            if which == 10 or which == 17:      # a sampler, vPos
                pass
            elif vertex and which == 1:
                attribs[number] = 'vertex.attrib[%d]' % USAGES[usage]
            elif vertex:
                outputs[number] = 'result.position' if usage[0] == 0 else 'result.texcoord[%d]' % usage[1]
            else:
                attribs[number] = 'fragment.texcoord[%d]' % usage[1]
        elif op == 65:                          # texkill
            mask = [i for i in range(4) if args[0] >> 16 + i & 1]
            temps.add(args[0] & 0x7FF)
            put('KIL r%d.%s' % (args[0] & 0x7FF, ''.join('xyzw'[(mask + mask[-1:] * 4)[i]] for i in range(4))))
        else:
            to, saturates = target(args[0])
            if saturates and vertex:
                sys.exit('%s: a vertex program has no _SAT' % name)
            end = '_SAT' if saturates else ''
            if op == 18 and vertex:             # lrp, which only the other programs have
                a, b, c = [source(w) for w in args[1:]]
                put('ADD t9, %s, %s' % (b, c[1:] if c[0] == '-' else '-' + c))
                put('MAD %s, %s, t9, %s' % (to, a, c))
                most[0] = 10
            elif op in SIMPLE:
                rest = [source(w) for w in args[1:]]
                put('%s%s %s, %s' % (SIMPLE[op], end, to, ', '.join(rest)))
            elif op in SCALAR:
                put('%s%s %s, %s' % (SCALAR[op], end, to, source(args[1], True)))
            elif op == 88:                      # cmp: >= 0, and there it is < 0
                a, b, c = [source(w) for w in args[1:]]
                put('CMP%s %s, %s, %s, %s' % (end, to, a, c, b))
            elif op == 90:                      # dp2add
                a, b, c = [source(w) for w in args[1:]]
                put('MUL t9.xy, %s, %s' % (a, b))
                put('ADD t9.x, t9.x, t9.y')
                put('ADD%s %s, t9.x, %s' % (end, to, c))
                most[0] = 10
            elif op in (66, 95):                # texld and texldl: there is one level
                put('TEX%s %s, %s, texture[%d], 2D' % (end, to, source(args[1]), args[2] & 0x7FF))
            else:
                sys.exit('%s: there is no instruction for %d' % (name, op))
    text = ['!!ARBvp1.0' if vertex else '!!ARBfp1.0']
    text += ['PARAM %s = program.env[%s];' % (c, c[1:]) for c in declared]
    text += ['PARAM %s = { %s };' % (c, ', '.join(repr(v) if v != int(v) or abs(v) >= 1e9 else str(int(v)) for v in values))
             for c, values in constants.items()]
    used = '\n'.join(lines)
    names = ['r%d' % t for t in sorted(temps)] + ['t%d' % t for t in range(most[0]) if re.search(r'\bt%d\b' % t, used)]
    if names:
        text.append('TEMP %s;' % ', '.join(names))
    return text + lines + ['END']


def assemblies(found):
    out = []
    for name, words in found.items():
        if 'namco22' not in name:
            continue
        out.append('static const char %s[] =\n%s;\n' % (name.replace('d3dbc3', 'arb'),
                   '\n'.join('   "%s\\n"' % line for line in assembly(name, words))))
    names = []
    for table in ('namco_vs', 'namco'):
        shaders = dict(TABLES['d3dbc3'])[table]
        names.append('static const char *const arb_%s[%d] =\n{\n   %s\n};\n' % (table, len(shaders), ',\n   '.join(
            name_of('d3dbc3', s).replace('d3dbc3', 'arb') if s else 'NULL' for s in shaders)))
    return '\n'.join(out + names).rstrip('\n') + '\n'


ARB_HEAD = ('/* Generated by Tools/shaders/d3d9.py from the bytecode of shaders/hlsl/float_namco22.hlsl in d3dbc3.h.\n'
            ' * Do not edit. */\n\n')


def digest(directory):
    text = b''
    for source in SOURCES:
        with open(os.path.join(directory, 'hlsl', source), 'rb') as f:
            text += f.read().replace(b'\r\n', b'\n')
    return hashlib.sha256(text).hexdigest()


def make(directory, output):
    with tempfile.TemporaryDirectory() as tmp:
        for source in SOURCES:
            with open(os.path.join(directory, 'hlsl', source), 'rb') as f, open(os.path.join(tmp, source), 'wb') as t:
                t.write(f.read())
        for header, tables in TABLES.items():
            text = ['/* Generated by Tools/shaders/d3d9.py from shaders/hlsl. Do not edit.\n'
                    ' * source-sha256: %s */\n' % digest(directory)]
            made, tail, found = {}, [], {}
            for table, shaders in tables:
                names = []
                for shader in shaders:
                    name = name_of(header, shader) if shader else None
                    if name and name not in made:
                        words = compiled(directory, shader, tmp)
                        made[name] = hold(name, shader[2], words)
                        found[name] = words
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
            if header == 'd3dbc3':
                with open(os.path.join(output, 'arb_namco22.h'), 'w', newline='\n') as f:
                    f.write(ARB_HEAD + assemblies(found))


def check(directory, writes=False):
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
        if header == 'd3dbc3':
            if writes:
                with open(os.path.join(directory, 'arb_namco22.h'), 'w', newline='\n') as f:
                    f.write(ARB_HEAD + assemblies(found))
            with open(os.path.join(directory, 'arb_namco22.h')) as f:
                if f.read() != ARB_HEAD + assemblies(found):
                    sys.exit('arb_namco22.h is not of the bytecode in d3dbc3.h')


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    if sys.argv[1] in ('--check', '--arb'):
        check(sys.argv[2], sys.argv[1] == '--arb')
    else:
        make(sys.argv[1], sys.argv[2])
