#!/usr/bin/env python3
"""Z80 -> C static recompiler for Penguin Adventure (MSX, ASCII8 ROM).

Reads the ROM plus the phase-1 analysis (analysis/functions.json, jumptables.json, tools/extra_entries.json) and writes
C into --out (build/generated): recomp_NN.c (functions), recomp_gen.h (prototypes), recomp_tab.c (dispatch table).
The output embeds game code: it is generated at build time into build/ and must never be committed.

Model (see runtime/engine.h): one C function per entry (bank, addr), `void f_BB_AAAA(uint16_t pc0)`; every basic-block
leader is a label that can be resumed through the switch at the top; each block starts with RT_POLL (events/IRQ);
CALL/RST push the real return address and rt_enter() the target; RET/JP (HL) set pc and return to the caller/driver.
Instruction semantics call the same helpers as the interpreter (runtime/z80ops.h); T-states mirror runtime/z80.c
(1 wait state per M1 fetch).  Usage: recomp.py --rom ROM --analysis DIR --out DIR [--chunks N]
"""
import argparse
import hashlib
import json
import os
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROM_SHA1 = 'fa6c059e14092d023b1f9f2df28e482f966287db'


def die(msg):
    sys.exit('recomp: ' + msg)


# ----------------------------------------------------------------------------------------------------------------
# inputs
# ----------------------------------------------------------------------------------------------------------------
def load_inputs(args):
    sys.path.insert(0, os.path.join(args.analysis, 'tools'))
    import z80  # analysis/tools/z80.py
    rom = open(args.rom, 'rb').read()
    sha = hashlib.sha1(rom).hexdigest()
    if sha != ROM_SHA1:
        die(f'ROM SHA-1 {sha} != {ROM_SHA1}')
    funcs = json.load(open(os.path.join(args.analysis, 'functions.json')))['functions']
    jt = json.load(open(os.path.join(args.analysis, 'jumptables.json')))
    extra = json.load(open(os.path.join(args.analysis, 'tools', 'extra_entries.json')))
    extra['_switches'] = json.load(open(os.path.join(args.analysis, 'bank_switches.json')))
    return z80, rom, funcs, jt, extra


def win(addr):
    """8 KB window index of a CPU address: 0 = 4000, 1 = 6000, 2 = 8000, 3 = A000."""
    return (addr - 0x4000) >> 13


