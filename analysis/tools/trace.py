"""Bank-aware recursive-descent tracer for Penguin Adventure (ASCII8-style register addresses).

Window registers (as used by this ROM): 68FFh -> 6000-7FFF, 70FFh -> 8000-9FFF, 78FFh -> A000-BFFF.
4000-5FFF is never switched (bank 0). A location is (bank, cpu_addr).
Usage: python3 -I trace.py <rom> <workdir> [<analysis-dir for JSON lists>]
Manual seeds / table-length overrides: extra_entries.json next to this script.
"""
import json
import sys
import os
from collections import defaultdict, Counter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from z80 import decode  # noqa: E402

ROM = open(sys.argv[1], 'rb').read()
OUT = sys.argv[2]
NB = len(ROM) // 0x2000

# 6000h/8000h/A000h added defensively (Konami-style addresses), never seen in this ROM.
BANKREG = {0x68FF: 0, 0x70FF: 1, 0x78FF: 2, 0x6000: 0, 0x8000: 1, 0xA000: 2}
WIN_BASE = [0x6000, 0x8000, 0xA000]
SHADOW = {0xF0F1: 0, 0xF0F2: 1, 0xF0F3: 2}


def win_of(addr):
    if 0x6000 <= addr < 0xC000:
        return (addr - 0x6000) >> 13
    return None


def bank_at(addr, st):
    if 0x4000 <= addr < 0x6000:
        return 0
    w = win_of(addr)
    if w is None:
        return None
    return st[w]


def reader(bank):
    def rd(a):
        if bank is None:
            return 0
        off = bank * 0x2000 + (a & 0x1FFF)
        return ROM[off]
    return rd


parent = {}                      # (bank, addr) -> (bank, addr) of the insn that first reached it
insns = {}                       # (bank, addr) -> Insn
insn_state = defaultdict(set)    # (bank, addr) -> set of bank states seen
visited = set()                  # (bank, addr, st)
entries = {}                     # (bank, addr) -> reason
call_targets = Counter()
switch_sites = []                # dicts
ind_jumps = []                   # dicts
io_sites = []
bios = defaultdict(list)         # target -> [(bank, site, kind)]
ram_refs = defaultdict(set)      # ram addr -> {(bank, site, rw)}
unresolved = []
hook_writes = []
ldir_sites = []
no_return = set()                # call targets that do not return normally (inline-table consumers)
extra_cref = []                  # (from_bank, from_addr, to_bank, to_addr, kind)


def unknown_regs(st=(None, None, None)):
    # 'M' = known bytes in the F0F1-F0F5 bank-shadow area; at a function entry the
    # invariant "shadow == current mapping" is assumed.
    return {'A': None, 'B': None, 'C': None, 'HL': None, 'DE': None, 'BC': None, 'STK': (),
            'M': {0xF0F1: st[0], 0xF0F2: st[1], 0xF0F3: st[2]}}


work = []


CUR = [None]


CURF = [('root',)]
summary = defaultdict(set)       # fkey -> exit states
waiting = defaultdict(list)      # fkey -> [(caller_bank, ret_addr, caller_fkey)]
started = set()
xbank_returns = []


def push(bank, addr, st, regs, reason=None, fkey=None):
    if fkey is None:
        fkey = CURF[0]
    if bank is None:
        return
    if (bank, addr) not in parent and CUR[0] is not None:
        parent[(bank, addr)] = CUR[0]
    r = dict(regs)
    r['M'] = dict(regs['M'])
    work.append((bank, addr, st, r, CUR[0], fkey))
    if reason and (bank, addr) not in entries:
        entries[(bank, addr)] = reason


def loc_for(target, st):
    return bank_at(target, st), target


RCUR = [None]


