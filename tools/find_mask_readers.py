"""Finds the pixel shaders that use the screen position for nothing but loading the eye-sized
pictures the game makes before the scene: the shadow and ambient occlusion masks and the track surface's details. Also those that
use it for the pattern things fade in and out with (and for the motion they write, which nobody reads of the focus view).

    python tools/find_mask_readers.py <folder with ps-*.dxbc> <folder with their disassembly, ps-*.txt> <output header>

Only checksums go into the header, nothing of the game's shaders.
"""
import glob
import os
import re
import struct
import sys

NAMES = {"TShadowMask": 0, "TDynamicAmbientOcclusionMask": 1, "TDeferredTrackDetail0Map": 2, "TDeferredTrackDetail1Map": 3,
         "TDeferredTrackDetail2Map": 4}


def masks(text):
    """The slots of the masks {name: slot} when every use of the screen position is a load of one, else None."""
    lines = [l.strip() for l in text.replace("\0", "").split("\n")]
    slot = {}
    for l in lines:
        m = re.match(r"// (\w+)\s+texture\s+\S+\s+2d\s+t(\d+)\s", l)
        if m and m[1] in NAMES:
            slot[int(m[2])] = NAMES[m[1]]
    code = [l for l in lines if l and not l.startswith("//")]
    pos = [re.search(r"dcl_input_ps_siv.*\b(v\d+)\.\w+, position", l) for l in code]
    pos = [m[1] for m in pos if m]
    if len(pos) != 1 or not slot:
        return None
    body = [l for l in code if not l.startswith("dcl_") and not l.startswith("ps_")]
    used = set()
    for i, l in enumerate(body):
        if not re.search(r"\b" + pos[0] + r"\b", l):
            continue
        m = re.match(r"fto[iu] (r\d+)\.xy, " + pos[0] + r"\.xyxx$", l)
        if not m:
            return None
        reg, loads, live = m[1], 0, {"x", "y"}
        branches = []  # per open if: [live before it, live after its first half or None]
        for n in body[i + 1:]:
            op = n.split()[0]
            args = n[len(op):].split(", ")
            if re.match(r"(switch|case|default)", op):
                return None  # not followed
            # Code in a loop sees at most what is live before it, so one pass in order will do; after it the same, as it
            # may have been left before any write.
            if op == "loop":
                branches.append([set(live), "loop"])
                continue
            if op == "endloop":
                if not branches or branches[-1][1] != "loop":
                    return None  # the conversion sits in the loop
                live = branches.pop()[0]
                continue
            if op == "else":
                if not branches:  # the conversion sits in the first half: the other never saw it
                    branches.append([set(), None])
                branches[-1][1] = live
                live = set(branches[-1][0])
                continue
            if op == "endif":
                if not branches:
                    continue  # the branch the conversion sits in ends
                before, half = branches.pop()
                live = live | (before if half is None else half)
                continue
            reads = [a for a in args[1:] if re.search(r"(?<![\w])" + reg + r"\.", a)] if len(args) > 1 else []
            if len(args) == 1 and re.search(r"(?<![\w])" + reg + r"\.", n):  # if, discard...
                reads = [args[0]]
            for a in reads:
                parts = set(re.search(reg + r"\.(\w+)", a)[1])
                if op.startswith("ld"):
                    t = re.search(r"\bt(\d+)\.", n)
                    # A load's address: x and y, with z and w the zeros written after the conversion.
                    if live == {"x", "y"} and t and int(t[1]) in slot and a == args[1]:
                        used.add(int(t[1]))
                        loads += 1
                        continue
                    if not live & parts:
                        continue
                    return None
                if live & parts:
                    # Other components of the register are free to be anything.
                    return None
            w = re.match(r"\s*" + reg + r"\.(\w+)$", args[0]) if args else None
            if w:
                live = live - set(w[1])
            if op.startswith("if"):
                branches.append([set(live), None])
            if not live and not branches:
                break
        if not loads:
            return None
    return {t: slot[t] for t in used} or None


