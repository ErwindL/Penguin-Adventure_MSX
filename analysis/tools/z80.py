"""Minimal Z80 decoder: length, mnemonic, control-flow class and key operands.

decode(mem_read, pc) -> Insn.  mem_read(addr) returns a byte (0..255).
Flow kinds: None (falls through), 'jp', 'jpcc', 'jr', 'jrcc', 'djnz', 'call', 'callcc',
'ret', 'retcc', 'reti', 'retn', 'rst', 'jpind' (JP (HL)/(IX)/(IY)), 'halt'.
"""
from dataclasses import dataclass, field

R8 = ['B', 'C', 'D', 'E', 'H', 'L', '(HL)', 'A']
RP = ['BC', 'DE', 'HL', 'SP']
RP2 = ['BC', 'DE', 'HL', 'AF']
CC = ['NZ', 'Z', 'NC', 'C', 'PO', 'PE', 'P', 'M']
ALU = ['ADD A,', 'ADC A,', 'SUB ', 'SBC A,', 'AND ', 'XOR ', 'OR ', 'CP ']
ROT = ['RLC', 'RRC', 'RL', 'RR', 'SLA', 'SRA', 'SLL', 'SRL']
X0Z7 = ['RLCA', 'RRCA', 'RLA', 'RRA', 'DAA', 'CPL', 'SCF', 'CCF']
IM = ['0', '0', '1', '2', '0', '0', '1', '2']
BLI = {(4, 0): 'LDI', (4, 1): 'CPI', (4, 2): 'INI', (4, 3): 'OUTI',
       (5, 0): 'LDD', (5, 1): 'CPD', (5, 2): 'IND', (5, 3): 'OUTD',
       (6, 0): 'LDIR', (6, 1): 'CPIR', (6, 2): 'INIR', (6, 3): 'OTIR',
       (7, 0): 'LDDR', (7, 1): 'CPDR', (7, 2): 'INDR', (7, 3): 'OTDR'}


@dataclass
class Insn:
    pc: int
    length: int
    text: str
    flow: str = None
    target: int = None          # jump/call/rst target
    port: int = None            # immediate port for IN A,(n)/OUT (n),A
    io: str = None              # 'in'/'out' (immediate) or 'inc'/'outc' (via C) or block op name
    mem: int = None             # absolute address operand (LD (nn),x / LD x,(nn))
    memw: bool = False          # mem is written
    imm16: int = None           # LD rr,nn immediate
    imm8: int = None
    dst: str = None             # destination register for LD r,n / LD rr,nn
    raw: bytes = b''
    tags: list = field(default_factory=list)


def s8(v):
    return v - 256 if v & 0x80 else v


def decode(rd, pc):
    b = [rd((pc + i) & 0xFFFF) for i in range(4)]
    op = b[0]
    if op == 0xCB:
        o = b[1]
        x, y, z = o >> 6, (o >> 3) & 7, o & 7
        t = (f'{ROT[y]} {R8[z]}' if x == 0 else
             f"{['', 'BIT', 'RES', 'SET'][x]} {y},{R8[z]}")
        return _mk(rd, pc, 2, t)
    if op == 0xED:
        return _ed(rd, pc, b)
    if op in (0xDD, 0xFD):
        ix = 'IX' if op == 0xDD else 'IY'
        o = b[1]
        if o == 0xCB:
            d, o2 = s8(b[2]), b[3]
            x, y, z = o2 >> 6, (o2 >> 3) & 7, o2 & 7
            m = f'({ix}{d:+d})'
            t = (f'{ROT[y]} {m}' if x == 0 else f"{['', 'BIT', 'RES', 'SET'][x]} {y},{m}")
            if x != 1 and z != 6:
                t += f',{R8[z]}'
            return _mk(rd, pc, 4, t)
        if o in (0xDD, 0xFD, 0xED):
            return _mk(rd, pc, 1, f'DB {op:02X}h ; prefix')
        ins = _main(rd, pc + 1, o, b[2], b[3], ix)
        ins.pc = pc
        ins.length += 1
        ins.raw = bytes(rd((pc + i) & 0xFFFF) for i in range(ins.length))
        return ins
    return _main(rd, pc, op, b[1], b[2], None)


