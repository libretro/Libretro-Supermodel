#!/usr/bin/env python3
"""air_native.py: the Metal renderer's shaders as this machine's code, for
mtlsim (mtlsim.h).

   air_native.py <out directory> <Src/Graphics/RHI/shaders/air.h>

Reads the libraries as the core carries them - the macOS one of each stage -
takes each apart as Metal would (the container, the hash of the bitcode in
it), has llvm-dis read the AIR and writes, for each library,

   <name>.ll      the AIR as it is, with what it calls of Metal's defined
                  and a way in for mtlsim: sim_<name>(in, resources, out)
   air_native.c   what each function takes and gives, from the AIR's own
                  metadata, and which library it came in

clang then compiles both. Anything in the AIR this does not know fails here,
so mtlsim never guesses. Needs llvm-dis and clang of an LLVM that reads the
bitcode rslc writes (that of LLVM 3.7 and later), as 18 does.

This program is free software; you can redistribute it and/or modify it
under the terms of the GNU General Public License, version 3 or later.
"""

import hashlib
import os
import re
import struct
import subprocess
import sys


def fail(why):
    sys.exit("air_native.py: " + why)


def libraries(path):
    """(name, bytes) of the macOS libraries in the header"""
    with open(path) as f:
        text = f.read()
    if "#else" not in text or "#endif" not in text:
        fail(path + ": not the header Tools/shaders/regen.sh writes")
    part = text[text.index("#else"):text.index("#endif")]
    out  = []
    for m in re.finditer(r"static const uint32_t (\w+)\[(\d+)\] =\n\{(.*?)\};", part, re.S):
        words = [int(w, 16) for w in re.findall(r"0x([0-9a-f]{8})", m.group(3))]
        if len(words) != int(m.group(2)):
            fail("%s: %d words of %s" % (m.group(1), len(words), m.group(2)))
        out.append((m.group(1), struct.pack("<%dI" % len(words), *words)))
    if not out:
        fail(path + ": no libraries")
    return out


def tags(data):
    """A run of the container's tags: name, 16-bit length, data"""
    at, out = 0, {}
    while data[at:at + 4] != b"ENDT":
        name = data[at:at + 4]
        size = struct.unpack_from("<H", data, at + 4)[0]
        out[name] = data[at + 6:at + 6 + size]
        at += 6 + size
        if at >= len(data):
            fail("a tag list with no end")
    return out


def take_apart(lib, name):
    """(function, stage, bitcode) of the one function"""
    if lib[:4] != b"MTLB":
        fail(name + ": not a Metal library")
    size, entries, entries_size, public, public_size, private, private_size, \
        code, code_size = struct.unpack_from("<9Q", lib, 16)
    if size != len(lib) or code + code_size != size:
        fail(name + ": the library's sizes do not add up")
    count = struct.unpack_from("<I", lib, entries)[0]
    if count != 1:
        fail(name + ": more than one function")
    length = struct.unpack_from("<I", lib, entries + 4)[0]
    entry  = tags(lib[entries + 8:entries + 4 + length])
    offsets = struct.unpack("<3Q", entry[b"OFFT"])
    if b"MDSZ" not in entry:
        fail(name + ": no size of the bitcode (MDSZ)")
    length  = struct.unpack("<Q", entry[b"MDSZ"])[0]
    bitcode = lib[code + offsets[2]:code + offsets[2] + length]
    if code + offsets[2] + length > size:
        fail(name + ": the bitcode runs past the library")
    if hashlib.sha256(bitcode).digest() != entry[b"HASH"]:
        fail(name + ": the bitcode is not what its hash says")
    return entry[b"NAME"].rstrip(b"\0").decode(), entry[b"TYPE"][0], bitcode


def split_args(text):
    """Top-level commas of an argument or operand list"""
    out, depth, cur = [], 0, ""
    for ch in text:
        if ch in "<({[":
            depth += 1
        elif ch in ">)}]":
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def comps(kind):
    m = re.match(r"<(\d) x (float|i32)>", kind)
    return int(m.group(1)) if m else 1


# Metal's name of a function of one number or vector, and LLVM's
UNARY = {"floor": "floor", "fabs": "fabs", "sqrt": "sqrt", "log2": "log2", "exp2": "exp2",
         "ceil": "ceil", "exp": "exp", "log": "log", "sin": "sin", "cos": "cos"}
BINARY = {"fmin": "minnum", "fmax": "maxnum", "powr": "pow", "pow": "pow"}