def trace_one(bank, addr, st, regs):
    RCUR[0] = regs
    hist = []
    while True:
        nb = bank_at(addr, st)
        if nb is not None and nb != bank:
            unresolved.append({'kind': 'fallthrough_window_change', 'bank': bank, 'addr': addr,
                               'target': addr, 'newbank': nb})
            bank = nb
        key = (bank, addr, st, CURF[0])
        if key in visited:
            return
        visited.add(key)
        if not (0x4000 <= addr < 0xC000):
            unresolved.append({'kind': 'flow_outside_rom', 'addr': addr, 'bank': bank})
            return
        ins = decode(reader(bank), addr)
        if (bank, addr) not in parent and CUR[0] is not None and CUR[0] != (bank, addr) and not hist:
            parent[(bank, addr)] = CUR[0]
        CUR[0] = (bank, addr)
        if hist and (bank, addr) not in parent:
            parent[(bank, addr)] = (hist[-1][0], hist[-1][1].pc)
        insns[(bank, addr)] = ins
        hist.append((bank, ins))
        insn_state[(bank, addr)].add(st)
        nxt = (addr + ins.length) & 0xFFFF
        t = ins.text
        raw = ins.raw
        pre_HL = regs['HL']
        # ---------- register tracking (very small constant propagation) ----------
        newA = 'keep'
        if raw[:1] == b'\x3e':
            newA = ins.imm8
        elif t == 'INC A' and isinstance(regs['A'], int):
            newA = (regs['A'] + 1) & 0xFF
        elif t == 'DEC A' and isinstance(regs['A'], int):
            newA = (regs['A'] - 1) & 0xFF
        elif t == 'XOR A':
            newA = 0
        elif ins.mem is not None and 'ld_a' in ins.tags:
            if ins.mem in regs['M']:
                newA = regs['M'][ins.mem]
            else:
                newA = None
        elif t.startswith(('LD A,', 'ADD A', 'ADC A', 'SUB', 'SBC A', 'AND', 'OR', 'XOR', 'INC A',
                           'DEC A', 'RLCA', 'RRCA', 'RLA', 'RRA', 'CPL', 'NEG', 'DAA', 'POP AF',
                           'IN A', 'RLC A', 'RRC A', 'SLA A', 'SRL A', "EX AF")) or t in ('EXX',):
            newA = None
        elif t.startswith(('LD A,(', 'IN A')):
            newA = None
        # ---------- I/O ----------
        if ins.io:
            port = ins.port
            if ins.io in ('inc', 'outc') or ins.io in ('INI', 'INIR', 'IND', 'INDR', 'OUTI', 'OTIR',
                                                       'OUTD', 'OTDR'):
                port = regs['C']
            io_sites.append({'bank': bank, 'addr': addr, 'insn': t, 'kind': ins.io,
                             'port': port})
        # ---------- memory refs ----------
        if ins.mem is not None:
            m = ins.mem
            if m in BANKREG and ins.memw:
                w = BANKREG[m]
                val = regs['A'] if 'st_a' in ins.tags else None
                switch_sites.append({'bank': bank, 'addr': addr, 'window': WIN_BASE[w],
                                     'value': val, 'insn': t})
                ls = list(st)
                ls[w] = val
                st = tuple(ls)
            elif m >= 0xC000:
                ram_refs[m].add((bank, addr, 'w' if ins.memw else 'r'))
            if ins.memw and 0xFD9A <= m <= 0xFFCA:
                hook_writes.append({'bank': bank, 'addr': addr, 'hook': m, 'insn': t,
                                    'HL': regs['HL'], 'A': regs['A']})
                if t.startswith('LD (') and t.endswith('),HL') and isinstance(regs['HL'], int):
                    hb, ha = loc_for(regs['HL'], st)
                    push(hb, ha, st, unknown_regs(st), f'hook {m:04X}h', fkey=('root', 'hook'))
        if 'st_a' in ins.tags and 0xF0F0 <= ins.mem <= 0xF0FF:
            regs['M'][ins.mem] = regs['A']
        if t == 'LD (HL),A' and isinstance(regs['HL'], int) and 0xF0F0 <= regs['HL'] <= 0xF0FF:
            regs['M'][regs['HL']] = regs['A']
        # LD (HL),A to a bank register
        if t == 'LD (HL),A' and regs['HL'] in BANKREG:
            w = BANKREG[regs['HL']]
            switch_sites.append({'bank': bank, 'addr': addr, 'window': WIN_BASE[w],
                                 'value': regs['A'], 'insn': t + f' ; HL={regs["HL"]:04X}h'})
            ls = list(st)
            ls[w] = regs['A']
            st = tuple(ls)
        if t in ('LD (HL),A', 'LD (DE),A', 'LD (BC),A') or t.startswith('LD (HL),'):
            r = {'LD (DE),A': 'DE', 'LD (BC),A': 'BC'}.get(t, 'HL')
            v = regs[r]
            if isinstance(v, int) and v >= 0xC000:
                ram_refs[v].add((bank, addr, 'w'))
                if 0xFD9A <= v <= 0xFFCA:
                    hook_writes.append({'bank': bank, 'addr': addr, 'hook': v, 'insn': t,
                                        'HL': regs['HL'], 'A': regs['A']})
            if isinstance(v, int) and 0x4000 <= v < 0xC000 and v not in BANKREG:
                unresolved.append({'kind': 'store_to_rom_area', 'bank': bank, 'addr': addr,
                                   'target': v, 'insn': t})
        if ins.imm16 is not None and ins.imm16 >= 0xC000:
            ram_refs[ins.imm16].add((bank, addr, 'p'))
        if t in ('LDIR', 'LDDR'):
            ldir_sites.append({'bank': bank, 'addr': addr, 'insn': t, 'HL': regs['HL'],
                               'DE': regs['DE'], 'BC': regs['BC']})
        # 16-bit / C tracking
        if ins.imm16 is not None and ins.dst in ('HL', 'DE', 'BC'):
            regs[ins.dst] = ins.imm16
            if ins.dst == 'BC':
                regs['C'] = ins.imm16 & 0xFF
                regs['B'] = ins.imm16 >> 8
        elif t == 'INC HL' and isinstance(regs['HL'], int):
            regs['HL'] = (regs['HL'] + 1) & 0xFFFF
        elif t == 'EX DE,HL':
            regs['HL'], regs['DE'] = regs['DE'], regs['HL']
        elif t.startswith(('LD HL,', 'POP HL', 'ADD HL', 'DEC HL', 'INC HL', 'LD H,', 'LD L,',
                           'INC H', 'INC L', 'DEC H', 'DEC L', 'EX (SP),HL', 'SBC HL', 'ADC HL')) \
                or (' L' in t and t.split()[0] in ('RL', 'RR', 'SLA', 'SRL', 'SRA', 'RLC', 'RRC',
                                                   'SET', 'RES')) or t == 'EXX':
            regs['HL'] = None
        if t.startswith(('LD DE,', 'POP DE', 'INC DE', 'DEC DE', 'LD D,', 'LD E,', 'INC E', 'DEC E',
                         'INC D', 'DEC D')) and ins.imm16 is None or t == 'EXX':
            regs['DE'] = None
        if raw[:1] == b'\x0e':
            regs['C'] = ins.imm8
        elif t.startswith(('LD C,', 'INC C', 'DEC C', 'POP BC', 'LD BC,', 'INC BC', 'DEC BC',
                           'IN C', 'EXX')) and ins.imm16 is None:
            regs['C'] = None
            regs['BC'] = None
        if t.startswith(('LD B,', 'INC B', 'DEC B', 'DJNZ', 'POP BC')) or t in ('LDIR', 'LDDR',
                                                                               'OTIR', 'INIR'):
            regs['BC'] = None
        if newA != 'keep':
            regs['A'] = newA
        if regs['STK'] is not None:
            if t.startswith('PUSH'):
                # value pushed: only HL tracked (HL was updated above only for non-PUSH insns)
                regs['STK'] = regs['STK'] + ((pre_HL if t == 'PUSH HL' else None),)
            elif t.startswith('POP'):
                if regs['STK']:
                    regs['STK'] = regs['STK'][:-1]
                else:
                    stack_anoms.append({'bank': bank, 'addr': f'{addr:04X}', 'what': 'pop of return address',
                                        'func': str(CURF[0][:2])})
                    regs['STK'] = None
            elif t.startswith('LD SP') or t in ('INC SP', 'DEC SP') or t.startswith('EX (SP)'):
                regs['STK'] = None
        # ---------- control flow ----------
        f = ins.flow
        if f is None:
            addr = nxt
            continue
        if f in ('ret', 'reti', 'retn'):
            if regs['STK'] and isinstance(regs['STK'][-1], int):
                pr = regs['STK'][-1]
                regs['STK'] = regs['STK'][:-1]
                pushret.append({'bank': bank, 'addr': f'{addr:04X}', 'target': f'{pr:04X}',
                                'state': list(st)})
                push(bank_at(pr, st), pr, st, regs, 'push_ret')
                return
            do_return(bank, addr, st)
            return
        if f == 'halt':
            addr = nxt
            continue
        if f == 'retcc':
            if regs['STK'] and isinstance(regs['STK'][-1], int):
                pr = regs['STK'][-1]
                r2 = dict(regs)
                r2['STK'] = regs['STK'][:-1]
                pushret.append({'bank': bank, 'addr': f'{addr:04X}', 'target': f'{pr:04X}',
                                'state': list(st)})
                push(bank_at(pr, st), pr, st, r2, 'push_ret')
            else:
                do_return(bank, addr, st)
            addr = nxt
            continue
        if f == 'jpind':
            tab = None
            for _, h_ in reversed(hist[-14:-1]):
                if h_.imm16 is not None and h_.dst == 'HL' and 0x4000 <= h_.imm16 < 0xC000:
                    tab = h_.imm16
                    break
            ind_jumps.append({'bank': bank, 'addr': addr, 'insn': t, 'HL': regs['HL'],
                              'state': list(st), 'table': tab,
                              'context': [h_.text for _, h_ in hist[-12:]]})
            if tab is not None and (bank, addr) != (0, 0x4069):
                parse_inline_table(bank, addr, tab, st, None, kind='computed_word_table')
            return
        tgt = ins.target
        if f in ('call', 'callcc', 'rst', 'jp', 'jpcc') and tgt < 0x4000:
            bios[tgt].append((bank, addr, f))
            if f in ('jp', 'jpcc'):
                do_return(bank, addr, st)   # tail call into BIOS returns to our caller
            if f == 'jp':
                return
            addr = nxt
            continue
        if tgt >= 0xC000:
            unresolved.append({'kind': f'{f}_to_ram', 'bank': bank, 'addr': addr, 'target': tgt})
            if f in ('jp', 'jr'):
                return
            addr = nxt
            continue
        tb = bank_at(tgt, st)
        if tb is None:
            unresolved.append({'kind': f'{f}_unknown_bank', 'bank': bank, 'addr': addr,
                               'target': tgt, 'state': list(st)})
            if f in ('jp', 'jr'):
                return
            addr = nxt
            continue
        if f in ('call', 'rst') and (tb, tgt) in INLINE_JT:
            call_targets[(tb, tgt)] += 1
            push(tb, tgt, st, unknown_regs(st), 'call', fkey=('helper', tb, tgt))
            parse_inline_table(bank, addr, nxt, st, tgt)
            return
        if f in ('call', 'callcc', 'rst'):
            call_targets[(tb, tgt)] += 1
            do_call(bank, addr, nxt, tb, tgt, st, regs['M'])
            if f in ('call', 'rst'):
                return
            addr = nxt
            continue
        if f in ('jp', 'jr'):
            if (tb, tgt, st, CURF[0]) in visited:
                return
            if (tb, tgt) not in parent:
                parent[(tb, tgt)] = (bank, addr)
            bank, addr = tb, tgt
            continue
        # conditional
        push(tb, tgt, st, regs)
        addr = nxt