class Gen:
    def __init__(self, z80, rom, funcs, jt, extra):
        self.z80 = z80
        self.rom = rom
        self.entries = {}       # (bank, addr) -> states list
        self.reason = {}
        self.noret = set()      # call targets that never return (inline-table dispatch helpers)
        for f in funcs:
            self.add_entry(f['bank'], int(f['addr'], 16), f.get('bank_states') or ['123'], 'functions.json')
        for e in extra.get('entries', []):
            self.add_entry(e['bank'], int(e['addr'], 16), [''.join(str(x) for x in e['state'])] if 'state' in e else ['123'], 'extra_entries.json')
        for t in jt:
            if t['kind'] in ('inline_after_call', 'computed_word_table'):
                if t.get('helper'):
                    self.noret.add(int(t['helper'], 16))
                for a in t['targets']:
                    ai = int(a, 16)
                    w = win(ai)     # a target in another window lives in that window's bank, not in the table's bank
                    tb = 0 if w == 0 else t['bank_state'][w - 1]
                    self.add_entry(tb, ai, [''.join(str(x) for x in t['bank_state'])], 'jumptables.json')
            elif t['kind'] == 'push_ret':
                self.add_entry(t['target_bank'], int(t['target'], 16), ['123'], 'jumptables.json push_ret')
        for n in extra.get('no_return', []):
            self.noret.add(int(n['addr'] if isinstance(n, dict) else n, 16))
        self.switches = {}      # (bank, addr) -> [(window index 0..2, value)]
        for sw in extra.get('_switches', []):
            self.switches.setdefault((sw['bank'], int(sw['addr'], 16)), []).append(({'6000': 0, '8000': 1, 'A000': 2}[sw['window']], sw['value']))
        self.auto = []          # entries added by the generator (cross-window transfers)
        self.fn = {}            # (bank, entry) -> FnInfo

    def add_entry(self, bank, addr, states, why):
        k = (bank, addr)
        if k not in self.entries:
            self.entries[k] = list(states)
            self.reason[k] = why
            return True
        return False

    # ---- decoding ----
    def reader(self, bank, home):
        rom = self.rom

        def rd(a):
            a &= 0xFFFF
            if a < 0x4000 or a >= 0xC000:
                return 0xFF
            w = win(a)
            b = bank if w == home else w   # other window: default mapping 0/1/2/3
            return rom[b * 0x2000 + (a & 0x1FFF)]
        return rd

    def discover(self, bank, entry):
        home = win(entry)
        rd = self.reader(bank, home)
        insns, leaders, ext = {}, {entry}, []
        work = [entry]
        cur_ins = [None]

        def internal(t):
            return 0x4000 <= t < 0xC000 and win(t) == home and (t == entry or (bank, t) not in self.entries)

        def target(t, leader=True):
            if internal(t):
                if leader:
                    leaders.add(t)
                work.append(t)
            else:
                ext.append((t, cur_ins[0]))
        while work:
            pc = work.pop()
            if pc in insns:
                continue
            ins = self.z80.decode(rd, pc)
            insns[pc] = ins
            cur_ins[0] = ins
            nxt = pc + ins.length
            fl = ins.flow
            if fl is None and is_blockop(ins):
                leaders.add(pc)
                target(nxt)
            elif fl is None:
                target(nxt, leader=False)
            elif fl in ('jp', 'jr'):
                target(ins.target)
            elif fl in ('jpcc', 'jrcc', 'djnz'):
                target(ins.target)
                target(nxt)
                leaders.add(nxt) if internal(nxt) else None
            elif fl in ('call', 'callcc', 'rst'):
                ext.append((ins.target, ins))
                if fl == 'call' and ins.target in self.noret:
                    continue
                target(nxt)
                leaders.add(nxt) if internal(nxt) else None
            elif fl == 'retcc':
                target(nxt)
                leaders.add(nxt) if internal(nxt) else None
            elif fl in ('ret', 'reti', 'retn', 'jpind'):
                pass
            elif fl == 'halt':
                die(f'HALT at {bank}:{pc:04X} (unsupported) in function {bank:02X}:{entry:04X} ({self.reason[(bank, entry)]})')
            else:
                die(f'unhandled flow {fl} at {bank}:{pc:04X}')
            if 'DB ' in ins.text and 'prefix' in ins.text:
                die(f'repeated prefix at {bank}:{pc:04X}')
        # EI: the instruction after EI is never interrupted but the one after that may be, so it must be a poll point
        for pc, ins in list(insns.items()):
            if ins.raw == b'\xfb':
                x = insns.get(pc + ins.length)
                if x is not None and x.flow is None:
                    y = pc + ins.length + x.length
                    if y in insns:
                        leaders.add(y)
        return insns, leaders, ext

    def states(self, bank, entry, insns):
        """Per-instruction possible mappings of the 6000/8000/A000 windows (hex digit strings, '-' unknown), by forward
        propagation from the entry states through the bank-switch sites of bank_switches.json."""
        st = {}
        work = []

        def push(pc, s):
            if pc in insns and s not in st.setdefault(pc, set()):
                st[pc].add(s)
                work.append((pc, s))
        for e in self.entries[(bank, entry)]:
            push(entry, (e + '---')[:3])
        while work:
            pc, s = work.pop()
            ins = insns[pc]
            outs = [s]
            sw = self.switches.get((bank, pc))
            if sw:
                outs = []
                for w, v in sw:
                    l = list(s)
                    l[w] = '%X' % v
                    outs.append(''.join(l))
                # one instruction with several recorded values: any of them, one window at a time
            nxt = pc + ins.length
            fl = ins.flow
            succ = []
            if fl in ('jp', 'jr'):
                succ = [ins.target]
            elif fl in ('jpcc', 'jrcc', 'djnz'):
                succ = [ins.target, nxt]
            elif fl in ('ret', 'reti', 'retn', 'jpind', 'halt') or (fl == 'call' and ins.target in self.noret):
                succ = []
            else:
                succ = [nxt]
            for o in outs:
                for t in succ:
                    push(t, o)
        return st

    def run_discovery(self):
        """Fixpoint. Cross-window transfers (target in another window than the function's home) get their bank from the
        source function's bank_states; a target that is no entry becomes an extra leader when some function of that bank
        already contains it, else a new (auto) entry."""
        self.xleaders = {}
        xt = []
        done = set()
        while True:
            pending = [k for k in sorted(self.entries) if k not in done]
            while pending:
                k = pending.pop(0)
                if k in done:
                    continue
                done.add(k)
                bank, entry = k
                insns, leaders, ext = self.discover(bank, entry)
                self.fn[k] = {'insns': insns, 'leaders': leaders, 'bank': bank, 'entry': entry, 'home': win(entry)}
                stt = self.states(bank, entry, insns)
                for t, src in ext:
                    if not (0x4000 <= t < 0xC000) or win(t) == win(entry):
                        continue
                    cands = {}
                    for st in stt.get(src.pc, ()):
                        d = st[win(t) - 1] if win(t) >= 1 else '0'
                        if d != '-':
                            cands.setdefault(int(d, 16), set()).add(st)
                    xt.append((t, cands, k, src))
                pending = [x for x in sorted(self.entries) if x not in done]
            contained = {}
            for (b, e), info in self.fn.items():
                contained.setdefault(b, set()).update(info['insns'])
            added = False
            for t, cands, k, src in xt:
                ok = False
                for tb in sorted(cands):
                    if (tb, t) in self.entries:
                        ok = True
                    elif t in contained.get(tb, ()):
                        self.xleaders.setdefault(tb, set()).add(t)
                        ok = True
                if not ok:
                    for tb in sorted(cands):
                        if self.add_entry(tb, t, ['123'] if tb < 4 else ['789'], f'auto from {k[0]:02X}:{k[1]:04X}'):
                            self.auto.append((tb, t, k[0], k[1], src.pc, src.text))
                            added = True
            if not added:
                break