def fades(text):
    """Whether the screen position goes into the 8x8 fading pattern and the motion vector, and nowhere else."""
    lines = [l.strip() for l in text.replace("\0", "").split("\n")]
    pos = [re.search(r"dcl_input_ps_siv.*\b(v\d+)\.\w+, position", l) for l in lines]
    pos = [m[1] for m in pos if m]
    body = [l for l in lines if l and not re.match(r"//|dcl_|ps_", l)]
    if len(pos) != 1:
        return False
    at = [i for i, l in enumerate(body) if re.search(r"\b" + pos[0] + r"\b", l)]
    if not at or len(at) > 2:
        return False
    # The pattern: both places' lowest three bits make the index, which goes into the table and nothing else.
    i = at[0]
    m = re.match(r"ftoi (r\d+)\.xy, " + pos[0] + r"\.xyxx$", body[i])
    if not m or body[i + 1:i + 3] != ["bfi {0}.x, l(3), l(3), {0}.x, l(0)".format(m[1]), "bfi {0}.x, l(3), l(0), {0}.y, {0}.x".format(m[1])]:
        return False
    live, table = {"x", "y"}, 0
    for n in body[i + 3:]:
        args = n[len(n.split()[0]):].split(", ")
        if "icb[" + m[1] + ".x + 0].x" in n:
            table += 1
            n = n.replace("icb[" + m[1] + ".x + 0].x", "")
            args = n[len(n.split()[0]):].split(", ")
        reads = args[1:] if len(args) > 1 else args
        for a in reads:
            r = re.search(r"\b" + m[1] + r"\.(\w+)", a)
            if r and live & set(r[1]):
                return False
        w = re.match(r"\s*" + m[1] + r"\.(\w+)$", args[0]) if len(args) > 1 else None
        if w:
            live -= set(w[1])
        if not live:
            break
        if re.match(r"if|loop|switch", n):
            return False
    if not table or live:
        return False
    return len(at) == 1 or bool(re.match(r"mad (r\d+)\.xy, -" + pos[0] + r"\.xyxx, cb2\[0\]\.zwzz, \1\.xyxx$", body[at[1]]))


def main():
    dxbc, text, out = sys.argv[1:4]
    rows, seen, named, fading = [], 0, 0, 0
    for f in sorted(glob.glob(os.path.join(text, "ps-*.txt"))):
        s = open(f, encoding="latin-1").read()
        seen += 1
        named += any(n + " " in s for n in NAMES)
        m = masks(s)
        if not m:
            if not fades(s):
                continue
            m = {}
            fading += 1
        b = open(os.path.join(dxbc, os.path.basename(f)[:-4] + ".dxbc"), "rb").read()
        at = {v: k for k, v in m.items()}
        rows.append((*struct.unpack_from("<4I", b, 4), *(at.get(k, -1) for k in range(5))))
    rows.sort()
    with open(out, "w", encoding="utf-8", newline="\n") as h:
        h.write("// Made by tools/find_mask_readers.py: the game's pixel shaders (by checksum) that use the screen position for nothing\n"
                "// but loading the shadow mask, the ambient occlusion mask and the three pictures of the track surface's\n"
                "// details, with their slots (-1: not read); all -1: for the pattern things fade with.\n"
                "#pragma once\n#include <cstdint>\n\nnamespace dr2 {\n\nstruct MaskReader {\n    std::uint32_t checksum[4];\n"
                "    signed char shadow, occlusion, detail[3];\n};\n\ninline constexpr MaskReader kMaskReaders[] = {\n")
        for r in rows:
            h.write("    {{0x%08x, 0x%08x, 0x%08x, 0x%08x}, %d, %d, {%d, %d, %d}},\n" % r)
        h.write("};\n\n}  // namespace dr2\n")
    print(seen, "pixel shaders,", named, "read a mask,", len(rows) - fading, "for nothing else;", fading, "use the fading pattern")


main()