SH = (0xF0F1, 0xF0F2, 0xF0F3)


def do_call(bank, site, ret, tb, tgt, st, M):
    sh = tuple(M.get(x) for x in SH)
    k = (tb, tgt, st, sh)
    caller = CURF[0]
    if k not in started:
        started.add(k)
        push(tb, tgt, st, unknown_regs(sh), 'call', fkey=k)
    spd = RCUR[0]['STK']
    waiting[k].append((bank, ret, caller, dict(M), spd))
    for e in list(summary[k]):
        cont(bank, ret, e, caller, M, spd)


def cont(bank, ret, ex, caller, M, SPD=()):
    e, esh = ex
    rb = bank_at(ret, e)
    if rb != bank:
        xbank_returns.append({'bank': bank, 'ret': ret, 'exit_state': list(e)})
    r = unknown_regs()
    r['STK'] = SPD
    m = dict(M)
    m.update(dict(zip(SH, esh)))
    r['M'] = m
    push(bank, ret, e, r, fkey=caller)


def do_return(bank, addr, st):
    k = CURF[0]
    if RCUR[0].get('STK') != ():
        stack_anoms.append({'bank': bank, 'addr': f'{addr:04X}', 'what': 'ret with stack ' + str(RCUR[0].get('STK')),
                            'func': str(k[:2] if k[0] not in ('root', 'helper') else k)})
    if k[0] in ('root', 'helper'):
        return
    ex = (st, tuple(RCUR[0]['M'].get(x) for x in SH))
    if ex in summary[k]:
        return
    summary[k].add(ex)
    for (cb, ret, caller, M, spd) in list(waiting[k]):
        cont(cb, ret, ex, caller, M, spd)


