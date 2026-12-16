#!/usr/bin/env python3
"""Writes port/src/script_versions_data.cpp: how each 9.6 single player script becomes the official V10.3 patch's.

Usage: make_data.py <9.6 data folder> <V10.3 data folder> <output .cpp>
The 9.6 folder is the 2004 freeware's or the 1999 CD's data (their single player scripts are identical); the V10.3
folder holds the patch's data1.cab extracted (see ../script_versions.md). Each converted file must match the CRC below.
"""
import os
import struct
import sys
import zlib

# file: (description, 9.6 CRC, V10.3 CRC), the description written above its data
RECOMPILED = "Recompiled by Rockstar for V10.3: only bytes the game never reads differ (miss2 leftovers)."
REBASED = ("Recompiled for V10.3 at the Residential jobs' new base 1660 (was 1596, see ste.scr); "
           "no other change, the rest are bytes the game never reads.")
GANG_DONE = ("ALL JOBS DONE! for the gang now tests its jobs counter (%d) == 7 instead of > 6: the same in play, "
             "since each job counts once. The rest are bytes the game never reads.")
FILES = {
    "bil.scr": ("Industrial's main script. " + RECOMPILED, 0xF6BE6901, 0x4405884C),
    "ste.scr": ("Residential's main script. V10.3 restores the Wang Cars bonuses already taken when a save is loaded "
                "(threads 166 to 173, flags 348 to 355: 64 commands at level start, the 8 threads now declared "
                "before LEVELSTART) and gives kill frenzy 6109 (car 83) weapon 18, car SMG, instead of 28, outside "
                "the weapon table, with death cause 11. The 64 added pointers move the jobs' base from 1596 to 1660.",
                0xA7245037, 0x81C534C1),
    "ste/ste_rm1.scr": ("Greatest Hits!. After its pass, if Tanks-Giving! (passed flag 283) was passed first, kills "
                        "phone 213 and disables its thread 691, so Tanks-Giving! is not offered again (reG2 issue "
                        "173). " + REBASED, 0xCB315C7F, 0x031096E8),
    "bil/bil_rm1.scr": ("The Russians' first job. After its pass, if their third yellow job (passed flag 126) was "
                        "passed first, kills phone 56 and disables its thread 821, so that job is not offered again "
                        "(reG2 issue 173). " + GANG_DONE % 151, 0x8D5AA38B, 0x63E5A054),
}
for name, crc96, crc103 in (
        ("ste_end", 0x34BF719F, 0x6DBB6204), ("ste_re1", 0xB0D01C1F, 0xD13282FA), ("ste_re2", 0x78B2EE6D, 0xF3401C14),
        ("ste_rh1", 0xF9A0CBF1, 0x068DEC50), ("ste_rh2", 0xB60A7E98, 0x95D42ED9), ("ste_rm2", 0x2BC22C17, 0x992563AF),
        ("ste_rm3", 0x03076AE8, 0xB73E52E9), ("ste_se1", 0x8D148922, 0xB26A8431), ("ste_se2", 0x0F457AD3, 0xDAED289F),
        ("ste_sh1", 0xA928368E, 0x2A066F96), ("ste_sh2", 0x06261616, 0x69630E42), ("ste_sm1", 0x9E35612C, 0xAEB83FCE),
        ("ste_sm2", 0x867382C9, 0x006315E8), ("ste_sm3", 0xF33FA2BC, 0x57F2D016), ("ste_ze1", 0xCD398F9E, 0x0B6021A6),
        ("ste_ze2", 0xA7B3075A, 0x2D4385C4), ("ste_zh1", 0xD154D921, 0xAE872B84), ("ste_zh2", 0xFF6428F0, 0x8A17C3D9),
        ("ste_zm1", 0x60B072C1, 0x8C6A81A0), ("ste_zm2", 0xE4450709, 0xAFD7E90B), ("ste_zm3", 0x60B70BB0, 0x0F571658)):
    FILES["ste/%s.scr" % name] = ("Residential job. " + REBASED, crc96, crc103)
GANG_COUNTER = {"k": 149, "z": 150, "r": 151}  # the Krishnas', the Zaibatsu's, the Russians'
for name, crc96, crc103 in (
        ("bil_end", 0x1ACA1E1F, 0xF384F488), ("bil_ke1", 0x6DC1530F, 0x25008FEF), ("bil_ke2", 0x1855B4CF, 0xAB3AC075),
        ("bil_kh1", 0x9B95BF23, 0x7145E750), ("bil_kh2", 0xCE65E635, 0x068F98AD), ("bil_km1", 0x5BA02F7A, 0xAE048081),
        ("bil_km2", 0x8A52ED65, 0x11B51869), ("bil_km3", 0x55976B30, 0xFF7EEA31), ("bil_re1", 0x30832698, 0x03FF0226),
        ("bil_re2", 0x6E79E25C, 0x4AB376AE), ("bil_rh1", 0xDB28B19C, 0xE7344B0B), ("bil_rh2", 0xC40A1CA4, 0xCC5E1947),
        ("bil_rm2", 0x9F1FFD72, 0xAAC0C171), ("bil_rm3", 0xCC300F92, 0x390D8374), ("bil_ze1", 0x030C72B5, 0xABCDAE10),
        ("bil_ze2", 0x30B1D73B, 0xF084C4A2), ("bil_zh1", 0xCE7CF3E6, 0x6DFC0CE7), ("bil_zh2", 0xA9E84497, 0xFE00BE1C),
        ("bil_zm1", 0x47A15F37, 0x776FEE1A), ("bil_zm2", 0xCA6F67EC, 0x00DFFFB2), ("bil_zm3", 0x166E6A2C, 0x19E11D8B)):
    if name == "bil_end":
        text = "Industrial's last job. " + RECOMPILED
    else:
        text = "Industrial job. " + GANG_DONE % GANG_COUNTER[name[4]]
    FILES["bil/%s.scr" % name] = (text, crc96, crc103)

