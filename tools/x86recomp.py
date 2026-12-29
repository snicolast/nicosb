"""Static x86 -> C translator for SpeedBusters.exe (phase B, docs/recomp_plan.md).

One C function per x86 function, over a Ctx (src/recomp/x86_rt.h) that holds the
registers and the flags, as Sega Rally 2 Native's tools/recomp.py does for the
PowerPC. The function is decoded by following its branches from its entry
(recursive descent, capstone), every instruction gets a label, and each one
becomes a few lines of C. Flags are lazy: an instruction that sets them keeps its
operands and result, and a condition is worked out from those when read.

This first version covers the integer instructions a leaf function uses; anything
else stops the translation of that function with the reason, so a function is
either translated completely or not at all.

  python tools/x86recomp.py OUTDIR 0x48aa30 [0x... ...]
  python tools/x86recomp.py OUTDIR all                          # every function, found by itself
  python tools/x86recomp.py OUTDIR all --ghidra                 # Ghidra's list instead (tools/ghidra_functions.py)
  python tools/x86recomp.py OUTDIR all --module RenderD3D5.dll  # the renderer: recomp_renderd3d5_gen.c
  python tools/x86recomp.py OUTDIR all --split                  # for the 64-bit program: several files
  python tools/x86recomp.py OUTDIR all --split --module CPA/DLL/menu.dll    # (a DLL's functions are found without a list)
"""
import bisect
import os
import struct
import sys

# capstone: the one pip installed, or the one NicoLauncher's build unpacks from its
# wheel (hub.toml) for the launcher's own Python, which has no packages
_PYLIB = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "build", "pylib")
if os.path.isdir(_PYLIB):
    sys.path.insert(0, _PYLIB)
import capstone
from capstone import x86

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import game

REG32 = {x86.X86_REG_EAX: "eax", x86.X86_REG_ECX: "ecx", x86.X86_REG_EDX: "edx", x86.X86_REG_EBX: "ebx",
         x86.X86_REG_ESP: "esp", x86.X86_REG_EBP: "ebp", x86.X86_REG_ESI: "esi", x86.X86_REG_EDI: "edi"}
REG16 = {x86.X86_REG_AX: "eax", x86.X86_REG_CX: "ecx", x86.X86_REG_DX: "edx", x86.X86_REG_BX: "ebx",
         x86.X86_REG_SP: "esp", x86.X86_REG_BP: "ebp", x86.X86_REG_SI: "esi", x86.X86_REG_DI: "edi"}
REG8L = {x86.X86_REG_AL: "eax", x86.X86_REG_CL: "ecx", x86.X86_REG_DL: "edx", x86.X86_REG_BL: "ebx"}
REG8H = {x86.X86_REG_AH: "eax", x86.X86_REG_CH: "ecx", x86.X86_REG_DH: "edx", x86.X86_REG_BH: "ebx"}

# x86 condition -> the runtime's predicate (x86_rt.h)
COND = {"jo": "CC_O", "jno": "!CC_O", "jb": "CC_C", "jae": "!CC_C", "je": "CC_Z", "jne": "!CC_Z",
        "jbe": "(CC_C || CC_Z)", "ja": "!(CC_C || CC_Z)", "js": "CC_S", "jns": "!CC_S",
        "jp": "CC_P", "jnp": "!CC_P", "jl": "(CC_S != CC_O)", "jge": "(CC_S == CC_O)",
        "jle": "(CC_Z || CC_S != CC_O)", "jg": "(!CC_Z && CC_S == CC_O)"}


class Unsupported(Exception):
    pass


# Bytes of the game's code changed before it is translated: mistakes of the original that
# show on screen, each with what was there (checked: another build of the game is left as it is)
FIXES = {
    # FUN_00474ea0 draws, after the sectors, the objects a car can knock down (the list at
    # [0x66cc54], 0x118 bytes each). It leaves out those over 175 m from the camera, but
    # the squared distance, metres 16.16 in an int32, turns negative from 181.02 m (32768
    # m^2), and then counts as near. So they were drawn far away, went missing from 181 to
    # 175 m and came back: California's four little yellow and black turn signs in front
    # of the yellow studio building at the end of the street blinked as the car came on
    # (Sergi, 2026-12-19, the same before any of our options). Again from 310 to 313 m,
    # 402 to 405 m and so on, on every track. Without the limit (its jge made two nops)
    # they are drawn at any distance, as the original already drew them past 181 m; the
    # view's test (FUN_0044afa0) still leaves out what is not in sight.
    ("SpeedBusters.exe", 0x00474f72): (b"\x7d\x16", b"\x90\x90"),
    # FUN_00477fa0, the frame clock: how long the frame before took, in 1/65536 s, from a
    # clock of whole milliseconds. A frame shorter than 0x222 (1/120 s) Sleeps the rest and
    # looks again, but not one of 0 (both looks in the same millisecond): that 0 went on to
    # the cars (FUN_00433d00, FUN_0042c7e0), which divide by it, and the game closed as the
    # race began or at any time in it, on PCs that make a frame in under 1 ms (issues 27
    # and 28, a 7900X and a 9950X3D; found by reading the code, not seen here). Its jle is
    # made a jl: a frame of 0 waits as any other short one.
    ("SpeedBusters.exe", 0x00478041): (b"\x7e\x57", b"\x7c\x57"),
}