stack_anoms = []
pushret = []
INLINE_JT = {(0, 0x4060)}
jumptables = []


def parse_inline_table(bank, site, tab, st, helper, kind='inline_after_call'):
    tb = bank_at(tab, st)
    rd = reader(tb)
    targets = []
    a = tab
    limit = 0x10000
    maxn = TABLE_LEN.get((tb, tab), 256)
    while a + 1 < limit and len(targets) < maxn:
        v = rd(a) | rd(a + 1) << 8
        if not (0x4000 <= v < 0xC000) or (tb, a) in insns:
            break
        if bank_at(v, st) is None:
            break
        targets.append(v)
        if v > tab:
            limit = min(limit, v)
        a += 2
    jumptables.append({'kind': kind, 'helper': helper, 'bank': bank, 'site': site,
                       'table_bank': tb, 'table': tab, 'n': len(targets), 'targets': targets,
                       'state': list(st)})
    if any(j['site'] == site and j['bank'] == bank and j['table'] == tab
           for j in jumptables[:-1]):
        jumptables.pop()
    for v in targets:
        r = unknown_regs(st)
        r['STK'] = RCUR[0]['STK']
        r['M'] = dict(RCUR[0]['M'])
        push(bank_at(v, st), v, st, r, 'jumptable')


def run(seeds):
    for s in seeds:
        push(*s)
    while work:
        bank, addr, st, regs, src, fk = work.pop()
        CUR[0] = src
        CURF[0] = fk
        trace_one(bank, addr, st, regs)