def define_air(name, result, args):
    """What a function of Metal's does, for the ones the shaders call"""
    names = ["%%a%d" % i for i in range(len(args))]
    head  = "define internal %s @%s(%s) {\n" % (
        result, name, ", ".join("%s %s" % a for a in zip(args, names)))
    given = ", ".join("%s %s" % a for a in zip(args, names))

    def llvm(function, suffix):
        return (head + "  %%r = call %s @llvm.%s.%s(%s)\n  ret %s %%r\n}\n"
                % (result, function, suffix, given, result)
                + "declare %s @llvm.%s.%s(%s)\n" % (result, function, suffix, ", ".join(args)))

    m = re.match(r"air\.dot\.v(\d)f32$", name)
    if m:
        n, body, total = int(m.group(1)), "", None
        for i in range(n):
            body += "  %%x%d = extractelement %s %%a0, i32 %d\n" % (i, args[0], i)
            body += "  %%y%d = extractelement %s %%a1, i32 %d\n" % (i, args[1], i)
            body += "  %%m%d = fmul float %%x%d, %%y%d\n" % (i, i, i)
            if total is None:
                total = "%m0"
            else:
                body += "  %%s%d = fadd float %s, %%m%d\n" % (i, total, i)
                total = "%%s%d" % i
        return head + body + "  ret float %s\n}\n" % total
    if re.match(r"air\.mix\.(v\d)?f32$", name):
        return head + ("  %%d = fsub %s %%a1, %%a0\n  %%m = fmul %s %%d, %%a2\n"
                       "  %%r = fadd %s %%a0, %%m\n  ret %s %%r\n}\n"
                       % (result, result, result, result))
    m = re.match(r"air\.(?:fast_)?(\w+)\.((v\d)?f32)$", name)
    if m and m.group(1) in UNARY and len(args) == 1:
        return llvm(UNARY[m.group(1)], m.group(2))
    if m and m.group(1) in BINARY and len(args) == 2:
        return llvm(BINARY[m.group(1)], m.group(2))
    if m and m.group(1) == "fract" and len(args) == 1:
        return (head + "  %%f = call %s @llvm.floor.%s(%s)\n  %%r = fsub %s %%a0, %%f\n  ret %s %%r\n}\n"
                % (result, m.group(2), given, result, result))
    if m and m.group(1) == "clamp" and len(args) == 3:
        return (head + "  %%l = call %s @llvm.maxnum.%s(%s %%a0, %s %%a1)\n"
                "  %%r = call %s @llvm.minnum.%s(%s %%l, %s %%a2)\n  ret %s %%r\n}\n"
                % (result, m.group(2), result, result, result, m.group(2), result, result, result))
    m = re.match(r"air\.clamp\.([su])\.((?:v\d)?i32)$", name)
    if m:
        kind = {"r": result, "s": m.group(1)}
        return head + ("  %%b = icmp %(s)slt %(r)s %%a0, %%a1\n  %%l = select BOOL %%b, %(r)s %%a1, %(r)s %%a0\n"
                       "  %%c = icmp %(s)sgt %(r)s %%l, %%a2\n  %%r = select BOOL %%c, %(r)s %%a2, %(r)s %%l\n"
                       "  ret %(r)s %%r\n}\n" % kind).replace("BOOL", re.sub("i32", "i1", result))
    m = re.match(r"air\.(min|max)\.([su])\.((?:v\d)?i32)$", name)
    if m:
        return llvm(m.group(2) + m.group(1), m.group(3))
    # a number of one kind as another: to a float, or from one, signed or not.
    # What does not fit is the nearest that does, as on a GPU, and never an
    # undefined value.
    m = re.match(r"air\.convert\.f\.(?:v\d)?f32\.([su])\.((?:v\d)?i32)$", name)
    if m:
        return head + "  %%r = %s %s %%a0 to %s\n  ret %s %%r\n}\n" % (
            "sitofp" if m.group(1) == "s" else "uitofp", args[0], result, result)
    m = re.match(r"air\.convert\.([su])\.((?:v\d)?i32)\.f\.((?:v\d)?f32)$", name)
    if m:
        sat = "llvm.fpto%si.sat.%s.%s" % (m.group(1), m.group(2), m.group(3))
        return (head + "  %%r = call %s @%s(%s %%a0)\n  ret %s %%r\n}\n" % (result, sat, args[0], result)
                + "declare %s @%s(%s)\n" % (result, sat, args[0]))
    if name == "air.sample_texture_2d.v4f32":
        # texture, sampler, where, an offset?, the offset, a level?, level or
        # bias, and a word mtlsim has no use for. The shaders sample the one
        # level a 2D layer or the overlay's texture has.
        if len(args) != 8:
            fail("a sample of %d arguments" % len(args))
        return head + (
            "  %o = alloca [4 x float], align 16\n"
            "  %u = extractelement <2 x float> %a2, i32 0\n"
            "  %v = extractelement <2 x float> %a2, i32 1\n"
            "  call void @mtlsim_sample(ptr %a0, ptr %a1, float %u, float %v, ptr %o)\n"
            "  %r = load <4 x float>, ptr %o, align 4\n  ret <4 x float> %r\n}\n")
    if name == "air.read_texture_2d.v4f32":
        # texture, where, the level, and a word mtlsim has no use for
        if len(args) != 4:
            fail("a read of %d arguments" % len(args))
        return head + (
            "  %o = alloca [4 x float], align 16\n"
            "  %x = extractelement <2 x i32> %a1, i32 0\n"
            "  %y = extractelement <2 x i32> %a1, i32 1\n"
            "  call void @mtlsim_read(ptr %a0, i32 %x, i32 %y, i32 %a2, ptr %o)\n"
            "  %r = load <4 x float>, ptr %o, align 4\n  ret <4 x float> %r\n}\n")
    m = re.match(r"air\.dfd([xy])\.(?:v(\d))?f32$", name)
    if m:
        n = int(m.group(2) or 1)
        return head + (
            "  %%o = alloca %s, align 16\n  store %s %%a0, ptr %%o, align 16\n"
            "  call void @mtlsim_derivative(i32 %d, i32 %d, ptr %%o)\n"
            "  %%r = load %s, ptr %%o, align 16\n  ret %s %%r\n}\n"
            % (result, result, 1 if m.group(1) == "x" else 2, n, result, result))
    if name == "air.discard_fragment":
        return head + "  call void @mtlsim_discard()\n  ret void\n}\n"
    fail("the shaders call %s, which mtlsim does not have" % name)