def _mk(rd, pc, n, t, **kw):
    ins = Insn(pc, n, t, **kw)
    ins.raw = bytes(rd((pc + i) & 0xFFFF) for i in range(n))
    return ins


def _ed(rd, pc, b):
    o = b[1]
    x, y, z = o >> 6, (o >> 3) & 7, o & 7
    p, q = y >> 1, y & 1
    nn = b[2] | b[3] << 8
    if x == 1:
        if z == 0:
            return _mk(rd, pc, 2, f'IN {R8[y] if y != 6 else "F"},(C)', io='inc')
        if z == 1:
            return _mk(rd, pc, 2, f'OUT (C),{R8[y] if y != 6 else "0"}', io='outc')
        if z == 2:
            return _mk(rd, pc, 2, f"{'SBC' if q == 0 else 'ADC'} HL,{RP[p]}")
        if z == 3:
            if q == 0:
                return _mk(rd, pc, 4, f'LD ({nn:04X}h),{RP[p]}', mem=nn, memw=True)
            return _mk(rd, pc, 4, f'LD {RP[p]},({nn:04X}h)', mem=nn)
        if z == 4:
            return _mk(rd, pc, 2, 'NEG')
        if z == 5:
            if y == 1:
                return _mk(rd, pc, 2, 'RETI', flow='reti')
            return _mk(rd, pc, 2, 'RETN', flow='retn')
        if z == 6:
            return _mk(rd, pc, 2, f'IM {IM[y]}')
        return _mk(rd, pc, 2, ['LD I,A', 'LD R,A', 'LD A,I', 'LD A,R', 'RRD', 'RLD', 'NOP*', 'NOP*'][y])
    if x == 2 and z <= 3 and y >= 4:
        n = BLI[(y, z)]
        io = n if z >= 2 else None
        return _mk(rd, pc, 2, n, io=io)
    return _mk(rd, pc, 2, f'DB EDh,{o:02X}h ; ED-NOP')


