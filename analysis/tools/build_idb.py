"""IDAPython: build the Penguin Adventure Z80 database from the ROM + tracer output.

Run headless:
  idat -A -c -pz80 -o<penguin.i64> -S"build_idb.py <rom> <workdir> <analysis-dir>" <rom>

Layout (linear address = what IDA shows; segment base makes offsets equal CPU addresses):
  BIOS   0000-3FFF  base 0      (names only, no bytes)
  B00    4000-5FFF  base 0      bank 0 (fixed)
  B01    6000-7FFF  base 0      bank 1  \
  B02    8000-9FFF  base 0      bank 2   > the default mapping 1/2/3, so most xrefs resolve natively
  B03    A000-BFFF  base 0      bank 3  /
  RAM    C000-FFFF  base 0
  Bnn    nn*0x10000 + window    base nn*0x1000 (offset == CPU address in that window), nn = 4..15
Cross-bank xrefs (bank 9 -> bank 0, bank 2 -> 3 fall-through, etc.) are added as user crefs
and the operands are turned into offsets to the right linear target.
"""
import json
import os
import idc
import ida_auto
import ida_bytes
import ida_funcs
import ida_name
import ida_offset
import ida_segment
import ida_ua
import ida_xref

ROMP, WORK, ADIR = idc.ARGV[1], idc.ARGV[2], idc.ARGV[3]
ROM = open(ROMP, 'rb').read()
WIN = {0: 0x4000, 1: 0x6000, 2: 0x8000, 3: 0xA000, 4: 0x6000, 5: 0x8000, 6: 0xA000, 7: 0x6000,
       8: 0x8000, 9: 0xA000, 10: 0x8000, 11: 0xA000, 12: 0x8000, 13: 0xA000, 14: 0x8000, 15: 0xA000}
ROLE = {0: 'code (fixed 4000h)', 1: 'code', 2: 'code', 3: 'code', 4: 'data', 5: 'data', 6: 'data',
        7: 'data', 8: 'data', 9: 'code (with 7/8 mapped)', 10: 'data', 11: 'data', 12: 'data',
        13: 'data', 14: 'sound driver code+data', 15: 'sound data'}


def lin(bank, addr):
    return addr if bank <= 3 else bank * 0x10000 + addr


def base_of(bank):
    return 0 if bank <= 3 else bank * 0x1000