def native(name, function, stage, bitcode, out):
    text = subprocess.run([os.environ.get("LLVM_DIS", "llvm-dis"), "-o", "-"], input=bitcode,
                          stdout=subprocess.PIPE, check=True).stdout.decode()
    nodes = dict(re.findall(r"^(!\d+) = !\{(.*)\}$", text, re.M))
    named = dict(re.findall(r"^(!air\.\w+) = !\{(.*)\}$", text, re.M))
    root  = named.get("!air.fragment" if stage else "!air.vertex")
    if not root:
        fail(name + ": no entry point of its stage")
    fn, outs, ins = split_args(nodes[root])
    if not fn.endswith("@" + function):
        fail(name + ": the entry point is not the function the library names")
    define = re.search(r"^define (.*) @%s\((.*)\) (#\d+ )?\{$" % re.escape(function), text, re.M)
    if not define:
        fail(name + ": no definition of " + function)
    result = define.group(1)
    kinds  = [re.match(r"(<\d x \w+>|float|i32|ptr)", a).group(1)
              for a in split_args(define.group(2))]
    own    = "air_" + name      # every library's function has the one name

    def strings(node):
        return re.findall(r'!"([^"]*)"', node)

    def ints(node):
        return [int(i) for i in re.findall(r"i32 (-?\d+)", node)]

    def after(node, what):
        """the number that follows a string"""
        m = re.search(r'!"%s", i32 (-?\d+)' % re.escape(what), node)
        if not m:
            fail("%s: no %s" % (name, what))
        return int(m.group(1))

    table_args, load, call = [], [], []
    nin = nptr = 0
    refs = split_args(nodes[ins]) if nodes[ins].strip() else []
    if len(refs) != len(kinds):
        fail(name + ": the metadata and the function disagree on its arguments")
    for i, ref in enumerate(refs):
        node, kind, words = nodes[ref], kinds[i], strings(nodes[ref])
        what = words[0]
        if ints(node)[0] != i:
            fail(name + ": arguments out of order")
        if kind == "ptr":
            load.append("  %%p%d = getelementptr ptr, ptr %%res, i32 %d\n"
                        "  %%a%d = load ptr, ptr %%p%d\n" % (i, nptr, i, i))
            nptr += 1
        else:
            load.append("  %%p%d = getelementptr [4 x float], ptr %%in, i32 %d\n"
                        "  %%a%d = load %s, ptr %%p%d, align 4\n"
                        % (i, nin, i, kind, i))
            nin += 1
        call.append("%s %%a%d" % (kind, i))
        if what == "air.vertex_input":
            table_args.append(("MTLSIM_VERTEX_INPUT", after(node, "air.location_index"), comps(kind), 0, ""))
        elif what == "air.fragment_input":
            table_args.append(("MTLSIM_VARYING", 0, comps(kind), 0, words[1]))
        elif what == "air.position":
            table_args.append(("MTLSIM_POSITION", 0, 4, 0, ""))
        elif what == "air.vertex_id":
            table_args.append(("MTLSIM_VERTEX_ID", 0, 1, 0, ""))
        elif what == "air.buffer":
            table_args.append(("MTLSIM_BUFFER", after(node, "air.location_index"), 0,
                               after(node, "air.buffer_size"), ""))
        elif what == "air.texture":
            table_args.append(("MTLSIM_TEXTURE", after(node, "air.location_index"), 0, 0, ""))
        elif what == "air.sampler":
            table_args.append(("MTLSIM_SAMPLER", after(node, "air.location_index"), 0, 0, ""))
        else:
            fail("%s: an argument that is %s" % (name, what))

    table_outs, store = [], []
    several   = result.startswith("<{")
    out_kinds = split_args(result[2:-2].strip()) if several else [result]
    out_refs  = split_args(nodes[outs])
    if len(out_refs) != len(out_kinds):
        fail(name + ": the metadata and the function disagree on its results")
    for i, ref in enumerate(out_refs):
        words = strings(nodes[ref])
        if words[0] == "air.position":
            table_outs.append(("MTLSIM_POSITION", 0, 4, 0, ""))
        elif words[0] == "air.vertex_output":
            table_outs.append(("MTLSIM_VARYING", 0, comps(out_kinds[i]), 0, words[1]))
        elif words[0] == "air.render_target":
            if out_kinds[i] != "<4 x float>":
                fail(name + ": a colour that is not four floats")
            table_outs.append(("MTLSIM_TARGET", ints(nodes[ref])[0], 4, 0, ""))
        else:
            fail("%s: a result that is %s" % (name, words[0]))
        value = "%r"
        if several:
            store.append("  %%r%d = extractvalue %s %%r, %d\n" % (i, result, i))
            value = "%%r%d" % i
        store.append("  %%o%d = getelementptr [4 x float], ptr %%out, i32 %d\n"
                     "  store %s %s, ptr %%o%d, align 4\n"
                     % (i, i, out_kinds[i], value, i))

    # the AIR, for this machine: no triple, no address spaces, a name of its
    # own, and what it declares of Metal's defined
    body = []
    for line in text.split("\n"):
        if line.startswith(("target ", "attributes ", "source_filename")):
            continue
        line = re.sub(r" addrspace\(\d\)", "", line)
        m = re.match(r"declare (.*) @(air\.[\w.]+)\((.*)\)", line)
        if m:
            types = [re.sub(r" (nocapture|readonly)", "", a) for a in split_args(m.group(3))]
            body.append(define_air(m.group(2), m.group(1), types))
            continue
        line = re.sub(r"\) #\d+( \{)?$", lambda g: ")" + (g.group(1) or ""), line)
        line = re.sub(r"@%s\b" % re.escape(function), "@" + own, line)
        body.append(line)
    body.append("declare void @mtlsim_sample(ptr, ptr, float, float, ptr)\n"
                "declare void @mtlsim_read(ptr, i32, i32, i32, ptr)\n"
                "declare void @mtlsim_derivative(i32, i32, ptr)\n"
                "declare void @mtlsim_discard()\n")
    body.append("define void @sim_%s(ptr %%in, ptr %%res, ptr %%out) {\n%s"
                "  %%r = call %s @%s(%s)\n%s  ret void\n}\n"
                % (name, "".join(load), result, own, ", ".join(call),
                   "".join(store)))
    with open(os.path.join(out, name + ".ll"), "w") as f:
        f.write("\n".join(body))
    return table_args, table_outs, len(re.findall(r"= (?:tail )?call .*@air\.dfd[xy]\.", text))


