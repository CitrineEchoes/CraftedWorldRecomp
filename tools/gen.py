"""Generate C for a whole NSO module.

Usage: gen.py <name> <nso> <base> <outdir> [--hle hle_symbols.txt] [--chunk N] [--simd asm|c]

--simd: FP/SIMD/CRC32 as AArch64 inline asm (default on arm64 hosts) or portable C (default elsewhere).

"""
import argparse
import array
import bisect
import json
import os
import platform
import re
import struct
import sys
import time
from collections import Counter

import unicorn as uc
from unicorn import arm64_const as A

from analyze import eh_frame_functions
from lifter import Insn, Lifter, Unsupported, bits, emit_asm_batch, hx, sext
from nso import Nso, R_AARCH64_JUMP_SLOT, R_AARCH64_RELATIVE

SCRATCH_MEM = 0x7300000000
LIFT_CACHE = 100000  # lifted instructions kept at once

def sext26(w):
    v = w & 0x03FFFFFF
    return v - 0x04000000 if v & 0x02000000 else v


def fname(a):
    return f'f_{a:x}'


def sitelabel(a):
    """A mid site's label, L_site_<address> (not L_<address>, which the lifted code's own labels use)."""
    return f'L_site_{a:x}'


def sanitize(sym):
    return 'hle_' + re.sub(r'[^A-Za-z0-9_]', '_', sym)


