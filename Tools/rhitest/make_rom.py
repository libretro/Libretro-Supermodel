#!/usr/bin/env python3
"""Writes a synthetic machine for the renderer hosts: a ROM set and the
Games.xml that describes it.

The program fills the tile generator with noise and then goes round a list of
scenes. Each scene is a set of writes to the Real3D: textures, models in
polygon memory, viewports and culling nodes, with every material bit, fog,
spotlight, priority and transparency setting taken from a seeded generator, so
that a run gives the same picture every time.

    make_rom.py <directory> [below]

leaves <directory>/synth.zip and <directory>/system/supermodel/Games.xml.
With below, all textures go past the last row of their page, in its left half.
"""
import math
import os
import random
import struct
import sys
import zipfile
import zlib

CROM_BASE = 0xFF800000
CODE = 0x700100            # the reset vector, 0xFFF00100
SCENES = 6
LAYERS = None, 0, 1        # translucent polygons of two scenes each: in both layers, or in one
POLY_RAM = 0x98000000
CULL_HIGH = 0x8E000000
TEXTURE_PORT = 0x90000000
FLUSH = 0x88000000
CONFIGURATION = 0x9C000000
VROM_MODELS = 0x140000     # words; below 0x100000 is polygon memory
VROM_TEXTURES = 0x180000

BELOW = sys.argv[2:] == ['below']
BELOW_TILE = 16

rng = random.Random(20261224)


def f2u(value):
    return struct.unpack('<I', struct.pack('<f', value))[0]


def pick(n):
    return rng.randrange(n)


class Program:
    """A PowerPC program, one method per instruction used."""

    def __init__(self):
        self.words = []

    def emit(self, word):
        self.words.append(word & 0xFFFFFFFF)

    def here(self):
        return len(self.words)

    def li32(self, reg, value):
        self.emit(0x3C000000 | reg << 21 | (value >> 16) & 0xFFFF)
        self.emit(0x60000000 | reg << 21 | reg << 16 | value & 0xFFFF)

    def stw(self, reg, base, offset):
        self.emit(0x90000000 | reg << 21 | base << 16 | offset & 0xFFFF)

    def stwu(self, reg, base, offset):
        self.emit(0x94000000 | reg << 21 | base << 16 | offset & 0xFFFF)

    def lwzu(self, reg, base, offset):
        self.emit(0x84000000 | reg << 21 | base << 16 | offset & 0xFFFF)

    def addi(self, dst, src, value):
        self.emit(0x38000000 | dst << 21 | src << 16 | value & 0xFFFF)

    def add(self, dst, a, b):
        self.emit(0x7C000214 | dst << 21 | a << 16 | b << 11)

    def mullw(self, dst, a, b):
        self.emit(0x7C0001D6 | dst << 21 | a << 16 | b << 11)

    def xor(self, dst, a, b):
        self.emit(0x7C000278 | a << 21 | dst << 16 | b << 11)

    def shl16(self, dst, src):
        self.emit(0x54000000 | src << 21 | dst << 16 | 16 << 11 | 31 << 1)

    def mtctr(self, reg):
        self.emit(0x7C0903A6 | reg << 21)

    def bdnz(self, target):
        self.emit(0x42000000 | (target - self.here()) * 4 & 0xFFFC)

    def cmpwi0(self, reg):
        self.emit(0x2C000000 | reg << 16)

    def beq(self, target):
        self.emit(0x41820000 | (target - self.here()) * 4 & 0xFFFC)

    def b(self, target):
        self.emit(0x48000000 | (target - self.here()) * 4 & 0x3FFFFFC)