INIT = ROM[2] | ROM[3] << 8
seeds = [(0, INIT, (None, None, None), unknown_regs(), 'cart INIT')]
EXTRA = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'extra_entries.json')
extra = json.load(open(EXTRA)) if os.path.exists(EXTRA) else {'entries': [], 'no_return': []}
for e in extra['entries']:
    seeds.append((e['bank'], int(e['addr'], 16), tuple(e['state']), unknown_regs(tuple(e['state'])),
                  e.get('reason', 'manual')))
TABLE_LEN = {(e['bank'], int(e['table'], 16)): e['n'] for e in extra.get('table_len', [])}
for e in extra['no_return']:
    no_return.add((e['bank'], int(e['addr'], 16)))
run(seeds)

# ------------- dump -------------
os.makedirs(OUT, exist_ok=True)


def h(v):
    return None if v is None else f'{v:04X}'


with open(os.path.join(OUT, 'listing.txt'), 'w') as fo:
    for (b, a) in sorted(insns, key=lambda k: (k[0], k[1])):
        i = insns[(b, a)]
        sts = ' '.join(''.join('-' if x is None else f'{x:X}' for x in s)
                       for s in sorted(insn_state[(b, a)], key=str))
        mark = ' <==' + entries[(b, a)] if (b, a) in entries else ''
        fo.write(f'{b:02d}:{a:04X}  {i.raw.hex():10s} {i.text:28s} ; st={sts}{mark}\n')