class Image:
    def __init__(self, path):
        self.data = open(path, "rb").read()
        d = self.data
        pe = struct.unpack_from("<I", d, 0x3C)[0]
        n = struct.unpack_from("<H", d, pe + 6)[0]
        opt = pe + 24
        self.base = struct.unpack_from("<I", d, opt + 28)[0]
        so = opt + struct.unpack_from("<H", d, pe + 20)[0]
        self.secs = []
        for i in range(n):
            vsize, va, rsize, raw = struct.unpack_from("<IIII", d, so + i * 40 + 8)
            self.secs.append((self.base + va, max(vsize, rsize), raw, rsize))
        # The addresses the loader fixes up when the module is not at its own base
        # (IMAGE_REL_BASED_HIGHLOW): the operands that are addresses into the module
        self.relocs = set()
        rva, size = struct.unpack_from("<II", d, opt + 96 + 5 * 8)
        if rva and size:
            blob = self.bytes_at(self.base + rva, size)
            o = 0
            while o + 8 <= len(blob):
                page, bsize = struct.unpack_from("<II", blob, o)
                if bsize < 8:
                    break
                for k in range((bsize - 8) // 2):
                    e = struct.unpack_from("<H", blob, o + 8 + k * 2)[0]
                    if e >> 12 == 3:
                        self.relocs.add(self.base + page + (e & 0xFFF))
                o += bsize

        self.entry_point = self.base + struct.unpack_from("<I", d, opt + 16)[0]
        self.fix(os.path.basename(path))
        rva, size = struct.unpack_from("<II", d, opt + 96)
        self.exports = []                      # their addresses; a DLL's may be data too
        if rva and size:
            nfuncs, _, funcs = struct.unpack_from("<III", self.bytes_at(self.base + rva, 40), 20)
            self.exports = [self.base + v for v in struct.unpack(
                "<%dI" % nfuncs, self.bytes_at(self.base + funcs, 4 * nfuncs)) if v]

    def fix(self, module):
        data = None
        for (name, va), (was, now) in FIXES.items():
            if name.lower() != module.lower():
                continue
            for start, size, raw, rsize in self.secs:
                if start <= va < start + size and va - start + len(was) <= rsize:
                    o = raw + va - start
                    if self.data[o:o + len(was)] == was:
                        data = data or bytearray(self.data)
                        data[o:o + len(now)] = now
                    else:
                        print("%s %08x: not the expected bytes, left as it is" % (name, va))
        if data:
            self.data = bytes(data)

    def bytes_at(self, va, n):
        for start, size, raw, rsize in self.secs:
            if start <= va < start + size:
                off = va - start
                return self.data[raw + off: raw + min(off + n, rsize)]
        raise Unsupported("address %08x outside the image" % va)


class Translator:
    def __init__(self, image, entry, end=None, movable=False, prefix="f", thunks=False, known=None):
        self.img = image
        self.prefix = prefix                   # of the C functions' names: two DLLs share their base
        # movable: a module the loader may put elsewhere (the renderer). Its addresses
        # (the fixed-up operands, call targets, return addresses, jump tables) get
        # RB added, the distance from its own base at run time (g_rb, recomp_rt.c)
        self.movable = movable
        self.ins = None
        self.entry = entry
        self.end = end or entry + 0x10000      # the next function's start (Ghidra's list)
        self.tables = {}                       # jmp address -> its jump table's targets
        self.known = known                     # every function's start in order, for the code of another one
        # thunks: an entry that is nothing but a jmp (the linker's table of them, at the
        # start of WAVx2BVR.dll) is a tail call to a function of its own, its target.
        # Decoded as one with the thunk, 0x10010c50's switch had its cases outside the
        # bounds of 0x1000141f, and the first sound stopped the program (2026-12-04)
        self.thunks = thunks
        self.thunk = None
        self.md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        self.md.detail = True
        self.insns = {}
        self.targets = set()
        self.lines = []

    # ------------------------------------------------------------- decoding
    def decode(self):
        todo = [self.entry]
        while todo:
            a = todo.pop()
            while a not in self.insns:
                ins = next(self.md.disasm(self.img.bytes_at(a, 16), a), None)
                if ins is None:
                    raise Unsupported("undecodable at %08x" % a)
                self.insns[a] = ins
                m = ins.mnemonic
                nxt = a + ins.size
                if m == "ret":
                    break
                if m == "jmp":
                    op = ins.operands[0]
                    if op.type != x86.X86_OP_IMM:
                        table = self.jump_table(op, a)
                        if table:                       # a switch: its cases are code of ours
                            self.tables[a] = table
                            for t in table:
                                self.targets.add(t)
                                todo.append(t)
                        break                           # else a jump out (a tail call)
                    if self.thunks and a == self.entry:
                        self.thunk = op.imm
                        break
                    self.targets.add(op.imm)
                    todo.append(op.imm)
                    break
                if m in COND or m in ("jecxz", "loop"):
                    t = ins.operands[0].imm
                    self.targets.add(t)
                    todo.append(t)
                a = nxt

    def jump_table(self, op, at):
        """MSVC's switch: jmp [reg*4 + table]. Its entries are read from the image for as
        long as they point inside the function the jmp is in (between its entry and the next
        one). That is not always this one: a function that ends with a jmp to another is
        translated with that one's code, and the bounds of menu.dll's 0x10007170 were looked
        for in those that go to it so. Buying a car in a championship stopped the program (2026-12-04)."""
        first, last = self.entry, self.end
        if self.known and not first <= at < last:
            i = bisect.bisect_right(self.known, at)
            first, last = self.known[i - 1] if i else 0, self.known[i] if i < len(self.known) else at + 0x10000
        if op.type != x86.X86_OP_MEM:
            return None
        m = op.mem
        if m.base or not m.index or m.scale != 4:
            return None
        base = m.disp & 0xFFFFFFFF

        def entry(a):
            try:
                v = struct.unpack("<I", self.img.bytes_at(a, 4))[0]
            except (Unsupported, struct.error):
                return None
            if self.movable and a not in self.img.relocs:
                return None                     # what follows the table: not an address
            return v if first <= v < last else None

        # The CRT's hand-written memmove (0x487e20) indexes its tables from 1 (entry 0
        # is the bytes of the instruction before) and with negative indexes (ecx - 4
        # into the table that ends where the next begins): one leading entry that is
        # not code of ours is skipped, and the entries just before the table count
        # too. Read as a tail call instead, those jumps left the function through
        # rt_jump, which took a return address off the stack, and the game crashed
        # at start (2026-11-30).
        out = []
        a = base if entry(base) is not None else base + 4
        while len(out) < 1024 and entry(a) is not None:
            out.append(entry(a))
            a += 4
        a = base - 4
        while len(out) < 1024 and entry(a) is not None and a >= base - 32:
            out.append(entry(a))
            a -= 4
        return out or None

    # ------------------------------------------------------------- operands
    def reloc_at(self, kind):
        """the current instruction's displacement or immediate is fixed up by the loader"""
        ins = self.ins
        if not self.movable or ins is None:
            return False
        enc = ins._raw.detail.contents.arch.x86.encoding
        off = enc.disp_offset if kind == "disp" else enc.imm_offset
        return off != 0 and (ins.address + off) in self.img.relocs

    def mem_addr(self, op, fs_ok=False):
        m = op.mem
        if m.segment == x86.X86_REG_FS and fs_ok:
            pass                                # an offset into the thread's TEB (SEH: fs:[0])
        elif m.segment != 0:
            raise Unsupported("segment override")
        parts = []
        if m.base:
            parts.append("c->" + REG32[m.base])
        if m.index:
            parts.append("c->%s*%d" % (REG32[m.index], m.scale) if m.scale != 1 else "c->" + REG32[m.index])
        if m.disp or not parts:
            parts.append("0x%xu" % (m.disp & 0xFFFFFFFF))
            if self.reloc_at("disp"):
                parts.append("RB")
        return "(uint32_t)(" + " + ".join(parts) + ")"

    def read(self, op, size=None):
        size = size or op.size
        if op.type == x86.X86_OP_IMM:
            if size == 4 and self.reloc_at("imm"):
                return "(0x%xu + RB)" % (op.imm & 0xFFFFFFFF)
            return "0x%xu" % (op.imm & ((1 << (size * 8)) - 1))
        if op.type == x86.X86_OP_REG:
            r = op.reg
            if r in REG32:
                return "c->" + REG32[r]
            if r in REG16:
                return "(uint16_t)c->" + REG16[r]
            if r in REG8L:
                return "(uint8_t)c->" + REG8L[r]
            if r in REG8H:
                return "(uint8_t)(c->%s >> 8)" % REG8H[r]
            raise Unsupported("register %d" % r)
        if op.type == x86.X86_OP_MEM:
            if op.mem.segment == x86.X86_REG_FS and size == 4:
                return "FS_RD32(%s)" % self.mem_addr(op, True)
            return "RD%d(%s)" % (size * 8, self.mem_addr(op))
        raise Unsupported("operand type")

    def write(self, op, value):
        if op.type == x86.X86_OP_REG:
            r = op.reg
            if r in REG32:
                return "c->%s = (uint32_t)(%s);" % (REG32[r], value)
            if r in REG16:
                n = REG16[r]
                return "c->%s = (c->%s & 0xffff0000u) | (uint16_t)(%s);" % (n, n, value)
            if r in REG8L:
                n = REG8L[r]
                return "c->%s = (c->%s & 0xffffff00u) | (uint8_t)(%s);" % (n, n, value)
            if r in REG8H:
                n = REG8H[r]
                return "c->%s = (c->%s & 0xffff00ffu) | ((uint32_t)(uint8_t)(%s) << 8);" % (n, n, value)
            raise Unsupported("register %d" % r)
        if op.type == x86.X86_OP_MEM:
            if op.mem.segment == x86.X86_REG_FS and op.size == 4:
                return "FS_WR32(%s, %s);" % (self.mem_addr(op, True), value)
            return "WR%d(%s, %s);" % (op.size * 8, self.mem_addr(op), value)
        raise Unsupported("write to operand type")

    # ------------------------------------------------------------- x87
    def fop(self, op):
        """an x87 operand's value: st(i) or memory (float, double)"""
        if op.type == x86.X86_OP_REG:
            return "ST(%d)" % (op.reg - x86.X86_REG_ST0)
        if op.type == x86.X86_OP_MEM:
            if op.size == 4:
                return "(double)f32(RD32(%s))" % self.mem_addr(op)
            if op.size == 8:
                return "RDF64(%s)" % self.mem_addr(op)
            if op.size == 10:
                return "RDF80(%s)" % self.mem_addr(op)
        raise Unsupported("x87 operand of %d bytes" % op.size)

    def iop(self, op):
        """fild/fiadd...: an integer memory operand as a double"""
        a = self.mem_addr(op)
        return {2: "(double)(int16_t)RD16(%s)", 4: "(double)(int32_t)RD32(%s)",
                8: "(double)RD64(%s)"}[op.size] % a

    def emit_fpu(self, ins):
        m = ins.mnemonic
        ops = ins.operands
        e = self.lines.append
        arith = {"fadd": "+", "fsub": "-", "fmul": "*", "fdiv": "/", "fsubr": "-r", "fdivr": "/r"}
        base = m[:-1] if m.endswith("p") and m[:-1] in arith else m
        if m in ("wait", "fwait", "fnclex", "fnop"):
            return True
        if m == "ffree":                     # empties the register, the top stays
            e("ffree(c, %d);" % (ops[0].reg - x86.X86_REG_ST0))
        elif m == "fninit":
            e("c->ftop = 0; c->ftag = 0; c->fsw = 0; c->fcw = 0x37f;")
        elif m == "fincstp":
            e("c->ftop = (c->ftop + 1) & 7;")
        elif m == "fdecstp":
            e("c->ftop = (c->ftop - 1) & 7;")
        elif m == "fld":
            if ops[0].type == x86.X86_OP_REG:
                e("{ double v = %s; fpush(c, v); }" % self.fop(ops[0]))
            else:
                e("fpush(c, %s);" % self.fop(ops[0]))
        elif m == "fild":
            e("fpush(c, %s);" % self.iop(ops[0]))
        elif m in ("fld1", "fldz", "fldpi", "fldl2e", "fldln2", "fldlg2", "fldl2t"):
            e("fpush(c, %s);" % {"fld1": "1.0", "fldz": "0.0", "fldpi": "3.14159265358979323846",
                                  "fldl2e": "1.44269504088896340736", "fldln2": "0.69314718055994530942",
                                  "fldlg2": "0.30102999566398119521", "fldl2t": "3.32192809488736234787"}[m])
        elif m in ("fst", "fstp"):
            op = ops[0]
            if op.type == x86.X86_OP_REG:
                # the register holds a value from now on, empty or not before
                # (fstp st(1) into a freed register, then the pop: the stack's
                # new top must count as full)
                i = op.reg - x86.X86_REG_ST0
                e("ST(%d) = ST(0); c->ftag |= 1u << ((c->ftop + %d) & 7);" % (i, i))
            elif op.size == 4:
                e("WR32(%s, bits32((float)ST(0)));" % self.mem_addr(op))
            elif op.size == 8:
                e("WRF64(%s, ST(0));" % self.mem_addr(op))
            elif op.size == 10:
                e("WRF80(%s, ST(0));" % self.mem_addr(op))
            else:
                raise Unsupported("fst of %d bytes" % op.size)
            if m == "fstp":
                e("fpop(c);")
        elif m in ("fist", "fistp"):
            op = ops[0]
            a = self.mem_addr(op)
            if op.size == 2:
                e("WR16(%s, fist16(c, ST(0)));" % a)
            elif op.size == 4:
                e("WR32(%s, fist32(c, ST(0)));" % a)
            else:
                e("WR64(%s, fround(c, ST(0)));" % a)
            if m == "fistp":
                e("fpop(c);")
        elif base in arith:
            o = arith[base]
            rev = o.endswith("r")
            o = o[0]
            pop = m.endswith("p")
            if len(ops) == 0:                          # faddp: st(1) op= st(0), pop
                dst, src = "ST(1)", "ST(0)"
            elif len(ops) == 2:
                dst, src = self.fop(ops[0]), self.fop(ops[1])
            elif ops[0].type == x86.X86_OP_MEM:
                dst, src = "ST(0)", self.fop(ops[0])
            elif pop:                                  # faddp st(i): st(i) op= st(0)
                dst, src = self.fop(ops[0]), "ST(0)"
            else:                                      # fadd st(i): st(0) op= st(i)
                dst, src = "ST(0)", self.fop(ops[0])
            # rounded as the control word's precision says (fprec): the game runs the FPU
            # at 24 bits (Direct3D's default), and its culling relies on it
            e("{ double s = %s; %s = fprec(c, %s); }" % (src, dst, ("s %s %s" % (o, dst)) if rev else ("%s %s s" % (dst, o))))
            if pop:
                e("fpop(c);")
        elif m in ("fiadd", "fisub", "fimul", "fidiv", "fisubr", "fidivr"):
            o = {"fiadd": "+", "fisub": "-", "fimul": "*", "fidiv": "/", "fisubr": "-", "fidivr": "/"}[m]
            v = self.iop(ops[0])
            e("ST(0) = fprec(c, %s);" % (("%s %s ST(0)" % (v, o)) if m.endswith("r") else ("ST(0) %s %s" % (o, v))))
        elif m in ("fcom", "fcomp", "fcompp", "fucom", "fucomp", "fucompp", "ficom", "ficomp", "ftst"):
            if m == "ftst":
                other = "0.0"
            elif m.startswith("fi"):
                other = self.iop(ops[0])
            elif ops:
                other = self.fop(ops[0])
            else:
                other = "ST(1)"
            e("fcompare(c, ST(0), %s);" % other)
            pops = 2 if m.endswith("pp") else 1 if m.endswith("p") else 0
            for _ in range(pops):
                e("fpop(c);")
        elif m in ("fnstsw", "fstsw"):
            if ops and ops[0].type == x86.X86_OP_MEM:
                e("WR16(%s, fstatus(c));" % self.mem_addr(ops[0]))
            else:
                e("c->eax = (c->eax & 0xffff0000u) | fstatus(c);")
        elif m in ("fnstcw", "fstcw"):
            e("WR16(%s, c->fcw);" % self.mem_addr(ops[0]))
        elif m == "fldcw":
            e("c->fcw = RD16(%s);" % self.mem_addr(ops[0]))
        elif m == "fxch":
            # capstone lists "fxch st(1)" as st(0), st(1): the register that is not st(0)
            i = (ops[-1].reg - x86.X86_REG_ST0) if ops else 1
            e("{ double t = ST(0); ST(0) = ST(%d); ST(%d) = t; }" % (i, i))
        elif m in ("fchs", "fabs", "fsqrt", "fsin", "fcos", "frndint", "f2xm1"):
            e("ST(0) = %s;" % {"fchs": "-ST(0)", "fabs": "fabs(ST(0))", "fsqrt": "fprec(c, sqrt(ST(0)))",
                                "fsin": "sin(ST(0))", "fcos": "cos(ST(0))",
                                "frndint": "(double)fround(c, ST(0))", "f2xm1": "exp2(ST(0)) - 1.0"}[m])
        elif m == "fpatan":
            e("ST(1) = atan2(ST(1), ST(0)); fpop(c);")
        elif m == "fptan":
            e("ST(0) = tan(ST(0)); fpush(c, 1.0);")
        elif m == "fyl2x":
            e("ST(1) = ST(1) * log2(ST(0)); fpop(c);")
        elif m == "fscale":
            e("ST(0) = ldexp(ST(0), (int)trunc(ST(1)));")
        elif m == "fprem":
            e("ST(0) = fmod(ST(0), ST(1)); c->fsw &= ~0x0400u;")
        else:
            return False
        return True

    # ------------------------------------------------------------- instructions
    def emit(self, ins):
        m = ins.mnemonic
        ops = ins.operands
        e = self.lines.append
        if m == "nop":
            return
        if (m.startswith("f") or m in ("wait",)) and self.emit_fpu(ins):
            return
        if m == "sahf":
            # (OF is not sahf's: it stays as it was)
            e("c->fl_of = (uint8_t)flag_of(c); c->fl_a = (c->eax >> 8) & 0xff; c->fl_cf = c->fl_a & 1; "
              "c->fl_kind = F_SAHF; c->fl_size = 1;")
            return
        if m == "mov":
            e(self.write(ops[0], self.read(ops[1], ops[0].size)))
        elif m in ("movzx", "movsx"):
            src = self.read(ops[1])
            if m == "movsx":
                src = "(int%d_t)%s" % (ops[1].size * 8, src)
            e(self.write(ops[0], "(uint32_t)(int32_t)" + src if m == "movsx" else src))
        elif m == "lea":
            e(self.write(ops[0], self.mem_addr(ops[1])))
        elif m in ("add", "sub", "and", "or", "xor", "cmp", "test"):
            size = ops[0].size
            a, b = self.read(ops[0]), self.read(ops[1], size)
            kind = {"add": "F_ADD", "sub": "F_SUB", "cmp": "F_SUB", "and": "F_LOGIC",
                    "or": "F_LOGIC", "xor": "F_LOGIC", "test": "F_LOGIC"}[m]
            expr = {"add": "a + b", "sub": "a - b", "cmp": "a - b", "and": "a & b", "test": "a & b",
                    "or": "a | b", "xor": "a ^ b"}[m]
            e("{ uint32_t a = %s, b = %s, r = %s; FLAGS(%s, %d, a, b, r);%s }"
              % (a, b, expr, kind, size, "" if m in ("cmp", "test") else " " + self.write(ops[0], "r")))
        elif m in ("inc", "dec"):
            size = ops[0].size
            e("{ uint32_t a = %s, r = a %s 1; FLAGS_KEEPCF(%s, %d, a, 1, r); %s }"
              % (self.read(ops[0]), "+" if m == "inc" else "-", "F_INC" if m == "inc" else "F_DEC", size,
                 self.write(ops[0], "r")))
        elif m == "neg":
            size = ops[0].size
            e("{ uint32_t a = 0, b = %s, r = a - b; FLAGS(F_SUB, %d, a, b, r); %s }"
              % (self.read(ops[0]), size, self.write(ops[0], "r")))
        elif m == "not":
            e(self.write(ops[0], "~" + self.read(ops[0])))
        elif m in ("shl", "shr", "sar"):
            size = ops[0].size
            cnt = self.read(ops[1]) if len(ops) > 1 else "1u"
            a = self.read(ops[0])
            if m == "sar":
                a = "(int%d_t)%s" % (size * 8, a)
            e("{ uint32_t n = (%s) & 31; if (n) { uint32_t a = %s; uint32_t r = SHIFT_%s(a, n, %d); "
              "FLAGS_SHIFT(%d, a, n, r, %d); %s } }"
              % (cnt, "(uint32_t)" + a if m != "sar" else "(uint32_t)(int32_t)" + a, m.upper(), size, size,
                 {"shl": 0, "shr": 1, "sar": 2}[m], self.write(ops[0], "r")))
        elif m == "imul" and len(ops) >= 2:
            src = ops[1] if len(ops) == 2 else ops[1]
            a = self.read(ops[0]) if len(ops) == 2 else self.read(ops[1])
            b = self.read(ops[1]) if len(ops) == 2 else self.read(ops[2], ops[0].size)
            e("{ int64_t p = (int64_t)(int32_t)(%s) * (int64_t)(int32_t)(%s); %s FLAGS_MUL(p); }"
              % (a, b, self.write(ops[0], "(uint32_t)p")))
        elif m == "cdq":
            e("c->edx = (int32_t)c->eax < 0 ? 0xffffffffu : 0;")
        elif m == "push":
            # the value first: "push [esp+8]" reads before esp moves
            e("{ uint32_t v = %s; c->esp -= 4; WR32(c->esp, v); }" % self.read(ops[0], 4))
        elif m == "call":
            op = ops[0]
            target = ("0x%xu%s" % (op.imm, " + RB" if self.movable else "")) if op.type == x86.X86_OP_IMM \
                else self.read(op, 4)
            e("rt_call(c, %s, 0x%xu%s);" % (target, ins.address + ins.size, " + RB" if self.movable else ""))
        elif m == "pushal":
            e("{ uint32_t s = c->esp; uint32_t v[8] = { c->eax, c->ecx, c->edx, c->ebx, s, c->ebp, c->esi, c->edi };"
              " for (int k = 0; k < 8; ++k) { c->esp -= 4; WR32(c->esp, v[k]); } }")
        elif m == "popal":
            e("c->edi = RD32(c->esp); c->esi = RD32(c->esp + 4); c->ebp = RD32(c->esp + 8);"
              " c->ebx = RD32(c->esp + 16); c->edx = RD32(c->esp + 20); c->ecx = RD32(c->esp + 24);"
              " c->eax = RD32(c->esp + 28); c->esp += 32;")
        elif m in ("adc", "sbb"):
            size = ops[0].size
            e("{ uint32_t a = %s, b = %s, cf = (uint32_t)CC_C, r = a %s b %s cf; %s; %s }"
              % (self.read(ops[0]), self.read(ops[1], size), "+" if m == "adc" else "-",
                 "+" if m == "adc" else "-",
                 "FLAGS_CARRY(%s, %d, a, b, cf, r)" % ("F_ADD" if m == "adc" else "F_SUB", size),
                 self.write(ops[0], "r")))
        elif m == "xchg":
            e("{ uint32_t a = %s, b = %s; %s %s }" % (self.read(ops[0]), self.read(ops[1]),
                                                     self.write(ops[0], "b"), self.write(ops[1], "a")))
        elif m in ("mul", "imul", "div", "idiv") and len(ops) == 1:
            size = ops[0].size
            if size != 4 and (size, m) != (1, "imul"):
                raise Unsupported("%d-bit %s at %08x" % (size * 8, m, ins.address))
            src = self.read(ops[0])
            if size == 1:                       # al times it into ax
                e("{ int32_t p = (int32_t)(int8_t)c->eax * (int8_t)(%s); c->eax = (c->eax & 0xffff0000u) | (uint16_t)p;"
                  " c->fl_cf = c->fl_of = (uint8_t)(p != (int8_t)p); FLAGS(F_MUL, 1, 0, 0, (uint32_t)p & 255); }" % src)
            elif m == "mul":
                e("{ uint64_t p = (uint64_t)c->eax * (uint32_t)(%s); c->eax = (uint32_t)p; c->edx = (uint32_t)(p >> 32);"
                  " c->fl_cf = c->fl_of = c->edx != 0; FLAGS(F_MUL, 4, 0, 0, c->eax); }" % src)
            elif m == "imul":
                e("{ int64_t p = (int64_t)(int32_t)c->eax * (int32_t)(%s); c->eax = (uint32_t)p;"
                  " c->edx = (uint32_t)((uint64_t)p >> 32); FLAGS_MUL(p); }" % src)
            elif m == "div":
                e("{ uint64_t n = (uint64_t)c->edx << 32 | c->eax; uint32_t d = %s;"
                  " c->eax = (uint32_t)(n / d); c->edx = (uint32_t)(n %% d); }" % src)
            else:
                e("{ int64_t n = (int64_t)((uint64_t)c->edx << 32 | c->eax); int32_t d = (int32_t)(%s);"
                  " c->eax = (uint32_t)(int32_t)(n / d); c->edx = (uint32_t)(int32_t)(n %% d); }" % src)
        elif m in ("shld", "shrd"):
            cnt = self.read(ops[2])
            if m == "shrd":
                e("{ uint32_t n = (%s) & 31; if (n) { uint32_t a = %s, b = %s;"
                  " uint32_t r = (a >> n) | (b << (32 - n)); c->fl_cf = (a >> (n - 1)) & 1; c->fl_of = 0;"
                  " FLAGS(F_SHIFT, 4, a, n, r); %s } }" % (cnt, self.read(ops[0]), self.read(ops[1]),
                                                            self.write(ops[0], "r")))
            else:
                e("{ uint32_t n = (%s) & 31; if (n) { uint32_t a = %s, b = %s;"
                  " uint32_t r = (a << n) | (b >> (32 - n)); c->fl_cf = (a >> (32 - n)) & 1; c->fl_of = 0;"
                  " FLAGS(F_SHIFT, 4, a, n, r); %s } }" % (cnt, self.read(ops[0]), self.read(ops[1]),
                                                            self.write(ops[0], "r")))
        elif m in ("rep movsd", "rep movsw", "rep movsb", "rep stosd", "rep stosw", "rep stosb",
                   "movsd", "movsw", "movsb", "stosd", "stosw", "stosb"):
            unit = {"d": 4, "w": 2, "b": 1}[m[-1]]
            rep = m.startswith("rep")
            if "movs" in m:
                body = ("WR%d(c->edi, RD%d(c->esi)); c->esi += DF_STEP(%d); c->edi += DF_STEP(%d);"
                        % (unit * 8, unit * 8, unit, unit))
            else:
                body = "WR%d(c->edi, c->eax); c->edi += DF_STEP(%d);" % (unit * 8, unit)
            e(("while (c->ecx) { %s c->ecx--; }" % body) if rep else body)
        elif m == "repne scasb":
            e("while (c->ecx) { uint32_t a = (uint8_t)c->eax, b = RD8(c->edi), r = a - b;"
              " c->edi += DF_STEP(1); c->ecx--; FLAGS(F_SUB, 1, a, b, r); if (r == 0) break; }")
        elif m == "leave":
            e("c->esp = c->ebp; c->ebp = RD32(c->esp); c->esp += 4;")
        elif m in ("cwde", "cbw", "cwd"):
            e({"cwde": "c->eax = (uint32_t)(int32_t)(int16_t)c->eax;",
               "cbw": "c->eax = (c->eax & 0xffff0000u) | (uint16_t)(int16_t)(int8_t)c->eax;",
               "cwd": "c->edx = (c->edx & 0xffff0000u) | ((int16_t)c->eax < 0 ? 0xffffu : 0);"}[m])
        elif m == "pop":
            e("{ uint32_t v = RD32(c->esp); c->esp += 4; %s }" % self.write(ops[0], "v"))
        elif m == "jmp" and ins.address in self.tables:
            cases = " ".join("case 0x%xu: goto L_%08x;" % (t, t) for t in sorted(set(self.tables[ins.address])))
            # the table's entries were fixed up with the module: back to its own base
            e("{ uint32_t t = %s%s; switch (t) { %s default: rt_bad_jump(c, t%s, 0x%xu%s); return; } }"
              % (self.read(ops[0], 4), " - RB" if self.movable else "", cases,
                 " + RB" if self.movable else "", ins.address, " + RB" if self.movable else ""))
        elif m == "jmp" and ops[0].type != x86.X86_OP_IMM:
            # a jump out through a pointer or a register: a tail call, done as one
            e("rt_jump(c, %s); return;" % self.read(ops[0], 4))
        elif m == "jmp" and self.thunk is not None:
            e("rt_jump(c, 0x%xu + RB); return;" % self.thunk)
        elif m == "jmp":
            e("goto L_%08x;" % ops[0].imm)
        elif m in COND:
            e("if (%s) goto L_%08x;" % (COND[m], ops[0].imm))
        elif m == "ret":
            pop = ops[0].imm if ops else 0
            e("c->eip = RD32(c->esp); c->esp += %d; return;" % (4 + pop))
        elif m.startswith("set") and ("j" + m[3:]) in COND:
            e(self.write(ops[0], "(%s) ? 1 : 0" % COND["j" + m[3:]]))
        elif m == "jecxz":
            e("if (c->ecx == 0) goto L_%08x;" % ops[0].imm)
        elif m == "loop":
            e("if (--c->ecx) goto L_%08x;" % ops[0].imm)
        elif m in ("std", "cld"):
            e("c->efl_sys %s;" % ("|= 0x400u" if m == "std" else "&= ~0x400u"))
        elif m == "pushfd":
            e("{ uint32_t v = flags_get(c); c->esp -= 4; WR32(c->esp, v); }")
        elif m == "popfd":
            e("{ uint32_t v = RD32(c->esp); c->esp += 4; flags_set(c, v); }")
        elif m == "rdtsc":
            e("{ uint64_t t = __rdtsc(); c->eax = (uint32_t)t; c->edx = (uint32_t)(t >> 32); }")
        elif m == "cpuid":
            e("{ int r[4]; __cpuidex(r, (int)c->eax, (int)c->ecx); c->eax = (uint32_t)r[0];"
              " c->ebx = (uint32_t)r[1]; c->ecx = (uint32_t)r[2]; c->edx = CPUID_EDX(r[3]); }")
        elif m == "int3":
            e("__debugbreak();")                 # as the original: a breakpoint exception
        elif m in ("rol", "ror", "rcl", "rcr"):
            size = ops[0].size
            bits = size * 8
            mask = (1 << bits) - 1
            cnt = self.read(ops[1]) if len(ops) > 1 else "1u"
            a = self.read(ops[0])
            if m in ("rol", "ror"):
                # CF: the bit rotated round; OF (defined for 1-bit rotates): from the top bits
                if m == "rol":
                    rot = "((a << n) | (a >> (%d - n)))" % bits
                    cf, of = "r & 1", "((r >> %d) ^ r) & 1" % (bits - 1)
                else:
                    rot = "((a >> n) | (a << (%d - n)))" % bits
                    cf, of = "(r >> %d) & 1" % (bits - 1), "((r >> %d) ^ (r >> %d)) & 1" % (bits - 1, bits - 2)
                e("{ uint32_t n = ((%s) & 31) %% %d; uint32_t a = (uint32_t)%s & 0x%xu; if ((%s) & 31) {"
                  " uint32_t r = n ? %s & 0x%xu : a; flags_cf_of(c, (int)(%s), (int)(%s)); %s } }"
                  % (cnt, bits, a, mask, cnt, rot, mask, cf, of, self.write(ops[0], "r")))
            else:
                # through CF: a rotate of bits+1, one step at a time
                if m == "rcl":
                    step = "{ uint32_t o = (a >> %d) & 1; a = ((a << 1) | cf) & 0x%xu; cf = o; }" % (bits - 1, mask)
                    of = "((a >> %d) & 1) ^ cf" % (bits - 1)
                else:
                    step = "{ uint32_t o = a & 1; a = (a >> 1) | (cf << %d); cf = o; }" % (bits - 1)
                    of = "((a >> %d) ^ (a >> %d)) & 1" % (bits - 1, bits - 2)
                e("{ uint32_t n = ((%s) & 31) %% %d; uint32_t a = (uint32_t)%s & 0x%xu, cf = (uint32_t)CC_C;"
                  " if ((%s) & 31) { for (uint32_t k = 0; k < n; ++k) %s flags_cf_of(c, (int)cf, (int)(%s)); %s } }"
                  % (cnt, bits + 1, a, mask, cnt, step, of, self.write(ops[0], "a")))
        elif m in ("bt", "bts", "btr", "btc"):
            size = ops[0].size
            if ops[0].type == x86.X86_OP_MEM and ops[1].type == x86.X86_OP_REG:
                # a register offset reaches beyond the operand: the bit string goes on in memory
                addr = "(%s + (uint32_t)(((int32_t)%s >> 5) * 4))" % (self.mem_addr(ops[0]), self.read(ops[1], 4))
                bit = "(%s & 31)" % self.read(ops[1], 4)
                v, w = "RD32(%s)" % addr, "WR32(%s, r);" % addr
            else:
                bit = "((%s) & %d)" % (self.read(ops[1], 4), size * 8 - 1)
                v, w = self.read(ops[0]), self.write(ops[0], "r")
            op = {"bt": "", "bts": "r = a | m;", "btr": "r = a & ~m;", "btc": "r = a ^ m;"}[m]
            e("{ uint32_t a = %s, m = 1u << %s, r = a; %s flags_cf(c, (a & m) != 0); %s }"
              % (v, bit, op, "" if m == "bt" else w))
        elif m in ("lock inc", "lock dec") and ops[0].type == x86.X86_OP_MEM and ops[0].size == 4:
            # other threads count on it too: done at once, as the x86 does
            d = "1" if m == "lock inc" else "-1"
            e("{ uint32_t a = (uint32_t)_InterlockedExchangeAdd((volatile long *)GUEST(%s), %s),"
              " r = a + (uint32_t)(%s); FLAGS_KEEPCF(%s, 4, a, 1, r); }"
              % (self.mem_addr(ops[0]), d, d, "F_INC" if d == "1" else "F_DEC"))
        elif m in ("cmpsb", "cmpsw", "cmpsd", "repe cmpsb", "repe cmpsw", "repe cmpsd",
                   "repne cmpsb", "repne cmpsw", "repne cmpsd"):
            unit = {"b": 1, "w": 2, "d": 4}[m[-1]]
            body = ("uint32_t a = RD%d(c->esi), b = RD%d(c->edi), r = a - b; FLAGS(F_SUB, %d, a, b, r);"
                    " c->esi += DF_STEP(%d); c->edi += DF_STEP(%d);" % (unit * 8, unit * 8, unit, unit, unit))
            if m.startswith("rep"):
                stop = "r != 0" if m.startswith("repe") else "r == 0"
                e("while (c->ecx) { %s c->ecx--; if (%s) break; }" % (body, stop))
            else:
                e("{ %s }" % body)
        else:
            raise Unsupported("%s at %08x" % (ins.mnemonic + " " + ins.op_str, ins.address))

    def translate(self):
        self.decode()
        name = "%s_%08x" % (self.prefix, self.entry)
        out = ["/* %08x: %d instructions */" % (self.entry, len(self.insns)),
               "void %s(Ctx *c)" % name, "{"]
        out.append("    goto L_%08x;" % self.entry)
        for a in sorted(self.insns):
            ins = self.insns[a]
            if a in self.targets or a == self.entry:
                out.append("L_%08x: /* %s %s */" % (a, ins.mnemonic, ins.op_str))
            else:
                out.append("    /* %08x: %s %s */" % (a, ins.mnemonic, ins.op_str))
            self.lines = []
            self.ins = ins
            self.emit(ins)
            # an instruction that falls through into a block decoded later still works:
            # the labels are in address order and fall-through is the next label
            out += ["    " + l for l in self.lines]
        out.append("}")
        # the original's first instructions, at least the 5 bytes a jump over them takes:
        # copied as they are to call the original (the oracle's check), so none may be relative
        n, a = 0, self.entry
        while n < 5:
            ins = self.insns.get(a)
            if ins is None or ins.mnemonic in COND or ins.mnemonic in ("jmp", "call", "ret", "loop", "jecxz"):
                n = 0
                break
            n += ins.size
            a += ins.size
        self.prologue = n
        self.pure = self.is_pure()
        return name, "\n".join(out)

    def is_pure(self):
        """No calls, no writes outside its own stack frame: running it twice (the
        original and the translation, the oracle's check) changes nothing."""
        for ins in self.insns.values():
            m = ins.mnemonic
            if m in ("call", "int", "int3", "in", "out", "rdtsc", "cpuid", "pushal", "popal") or "stos" in m \
                    or "movs" in m or m in ("fldcw", "fninit") or (m == "jmp" and ins.address not in self.tables
                                                                   and ins.operands[0].type != x86.X86_OP_IMM):
                return False
            # esp moved by anything but push, pop and add/sub of a constant: the stack
            # probe (_chkstk), which the check would run on the wrong stack
            if m not in ("push", "pop", "ret") and ins.operands and ins.operands[0].type == x86.X86_OP_REG                     and ins.operands[0].reg == x86.X86_REG_ESP                     and not (m in ("add", "sub") and ins.operands[1].type == x86.X86_OP_IMM):
                return False
            for op in ins.operands:
                if op.type == x86.X86_OP_MEM and (op.access & capstone.CS_AC_WRITE):
                    if op.mem.base not in (x86.X86_REG_ESP, x86.X86_REG_EBP) or op.mem.index:
                        return False
                    if op.mem.base == x86.X86_REG_EBP and op.mem.disp > 0:
                        return False                    # the caller's arguments, not its own frame
        return True


# Functions left native on purpose, with why: translated, they change what the game
# does, and the cause is not found yet. Each is a debt, to be translated once it is.
KEEP_NATIVE = {
    # RenderD3D5.dll's DirectDraw setup (cooperative level, display mode, the primary,
    # back and depth surfaces; once per screen). Translated, Hollywood's rivals, King
    # Kong and the T-rex flickered and went missing; with everything else translated
    # and this one native the race is right (Sergi's bisection on a 120 Hz PC,
    # 2026-12-01). Its choices read back the same on the test PC, so the difference is not in
    # them. The 64-bit program replaces DirectDraw anyway.
    # In doubt since 2026-12-04: that flicker changes from one start to the next whatever
    # is translated (docs/render_abi.md, "The view's planes"), and the bisection gave each
    # case one race. To be tried again now that it is fixed.
    ("RenderD3D5.dll", 0x10007780): "kept native: DirectDraw setup, translated it makes objects flicker",
}


# The exe's functions the port's own code calls or takes the place of (src/runtime): found
# from the entry point anyway, and named here so they always are
EXE_SEEDS = [
    0x004833a0,     # WinMain (app.cpp)
    0x00482d40,     # makes the game's window (app.cpp)
    0x00474ea0,     # draws the track's sectors (guest_modules.cpp)
    0x00446080,     # draws an object (guest_modules.cpp)
    0x00477fa0,     # the frame clock (guest_modules.cpp)
    0x0045c9d0,     # the processor's speed test (guest_modules.cpp)
    0x00457820,     # a cheat was typed (stats_guest.cpp)
    0x0041b940,     # a car's force feedback block (winapi_dinput.cpp)
]


def main():
    args = sys.argv[1:]
    split = "--split" in args            # the 64-bit program: several files, built in parallel
    if split:
        args.remove("--split")
    ghidra = "--ghidra" in args          # the exe's functions from Ghidra's list, as before 2026-12-14
    if ghidra:
        args.remove("--ghidra")
    module = "SpeedBusters.exe"
    if "--module" in args:                # another of the game's modules: the renderer
        i = args.index("--module")
        module = args[i + 1]
        del args[i:i + 2]
    outdir = args[0]
    img = Image(game.file(module))
    movable = module != "SpeedBusters.exe"
    module = os.path.basename(module)
    # A DLL's functions can be found without Ghidra's list: from its entry point and
    # its exports, what they call, and the addresses the loader fixes up, which tell
    # a pointer from a number that looks like one. The exe has no fix-ups.
    discover = split and movable and args[1:] == ["all"]
    # The exe's are found the same way, from its entry point, without Ghidra: what the
    # functions call first, then the addresses in the code and the data that point into
    # it (no fix-ups here to tell a pointer from a number: see `weak` below). Nobody who
    # builds the game needs Ghidra; a list made with tools/ghidra_functions.py is only
    # compared with what was found (or used, with --ghidra)
    find = not movable and args[1:] == ["all"] and not ghidra
    listing = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                           "out", "decomp", module + "_functions.txt")
    if discover:
        entries = sorted({img.entry_point} | set(img.exports))
    elif find:
        # (its exports too: the game takes 0x4a0450 by its name through GetProcAddress, from
        # 0x49df0a, and nothing calls it; without it the menu stopped the game, 2026-12-14)
        entries = sorted({img.entry_point} | set(EXE_SEEDS) | set(img.exports))
    elif args[1:] == ["all"]:            # every function Ghidra found (out/decomp/<module>_functions.txt)
        if os.path.exists(listing):
            entries = [int(line.split()[0], 16) for line in open(listing) if line.strip()]
        else:                            # it stays as it is, natively, until the list is made
            print("no %s: python tools/ghidra_functions.py %s (nothing of it translated)" % (listing, module))
            entries = []
    else:
        entries = [int(a, 16) for a in args[1:]]
    stem = "recomp" if module == "SpeedBusters.exe" else "recomp_%s" % os.path.splitext(module)[0].lower()
    rb = "g_rb" if not (split and movable) else "g_%s_rb" % stem     # several modules in one program: one each
    done, failed = [], []
    body = ["/* generated by tools/x86recomp.py from the player's %s: do not edit */" % module,
            '#include "x86_rt.h"', "",
            "/* the module's own base; where it is loaded instead, its addresses move by g_rb */",
            "const uint32_t g_recomp_base = 0x%08xu;" % img.base,
            "#define RB %s" % rb, ""]
    # Ghidra's list has the functions something calls. The ones only reached through
    # a pointer (the C runtime's initialisers, callbacks, handlers, SEH filters) are
    # not in it: 0x487642, called by _initterm from a table, stopped the 64-bit
    # program at its first steps, and in the oracle some 370 of them had been
    # running natively unnoticed (2026-12-02). They are found here: an address in the
    # code that an instruction loads as a constant, or that sits in the data, and
    # that no known function's instructions cover, is translated too; then what
    # those refer to, until nothing new turns up.
    listed = set(entries)
    start = img.entry_point if discover or find else min(entries, default=0)
    code_secs = [(a, n) for a, n, raw, rsize in img.secs if entries and a <= start < a + n]
    text = code_secs[0] if code_secs and args[1:] == ["all"] else None      # only with the whole list
    if discover or find:
        entries = [e for e in entries if text[0] <= e < text[0] + text[1]]      # the rest are variables
        listed = set(entries)
    owner, covered, imms, calls, out = {}, set(), set(), set(), {}

    def one(e, end, known=None):
        if (module, e) in KEEP_NATIVE and not split:          # (the 64-bit program has no native code)
            return KEEP_NATIVE[(module, e)]
        try:
            t = Translator(img, e, end, movable, "f" if rb == "g_rb" else stem[7:], discover or find, known)
            name, code = t.translate()
        except (Unsupported, capstone.CsError, struct.error, IndexError) as exc:
            return str(exc) or type(exc).__name__
        if t.thunk is not None:
            calls.add(t.thunk)
        for a, ins in t.insns.items():
            owner[a] = ins.size
            covered.update(range(a + 1, a + ins.size))
            # what one found through a pointer calls can be in no list either (0x48993e, which only
            # the C runtime's 0x4876ea does on the way out: the 64-bit program stopped there)
            if (ins.mnemonic == "call" and text and ins.operands[0].type == x86.X86_OP_IMM
                    and text[0] <= ins.operands[0].imm < text[0] + text[1]):
                calls.add(ins.operands[0].imm)
            if ins.mnemonic == "call" or ins.mnemonic.startswith("j") or ins.mnemonic == "loop":
                continue
            t.ins = ins
            for op in ins.operands:
                if op.type == x86.X86_OP_IMM and text and text[0] <= (op.imm & 0xFFFFFFFF) < text[0] + text[1] \
                        and (not discover or t.reloc_at("imm")):
                    imms.add(op.imm & 0xFFFFFFFF)
        return (name, code, t.prologue if e in listed else -1, t.pure)

    def in_data():
        """dwords of the other sections that are addresses in the code"""
        found = set()
        for a, n, raw, rsize in img.secs:
            if (a, n) == text:
                continue
            for o in range(0, max(0, min(rsize, len(img.data) - raw) - 3), 4):
                v = struct.unpack_from("<I", img.data, raw + o)[0]
                if text[0] <= v < text[0] + text[1] and (not discover or a + o in img.relocs):
                    found.add(v)
        return found

    def after_code(a):
        """a function can start here: after a ret, padding, or another function's last instruction"""
        try:
            before = img.bytes_at(a - 3, 3)
        except Unsupported:
            return False
        return a % 16 == 0 or before[2] in (0xC3, 0xCC, 0x90) or before[0] == 0xC2 or any(
            a - k in owner and owner[a - k] == k for k in range(1, 8))

    todo, known = list(entries), set(entries)
    data = in_data() if text else set()
    weak = set()                # (find) the exe's functions found only through a pointer
    while todo:
        while todo:
            order = sorted(known)
            ends = dict(zip(order, order[1:]))
            for e in todo:
                out[e] = one(e, ends.get(e))
            new = calls - known
            listed |= calls if discover or find else set()
            # (find) what is called, all of it, before any pointer: a number that only looks
            # like an address can then be told from one into a function's middle
            if not (find and new):
                ptrs = {a for a in imms if a not in known and a not in covered}
                ptrs |= {a for a in data if a not in known and a not in covered and a not in owner and after_code(a)}
                weak |= ptrs - new
                new |= ptrs
            todo = sorted(new)
            known |= new
        if find:
            # a pointer found before the code around it was decoded, into one of its instructions
            for e in sorted(weak & covered):
                known.discard(e)
                out.pop(e, None)
        if discover or find:        # again, now that each one's end is known (the switches' tables)
            order = sorted(known)
            ends = dict(zip(order, order[1:]))
            if find:
                # a switch's table ends where the next function begins. Without fix-ups, a
                # number in the data can look like an address in a function's middle: only
                # the functions something calls (and the seeds) bound the others' tables
                strong = sorted(known - weak)
                ends = {}
                for e in known:
                    i = bisect.bisect_right(strong, e)
                    ends[e] = strong[i] if i < len(strong) else None
                order = strong
            for e in known:
                out[e] = one(e, ends.get(e), order)
            # what the cases decoded only now call: 0x412d70 ends with a jmp into 0x413960's
            # switch, whose four cases call 0x4139a0, 0x413a00, 0x413bb0 and 0x413d10, and
            # those were left out (2026-12-14). Found, they are translated, and all again
            todo = sorted(calls - known)
            known |= set(todo)
            listed |= set(todo)
    by_pointer = 0
    for e in sorted(out):
        r = out[e]
        if isinstance(r, str):
            if e in listed:
                failed.append((e, r))       # (a pointer that is not code after all: no word of it)
            continue
        name, code, pro, pure = r
        body.append(code)
        body.append("")
        done.append((e, name, pro, pure))
        by_pointer += e not in listed
    body.append("const RecompEntry g_recomp_table[] = {")
    for e, name, pro, pure in done:
        body.append("    { 0x%08xu, %s, %d, %d }," % (e, name, pro, pure))
    body.append("    { 0, 0, 0, 0 }")
    body.append("};")
    os.makedirs(outdir, exist_ok=True)

    def write(name, text):
        path = os.path.join(outdir, name)
        if not os.path.exists(path) or open(path, encoding="utf-8").read() != text:
            open(path, "w", encoding="utf-8", newline="\n").write(text)       # unchanged: not rebuilt
        return path

    if split:
        # the functions in files of some 40,000 lines, then the table: the exe's one
        # file takes the 64-bit compiler minutes on a single core
        head, funcs, table = body[:body.index("") + 1 + 3], [], []
        i = len(head)
        while not body[i].startswith("const RecompEntry"):
            funcs.append(body[i])           # one function's text, or the "" after it
            i += 1
        table = body[i:]
        files, cur, lines = [], [], 0
        for part in funcs:
            cur.append(part)
            lines += part.count("\n") + 1
            if lines >= 40000 and part == "":
                files.append(cur)
                cur, lines = [], 0
        if cur:
            files.append(cur)
        names = []
        for k, parts in enumerate(files):
            names.append("%s_%02d.c" % (stem, k))
            write(names[-1], "\n".join(head[:3] + ["extern uint32_t %s;" % rb, "#define RB %s" % rb, ""] + parts) + "\n")
        protos = ["void %s(Ctx *c);" % name for _, name, _, _ in done]
        names.append("%s_table.c" % stem)
        tname = "g_recomp_table" if module == "SpeedBusters.exe" else "g_%s_table" % stem
        write(names[-1], "\n".join(head[:3] + ["const uint32_t %s = 0x%08xu;" % ("g_recomp_base" if module == "SpeedBusters.exe" else "g_%s_base" % stem, img.base)] + ([] if rb == "g_rb" else ["uint32_t %s;" % rb]) + [""] + protos + [""]
                                   + [table[0].replace("g_recomp_table", tname)] + table[1:]) + "\n")
        path = write("%s_files.cmake" % stem, "set(%s_SOURCES\n%s)\n" % (
            stem.upper(), "".join("    ${GEN_DIR}/%s\n" % n for n in names)))
    else:
        path = write("recomp_gen.c" if module == "SpeedBusters.exe" else "%s_gen.c" % stem, "\n".join(body) + "\n")
    print("translated %d%s, not translated %d -> %s" % (
        len(done), " (%d of them found through pointers)" % by_pointer if by_pointer else "", len(failed), path))
    for e, why in failed:
        print("  %08x: %s" % (e, why))
    if find and os.path.exists(listing):
        # Ghidra's list, where a developer has one: what it has that was not found. A function
        # nothing calls and no pointer names never runs, so a few of those are expected
        theirs = {int(line.split()[0], 16) for line in open(listing) if line.strip()}
        ours = {e for e, _, _, _ in done}
        missing = sorted(theirs - ours)
        inside = sum(1 for a in missing if a in covered or a in owner)
        print("Ghidra's list: %d functions, %d of them not found here (%d inside code translated with another)%s" % (
            len(theirs), len(missing), inside, ": " + " ".join("%08x" % a for a in missing[:60]) if missing else ""))


if __name__ == "__main__":
    main()