class Module:
    def __init__(self, name, path, base, simd='asm'):
        self.name = name
        self.nso = Nso(path)
        self.base = base
        n = self.nso
        self.lo = base + n.text[0]
        self.hi = base + n.text[0] + n.text[1]
        # (an array: 4 bytes a word - a tuple of Python ints took 40, 280 MB on a 28 MB module)
        self.words = array.array('I', bytes(n.image[n.text[0]:n.text[0] + n.text[1] // 4 * 4]))
        assert self.words.itemsize == 4
        if sys.byteorder == 'big':
            self.words.byteswap()
        self.lifter = Lifter(base, simd)
        # (PATCHES_BY_BUILD, below: hand-written replacements by address, for a module's build id)
        # (clang/LLD builds may leave the build id all zeros: the embedded SDK version (~0x130000) then says who it is)
        self.build = n.build_id[:16] or f'sdk{n.sdk_version:x}'
        self.patches = PATCHES_BY_BUILD.get(self.build, {})
        print(f'{name}: build {self.build}, patches {"on" if self.patches else "off"}', file=sys.stderr)
        self.cache = {}
        self.unsupported = set()
        self.stats = Counter()
        self.mu = None

    def in_text(self, a):
        return self.lo <= a < self.hi and a % 4 == 0

    def word(self, a):
        return self.words[(a - self.lo) // 4]

    def direct(self, a):
        """Whether a direct b/bl to a may call the lifted function there."""
        return self.in_text(a)

    SETJMP_NAMES = ('setjmp', '_setjmp')

    def is_setjmp_stub(self, t):
        """Whether t is the PLT stub of an imported setjmp (adrp x16; ldr x17, [x16, #o]; add x16, x16, #o; br x17
        through a JUMP_SLOT naming it). Its calls take a host setjmp too (call_setjmp), so a longjmp lands there."""
        if getattr(self, '_setjmp_slots', None) is None:
            self._setjmp_slots = set()
            for off, typ, sym, add in self.nso.relocs:
                if typ == R_AARCH64_JUMP_SLOT and sym < len(self.nso.syms) and self.nso.syms[sym][0] in self.SETJMP_NAMES:
                    self._setjmp_slots.add(self.base + off)
        if not self._setjmp_slots or not self.in_text(t) or not self.in_text(t + 4):
            return False
        w0, w1 = self.word(t), self.word(t + 4)
        if (w0 & 0x9F00001F) != 0x90000010 or (w1 & 0xFFC003FF) != 0xF9400211:  # adrp x16 / ldr x17, [x16, #imm]
            return False
        immlo, immhi = (w0 >> 29) & 3, (w0 >> 5) & 0x7FFFF
        imm = ((immhi << 2) | immlo) << 12
        if imm & (1 << 32):
            imm -= 1 << 33
        slot = (t & ~0xFFF) + imm + ((w1 >> 10) & 0xFFF) * 8
        return slot in self._setjmp_slots

    def call_setjmp(self, call):
        """A call to setjmp: under a host setjmp (runtime/dispatch.c: rt_setjmp_slot, keyed by the guest jmp_buf)
        that the game's longjmp (the HLE one) jumps back to, with the guest registers it saved."""
        return (f'{{ extern void **rt_setjmp_slot(Cpu *); if (!__builtin_setjmp(rt_setjmp_slot(c))) {{ {call} }} }}')

    def lift(self, a):
        ins = self.cache.get(a)
        if ins is None:
            try:
                ins = self.lifter.lift(self.word(a), a)
            except Unsupported as e:
                self.unsupported.add(a)
                self.stats['unsupported'] = len(self.unsupported)
                ins = Insn('trap', f'rt_udf(c, {hx(a)}); /* {e} */')
            # The last ones only: every instruction of a big module kept (7 million) was over 4 GB, and a handheld PC
            # with 9.5 GB of RAM ran out of it while the compilers worked (Legion Go 2, 2026-12-26)
            if len(self.cache) >= LIFT_CACHE:
                self.cache.clear()
            self.cache[a] = ins
        return ins

    def boundaries(self):
        n, b = self.nso, self.base
        starts = set()
        for a in eh_frame_functions(n):
            starts.add(b + a)
        for name, info, shndx, value, size in n.syms:
            if shndx and (info & 0xF) == 2:
                starts.add(b + value)
        for off, typ, sym, add in n.relocs:
            if typ == R_AARCH64_RELATIVE:
                starts.add(b + add)
        starts = sorted(a for a in starts if self.in_text(a))
        return starts

    def symbol(self, name):
        """The module offset of a defined symbol in the NSO's own table (the manifest's mangled names; the lowest of
        several), or None. Its section isn't checked: in_text does that for the site's address."""
        if getattr(self, '_symbols', None) is None:
            self._symbols = {}
            for n, info, shndx, value, size in self.nso.syms:
                if shndx and n:
                    self._symbols.setdefault(n, set()).add(value)
        vals = self._symbols.get(name)
        return min(vals) if vals else None

    # ------------------------------------------------------------ jump tables

    def emu(self):
        if self.mu is None:
            mu = uc.Uc(uc.UC_ARCH_ARM64, uc.UC_MODE_ARM)
            n = self.nso
            mu.mem_map(self.base, len(n.image))
            mu.mem_write(self.base, bytes(n.image))
            mu.mem_map(SCRATCH_MEM, 0x100000)
            mu.reg_write(A.UC_ARM64_REG_CPACR_EL1, 0x300000)
            self.mu = mu
        return self.mu

    def jump_table(self, br_pc, entry, end):
        """Resolve `br xN` targets from a bounds-checked jump table, or None."""
        r = self._jump_table_fallthrough(br_pc, entry, end)
        if r is None:
            r = self._jump_table_taken(br_pc, entry, end)
        return r

    def _index_regs(self, start, at, idx):
        """The index register plus registers holding the same value in start..at: sources it was
        copied/masked from, and copies of those (the table lookup sometimes recomputes the index
        from another copy after the bounds check)."""
        def copy_src(w):
            if (w & 0x7F800000) == 0x12000000:  # AND (imm)
                return bits(w, 5, 5)
            if (w & 0x7FE0FFE0) == 0x2A0003E0:  # MOV (ORR with zr)
                return bits(w, 16, 5)
            if (w & 0x7F800000) in (0x53000000, 0x13000000):  # UBFM/SBFM (uxtb, uxth, sxtw...)
                return bits(w, 5, 5)
            return None
        regs = {idx}
        changed = True
        while changed:
            changed = False
            for a in range(start, at, 4):
                w = self.word(a)
                rd, src = w & 31, copy_src(w)
                if src is None or src >= 31 or rd >= 31:
                    continue
                for x, y in ((rd, src), (src, rd)):
                    if x in regs and y not in regs:
                        regs.add(y)
                        changed = True
        return sorted(regs)

    def _set_index(self, mu, regs, i):
        for r in regs:
            mu.reg_write(A.UC_ARM64_REG_X0 + r if r < 29 else A.UC_ARM64_REG_X29, i)

    def _emulate_table(self, br_pc, entry, end, start, idx, count, set_at):
        """Run start..br for each index value (set at address set_at), collect targets."""
        mu = self.emu()
        rn = bits(self.word(br_pc), 5, 5)

        def step_to(frm, to):
            pc = frm
            for _ in range(64):
                if pc == to:
                    return True
                mu.emu_start(pc, 0, count=1)
                pc = mu.reg_read(A.UC_ARM64_REG_PC)
            return False

        targets = []
        try:
            for i in range(count):
                for r in range(29):
                    mu.reg_write(A.UC_ARM64_REG_X0 + r, SCRATCH_MEM + 0x80000)
                mu.reg_write(A.UC_ARM64_REG_SP, SCRATCH_MEM + 0x80000)
                a2 = entry
                while a2 < start:
                    w2 = self.word(a2)
                    if (w2 & 0x1F000000) == 0x10000000 or (w2 & 0xFF800000) == 0x91000000:
                        mu.emu_start(a2, 0, count=1)
                    a2 += 4
                if set_at != start and not step_to(start, set_at):
                    return None
                self._set_index(mu, [idx], i)
                if not step_to(set_at, br_pc):
                    return None
                t = mu.reg_read(A.UC_ARM64_REG_X0 + rn if rn < 29 else
                                (A.UC_ARM64_REG_X29 if rn == 29 else A.UC_ARM64_REG_X30))
                if not (entry <= t < end) or t % 4:
                    return None
                targets.append(t)
        except uc.UcError:
            return None
        return sorted(set(targets))

    def _jump_table_taken(self, br_pc, entry, end):
        """Form: cmp idx, #N ; b.ls/b.lo table ... table: <address math> ; br"""
        # start of the block holding the br
        s = br_pc
        while (s - 4 >= entry and br_pc - (s - 4) <= 4 * 12 and self.lift(s - 4).kind in ('op', 'asm')):
            s -= 4
        for g in range(entry, end, 4):
            w = self.word(g)
            if (w & 0xFF000010) != 0x54000000 or bits(w, 0, 4) not in (9, 3):
                continue
            t = g + sext(bits(w, 5, 19), 19) * 4
            if t != s:
                continue
            cw = self.word(g - 4) if g - 4 >= entry else 0
            if (cw & 0x7F80001F) != 0x7100001F or bits(cw, 22, 1):
                continue
            limit = bits(cw, 10, 12)
            count = limit + 1 if bits(w, 0, 4) == 9 else limit
            if count <= 0 or count > 4096:
                continue
            return self._emulate_table(br_pc, entry, end, s, bits(cw, 5, 5), count, s)
        return None

    def _jump_table_fallthrough(self, br_pc, entry, end):
        rn = bits(self.word(br_pc), 5, 5)
        # find the guarding b.hi / b.hs and its cmp, scanning backwards
        a = br_pc - 4
        guard = cmp = None
        while a >= entry and br_pc - a <= 4 * 16:
            w = self.word(a)
            if (w & 0xFF000010) == 0x54000000 and bits(w, 0, 4) in (8, 2):
                guard = a
                break
            if self.lift(a).kind in ('b', 'bl', 'blr', 'br', 'ret', 'trap'):
                return None
            a -= 4
        if guard is None:
            return None
        a = guard - 4
        while a >= entry and guard - a <= 4 * 8:
            w = self.word(a)
            # SUBS (imm) with Rd = zr, i.e. CMP #imm
            if (w & 0x7F80001F) == 0x7100001F:
                cmp = a
                break
            if self.lift(a).kind != 'op':
                return None
            a -= 4
        if cmp is None:
            return None
        w = self.word(cmp)
        if bits(w, 22, 1):
            return None
        limit = bits(w, 10, 12)
        count = limit + 1 if bits(self.word(guard), 0, 4) == 8 else limit
        if count <= 0 or count > 4096:
            return None
        idx = bits(w, 5, 5)
        # window start: back from cmp to the first control-flow instruction
        start = cmp
        while (start - 4 >= entry and cmp - (start - 4) <= 4 * 12 and self.lift(start - 4).kind in ('op', 'asm')):
            start -= 4
        idx_regs = self._index_regs(start, cmp, idx)
        mu = self.emu()
        targets = []

        def step_to(frm, to):
            # single-step: Unicorn's `until` is unreliable mid translation-block
            pc = frm
            for _ in range(64):
                if pc == to:
                    return True
                mu.emu_start(pc, 0, count=1)
                pc = mu.reg_read(A.UC_ARM64_REG_PC)
            return False

        try:
            for i in range(count):
                for r in range(29):
                    mu.reg_write(A.UC_ARM64_REG_X0 + r, SCRATCH_MEM + 0x80000)
                mu.reg_write(A.UC_ARM64_REG_SP, SCRATCH_MEM + 0x80000)
                # replay address materialization (ADRP/ADR/ADD-imm) from the function entry, so table
                # bases computed before loops or branches are known
                a2 = entry
                while a2 < start:
                    w2 = self.word(a2)
                    if (w2 & 0x1F000000) == 0x10000000 or (w2 & 0xFF800000) == 0x91000000:
                        mu.emu_start(a2, 0, count=1)
                    a2 += 4
                if not step_to(start, cmp):
                    return None
                self._set_index(mu, idx_regs, i)
                if not step_to(cmp, br_pc):
                    return None
                t = mu.reg_read(A.UC_ARM64_REG_X0 + rn if rn < 29 else
                                (A.UC_ARM64_REG_X29 if rn == 29 else A.UC_ARM64_REG_X30))
                if not (entry <= t < end) or t % 4:
                    return None
                targets.append(t)
        except uc.UcError:
            return None
        return sorted(set(targets))

    # ------------------------------------------------------------ functions

    def computed_target(self, br_pc, entry):
        """True if the br register comes from address arithmetic (a table) rather than a load."""
        rn = bits(self.word(br_pc), 5, 5)
        a = br_pc - 4
        while a >= entry and br_pc - a <= 4 * 16:
            w = self.word(a)
            if self.lift(a).kind not in ('op', 'asm'):
                return False
            if (w & 31) == rn:
                if (w & 0x1F000000) == 0x0B000000:  # ADD/SUB (shifted or extended register)
                    return True
                if (w & 0x9F000000) == 0x10000000:  # ADR
                    return True
                return False
            a -= 4
        return False

    def scan(self, entry, end):
        """Collect labels and external entries referenced by a function."""
        labels, ext, tables = {entry}, set(), {}
        terminated = False
        here = lambda t: entry <= t < end
        for a in range(entry, end, 4):
            ins = self.lift(a)
            if ins.kind in ('b', 'bcond'):
                t = ins.target
                if here(t):
                    labels.add(t)
                elif self.in_text(t):
                    ext.add(t)
            elif ins.kind == 'bl':
                if self.in_text(ins.target):
                    ext.add(ins.target)
            elif ins.kind == 'br':
                jt = self.jump_table(a, entry, end)
                if jt and not all(here(t) for t in jt):
                    tables[a] = 'all'
                    self.stats['br_all_labels'] += 1
                elif jt:
                    tables[a] = jt
                    labels.update(jt)
                    self.stats['jumptables'] += 1
                elif self.computed_target(a, entry):
                    # unresolved table jump: allow jumping to any instruction of the function
                    tables[a] = 'all'
                    self.stats['br_all_labels'] += 1
                else:
                    self.stats['br_dispatch'] += 1
            terminated = ins.kind in ('b', 'br', 'ret', 'trap')
        if not terminated and end < self.hi:
            ext.add(end)
        return labels, ext, tables

    def render_single(self, ins, a, jump, refs):
        """C for one lifted instruction (no batching); used for patch variants."""
        k = ins.kind
        if k == 'asm':
            return [emit_asm_batch([ins.asm])]
        if k in ('op', 'trap'):
            return [ins.code]
        if k == 'b':
            return [jump(ins.target)]
        if k == 'bcond':
            return [f'if ({ins.cond}) {{ {jump(ins.target)} }}']
        if k == 'bl':
            t = ins.target
            if self.direct(t):
                refs.add(t)
                if self.is_setjmp_stub(t):
                    return [f'c->x[30] = {hx(a + 4)}; ' + self.call_setjmp(f'{fname(t)}(c);')]
                return [f'c->x[30] = {hx(a + 4)}; {fname(t)}(c);']
            return [f'c->x[30] = {hx(a + 4)}; c->pc = {hx(t)}; rt_dispatch(c);']
        if k == 'blr':
            return [f'c->pc = {ins.target}; c->x[30] = {hx(a + 4)}; rt_dispatch(c);']
        if k == 'br':
            return [f'c->pc = {ins.target}; __attribute__((musttail)) return rt_dispatch(c);']
        if k == 'ret':
            return ['return;']
        raise Unsupported(k)

    def emit_function(self, entry, end, labels, tables, hle):
        out = [f'void {fname(entry)}(Cpu *c) {{']
        if entry in hle:
            out.append(f'    {sanitize(hle[entry])}(c);')
            out.append('}')
            return out
        out.append(f'    FN_ENTER({hx(entry)});')
        batch = []
        refs = set()

        def flush():
            if batch:
                out.append('    ' + emit_asm_batch(batch))
                batch.clear()

        def jump(t):
            if entry <= t < end:
                return f'goto L_{t:x};'
            if not self.direct(t):
                return f'c->pc = {hx(t)}; __attribute__((musttail)) return rt_dispatch(c);'
            refs.add(t)
            return f'__attribute__((musttail)) return {fname(t)}(c);'

        # Functions with jump tables also get the all-instruction fallback: a table whose emulation
        # missed some cases then still reaches the right instruction instead of aborting.
        all_labels = bool(tables)
        if all_labels:
            labels = set(range(entry, end, 4))
        last = None
        for a in range(entry, end, 4):
            ins = self.lift(a)
            if a in labels:
                flush()
                out.append(f'L_{a:x}:;')
            if a in self.patches:  # hand-written replacement for one instruction (PATCHES_BY_BUILD)
                flush()
                out.append('    ' + self.patches[a](self, a))
                last = 'op'
                continue
            k = ins.kind
            if k == 'asm':
                if len(batch) >= 24:
                    flush()
                batch.append(ins.asm)
                try:
                    emit_asm_batch(batch)
                except Unsupported:
                    batch.pop()
                    flush()
                    batch.append(ins.asm)
                last = k
                continue
            flush()
            if k == 'op' or k == 'trap':
                out.append('    ' + ins.code)
            elif k == 'b':
                out.append('    ' + jump(ins.target))
            elif k == 'bcond':
                out.append(f'    if ({ins.cond}) {{ {jump(ins.target)} }}')
            elif k == 'bl':
                t = ins.target
                if self.direct(t):
                    refs.add(t)
                    if self.is_setjmp_stub(t):
                        out.append(f'    c->x[30] = {hx(a + 4)}; ' + self.call_setjmp(f'{fname(t)}(c);'))
                    else:
                        out.append(f'    c->x[30] = {hx(a + 4)}; {fname(t)}(c);')
                else:
                    out.append(f'    c->x[30] = {hx(a + 4)}; c->pc = {hx(t)}; rt_dispatch(c);')
            elif k == 'blr':
                out.append(f'    c->pc = {ins.target}; c->x[30] = {hx(a + 4)}; rt_dispatch(c);')
            elif k == 'br':
                jt = tables.get(a)
                if jt == 'all':
                    out.append(f'    c->pc = {ins.target}; goto L_dispatch;')
                    continue
                if jt:
                    cases = ' '.join(f'case {hx(t)}: goto L_{t:x};' for t in jt)
                    out.append(f'    switch ({ins.target}) {{ {cases} default: break; }}')
                    out.append(f'    c->pc = {ins.target}; goto L_dispatch;')
                    continue
                out.append(f'    c->pc = {ins.target}; __attribute__((musttail)) return rt_dispatch(c);')
            elif k == 'ret':
                out.append('    return;')
            last = k
        flush()
        if last not in ('b', 'br', 'ret', 'trap'):
            out.append('    ' + jump(end) if end < self.hi else f'    rt_udf(c, {hx(end)});')
        if all_labels:
            out.append('L_dispatch:')
            cases = ' '.join(f'case {hx(t)}: goto L_{t:x};' for t in range(entry, end, 4))
            out.append(f'    switch (c->pc) {{ {cases} default: break; }}')
            out.append('    __attribute__((musttail)) return rt_dispatch(c);')
        out.append('}')
        self._refs = refs
        wrapper = ORIGINAL_WRAPPERS_BY_BUILD.get(self.build, {}).get(entry)
        if wrapper:
            out = wrap_original(entry, out, wrapper)
        return out


# A module's hand-written changes, by its build id (the first 16 hex digits):
# PATCHES_BY_BUILD: address -> patch(gen, address), the C for that one instruction; HLE_BY_BUILD: address -> an HLE name
# from hle_symbols.txt, for a build without symbol names; ORIGINAL_WRAPPERS_BY_BUILD: address -> a runtime function that
# gets the lifted body as its original (wrap_original).
def _player_id(gen, addr):
    x = gen.word(addr)
    rn, rd = x >> 16 & 31, x & 31
    assert x & 0xffe0ffe0 == 0x1a8027e0, hex(addr)
    return f'{{ extern uint32_t yoshi_player_id(uint32_t); c->x[{rd}] = yoshi_player_id((uint32_t)c->x[{rn}]); }}'

def _player_id_next(gen, addr):
    x = gen.word(addr)
    rn, rd = x >> 5 & 31, x & 31
    assert x & 0xfffffc00 == 0x1a9f3000, hex(addr)
    return f'{{ extern uint32_t yoshi_player_id(uint32_t); c->x[{rd}] = yoshi_player_id((uint32_t)c->x[{rn}] - 1); }}'


# Yoshi's Crafted World 1.0.0: where a loop over the players makes an EPlayerID of an index, "index < 2 ? index + 1 : 0"
def _other_player(reg):
    """The cinc of "the other player" (cmp id, #1; mov w8, #1; cinc wD, w8, eq): 2 for 1, 1 for any other. reg: the one with the
    Yoshi, 0: its id is in w1"""
    def make(gen, addr):
        x = gen.word(addr)
        assert x & 0xffffffe0 == 0x1a881500, hex(addr)
        who = f'*(uint8_t *)(uintptr_t)(c->x[{reg}] + 0x9cc)' if reg else '(uint8_t)c->x[1]'
        return f'{{ extern uint32_t yoshi_other_player(Cpu *, uint32_t); c->x[{x & 31}] = yoshi_other_player(c, {who}); }}'
    return make

# Whom a Yoshi climbs on, carries, pushes or goes through (UPlayerPiggybackComponent and the Yoshi's own moves)
YOSHI_OTHER_PLAYERS = {
    0x7000478154: 20, 0x70004bd98c: 19, 0x70004bdd98: 19, 0x70004bdf60: 19, 0x70004be4f0: 20, 0x70004be548: 20,
    0x70004be6e0: 20, 0x70004eccfc: 0, 0x70004f004c: 20,
}
# (cmp wN, #2; csinc wD, wzr, wN, hs): the csinc. yoshi_player_id (runtime/hle/yoshi_players.c) has the 2 - and more with
# the study of 3 and 4 players. Found by the pattern in the game's own code (not the engine's), 106 of them.
YOSHI_PLAYER_IDS = (
    0x7000023d1c, 0x700002420c, 0x7000026734, 0x7000026898, 0x700002a158, 0x700003e4f4, 0x700003f038, 0x700003f2f4,
    0x70000887e8, 0x70000888d0, 0x70000fa608, 0x700016a428, 0x700016bc18, 0x70001be778, 0x70001be9ac, 0x70001c3720,
    0x70001d2ab8, 0x70001d3d30, 0x70001d5e70, 0x70001d5f30, 0x70001d5ff0, 0x70001d63a8, 0x70001d65d0, 0x70001d9f90,
    0x70001e4fe4, 0x70001ee96c, 0x70001eede4, 0x70001ef424, 0x70001efee4, 0x70001f008c, 0x70001f0128, 0x70001f01d4,
    0x70001f37d8, 0x70001f3930, 0x70001f44dc, 0x7000223db0, 0x7000223ef4, 0x700022d8d4, 0x700022d920, 0x700022dc3c,
    0x700022dfe8, 0x700023b658, 0x70002531d0, 0x700025343c, 0x700025355c, 0x7000260eb4, 0x7000266a78, 0x7000266b7c,
    0x7000266bc4, 0x70002a0ef8, 0x70002a264c, 0x70002a4108, 0x70002a42ac, 0x70002bc1e0, 0x70002d80f8, 0x70002e2c60,
    0x7000326330, 0x700034d35c, 0x700034dd74, 0x700034df9c, 0x700034e990, 0x700034eb68, 0x700034ee64, 0x700034f328,
    0x700034f3ac, 0x700034f528, 0x700034f6a4, 0x700034f72c, 0x7000370c5c, 0x7000385b14, 0x70003a73bc, 0x70003a7668,
    0x70003aa738, 0x70003aaa08, 0x70003e121c, 0x70003e5288, 0x7000404724, 0x700041100c, 0x7000418284, 0x7000465018,
    0x7000465be8, 0x700046a3cc, 0x700046b58c, 0x70004935d4, 0x7000532e7c, 0x7000559c74, 0x7000563718, 0x7000569e28,
    0x7000569f18, 0x7000569fe8, 0x700056a0c8, 0x700056ae64, 0x700056afe4, 0x700056bde8, 0x700056d1b8, 0x700056d200,
    0x700056d260, 0x700056d2c8, 0x700056d330, 0x700056e7ec, 0x70005be904, 0x70005fd4bc, 0x700062c49c, 0x7000633e38,
    0x700064ae84, 0x700064aef0,
)
# The same with the index + 1 already made (cmp N, #2; csel wD, wM, wzr, lo - M = N + 1): the csel
YOSHI_PLAYER_IDS_NEXT = (
    0x70000fdb84, 0x700010672c, 0x70001c3dc4, 0x70001c409c, 0x70001da518, 0x70001db978, 0x70001de158, 0x70001ee8f0,
    0x70001effd0, 0x70002a0a54, 0x7000328760, 0x70003a9278, 0x7000432d78, 0x7000432f74, 0x7000433108, 0x7000434200,
    0x7000465114, 0x700050f008, 0x700054d788, 0x700054da00, 0x700055232c, 0x7000553de4, 0x7000554494, 0x7000554e40,
    0x7000555008, 0x700055fed8, 0x70005602dc, 0x7000563968, 0x700058e534, 0x70005913d4, 0x7000591798, 0x700059184c,
    0x70005bd6dc, 0x70005be78c, 0x700062c354, 0x7000634094,
)
PATCHES_BY_BUILD = {
    # Yoshi's Crafted World 1.0.0: nvn.SyncInterval starts at 1, not -1 (the title runs at every second vsync else, before
    # the game sets its rate: runtime/hle/yoshi.c yoshi_frame_rate)
    '7253a3bbe715d092': {0x700280a3bc: lambda gen, addr: 'c->x[2] = 1;', **{a: _player_id for a in YOSHI_PLAYER_IDS},
                         **{a: _player_id_next for a in YOSHI_PLAYER_IDS_NEXT},
                         **{a: _other_player(r) for a, r in YOSHI_OTHER_PLAYERS.items()}},
}
HLE_BY_BUILD = {}
ORIGINAL_WRAPPERS_BY_BUILD = {
    # Yoshi's Crafted World 1.0.0 (runtime/hle/yoshi.c): the function that sets 30 or 60 images a second, and
    # UCameraComponent::GetCameraView - the picture's shape; UUserInterfaceSettings::GetDPIScaleBasedOnSize - its interface;
    # UWidget::UpdateRenderTransform - its curtains cover it
    # FT_New_Memory_Face and FSlateFontCache::ConditionalFlushCache - its button icons (runtime/nvn/yoshi_glyphs.c)
    # UIButtonMenuBase's set-up - the map's menu with amiibo disabled
    # FCompression::UncompressMemory - the files' blocks, by libdeflate (runtime/hle/inflate.c)
    # where the graphics' images and tables go in memory (runtime/hle/heaps.c);
    # the start of a level from the map (tests go to any level: RECOMP_YOSHI_LEVEL);
    # the set-up of what the camera (two of them), a component and the solar car keep of each player;
    # a scene's player as it dresses its Yoshis (two more of them);
    # the watch over the players' controllers;
    # the player a winged egg flies to; where each lands past the goal - the study of 3 and 4 players
    # (runtime/hle/yoshi_players.c)
    '7253a3bbe715d092': {0x700061c61c: 'yoshi_frame_rate', 0x7001e3d764: 'yoshi_camera_view',
                         0x7002508fd8: 'yoshi_ui_scale', 0x70019a265c: 'yoshi_widget_transform',
                         0x700003eb3c: 'yoshi_vibration_controller', 0x70006f7124: 'yoshi_vibration_players',
                         0x7002ad834c: 'yoshi_font_open', 0x7000e27e68: 'yoshi_font_frame',
                         0x70006a58b4: 'yoshi_menu_set_up',
                         0x7000b81290: 'yoshi_uncompress',
                         0x70027fb2c0: 'yoshi_gpu_memory',
                         0x7000045078: 'yoshi_start_course',
                         0x70000fda5c: 'yoshi_camera_target',
                         0x70000fe660: 'yoshi_camera_range',
                         0x70001e6088: 'yoshi_begin_1e6088',
                         0x7000431f0c: 'yoshi_solar_car',
                         0x7000625d70: 'yoshi_scene_begins',
                         0x7000585288: 'yoshi_players_text', 0x700061e9d4: 'yoshi_controllers_watch',
                         0x70002722d4: 'yoshi_own_or_first', 0x7000272398: 'yoshi_own_or_first',
                         0x70004c2a7c: 'yoshi_nearest_player', 0x70002a5d00: 'yoshi_goal_place'},
}


def wrap_original(entry, body, wrapper):
    """Intercept direct and indirect calls while keeping the original callable."""
    body = list(body)
    original = fname(entry) + '_original'
    body[0] = f'static void {original}(Cpu *c) {{'
    body += [f'void {wrapper}(Cpu *, GuestFn);',
             f'void {fname(entry)}(Cpu *c) {{ {wrapper}(c, {original}); }}']
    return body


def write_if_changed(path, text):
    """Leaves unchanged chunks untouched so make only recompiles what a patch affected."""
    try:
        with open(path) as f:
            if f.read() == text:
                return
    except FileNotFoundError:
        pass
    with open(path, 'w') as f:
        f.write(text)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('name')
    ap.add_argument('nso')
    ap.add_argument('base', type=lambda s: int(s, 0))
    ap.add_argument('outdir')
    ap.add_argument('--hle')
    ap.add_argument('--chunk', type=int, default=1500)  # functions per file at most
    ap.add_argument('--chunk-bytes', type=int, default=1500000)  # and about this much C (even compile times)
    ap.add_argument('--big-fn', type=int, default=100000)  # bytes of C from which a function gets its own file
    ap.add_argument('--limit', type=int, default=0)
    ap.add_argument('--simd', choices=('asm', 'c'),
                    default='asm' if platform.machine().lower() in ('arm64', 'aarch64') else 'c')
    args = ap.parse_args()

    t0 = time.time()
    m = Module(args.name, args.nso, args.base, args.simd)
    starts = m.boundaries()
    hle = {}
    if args.hle and os.path.exists(args.hle):
        want = {l.strip() for l in open(args.hle) if l.strip() and not l.startswith('#')}
        for name, info, shndx, value, size in m.nso.syms:
            if shndx and name in want:
                hle[args.base + value] = name
        # (a build without the names: the replacements by address)
        for addr, name in HLE_BY_BUILD.get(m.build, {}).items():
            if name in want:
                hle[addr] = name
    # Partition text into functions; any branch/call target outside its function becomes a new
    # boundary (splitting the containing function) until a fixpoint is reached.
    start_set = set(starts)
    for i, w in enumerate(m.words):
        if (w & 0xFC000000) == 0x94000000:
            t = m.lo + i * 4 + sext26(w) * 4
            if m.in_text(t):
                start_set.add(t)
    # Code addresses materialized in registers (callbacks, vtables built at runtime): ADR, or
    # ADRP followed shortly by ADD on the same register.
    adrp_regs = {}

    for i, w in enumerate(m.words):
        pc = m.lo + i * 4
        if (w & 0x9F000000) == 0x10000000:  # ADR
            imm = ((w >> 5) & 0x7FFFF) << 2 | ((w >> 29) & 3)
            if imm & (1 << 20):
                imm -= 1 << 21
            if m.in_text(pc + imm):
                start_set.add(pc + imm)
        elif (w & 0x9F000000) == 0x90000000:  # ADRP
            imm = ((w >> 5) & 0x7FFFF) << 2 | ((w >> 29) & 3)
            if imm & (1 << 20):
                imm -= 1 << 21
            adrp_regs[w & 31] = ((pc & ~0xFFF) + (imm << 12), i)
        elif (w & 0xFFC00000) == 0x91000000:  # ADD (imm, 64-bit, no shift)
            rn, rd = (w >> 5) & 31, w & 31
            if rn in adrp_regs and i - adrp_regs[rn][1] <= 8:
                t = adrp_regs[rn][0] + ((w >> 10) & 0xFFF)
                if m.in_text(t):
                    start_set.add(t)
    scanned = {}
    rounds = 0
    while True:
        rounds += 1
        order = sorted(start_set)
        new = set()
        for i, a in enumerate(order):
            end = order[i + 1] if i + 1 < len(order) else m.hi
            key = (a, end)
            if key not in scanned:
                scanned[key] = m.scan(a, end)
            new |= scanned[key][1] - start_set
        if not new:
            break
        start_set |= new
        # (the functions the new boundaries split: their scans are of no more use)
        order = sorted(start_set)
        ends = dict(zip(order, order[1:] + [m.hi]))
        scanned = {k: v for k, v in scanned.items() if ends[k[0]] == k[1]}
    entries = {}
    for i, a in enumerate(order):
        end = order[i + 1] if i + 1 < len(order) else m.hi
        labels, ext, tables = scanned.pop((a, end))
        entries[a] = (end, labels, tables)
    print(f'{args.name}: {len(starts)} boundaries, {len(entries)} functions, {rounds} rounds, {dict(m.stats)}, '
          f'{time.time() - t0:.0f}s', file=sys.stderr)

    os.makedirs(args.outdir, exist_ok=True)
    order = sorted(entries)
    if args.limit:
        order = order[:args.limit]
    nchunks = 0
    ci = 0
    pending = None  # (address, lines, refs) of a big function that starts the next file
    while ci < len(order) or pending:
        body, refs, size, fns = [], set(), 0, []
        while (pending or ci < len(order)) and len(fns) < args.chunk and size < args.chunk_bytes:
            if pending:
                a, lines, r = pending
                pending = None
            else:
                a = order[ci]
                ci += 1
                end, labels, tables = entries.pop(a)
                lines = m.emit_function(a, end, labels, tables, hle)
                r = getattr(m, '_refs', set())
                m._refs = set()
            n = sum(len(l) + 1 for l in lines)
            if n > args.big_fn and fns:  # (a big function gets a file of its own: they compile in parallel)
                pending = (a, lines, r)
                break
            body += lines
            size += n
            fns.append(a)
            refs |= r
            if n > args.big_fn:
                break
        path = os.path.join(args.outdir, f'{args.name}_{nchunks:03d}.c')
        # simd.h always: a patch (PATCHES_BY_BUILD) may use its FP_SETS/VSF32 macros, and on AArch64 hosts (--simd asm)
        # cpu.h does not include it. Unused statics are dropped, so --simd c is unaffected.
        text = ['#include "cpu.h"\n', '#include "simd.h"\n']
        text += [f'void {fname(r)}(Cpu *c);\n' for r in sorted(refs)]
        text += [f'void {sanitize(hle[a])}(Cpu *c);\n' for a in sorted(set(hle) & set(fns))]
        text += ['\n'.join(body), '\n']
        write_if_changed(path, ''.join(text))
        nchunks += 1
        # (progress lines: make gen's output)
        print(f'{args.name}: progress {ci}/{len(order)} files {nchunks}', file=sys.stderr, flush=True)
    for fn in os.listdir(args.outdir):  # an earlier run's extra chunks
        mm = re.fullmatch(re.escape(args.name) + r'_(\d{3})\.c', fn)
        if mm and int(mm.group(1)) >= nchunks:
            os.remove(os.path.join(args.outdir, fn))
    import io
    with io.StringIO() as f:
        f.write('#include "cpu.h"\n')
        for a in order:
            f.write(f'void {fname(a)}(Cpu *c);\n')
        f.write(f'const uint64_t {args.name}_fn_addrs[] = {{\n')
        f.write(',\n'.join(hx(a) for a in order))
        f.write('};\n')
        f.write(f'const GuestFn {args.name}_fn_ptrs[] = {{\n')
        f.write(',\n'.join(fname(a) for a in order))
        f.write('};\n')
        f.write(f'const uint64_t {args.name}_fn_count = {len(order)};\n')
        write_if_changed(os.path.join(args.outdir, f'{args.name}_table.c'), f.getvalue())
    print(f'{args.name}: wrote {nchunks} chunks, {time.time() - t0:.0f}s total', file=sys.stderr)


if __name__ == '__main__':
    main()