# ----------------------------------------------------------------------------------------------------------------
# instruction semantics
# ----------------------------------------------------------------------------------------------------------------
CC = ['!(z->r[Z_F] & FL_Z)', '(z->r[Z_F] & FL_Z)', '!(z->r[Z_F] & FL_C)', '(z->r[Z_F] & FL_C)',
      '!(z->r[Z_F] & FL_PV)', '(z->r[Z_F] & FL_PV)', '!(z->r[Z_F] & FL_S)', '(z->r[Z_F] & FL_S)']


def is_blockop(ins):
    r = ins.raw
    return len(r) >= 2 and r[0] == 0xED and (r[1] >> 6) == 2 and (r[1] & 7) < 4 and ((r[1] >> 3) & 7) >= 4


class Emit:
    """Semantics of one non-flow instruction: C statements, M1 count, T-states, and the M1 count before an I/O access."""
    def __init__(self, lines, m1, t, io_pre=None, ldr=None):
        self.lines, self.m1, self.t, self.io_pre, self.ldr = lines, m1, t, io_pre, ldr

    @property
    def total(self):
        return self.m1 + self.t


def s8(v):
    return v - 256 if v & 0x80 else v


def emit_insn(ins):
    raw = ins.raw
    ixn, k = None, 0
    if raw[0] in (0xDD, 0xFD):
        ixn = 'ix' if raw[0] == 0xDD else 'iy'
        k = 1
        if raw[1] == 0xCB:
            return emit_ddcb(ins, ixn)
        if raw[1] in (0xDD, 0xFD, 0xED):
            die(f'prefix chain at {ins.pc:04X}')
    op = raw[k]
    if op == 0xCB:
        return emit_cb(ins)
    if op == 0xED:
        if ixn:
            die(f'DD/FD ED at {ins.pc:04X}')
        return emit_ed(ins)
    return emit_main(ins, op, k, ixn)


def reg_expr(i, ixn):
    if ixn and i == 4:
        return f'((uint8_t *)&z->{ixn})[1]'
    if ixn and i == 5:
        return f'((uint8_t *)&z->{ixn})[0]'
    return f'z->r[{i}]'


def getrp(p, ixn):
    return ['Z_BC(z)', 'Z_DE(z)', f'z->{ixn}' if ixn else 'Z_HL(z)', 'z->sp'][p]


def setrp(p, ixn, v):
    if p == 0:
        return f'Z_SET_BC(z, {v});'
    if p == 1:
        return f'Z_SET_DE(z, {v});'
    if p == 2:
        return f'z->{ixn} = {v};' if ixn else f'Z_SET_HL(z, {v});'
    return f'z->sp = {v};'