def _main(rd, pc, op, b1, b2, ix):
    x, y, z = op >> 6, (op >> 3) & 7, op & 7
    p, q = y >> 1, y & 1
    nn = b1 | b2 << 8
    HL = ix or 'HL'
    disp = s8(b1)

    def r8(i, allow_ixh=True):
        # returns (name, extra_len) -- extra byte for (IX+d)
        if i == 6:
            return (f'({ix}{disp:+d})', 1) if ix else ('(HL)', 0)
        if ix and allow_ixh and i in (4, 5):
            return (ix + ('H' if i == 4 else 'L'), 0)
        return (R8[i], 0)

    def rp(i):
        return HL if i == 2 else RP[i]

    if x == 0:
        if z == 0:
            if y == 0:
                return _mk(rd, pc, 1, 'NOP')
            if y == 1:
                return _mk(rd, pc, 1, "EX AF,AF'")
            t = (pc + 2 + s8(b1)) & 0xFFFF
            if y == 2:
                return _mk(rd, pc, 2, f'DJNZ {t:04X}h', flow='djnz', target=t)
            if y == 3:
                return _mk(rd, pc, 2, f'JR {t:04X}h', flow='jr', target=t)
            return _mk(rd, pc, 2, f'JR {CC[y - 4]},{t:04X}h', flow='jrcc', target=t)
        if z == 1:
            if q == 0:
                return _mk(rd, pc, 3, f'LD {rp(p)},{nn:04X}h', imm16=nn, dst=rp(p))
            return _mk(rd, pc, 1, f'ADD {HL},{rp(p)}')
        if z == 2:
            if p < 2:
                r = RP[p]
                return _mk(rd, pc, 1, f'LD ({r}),A' if q == 0 else f'LD A,({r})',
                           tags=['stind' if q == 0 else 'ldind'])
            if p == 2:
                if q == 0:
                    return _mk(rd, pc, 3, f'LD ({nn:04X}h),{HL}', mem=nn, memw=True)
                return _mk(rd, pc, 3, f'LD {HL},({nn:04X}h)', mem=nn)
            if q == 0:
                return _mk(rd, pc, 3, f'LD ({nn:04X}h),A', mem=nn, memw=True, tags=['st_a'])
            return _mk(rd, pc, 3, f'LD A,({nn:04X}h)', mem=nn, tags=['ld_a'])
        if z == 3:
            return _mk(rd, pc, 1, f"{'INC' if q == 0 else 'DEC'} {rp(p)}")
        if z in (4, 5):
            n, e = r8(y)
            return _mk(rd, pc, 1 + e, f"{'INC' if z == 4 else 'DEC'} {n}")
        if z == 6:
            n, e = r8(y)
            v = rd((pc + 1 + e) & 0xFFFF)
            return _mk(rd, pc, 2 + e, f'LD {n},{v:02X}h', imm8=v, dst=n)
        return _mk(rd, pc, 1, X0Z7[y])
    if x == 1:
        if op == 0x76:
            return _mk(rd, pc, 1, 'HALT', flow='halt')
        # with (IX+d) operand, the other register is plain H/L
        if ix and (y == 6 or z == 6):
            a, e1 = r8(y, False)
            c, e2 = r8(z, False)
        else:
            a, e1 = r8(y)
            c, e2 = r8(z)
        return _mk(rd, pc, 1 + e1 + e2, f'LD {a},{c}', dst=a)
    if x == 2:
        n, e = r8(z)
        return _mk(rd, pc, 1 + e, f'{ALU[y]}{n}')
    # x == 3
    if z == 0:
        return _mk(rd, pc, 1, f'RET {CC[y]}', flow='retcc')
    if z == 1:
        if q == 0:
            return _mk(rd, pc, 1, f'POP {HL if p == 2 else RP2[p]}')
        if p == 0:
            return _mk(rd, pc, 1, 'RET', flow='ret')
        if p == 1:
            return _mk(rd, pc, 1, 'EXX')
        if p == 2:
            return _mk(rd, pc, 1, f'JP ({HL})', flow='jpind')
        return _mk(rd, pc, 1, f'LD SP,{HL}')
    if z == 2:
        return _mk(rd, pc, 3, f'JP {CC[y]},{nn:04X}h', flow='jpcc', target=nn)
    if z == 3:
        if y == 0:
            return _mk(rd, pc, 3, f'JP {nn:04X}h', flow='jp', target=nn)
        if y == 2:
            return _mk(rd, pc, 2, f'OUT ({b1:02X}h),A', io='out', port=b1)
        if y == 3:
            return _mk(rd, pc, 2, f'IN A,({b1:02X}h)', io='in', port=b1)
        if y == 4:
            return _mk(rd, pc, 1, f'EX (SP),{HL}', tags=['exsp'])
        if y == 5:
            return _mk(rd, pc, 1, 'EX DE,HL')
        if y == 6:
            return _mk(rd, pc, 1, 'DI')
        if y == 7:
            return _mk(rd, pc, 1, 'EI')
    if z == 4:
        return _mk(rd, pc, 3, f'CALL {CC[y]},{nn:04X}h', flow='callcc', target=nn)
    if z == 5:
        if q == 0:
            return _mk(rd, pc, 1, f'PUSH {HL if p == 2 else RP2[p]}', tags=['push'])
        if p == 0:
            return _mk(rd, pc, 3, f'CALL {nn:04X}h', flow='call', target=nn)
    if z == 6:
        return _mk(rd, pc, 2, f'{ALU[y]}{b1:02X}h', imm8=b1)
    return _mk(rd, pc, 1, f'RST {y * 8:02X}h', flow='rst', target=y * 8)