json.dump({'xbank_returns': xbank_returns, 'stack_anoms': stack_anoms, 'pushret': pushret,
           'summaries': {f'{k[0]}:{k[1]:04X}:{k[2]}': sorted(map(str, v)) for k, v in summary.items()
                         if any(x[0] != k[2] for x in v)}},
          open(os.path.join(OUT, 'summaries.json'), 'w'), indent=1, default=str)
json.dump({f'{b}:{a:04X}': f'{pb}:{pa:04X}' for (b, a), (pb, pa) in parent.items()},
          open(os.path.join(OUT, 'parent.json'), 'w'))
res = {
    'n_insns': len(insns),
    'entries': [{'bank': b, 'addr': h(a), 'reason': r} for (b, a), r in sorted(entries.items())],
    'call_targets': [{'bank': b, 'addr': h(a), 'n': n} for (b, a), n in sorted(call_targets.items())],
    'switch_sites': [dict(s, addr=h(s['addr']), window=h(s['window'])) for s in switch_sites],
    'ind_jumps': [dict(s, addr=h(s['addr']), HL=h(s['HL'])) for s in ind_jumps],
    'io_sites': [dict(s, addr=h(s['addr'])) for s in io_sites],
    'bios': {h(k): [(b, h(a), f) for b, a, f in v] for k, v in sorted(bios.items())},
    'ram_refs': {h(k): sorted([(b, h(a), rw) for b, a, rw in v]) for k, v in sorted(ram_refs.items())},
    'unresolved': [dict(u, addr=h(u['addr']), target=h(u.get('target'))) for u in unresolved],
    'hook_writes': [dict(s, addr=h(s['addr']), hook=h(s['hook']), HL=h(s['HL'])) for s in hook_writes],
    'jumptables': [dict(j, site=h(j['site']), table=h(j['table']), helper=h(j['helper']),
                        targets=[h(x) for x in j['targets']]) for j in jumptables],
    'ldir_sites': [dict(s, addr=h(s['addr']), HL=h(s['HL']), DE=h(s['DE']), BC=h(s['BC']))
                   for s in ldir_sites],
}
json.dump(res, open(os.path.join(OUT, 'trace.json'), 'w'), indent=1, default=str)
# coverage
cov = defaultdict(set)
for (b, a), i in insns.items():
    for k in range(i.length):
        cov[b].add(a + k)
print('insns', len(insns), 'entries', len(entries), 'calltargets', len(call_targets))
for b in range(NB):
    print(f'bank {b:2d}: code bytes {len(cov[b]):5d}')
print('switch sites', len(switch_sites), 'ind jumps', len(ind_jumps), 'unresolved', len(unresolved))
print('unresolved kinds', Counter(u['kind'] for u in unresolved))
for k in sorted(started, key=str):
    if not summary[k]:
        print('noreturn?', k[0], f'{k[1]:04X}', k[2], k[3])