def emit_main(ins, op, k, ixn):
    x, y, zz = op >> 6, (op >> 3) & 7, op & 7
    p, q = y >> 1, y & 1
    raw = ins.raw
    m1 = 2 if ixn else 1
    pre = 4 if ixn else 0
    ix8 = 8 if ixn else 0
    uses_d = bool(ixn) and ((x == 0 and zz in (4, 5, 6) and y == 6) or (x == 1 and op != 0x76 and (y == 6 or zz == 6)) or (x == 2 and zz == 6))
    pos = k + 1
    ea = 'Z_HL(z)'
    if uses_d:
        d = s8(raw[pos]); pos += 1
        ea = f'(uint16_t)(z->{ixn} + ({d}))'
    imm8 = raw[pos] if pos < len(raw) else 0
    imm16 = (raw[pos] | raw[pos + 1] << 8) if pos + 1 < len(raw) else 0
    hlx = getrp(2, ixn)
    L = []

    def R(i):
        return reg_expr(i, ixn)

    def done(t, io_pre=None):
        return Emit(L, m1, pre + t, io_pre)
    if x == 0:
        if zz == 0:
            if y == 0:
                return done(4)
            if y == 1:
                L.append("{ uint8_t t_ = z->r[Z_A]; z->r[Z_A] = z->r2[Z_A]; z->r2[Z_A] = t_; t_ = z->r[Z_F]; z->r[Z_F] = z->r2[Z_F]; z->r2[Z_F] = t_; }")
                return done(4)
        elif zz == 1:
            if q == 0:
                L.append(setrp(p, ixn, f'0x{imm16:04X}'))
                return done(10)
            L.append(f'{{ uint16_t t_ = z80_add16(z, {hlx}, {getrp(p, ixn)}); {setrp(2, ixn, "t_")} }}')
            return done(11)
        elif zz == 2:
            if p < 2:
                r = 'Z_BC(z)' if p == 0 else 'Z_DE(z)'
                L.append(f'mem_write8({r}, z->r[Z_A]);' if q == 0 else f'z->r[Z_A] = mem_read8({r});')
                return done(7)
            if p == 2:
                L.append(f'rt_write16(0x{imm16:04X}, {hlx});' if q == 0 else f'{{ uint16_t t_ = mem_read16(0x{imm16:04X}); {setrp(2, ixn, "t_")} }}')
                return done(16)
            L.append(f'mem_write8(0x{imm16:04X}, z->r[Z_A]);' if q == 0 else f'z->r[Z_A] = mem_read8(0x{imm16:04X});')
            return done(13)
        elif zz == 3:
            L.append(f'{{ uint16_t t_ = (uint16_t)({getrp(p, ixn)} {"-" if q else "+"} 1); {setrp(p, ixn, "t_")} }}')
            return done(6)
        elif zz in (4, 5):
            fn = 'z80_inc8' if zz == 4 else 'z80_dec8'
            if y == 6:
                L.append(f'{{ uint16_t a_ = {ea}; uint8_t v_ = mem_read8(a_); mem_write8(a_, {fn}(z, v_)); }}')
                return done(11 + ix8)
            L.append(f'{R(y)} = {fn}(z, {R(y)});')
            return done(4)
        elif zz == 6:
            if y == 6:
                L.append(f'mem_write8({ea}, 0x{imm8:02X});')
                return done(10 + (5 if ixn else 0))
            L.append(f'{R(y)} = 0x{imm8:02X};')
            return done(7)
        else:
            if y < 4:
                L.append(f'z80_rota(z, {y});')
            else:
                L.append(['z80_daa(z);', 'z80_cpl(z);', 'z80_scf(z);', 'z80_ccf(z);'][y - 4])
            return done(4)
    if x == 1:
        if op == 0x76:
            die(f'HALT at {ins.pc:04X}')
        if zz == 6:
            L.append(f'z->r[{y}] = mem_read8({ea});')
            return done(7 + ix8)
        if y == 6:
            L.append(f'mem_write8({ea}, z->r[{zz}]);')
            return done(7 + ix8)
        L.append(f'{R(y)} = {R(zz)};')
        return done(4)
    if x == 2:
        if zz == 6:
            L.append(f'z80_alu8(z, {y}, mem_read8({ea}));')
            return done(7 + ix8)
        L.append(f'z80_alu8(z, {y}, {R(zz)});')
        return done(4)
    # x == 3
    if zz == 1:
        if q == 0:
            L.append(f'{{ uint16_t t_ = rt_pop16(z); ' + ('Z_SET_AF(z, t_);' if p == 3 else setrp(p, ixn, 't_')) + ' }')
            return done(10)
        if p == 1:
            L.append('for (int i_ = 0; i_ < 6; i_++) { uint8_t t_ = z->r[i_]; z->r[i_] = z->r2[i_]; z->r2[i_] = t_; }')
            return done(4)
        if p == 3:
            L.append(f'z->sp = {hlx};')
            return done(6)
    if zz == 3:
        if y == 2:
            L.append(f'io_out((uint16_t)(z->r[Z_A] << 8 | 0x{imm8:02X}), z->r[Z_A]);')
            return done(11, m1)
        if y == 3:
            L.append(f'{{ uint16_t pt_ = (uint16_t)(z->r[Z_A] << 8 | 0x{imm8:02X}); z->r[Z_A] = io_in(pt_); }}')
            return done(11, m1)
        if y == 4:
            L.append(f'{{ uint16_t t_ = mem_read16(z->sp); rt_write16(z->sp, {hlx}); {setrp(2, ixn, "t_")} }}')
            return done(19)
        if y == 5:
            L.append('{ uint16_t d_ = Z_DE(z), h_ = Z_HL(z); Z_SET_DE(z, h_); Z_SET_HL(z, d_); }')
            return done(4)
        if y == 6:
            L.append('z->iff1 = z->iff2 = 0;')
            return done(4)
        if y == 7:
            L.append('z->iff1 = z->iff2 = 1; z->ei_pending = 1;')
            return done(4)
    if zz == 5 and q == 0:
        L.append(f'rt_push16(z, {"Z_AF(z)" if p == 3 else getrp(p, ixn)});')
        return done(11)
    if zz == 6:
        L.append(f'z80_alu8(z, {y}, 0x{imm8:02X});')
        return done(7)
    die(f'unsupported opcode {raw.hex()} at {ins.pc:04X}')