SIG = 3  # words in a match's signature
MIN_RUN = 3  # shortest copied run, in words


def words(data):
    return list(struct.unpack("<%dH" % (len(data) // 2), data))


def signature(w, i):
    return tuple((w[i + k + 1] - w[i + k]) & 0xFFFF for k in range(SIG))


def diff(a, b):
    """Ops (literal words, source word, count, add): the literals, then count source words from there, each plus add.
    Runs that differ from the source by a constant (moved pointers and indexes) copy with that constant added."""
    index = {}
    for i in range(len(a) - SIG):
        index.setdefault(signature(a, i), []).append(i)
    ops, literals, j, hint = [], [], 0, 0

    def run(i, j, add):
        n = 0
        while i + n < len(a) and j + n < len(b) and (a[i + n] + add) & 0xFFFF == b[j + n]:
            n += 1
        return n

    while j < len(b):
        best = (0, 0, 0)
        candidates = [hint] if hint < len(a) else []
        if j + SIG < len(b):
            candidates += sorted(index.get(signature(b, j), ()), key=lambda i: abs(i - hint))[:32]
        for i in candidates:
            add = (b[j] - a[i]) & 0xFFFF
            n = run(i, j, add)
            if n > best[1] or (n == best[1] and n and add == 0 and best[2] != 0):
                best = (i, n, add)
        if best[1] >= MIN_RUN:
            ops.append((literals, best[0], best[1], best[2]))
            literals, j, hint = [], j + best[1], best[0] + best[1]
        else:
            literals.append(b[j])
            j += 1
    if literals:
        ops.append((literals, 0, 0, 0))
    return ops


def apply(a, ops):
    out = []
    for literals, i, n, add in ops:
        out += literals
        out += [(x + add) & 0xFFFF for x in a[i:i + n]]
    return out


def find(root, rel):
    for folder, _, files in os.walk(root):
        for f in files:
            path = os.path.join(folder, f)
            if os.path.relpath(path, root).replace(os.sep, "/").lower() == rel:
                return path
    sys.exit("missing " + rel + " in " + root)


def wrap(items, indent="    ", width=120):
    lines, line = [], indent
    for item in items:
        if len(line) + len(item) + 1 > width:
            lines.append(line.rstrip())
            line = indent
        line += item + " "
    if line.strip():
        lines.append(line.rstrip())
    return lines


def comment(text):
    return ["// " + l.strip() for l in wrap(text.split(), "", 117)]


def main():
    old_root, new_root, out_path = sys.argv[1:4]
    out = ["// Generated by port/docs/script_versions/make_data.py from the 9.6 scripts and the official V10.3 patch's;",
           "// do not edit. Each entry turns one 9.6 file into V10.3's (see port/docs/script_versions.md).",
           '#include "script_versions.hpp"', "", "namespace", "{"]
    entries = []
    for n, rel in enumerate(sorted(FILES)):
        text, crc96, crc103 = FILES[rel]
        a = open(find(old_root, rel), "rb").read()
        b = open(find(new_root, rel), "rb").read()
        if zlib.crc32(a) != crc96 or zlib.crc32(b) != crc103:
            sys.exit("%s: CRC %08X / %08X, expected %08X / %08X" % (rel, zlib.crc32(a), zlib.crc32(b), crc96, crc103))
        wa, wb = words(a), words(b)
        ops = diff(wa, wb)
        assert apply(wa, ops) == wb
        out += [""] + comment("data\\%s: %s" % (rel.replace("/", "\\"), text))
        out += ["// Ours: the 9.6 file (1999 CD, 2004 freeware), %d bytes, CRC-32 %08X." % (len(a), crc96),
                "// Becomes: data\\%s of the V10.3 patch's data1.cab, %d bytes, CRC-32 %08X." % (rel.replace("/", "\\"),
                                                                                         len(b), crc103)]
        lits = [w for op in ops for w in op[0]]
        out.append("const uint16_t kWords%d[] = {" % n)
        out += wrap(["%d," % w for w in lits] or ["0,"])
        out.append("};")
        out.append("const ScriptVersions::Op kOps%d[] = {" % n)
        out += wrap(["{%d, %d, %d, %d}," % (len(op[0]), op[1], op[2], op[3]) for op in ops])
        out.append("};")
        entries.append("    {0x%08X, %d, 0x%08X, %d, kOps%d, %d, kWords%d}, // %s" % (crc96, len(a), crc103, len(b), n,
                                                                                    len(ops), n, rel))
    out += ["} // namespace", "", "const ScriptVersions::Entry ScriptVersions::kEntries[] = {"] + entries
    out += ["};", "const size_t ScriptVersions::kEntryCount = sizeof(kEntries) / sizeof(kEntries[0]);", ""]
    open(out_path, "w", newline="\n").write("\n".join(out))


if __name__ == "__main__":
    main()