# ======================= post-pass: functions and machine-readable lists =======================
ADIR = sys.argv[3] if len(sys.argv) > 3 else None
BIOS_NAMES = {0x00: 'CHKRAM', 0x08: 'SYNCHR', 0x0C: 'RDSLT', 0x10: 'CHRGTR', 0x14: 'WRSLT',
              0x18: 'OUTDO', 0x1C: 'CALSLT', 0x20: 'DCOMPR', 0x24: 'ENASLT', 0x28: 'GETYPR',
              0x30: 'CALLF', 0x38: 'KEYINT', 0x3B: 'INITIO', 0x41: 'DISSCR', 0x44: 'ENASCR',
              0x47: 'WRTVDP', 0x4A: 'RDVRM', 0x4D: 'WRTVRM', 0x50: 'SETRD', 0x53: 'SETWRT',
              0x56: 'FILVRM', 0x59: 'LDIRMV', 0x5C: 'LDIRVM', 0x5F: 'CHGMOD', 0x62: 'CHGCLR',
              0x69: 'CLRSPR', 0x72: 'INIGRP', 0x7B: 'INIT32', 0x90: 'GICINI', 0x93: 'WRTPSG',
              0x96: 'RDPSG', 0xD5: 'GTSTCK', 0xD8: 'GTTRIG', 0x138: 'RSLREG', 0x13B: 'WSLREG',
              0x13E: 'RDVDP', 0x141: 'SNSMAT', 0x156: 'KILBUF'}
ROM_CONST_NAMES = {0x0006: 'VDP.DR (read port)', 0x0007: 'VDP.DW (write port)',
                   0x002B: 'ROM ID byte 1 (bit7: 0=60Hz 1=50Hz)', 0x002C: 'ROM ID byte 2'}

entry_set = set(entries)
for (b, a) in call_targets:
    entry_set.add((b, a))


def succs(b, a):
    i = insns[(b, a)]
    out = []
    f = i.flow
    nxt = a + i.length
    sts = insn_state[(b, a)]
    ft = f in (None, 'jpcc', 'jrcc', 'djnz', 'retcc', 'callcc', 'halt') or \
        (f in ('call', 'rst') and (i.target < 0x4000 or i.target >= 0xC000))
    if f in ('call', 'rst') and 0x4000 <= i.target < 0xC000:
        # normal call: returns, unless helper consumes an inline table
        ft = not any((bank_at(i.target, s), i.target) in INLINE_JT for s in sts)
    if ft:
        for s in sts:
            nb = bank_at(nxt, s)
            if (nb, nxt) in insns:
                out.append((nb, nxt))
    if f in ('jp', 'jpcc', 'jr', 'jrcc', 'djnz') and 0x4000 <= i.target < 0xC000:
        for s in sts:
            tb = bank_at(i.target, s)
            if (tb, i.target) in insns:
                out.append((tb, i.target))
    return set(out)


owner = defaultdict(set)
func_body = {}
for e in sorted(entry_set):
    if e not in insns:
        continue
    seen = {e}
    stack = [e]
    while stack:
        x = stack.pop()
        for y in succs(*x):
            if y in seen or y in entry_set:
                continue
            seen.add(y)
            stack.append(y)
    func_body[e] = seen
    for x in seen:
        owner[x].add(e)

NAMES = {(0, INIT): 'cart_init', (0, 0x4023): 'irq_hkeyi_handler', (0, 0x4060): 'jump_index_inline',
         (0, 0x4056): 'add_hl_a', (0, 0x4055): 'add_hl_2a', (0, 0x405B): 'add_de_a',
         (0, 0x4145): 'sound_command', (14, 0x8082): 'sound_driver_tick', (2, 0x8000): 'game_frame',
         (0, 0x44BB): 'read_input', (0, 0x44C8): 'read_joystick_keyboard', (0, 0x4485): 'sound_init',
         (2, 0x8A55): 'game_frame_post'}
funcs = []
for e, body in sorted(func_body.items()):
    b, a = e
    end = max(x[1] + insns[x].length for x in body if x[0] == b)
    sts = sorted({''.join('-' if v is None else f'{v:X}' for v in s) for s in insn_state[e]})
    funcs.append({'bank': b, 'addr': f'{a:04X}', 'end': f'{end:04X}',
                  'name': NAMES.get(e, f'fn_{b:02d}_{a:04X}'),
                  'reason': entries.get(e, 'call'), 'n_insns': len(body),
                  'bank_states': sts, 'cross_bank_body': sorted({x[0] for x in body} - {b})})