def emit_cb(ins):
    op = ins.raw[1]
    x, y, zz = op >> 6, (op >> 3) & 7, op & 7
    L = []
    if zz == 6:
        L.append(f'{{ uint16_t a_ = Z_HL(z); uint8_t r_ = z80_cb(z, {x}, {y}, mem_read8(a_), (uint8_t)(a_ >> 8)); '
                 + (f'mem_write8(a_, r_); ' if x != 1 else '') + '(void)r_; }')
        return Emit(L, 2, 12 if x == 1 else 15)
    L.append(f'{{ uint8_t r_ = z80_cb(z, {x}, {y}, z->r[{zz}], z->r[{zz}]); ' + (f'z->r[{zz}] = r_; ' if x != 1 else '') + '(void)r_; }')
    return Emit(L, 2, 8)


def emit_ddcb(ins, ixn):
    raw = ins.raw
    d = s8(raw[2])
    op = raw[3]
    x, y, zz = op >> 6, (op >> 3) & 7, op & 7
    st = (f'{{ uint16_t a_ = (uint16_t)(z->{ixn} + ({d})); uint8_t r_ = z80_cb(z, {x}, {y}, mem_read8(a_), (uint8_t)(a_ >> 8)); ')
    if x != 1:
        st += 'mem_write8(a_, r_); ' + (f'z->r[{zz}] = r_; ' if zz != 6 else '')
    st += '(void)r_; }'
    return Emit([st], 2, 20 if x == 1 else 23)   # the DD/FD prefix is part of the 20/23 T-states


def emit_ed(ins):
    raw = ins.raw
    op = raw[1]
    x, y, zz = op >> 6, (op >> 3) & 7, op & 7
    p, q = y >> 1, y & 1
    nn = (raw[2] | raw[3] << 8) if len(raw) >= 4 else 0
    L = []
    if x != 1:
        return Emit(L, 2, 8)         # ED NOP (block ops are handled by the block builder)
    if zz == 0:
        L.append('{ uint8_t v_ = io_in(Z_BC(z)); z80_in_flags(z, v_); ' + (f'z->r[{y}] = v_; ' if y != 6 else '') + '}')
        return Emit(L, 2, 12, 2)
    if zz == 1:
        L.append(f'io_out(Z_BC(z), {"0" if y == 6 else f"z->r[{y}]"});')
        return Emit(L, 2, 12, 2)
    if zz == 2:
        fn = 'z80_adc16' if q else 'z80_sbc16'
        L.append(f'{{ uint16_t t_ = {fn}(z, Z_HL(z), {getrp(p, None)}); Z_SET_HL(z, t_); }}')
        return Emit(L, 2, 15)
    if zz == 3:
        if q:
            L.append(f'{{ uint16_t t_ = mem_read16(0x{nn:04X}); {setrp(p, None, "t_")} }}')
        else:
            L.append(f'rt_write16(0x{nn:04X}, {getrp(p, None)});')
        return Emit(L, 2, 20)
    if zz == 4:
        L.append('z80_neg(z);')
        return Emit(L, 2, 8)
    if zz == 6:
        L.append(f'z->im = {0 if (y & 3) < 2 else (1 if (y & 3) == 2 else 2)};')
        return Emit(L, 2, 8)
    if zz == 7:
        if y == 0:
            L.append('z->i = z->r[Z_A];')
            return Emit(L, 2, 9)
        if y == 1:
            L.append('z->rr = z->r[Z_A];')
            return Emit(L, 2, 9, None, 'wr')
        if y == 3:
            L.append('z80_ld_a_ir(z, z->rr);')
            return Emit(L, 2, 9, None, 'rd')
        if y == 2:
            L.append('z80_ld_a_ir(z, z->i);')
            return Emit(L, 2, 9)
        if y == 4:
            L.append('{ uint16_t a_ = Z_HL(z); mem_write8(a_, z80_rrd(z, mem_read8(a_))); }')
            return Emit(L, 2, 18)
        if y == 5:
            L.append('{ uint16_t a_ = Z_HL(z); mem_write8(a_, z80_rld(z, mem_read8(a_))); }')
            return Emit(L, 2, 18)
        return Emit(L, 2, 8)
    die(f'unsupported ED {raw.hex()} at {ins.pc:04X}')