def bank_for(addr, state):
    if addr < 0x6000:
        return 0
    return state[(addr - 0x6000) // 0x2000]


def offset_operand(ea, value, to):
    insn = ida_ua.insn_t()
    if not ida_ua.decode_insn(insn, ea):
        return
    for i in range(3):
        op = insn.ops[i]
        if op.type in (ida_ua.o_near, ida_ua.o_far, ida_ua.o_mem, ida_ua.o_imm) and \
                (op.addr == value or op.value == value or (op.addr & 0xFFFF) == value):
            ida_offset.op_offset(ea, i, idc.REF_OFF16, idc.BADADDR, to - value)
            return


# ---------- segments ----------
seg = ida_segment.get_first_seg()
while seg:
    nxt = ida_segment.get_next_seg(seg.start_ea)
    ida_segment.del_segm(seg.start_ea, ida_segment.SEGMOD_KILL)
    seg = nxt


def mkseg(start, end, name, cls, base):
    s = ida_segment.segment_t()
    s.start_ea = start
    s.end_ea = end
    s.bitness = 0
    s.sel = ida_segment.setup_selector(base)
    s.comb = ida_segment.scPub
    s.align = ida_segment.saRelByte
    ida_segment.add_segm_ex(s, name, cls, ida_segment.ADDSEG_NOSREG | ida_segment.ADDSEG_OR_DIE)


mkseg(0x0000, 0x4000, 'BIOS', 'CODE', 0)
mkseg(0xC000, 0x10000, 'RAM', 'DATA', 0)
for b in range(16):
    st = lin(b, WIN[b])
    mkseg(st, st + 0x2000, f'B{b:02d}', 'CODE' if b in (0, 1, 2, 3, 9, 14) else 'DATA', base_of(b))
    ida_bytes.put_bytes(st, ROM[b * 0x2000:(b + 1) * 0x2000])
    ida_segment.set_segment_cmt(ida_segment.getseg(st),
                                f'ROM bank {b} (file 0x{b * 0x2000:05X}) in window {WIN[b]:04X}h: {ROLE[b]}', 0)
idc.set_inf_attr(idc.INF_START_EA, 0x406A)
idc.set_inf_attr(idc.INF_START_IP, 0x406A)

# ---------- names: BIOS + system area + RAM ----------
BIOS = {0x00: 'CHKRAM', 0x20: 'DCOMPR', 0x24: 'ENASLT', 0x38: 'KEYINT', 0x47: 'WRTVDP',
        0x4A: 'RDVRM', 0x4D: 'WRTVRM', 0x53: 'SETWRT', 0x56: 'FILVRM', 0x5C: 'LDIRVM',
        0x93: 'WRTPSG', 0x96: 'RDPSG', 0x138: 'RSLREG', 0x13E: 'RDVDP', 0x141: 'SNSMAT',
        0x0006: 'BIOS_VDP_DR', 0x0007: 'BIOS_VDP_DW', 0x002B: 'BIOS_ROMID1'}
for a, n in BIOS.items():
    ida_name.set_name(a, n, ida_name.SN_NOWARN)
RAMN = {0xFCC1: 'EXPTBL', 0xFD9A: 'H_KEYI', 0xFD9F: 'H_TIMI', 0xFC9E: 'JIFFY', 0xFBE5: 'NEWKEY',
        0xF0F1: 'bank_shadow_6000', 0xF0F2: 'bank_shadow_8000', 0xF0F3: 'bank_shadow_A000',
        0xF0F4: 'snd_saved_8000', 0xF0F5: 'snd_saved_A000', 0xE000: 'game_state',
        0xE001: 'game_substate', 0xE003: 'frame_counter', 0xE005: 'irq_busy_flag',
        0xE006: 'input_edge', 0xE007: 'input_now', 0xE079: 'psg_r7_shadow',
        0x68FF: 'MAPPER_6000', 0x70FF: 'MAPPER_8000', 0x78FF: 'MAPPER_A000'}
for a, n in RAMN.items():
    if a >= 0xC000:
        ida_name.set_name(a, n, ida_name.SN_NOWARN)

# ---------- code ----------
insns = json.load(open(os.path.join(WORK, 'insns.json')))
for b, a, n, flow, tgt, tbs in insns:
    ida_ua.create_insn(lin(b, a))
ida_auto.auto_wait()
for b, a, n, flow, tgt, tbs in insns:
    ea = lin(b, a)
    if not ida_bytes.is_code(ida_bytes.get_flags(ea)):
        ida_bytes.del_items(ea, 0, n)
        ida_ua.create_insn(ea)
    # cross-segment targets
    if tgt is not None and 0x4000 <= tgt < 0xC000:
        for tb in tbs:
            if tb is None:
                continue
            to = lin(tb, tgt)
            natural = (base_of(b) * 16) + tgt
            if to != natural:
                ft = {'call': ida_xref.fl_CN, 'callcc': ida_xref.fl_CN, 'rst': ida_xref.fl_CN}.get(
                    flow, ida_xref.fl_JN)
                ida_xref.add_cref(ea, to, ft | ida_xref.XREF_USER)
                if len(tbs) == 1:
                    offset_operand(ea, tgt, to)
    # fall-through across a segment border (bank 2 -> bank 3 at A000h is natural; others manual)
# explicit: bank 2 code at 9FFx runs straight into A000h (bank 3) -- natural in this layout.

funcs = json.load(open(os.path.join(ADIR, 'functions.json')))['functions']
for f in funcs:
    ea = lin(f['bank'], int(f['addr'], 16))
    ida_funcs.add_func(ea)
    ida_name.set_name(ea, f['name'], ida_name.SN_NOWARN | ida_name.SN_NOCHECK)
    if f['bank_states'] and f['bank_states'] != ['123']:
        idc.set_func_cmt(ea, 'bank mapping (6000/8000/A000) at entry: ' + ', '.join(f['bank_states']), 1)
ida_auto.auto_wait()

# ---------- bank switches / jump tables ----------
for s in json.load(open(os.path.join(ADIR, 'bank_switches.json'))):
    ea = lin(s['bank'], int(s['addr'], 16))
    v = s['value']
    idc.set_cmt(ea, f"BANK {s['window']}h <- {('?' if v is None else v)}", 0)
for j in json.load(open(os.path.join(ADIR, 'jumptables.json'))):
    if 'table' not in j or j.get('table') is None:
        continue
    tb = j['table_bank']
    t0 = int(j['table'], 16)
    for k, tg in enumerate(j['targets']):
        ea = lin(tb, t0 + 2 * k)
        ida_bytes.del_items(ea, 0, 2)
        ida_bytes.create_word(ea, 2)
        tv = int(tg, 16)
        to = lin(bank_for(tv, j['bank_state']), tv)
        ida_offset.op_offset(ea, 0, idc.REF_OFF16, idc.BADADDR, to - tv)
        ida_xref.add_cref(lin(j['site_bank'], int(j['site'], 16)), to, ida_xref.fl_JN | ida_xref.XREF_USER)
    idc.set_cmt(lin(tb, t0), f"jump table ({j['kind']}), {j['n']} entries, {j['note']}", 0)
ida_name.set_name(lin(2, 0x8A55), 'game_frame_post', ida_name.SN_NOWARN)
idc.set_cmt(lin(0, 0x40F7), 'Konami Game Master entry (pointer at 4021h in the CD header at 4010h); '
            'not called by the game itself', 0)
ida_auto.auto_wait()
print('build_idb: done')
idc.qexit(0)
