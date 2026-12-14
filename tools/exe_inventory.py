"""What the recompiler has to handle in SpeedBusters.exe (GOG, MSVC 6.0).

Reads the function starts Ghidra found (out/decomp/SpeedBusters.exe_functions.txt,
from `python tools/decompile.py -t SpeedBusters.exe --all`) and disassembles each
function with capstone, from its start to the next one, to count what an x86 to
C++ translation must cope with:

  - instructions and functions, their sizes
  - x87 floating point (MSVC 6 has no SSE: every float is x87)
  - MMX / SSE (should be none)
  - indirect calls and jumps: through a register, through memory, jump tables
  - calls into the imports (kernel32, user32...) and through pointers filled at
    run time (the plug-ins' entry points: renderer, sound, input, menus)
  - string ops (rep movs/stos), flags tricks (adc/sbb/setcc), 16-bit operands

  python tools/exe_inventory.py            -> out/exe_inventory.json + a summary
"""
import collections
import json
import os
import struct
import sys

import capstone
from capstone import x86

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import game

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FUNCS = os.path.join(ROOT, "out", "decomp", "SpeedBusters.exe_functions.txt")
OUT = os.path.join(ROOT, "out", "exe_inventory.json")


def sections(data):
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    n = struct.unpack_from("<H", data, pe + 6)[0]
    opt = pe + 24
    base = struct.unpack_from("<I", data, opt + 28)[0]
    so = opt + struct.unpack_from("<H", data, pe + 20)[0]
    out = []
    for i in range(n):
        name = data[so + i * 40:so + i * 40 + 8].rstrip(b"\0").decode("latin1")
        vsize, va, rsize, raw = struct.unpack_from("<IIII", data, so + i * 40 + 8)
        out.append((name, base + va, vsize, raw, rsize))
    imp_rva, imp_size = struct.unpack_from("<II", data, opt + 104)   # import directory
    iat_rva, iat_size = struct.unpack_from("<II", data, opt + 96 + 12 * 8)
    return base, out, (base + iat_rva, iat_size)


def main():
    exe = game.file("SpeedBusters.exe")
    data = open(exe, "rb").read()
    base, secs, (iat, iat_size) = sections(data)
    text = next(s for s in secs if s[0] == ".text")
    _, tva, tvsize, traw, trsize = text
    code = data[traw:traw + trsize]
    starts = sorted(int(line.split()[0], 16) for line in open(FUNCS) if line.strip())
    starts = [s for s in starts if tva <= s < tva + tvsize]
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    md.detail = True

    data_secs = [(s[1], s[1] + s[2]) for s in secs if s[0] in (".data", ".rdata")]
    def in_data(a):
        return any(lo <= a < hi for lo, hi in data_secs)

    totals = collections.Counter()
    mnemonics = collections.Counter()
    funcs = []
    for i, start in enumerate(starts):
        end = starts[i + 1] if i + 1 < len(starts) else tva + tvsize
        blob = code[start - tva:end - tva]
        f = collections.Counter()
        for ins in md.disasm(blob, start):
            f["insns"] += 1
            mnemonics[ins.mnemonic] += 1
            groups = set(ins.groups)
            if x86.X86_GRP_FPU in groups or ins.mnemonic.startswith("f"):
                f["x87"] += 1
            if groups & {x86.X86_GRP_MMX, x86.X86_GRP_SSE1, x86.X86_GRP_SSE2, x86.X86_GRP_3DNOW}:
                f["simd"] += 1
            if ins.mnemonic in ("call", "jmp"):
                op = ins.operands[0]
                if op.type == x86.X86_OP_REG:
                    f["indirect_" + ins.mnemonic + "_reg"] += 1
                elif op.type == x86.X86_OP_MEM:
                    m = op.mem
                    if m.base == 0 and m.index == 0 and iat <= m.disp < iat + iat_size:
                        f["import_call"] += 1
                    elif m.base == 0 and m.index == 0 and in_data(m.disp):
                        f["pointer_" + ins.mnemonic] += 1          # plug-in entry points, vtables
                    elif ins.mnemonic == "jmp" and m.index != 0 and m.scale == 4:
                        f["jump_table"] += 1
                    else:
                        f["indirect_" + ins.mnemonic + "_mem"] += 1
                elif ins.mnemonic == "call":
                    f["direct_call"] += 1
            if ins.mnemonic.startswith("rep"):
                f["rep_string"] += 1
            if ins.mnemonic in ("adc", "sbb") or ins.mnemonic.startswith("set") or ins.mnemonic.startswith("cmov"):
                f["flag_tricks"] += 1
            if ins.mnemonic in ("pushfd", "popfd", "pushf", "popf", "lahf", "sahf"):
                f["flags_saved"] += 1
            if ins.mnemonic in ("int", "int3", "in", "out", "cpuid", "rdtsc"):
                f["system_" + ins.mnemonic] += 1
        f["bytes"] = len(blob)
        totals.update(f)
        totals["functions"] += 1
        funcs.append({"start": "%08x" % start, **f})

    json.dump({"totals": totals, "functions": funcs, "mnemonics": mnemonics.most_common(80)},
              open(OUT, "w"), indent=1)
    print("functions %d, %d bytes, %d instructions" % (totals["functions"], totals["bytes"], totals["insns"]))
    for k in sorted(totals):
        if k not in ("functions", "bytes", "insns"):
            print("  %-22s %d" % (k, totals[k]))
    big = sorted(funcs, key=lambda f: -f["bytes"])[:10]
    print("largest:", ", ".join("%s (%d)" % (f["start"], f["bytes"]) for f in big))
    x87 = sum(1 for f in funcs if f.get("x87"))
    print("functions with x87: %d of %d" % (x87, len(funcs)))
    print("mnemonics:", ", ".join("%s %d" % m for m in mnemonics.most_common(25)))
    print("->", OUT)


if __name__ == "__main__":
    main()