def model(polygons, own_palette, materials, layer=None):
    """A model's polygon headers and vertices, as words. layer: the translucent one that all of it is in."""
    heads = []
    for _ in range(materials):
        h = [0] * 7
        h[0] = pick(64) << 26 | pick(2) << 7
        h[1] = ((0 if own_palette else 2) | pick(2) << 3 | pick(2) << 5
                | (0x10 if pick(4) == 0 else 0) | pick(2) << 6 | pick(2))
        h[2] = (pick(256) & 0xF3) & ~(pick(2) << 4)
        h[3] = pick(4) << 6 | pick(4) << 3 | pick(4)
        h[4] = pick(256) & 0x5F
        h[5] = pick(256) & 0x9F
        h[6] = ((0x80000000 if pick(4) == 0 else 0)
                | (0x800000 if pick(3) else (8 + pick(20)) << 18)
                | pick(2) << 17 | pick(2) << 16 | pick(32) << 11
                | (0x400 if pick(4) else 0) | pick(8) << 7 | pick(4) << 5
                | (1 << 4 if pick(12) == 0 else 0) | (1 << 3 if pick(8) == 0 else 0)
                | (pick(8) if pick(4) == 0 else 0)) or 0x400
        if BELOW:
            # from the 896th row on, 256 high and up to 64 wide
            tile = BELOW_TILE + pick(8)
            h[3] = h[3] & 0xC8 | 3
            h[4] = h[4] & 0x40 | tile >> 1
            h[5] = (tile & 1) << 7 | 28
        if layer is not None:
            h[6] = h[6] & ~0x20000 | layer << 17
        heads.append(h)
    out = []
    previous = 3
    for p in range(polygons):
        h = list(heads[(p // 3 + (pick(materials) if pick(5) == 0 else 0)) % materials])
        quad = pick(2)
        shared = 0
        if quad:
            h[0] |= 0x40
        if p and pick(3) == 0:
            bits = 1 << pick(previous)
            if pick(2):
                bits |= 1 << pick(previous)
            h[0] |= bits
            shared = bin(bits).count('1')
        previous = 4 if quad else 3
        if pick(40) == 0:
            h[0] |= 0x300
        normal = [(pick(200) - 100) / 100.0, (pick(200) - 100) / 100.0, 1.0]
        for i in range(3):
            h[1 + i] |= (int(normal[i] * 2000000) << 8) & 0xFFFFFFFF
        h[4] |= pick(1 << 24) << 8
        h[5] |= pick(1 << 24) << 8
        if p == polygons - 1:
            h[1] |= 4
        out += h
        centre = [(pick(800) - 400) / 100.0, (pick(600) - 300) / 100.0, (pick(400) - 200) / 100.0]
        for _ in range(previous - shared):
            at = [centre[0] + (pick(200) - 100) / 100.0, centre[1] + (pick(200) - 100) / 100.0,
                  centre[2] + (pick(50) - 25) / 100.0]
            if quad and pick(20) == 0:
                at = list(centre)
            for c in at:
                out.append((int(c * 2048) << 8 | pick(256)) & 0xFFFFFFFF)
            out.append(pick(1 << 32) & 0x0FFF0FFF)
    return out


def matrices():
    out = [0, 0, 0, 0, 0, -1, 1, 0, 0, 0, -1, 0]
    for m in range(1, 16):
        a = m * 0.4
        out += [0, 0, -8.0 - m * 0.3, math.cos(a), 0, math.sin(a), 0, 1, 0, -math.sin(a), 0, math.cos(a)]
    return [f2u(v) for v in out]


def viewport(index, scene, child, link):
    w = [0] * 0x40
    small = index == 1
    w[0x00] = (1 if index == 2 else 0) << 3
    w[0x01] = link
    w[0x02] = child
    w[0x03] = f2u(2)
    w[0x04], w[0x05], w[0x06] = f2u(-.5), f2u(.5), f2u(.7)
    w[0x07] = f2u(.8)
    w[0x08], w[0x09] = f2u(1), f2u(1.2)
    w[0x0A] = w[0x0B] = f2u(.5)
    w[0x14] = ((200 if small else 496) * 4) | ((150 if small else 384) * 4) << 16
    w[0x1A] = (100 * 16 | 80 * 16 << 16) if small else 0
    w[0x16] = 0x809000
    w[0x17] = 0x808000
    w[0x1C] = 248 * 16 | 192 * 16 << 16
    w[0x1D] = 100 * 8 | 20 << 16
    w[0x1E] = 240 * 8 | 20 << 16
    w[0x1F] = f2u(1000)
    w[0x20] = pick(1 << 14) & 0x3800 | (0x40 if index == 0 and scene % 3 == 0 else 0) | 0x500
    w[0x21] = f2u(.01)
    w[0x22] = pick(1 << 24)
    w[0x23] = f2u(0.02 if scene & 1 else 0)
    w[0x24] = 0x00408000 | pick(1 << 23) & 0x40FF00
    w[0x25] = 0x00800000
    return w


def texture_header():
    h = (pick(64) | pick(32) << 7 | pick(5) << 14 | pick(5) << 17 | pick(2) << 20 | pick(8) << 21
         | (1 if pick(3) == 0 else 2 if pick(5) == 0 else 0) << 24)
    height = 32 << ((h >> 17) & 7)
    if (h >> 20) & 1 and 32 * ((h >> 7) & 31) + height > 1024:
        h &= ~(1 << 20)
    return h


def build(directory):
    crom = bytearray(b'\x48\x00\x00\x00' * (0x800000 // 4))
    vrom = [0] * 0x200000

    rom_models = []
    at = VROM_MODELS
    for m in range(16):
        words = model(100, m % 4 == 3, 1 + pick(9), LAYERS[m % 3])
        vrom[at:at + len(words)] = words
        rom_models.append(at)
        at += len(words) + 16
    assert at < VROM_TEXTURES
    for i in range(0x80000):
        vrom[VROM_TEXTURES + i] = rng.getrandbits(32)

    # each list: destination, count, words...; ends with a zero destination
    lists = []
    lod = []
    for _ in range(512):
        lod += [f2u(0), f2u(100)]
    # writes that come while the Real3D draws wait in low culling memory: half of it each for
    # culling and polygon memory
    first = [(CONFIGURATION, [0x80000]), (CONFIGURATION + 8, [0x100000]),
             (CULL_HIGH + 0x8000 * 4, lod), (CULL_HIGH + 0x9000 * 4, matrices())]
    for scene in range(SCENES):
        blocks = list(first) if scene == 0 else []
        first = []
        # register writes are blocks of one word, as each has its own address
        for _ in range(48 if scene == 0 else 8):
            words = [VROM_TEXTURES + pick(0x40000), texture_header(), 0]
            for i in range(3):
                blocks.append((TEXTURE_PORT + 4 * i, [words[i]]))
        blocks.append((POLY_RAM + 0x400 * 4, [pick(1 << 24) for _ in range(4096)]))
        ram_models = []
        at = 0x4000 + scene * 0x10000
        for m in range(8):
            words = model(80, m & 1, 1 + pick(9), LAYERS[scene // 2])
            blocks.append((POLY_RAM + at * 4, words))
            ram_models.append(at)
            at += len(words) + 8
        node = 0x1000
        views = []
        for v in range(3):
            count = 6
            views.append(viewport(v, scene, 0x800000 + node, 0x800040 + v * 0x40 if v < 2 else 0x01000000))
            nodes = []
            for k in range(count):
                target = rom_models[pick(5) * 3 + scene // 2] if pick(2) else ram_models[pick(8)]
                nodes += [2, f2u(1) | 3, 0x8000 | pick(0x8000) if pick(2) else 0, 1 + pick(15), 0, 0, 0,
                          0x01000000 | target, 0x800000 + node + (k + 1) * 10 if k < count - 1 else 0x01000000,
                          0x7FFF7FFF]
            blocks.append((CULL_HIGH + node * 4, nodes))
            node += count * 10
        for v in range(3):
            blocks.append((CULL_HIGH + v * 0x40 * 4, views[v]))
        blocks.append((FLUSH, [0]))
        lists.append(blocks)

    at = 0
    starts = []
    for blocks in lists:
        starts.append(CROM_BASE + at)
        for address, words in blocks:
            # addresses and counts are the program's own, the rest is little endian
            data = struct.pack('>II', address, len(words)) + struct.pack('<%dI' % len(words), *words)
            crom[at:at + len(data)] = data
            at += len(data)
        crom[at:at + 8] = bytes(8)
        at += 8
    assert at < CODE

    p = Program()
    p.li32(5, 1103515245)
    p.li32(6, 12345)
    p.li32(3, 0x1234567)
    p.li32(4, 0xF1000000)      # tile generator memory: noise
    p.li32(7, 0x120000 // 4)
    p.mtctr(7)
    loop = p.here()
    p.mullw(3, 3, 5)
    p.add(3, 3, 6)
    p.stw(3, 4, 0)
    p.addi(4, 4, 4)
    p.bdnz(loop)
    p.li32(8, 0xF1180000)
    for reg, value in ((0x20, 0x0505F0F0), (0x60, 0x80000080), (0x64, 0x80000080), (0x68, 0x80000080),
                       (0x6C, 0x80000080), (0x08, 0xEE0000EE)):
        p.li32(9, value)
        p.stw(9, 8, reg)
    p.li32(10, 0)
    again = p.here()
    for scene, start in enumerate(starts):
        # every layer, the lower ones, none, ...
        for layer in range(1, 4):
            on = scene % 3 == 0 or (scene % 3 == 1 and layer >= 2)
            p.li32(9, (0x80000000 if on else 0) | 0x80)
            p.stw(9, 8, 0x60 + 4 * layer)
        p.li32(11, 0x80000080 if scene % 3 == 0 else 0x00000080)
        p.li32(20, start - 4)
        block = p.here()
        p.lwzu(21, 20, 4)
        p.cmpwi0(21)
        end = p.here()
        p.emit(0)
        p.lwzu(22, 20, 4)
        p.mtctr(22)
        p.addi(21, 21, -4)
        copy = p.here()
        p.lwzu(23, 20, 4)
        p.stwu(23, 21, 4)
        p.bdnz(copy)
        p.b(block)
        done = p.here()
        p.words[end] = 0x41820000 | (done - end) * 4 & 0xFFFC
        # scroll and colour offset
        p.addi(10, 10, 1)
        p.xor(13, 10, 11)
        p.stw(13, 8, 0x60)
        p.shl16(14, 10)
        p.stw(14, 8, 0x40)
        p.li32(7, 400000)
        p.mtctr(7)
        wait = p.here()
        p.bdnz(wait)
    p.b(again)
    code = b''.join(struct.pack('>I', w) for w in p.words)
    crom[CODE:CODE + len(code)] = code

    files = {'crom.bin': bytes(crom), 'bcrom.bin': bytes(0x800000),
             'vrom.bin': struct.pack('<%dI' % len(vrom), *vrom),
             'sprog.bin': struct.pack('>II', 0x10000, 0x10) + bytes(8) + b'\x60\xFE' + bytes(0x80000 - 18),
             'samp.bin': bytes(0x400000)}
    system = os.path.join(directory, 'system', 'supermodel')
    os.makedirs(system, exist_ok=True)
    with zipfile.ZipFile(os.path.join(directory, 'synth.zip'), 'w', zipfile.ZIP_DEFLATED) as z:
        for name, data in files.items():
            z.writestr(name, data)

    def region(name, file):
        return ('<region name="%s" stride="1" chunk_size="1"><file offset="0" name="%s" crc32="0x%08X"/></region>'
                % (name, file, zlib.crc32(files[file])))
    with open(os.path.join(system, 'Games.xml'), 'w') as f:
        f.write('<games><game name="synth"><identity><title>Synthetic</title><version>1</version>'
                '<manufacturer>none</manufacturer><year>2026</year></identity><hardware>'
                '<platform>Sega Model 3</platform><stepping>2.0</stepping><inputs><input type="common"/>'
                '<input type="gun1"/><input type="gun2"/></inputs></hardware><roms>'
                + region('crom', 'crom.bin') + region('banked_crom', 'bcrom.bin') + region('vrom', 'vrom.bin')
                + region('sound_program', 'sprog.bin') + region('sound_samples', 'samp.bin')
                + '</roms></game></games>\n')


if __name__ == '__main__':
    if len(sys.argv) != 2 and not BELOW:
        sys.exit(__doc__)
    build(sys.argv[1])