if ADIR:
    os.makedirs(ADIR, exist_ok=True)
    json.dump({'_doc': 'One entry per function entry point. bank = 8KB ROM bank (file offset bank*0x2000), '
                       'addr/end = CPU address in its window (end exclusive, max over reachable insns of the '
                       'entry bank). bank_states = mapping of windows 6000/8000/A000 seen at entry '
                       '(hex bank numbers, - = unknown).',
               'functions': funcs}, open(os.path.join(ADIR, 'functions.json'), 'w'), indent=1)
    jt = []
    for j in jumptables:
        jt.append({'kind': j['kind'], 'site_bank': j['bank'], 'site': f"{j['site']:04X}",
                   'helper': None if j['helper'] is None else f"{j['helper']:04X}",
                   'table_bank': j['table_bank'], 'table': f"{j['table']:04X}", 'n': j['n'],
                   'targets': [f'{x:04X}' for x in j['targets']],
                   'bank_state': j['state'],
                   'note': 'count derived heuristically (stops at code/first target)'
                   if (j['table_bank'], j['table']) not in TABLE_LEN else 'count overridden manually'})
    jt.append({'kind': 'push_ret', 'note': 'game_frame (2:8000) pushes 8A55h before dispatching via '
               'jump_index_inline when E000h < 3; every RET of a state handler lands at 8A55h',
               'sites': sorted({(p['bank'], p['addr']) for p in pushret}), 'target': '8A55',
               'target_bank': 2})
    jt.append({'kind': 'jp_hl_unresolved', 'sites': [
        {'bank': x['bank'], 'addr': x['addr'], 'insn': x['insn'], 'table': None if x['table'] is None
         else f"{x['table']:04X}"} for x in ind_jumps]})
    json.dump(jt, open(os.path.join(ADIR, 'jumptables.json'), 'w'), indent=1)
    seen_io = {}
    for x in io_sites:
        k = (x['bank'], x['addr'])
        seen_io[k] = {'bank': x['bank'], 'addr': f"{x['addr']:04X}", 'insn': x['insn'],
                      'port': 'VDP data port, C = (0007h) from BIOS ROM (=98h on MSX)'
                      if x['port'] is None else f"{x['port']:02X}"}
    json.dump(sorted(seen_io.values(), key=lambda v: (v['bank'], v['addr'])),
              open(os.path.join(ADIR, 'io_sites.json'), 'w'), indent=1)
    bc = []
    for tgt, sites in sorted(bios.items()):
        u = sorted(set(sites))
        bc.append({'target': f'{tgt:04X}', 'name': BIOS_NAMES.get(tgt, '?'),
                   'count': len(u), 'by_kind': dict(Counter(k for _, _, k in u)),
                   'sites': [{'bank': b, 'addr': f'{a:04X}', 'kind': k} for b, a, k in u]})
    json.dump(bc, open(os.path.join(ADIR, 'bios_calls.json'), 'w'), indent=1)
    sw = sorted({(s['bank'], s['addr'], s['window'], s['value'], s['insn']) for s in switch_sites})
    json.dump([{'bank': b, 'addr': f'{a:04X}', 'window': f'{w:04X}', 'value': v, 'insn': t}
               for b, a, w, v, t in sw], open(os.path.join(ADIR, 'bank_switches.json'), 'w'), indent=1)
    ram = {}
    for m, refs in sorted(ram_refs.items()):
        ram[f'{m:04X}'] = sorted({f'{b}:{a:04X}:{rw}' for b, a, rw in refs})
    json.dump(ram, open(os.path.join(ADIR, 'ram_refs.json'), 'w'), indent=0)
    print('functions', len(funcs))
    il = []
    for (b, a), i in sorted(insns.items()):
        tb = sorted({bank_at(i.target, s) for s in insn_state[(b, a)]}, key=str) if i.target is not None and 0x4000 <= i.target < 0xC000 else []
        il.append([b, a, i.length, i.flow, i.target, tb])
    json.dump(il, open(os.path.join(OUT, 'insns.json'), 'w'))