# ----------------------------------------------------------------------------------------------------------------
# function emission
# ----------------------------------------------------------------------------------------------------------------
class FnWriter:
    def __init__(self, gen, info, gleaders):
        self.gen, self.info = gen, info
        self.bank, self.entry = info['bank'], info['entry']
        self.insns = info['insns']
        self.leaders = sorted((set(gleaders) & set(self.insns)) | {self.entry})
        self.lset = set(self.leaders)
        self.out = []
        self.pend = 0
        self.rn = 0       # pending M1 fetches (R register increments)

    def internal(self, t):
        return t in self.insns

    def rflush(self):
        n, self.rn = self.rn, 0
        if n:
            self.out.append(f'z->rr = (uint8_t)((z->rr & 0x80) | ((z->rr + {n}) & 0x7F));')

    def flush(self, extra=0):
        self.rflush()
        n = self.pend + extra
        self.pend = 0
        if n:
            self.out.append(f'z->cycles += {n};')

    def transfer(self, t):
        """Unconditional transfer to t (pending cycles already flushed)."""
        if t in self.lset:
            self.out.append(f'goto L_{t:04X};')
        else:
            self.out.append(f'rt_enter(0x{t:04X}); return;')

    def block(self, start):
        o = self.out
        o.append(f'L_{start:04X}:')
        o.append(f'RT_POLL(0x{start:04X});')
        self.pend = 0
        self.rn = 0
        pc = start
        first = True
        self.ei_prev = False    # the previous instruction of this block was EI (its delay is still pending)
        while True:
            ins = self.insns[pc]
            nxt = pc + ins.length
            fl = ins.flow
            raw = ins.raw
            ei_prev = self.ei_prev
            self.ei_prev = raw == b'\xfb'
            if fl is None and is_blockop(ins):
                op = raw[1]
                y, zz = (op >> 3) & 7, op & 7
                self.rn += 2
                self.flush(2)
                o.append(f'if (z80_blockop(z, {y}, {zz})) {{ z->cycles += 21; goto L_{pc:04X}; }}')
                o.append('z->cycles += 16;')
                if not first:
                    die(f'block op not at block start: {pc:04X}')
            elif fl is None:
                e = emit_insn(ins)
                if e.ldr == 'rd':
                    self.rn += 2
                    self.rflush()
                elif e.ldr == 'wr':
                    self.rn = 0
                if e.io_pre is not None:
                    self.flush(e.io_pre)
                    o.extend(e.lines)
                    self.pend = e.total - e.io_pre
                else:
                    o.extend(e.lines)
                    self.pend += e.total
                if not e.ldr:
                    self.rn += e.m1
                if ei_prev:
                    o.append('z->ei_pending = 0;')     # the next poll (at the following leader) may accept an IRQ
            else:
                self.flow(ins, nxt, first, ei_prev)
                return
            first = False
            if nxt in self.lset:
                self.flush()
                o.append(f'goto L_{nxt:04X};')
                return
            if nxt not in self.insns:
                self.flush()
                o.append(f'rt_enter(0x{nxt:04X}); return;')
                return
            pc = nxt

    def after(self, nxt):
        """Fall through to nxt after a conditional/call flow instruction (pending already flushed)."""
        if nxt in self.lset:
            self.out.append(f'goto L_{nxt:04X};')
        else:
            self.out.append(f'rt_enter(0x{nxt:04X}); return;')

    def call(self, t, nxt):
        """RT_CALL, plus a check that the callee did not remap the caller's own window (window 0 is fixed)."""
        w = win(self.info['entry'])
        if w == 0:
            return f'RT_CALL(0x{t:04X}, 0x{nxt:04X})'
        return f'RT_CALLW(0x{t:04X}, 0x{nxt:04X}, {w}, {self.bank})'

    def flow(self, ins, nxt, first, ei_prev=False):
        o = self.out
        fl, raw = ins.flow, ins.raw
        ixk = 1 if raw[0] in (0xDD, 0xFD) else 0
        op = raw[ixk]
        y = (op >> 3) & 7
        if ei_prev:
            o.append('z->ei_pending = 0;')
        base = (1 + 4 + 1) if ixk else 1   # M1 (+ prefix T4 + second M1) before the flow instruction's own T-states
        self.rn += 2 if (ixk or fl in ('reti', 'retn')) else 1
        if fl in ('jrcc', 'jpcc', 'djnz', 'callcc', 'retcc'):
            self.rflush()
        if fl in ('jp', 'jr'):
            t = ins.target
            if t == ins.pc and first:
                per = base + (12 if fl == 'jr' else 10)
                self.rn = 0
                self.flush()
                o.append(f'rt_idle(z, {per}, 0x{t:04X}); goto L_{t:04X};')
                return
            self.flush(base + (12 if fl == 'jr' else 10))
            self.transfer(t)
        elif fl in ('jrcc', 'jpcc'):
            cond = CC[y - 4] if fl == 'jrcc' else CC[y]
            tk = base + (12 if fl == 'jrcc' else 10)
            nt = base + (7 if fl == 'jrcc' else 10)
            self.taken_branch(cond, ins.target, self.pend + tk)
            self.flush(nt)
            self.after(nxt)
        elif fl == 'djnz':
            self.taken_branch('--z->r[Z_B]', ins.target, self.pend + base + 13)
            self.flush(base + 8)
            self.after(nxt)
        elif fl in ('call', 'rst'):
            t = ins.target
            cyc = base + (17 if fl == 'call' else 11)
            self.flush(cyc)
            if fl == 'call' and t in self.gen.noret:
                o.append(f'rt_push16(z, 0x{nxt:04X}); rt_enter(0x{t:04X}); return;')
                return
            o.append(self.call(t, nxt) + ';')
            self.after(nxt)
        elif fl == 'callcc':
            t = ins.target
            cont = f'goto L_{nxt:04X};' if nxt in self.lset else f'rt_enter(0x{nxt:04X}); return;'
            o.append(f'if ({CC[y]}) {{ z->cycles += {self.pend + base + 17}; {self.call(t, nxt)}; {cont} }}')
            self.flush(base + 10)
            self.after(nxt)
        elif fl == 'ret':
            self.flush(base + 10)
            o.append('z->pc = rt_pop16(z); return;')
        elif fl == 'retcc':
            o.append(f'if ({CC[y]}) {{ z->cycles += {self.pend + base + 11}; z->pc = rt_pop16(z); return; }}')
            self.flush(base + 5)
            self.after(nxt)
        elif fl in ('reti', 'retn'):
            self.flush(2 + 14)
            o.append('z->pc = rt_pop16(z); z->iff1 = z->iff2; return;')
        elif fl == 'jpind':
            ixn = 'ix' if raw[0] == 0xDD else ('iy' if raw[0] == 0xFD else None)
            self.flush(base + 4)
            o.append(f'z->pc = {getrp(2, ixn)}; return;')
        else:
            die(f'flow {fl}')

    def taken_branch(self, cond, t, cyc_taken):
        o = self.out
        if t in self.lset:
            o.append(f'if ({cond}) {{ z->cycles += {cyc_taken}; goto L_{t:04X}; }}')
        else:
            o.append(f'if ({cond}) {{ z->cycles += {cyc_taken}; rt_enter(0x{t:04X}); return; }}')

    def emit(self):
        b, e = self.bank, self.entry
        head = [f'void f_{b:02X}_{e:04X}(uint16_t pc0)', '{', '    Z80 *z = &msx.cpu;', '    switch (pc0) {']
        for l in self.leaders:
            if l != e:
                head.append(f'    case 0x{l:04X}: goto L_{l:04X};')
        head.append(f'    default: goto L_{e:04X};')
        head.append('    }')
        for l in self.leaders:
            self.block(l)
        return '\n'.join(head) + '\n' + '\n'.join(self.out) + '\n}\n'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rom', required=True)
    ap.add_argument('--analysis', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--chunks', type=int, default=8)
    args = ap.parse_args()
    z80, rom, funcs, jt, extra = load_inputs(args)
    g = Gen(z80, rom, funcs, jt, extra)
    g.run_discovery()

    gleaders = {}
    for (bank, entry), info in g.fn.items():
        gleaders.setdefault(bank, set()).update(info['leaders'])
    for bank, ls in g.xleaders.items():
        gleaders.setdefault(bank, set()).update(ls)
    for (bank, entry), info in g.fn.items():
        info['gl'] = gleaders[bank]

    os.makedirs(args.out, exist_ok=True)
    keys = sorted(g.fn)
    chunks = [[] for _ in range(args.chunks)]
    sizes = [0] * args.chunks
    texts = {}
    for k in keys:
        info = g.fn[k]
        txt = FnWriter(g, info, info['gl']).emit()
        texts[k] = txt
        i = sizes.index(min(sizes))
        chunks[i].append(k)
        sizes[i] += len(txt)
    hdr = ['/* generated by tools/recomp/recomp.py from the game ROM: do not edit, do not commit */',
           '#ifndef RECOMP_GEN_H', '#define RECOMP_GEN_H', '#include "engine.h"']
    hdr += [f'void f_{b:02X}_{e:04X}(uint16_t pc0);' for (b, e) in keys]
    hdr.append('#endif')
    write(os.path.join(args.out, 'recomp_gen.h'), '\n'.join(hdr) + '\n')
    for i, ch in enumerate(chunks):
        body = ['/* generated by tools/recomp/recomp.py from the game ROM: do not edit, do not commit */',
                '#include "recomp_gen.h"']
        body += [texts[k] for k in ch]
        write(os.path.join(args.out, f'recomp_{i:02d}.c'), '\n'.join(body))
    # dispatch table: every leader label -> function (prefer the function whose entry it is)
    tab = {}
    for k in keys:
        info = g.fn[k]
        for l in sorted((info['gl'] & set(info['insns'])) | {info['entry']}):
            cur = tab.get((k[0], l))
            if cur is None or (l == info['entry'] and cur[1] != l):
                tab[(k[0], l)] = (k[1], k[1])
    rows = ['/* generated by tools/recomp/recomp.py from the game ROM: do not edit, do not commit */',
            '#include "recomp_gen.h"', 'static const RtEntry tab[] = {']
    for (b, l), (fe, _) in sorted(tab.items()):
        rows.append(f'    {{{b}, 0x{l:04X}, 0x{fe:04X}, f_{b:02X}_{fe:04X}}},')
    cov = {}
    for k in keys:
        for a in g.fn[k]['insns']:
            row = cov.setdefault(k[0], bytearray(0x1000))
            o = a - 0x4000
            row[o >> 3] |= 1 << (o & 7)
    rows.append('};')
    rows.append('/* instruction start addresses covered by native code, [bank][(pc-0x4000)/8] bit (pc-0x4000)%8 */')
    rows.append('static const uint8_t cov[16][0x1000] = {')
    for b, row in sorted(cov.items()):
        rows.append(f'    [{b}] = {{' + ','.join(f'{x}' for x in row) + '},')
    rows.append('};')
    rows.append(f'int rt_generated_init(void) {{ return rt_register(tab, (int)(sizeof tab / sizeof tab[0]), cov, {len(rom)}u, 0x{zlib.crc32(rom) & 0xFFFFFFFF:08X}u); }}')
    write(os.path.join(args.out, 'recomp_tab.c'), '\n'.join(rows) + '\n')
    ninsn = sum(len(i['insns']) for i in g.fn.values())
    print(f'recomp: {len(g.fn)} functions, {len(tab)} block labels, {ninsn} instructions, '
          f'{len(g.auto)} auto entries, {sum(sizes)//1024} KB of C -> {args.out}')
    for a in g.auto:
        print(f'recomp: auto entry bank {a[0]} {a[1]:04X} (from {a[2]:02X}:{a[3]:04X}, {a[4]:04X} {a[5]})')


def write(path, text):
    old = None
    try:
        old = open(path).read()
    except OSError:
        pass
    if old != text:
        open(path, 'w').write(text)


if __name__ == '__main__':
    main()