def main():
    if len(sys.argv) != 3:
        fail("usage: air_native.py <out directory> <air.h>")
    out   = sys.argv[1]
    table = ['/* made by air_native.py from Src/Graphics/RHI/shaders/air.h */', '#include "mtlsim.h"', ""]
    rows  = []
    for name, lib in libraries(sys.argv[2]):
        name = name[4:] if name.startswith("air_") else name
        function, stage, bitcode = take_apart(lib, name)
        args, outs, derivatives = native(name, function, stage, bitcode, out)
        fnv = 2166136261
        for b in lib:
            fnv = ((fnv ^ b) * 16777619) & 0xffffffff
        def rows_of(items):
            return ",\n".join('   { %s, %d, %d, %d, "%s" }' % i for i in items)
        table += ["void sim_%s(const float *in, void *const *res, float *out);" % name,
                  "static const mtlsim_arg_t %s_args[] = {\n%s\n};" % (name, rows_of(args)),
                  "static const mtlsim_arg_t %s_outs[] = {\n%s\n};" % (name, rows_of(outs))]
        rows.append('   { "%s", "%s", %d, %du, 0x%08xu, sim_%s, %s_args, %s_outs, %d, %d, %d }'
                    % (function, name, stage, len(lib), fnv, name, name, name, len(args), len(outs), derivatives))
    table += ["const mtlsim_function_t mtlsim_functions[] = {\n%s\n};" % ",\n".join(rows),
              "const unsigned mtlsim_num_functions = %d;" % len(rows), ""]
    with open(os.path.join(out, "air_native.c"), "w") as f:
        f.write("\n".join(table))


main()
