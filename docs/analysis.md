# Penguin Adventure (Konami 1986, RC-743): statische analyse (fase 1)

ROM: `Penguin Adventure (1986)(Konami)(JP)[RC-743].rom`, 131072 bytes, SHA-1 fa6c059e14092d023b1f9f2df28e482f966287db. Header `AB`, INIT=406Ah, STATEMENT/DEVICE/TEXT=0. Op 4010h staat een Konami-"CD"-header voor de **Game Master** (verwijst naar E092/E090/E083/E086 en naar de entry 40F7h).

Methode: een eigen Z80-decoder plus een tracer die banks volgt (`analysis/tools/z80.py`, `trace.py`). De tracer doet constant propagation van A/HL/DE/BC, houdt de bank-shadow (F0F1-F0F5) bij en maakt per functie een samenvatting van de exit-mapping, met de mapping bij entry als context. Hij herkent inline jumptables, push/ret en woordtabellen. De IDA-database is uit die resultaten opgebouwd (`build_idb.py`).

## 1. Mapper
- Registers **68FFh/70FFh/78FFh** → vensters 6000/8000/A000 (8 KB, 16 banks). 4000-5FFF wordt nooit geschakeld (bank 0). Er zijn geen writes naar 6000/8000/A000 of 5000/7000/9000/B000.
- Dat is ASCII8-decodering. Onder Konami-zonder-SCC zouden 70FF en 78FF allebei het 6000-venster schakelen en zou het spel crashen. **De dump is dus vrijwel zeker naar ASCII8 omgezet** (`xxFF` is een typische conversiepatch). De emulatie moet de dump volgen.
- Wissels gebeuren **inline**: `DI; LD A,n; LD (68FF),A; LD (F0F1),A…; EI`. Er zijn 763 unieke sites (`bank_switches.json`). Shadows: F0F1/2/3. `sound_command` (0:4145) bewaart 8000/A000 in F0F4/F0F5 en zet ze terug. De IRQ zet terug vanuit de shadow.
- **Alle CALL/JP-doelen in 6000-BFFF hebben statisch precies één bank** (2969 transfers, geen ambigue).

| set 6000/8000/A000 | gebruik | code die draait |
|---|---|---|
| 1/2/3 | standaard | 0,1,2,3 |
| 1/C/D, 1/A/B, 1/C/3, 1/A/3 | data lezen uit 10-13 | 0,1 |
| 4/5/6 | data (gfx/levels) | 0 |
| 7/8/9 | 7,8 = data; bank 9 = code op A000 | 0,9 |
| 1/E/F (ook 7/E/F) | geluidsdriver | 14 |

| bank | venster | inhoud | code-bytes | functies |
|---|---|---|---|---|
| 0 | 4000 | code (vast) | 7581 | 111 |
| 1 | 6000 | code | 7634 | 103 |
| 2 | 8000 | code (valt door naar 3) | 6741 | 89 |
| 3 | A000 | code | 6385 | 122 |
| 4,5,6 / 7,8 / 10,11 / 12,13 / 15 | – | data | 0 | 0 |
| 9 | A000 | code + data | 3028 | 60 |
| 14 | 8000 | sounddriver + data | 974 | 14 |

Totaal ~32,3 KB code, ~98,7 KB data, 499 entries (in IDA samengevoegd tot 471). IDA's eigen autoanalyse markeert nog ~1,6 KB extra als code in B03/B09; dat is niet geverifieerd.

## 2. Init / hoofdlus / IRQ
- INIT 0:406A: DI, IM 1 → banks 1/2/3 → RSLREG+EXPTBL → ENASLT (page 2) → **H.KEYI(FD9A)=JP 4023** → RAM E000-F0EF wissen → **SP=F0F0** → E005=1 → sound_init (0:4485: PSG R7=BF, commando CBh, FILVRM 0000-3FFF, VDP R0-R7 uit 44AE) → E005=0 → EI → **`JR $` op 0:40F5**. **Het hele spel draait in de interrupt.** H.TIMI wordt niet gebruikt.
- IRQ 0:4023: RDVDP (bevestigt de VDP; daardoor slaat de BIOS-KEYINT JIFFY en de key-scan over) → DI, banks 14/15, sound tick 14:8082 → terug uit de shadow → als E005 bit0=0: E005=1, **EI**, input 0:44BB (PSG R15=8F, R14 = joystick, SNSMAT), game_frame 2:8000, E005=0. Een geneste IRQ voert alleen sound uit.
- game_frame: E003++, dispatch op E000 (16 states) via 0:4060. Bij E000<3 eerst `PUSH 8A55h` (post-processing na elke handler).
- VDP: Screen 2, 16x16-sprites, NT 3800, PT 2000, CT 0000, SAT 3B00, SPT 1800.

## 3. I/O, BIOS, RAM
- Directe I/O alleen `OUT (C),A` (0:4286/43A1/43AC/43F2) en `OUTI` (0:4273), met C=(0007h) (VDP 98h). Geen directe PSG/PPI-I/O, geen IN.
- BIOS: DCOMPR (RST 20h) 20, ENASLT 1, WRTVDP 1+1jp, RDVRM 2, WRTVRM 44+7jp, SETWRT 3, FILVRM 4+1jp, LDIRVM 1jp, WRTPSG 8+2jp, RDPSG 1, RSLREG 1, RDVDP 2, SNSMAT 13. ROM-bytes gelezen: 0007h en 002Bh (karakterset, bepaalt extra tekst, 0:5C44).
- RAM: alleen E000-F0FF plus stack. Systeemgebied alleen EXPTBL en H.KEYI; JIFFY/NEWKEY worden niet gebruikt. Indeling: E000-E0FF globaal (E000 state, E003 frames, E005 busy, E006/7 input, E079 PSG-R7), E100-E5FF objecten (E280 objecttabel), EB80-EBFF/EE80-EEFF VRAM-buffers, F0F1-F5 bank-shadows. De Game Master leest D31A.

## 4. Indirecte control flow (`jumptables.json`)
- `jump_index_inline` 0:4060 met woordtabel achter de CALL: 19× (o.a. 2:8014 16×, 1:7082 38×, 2:96FC 28×, 3:A988 28×). Lengte heuristisch; een CALL naar 4060 komt nooit terug.
- Bank 9: `JP (HL)` op 9:A8D0 met tabellen A8D1 (15) en A98A (16, handmatig vastgezet).
- push/ret: alleen 8A55h. Geen JP (IX)/(IY), geen RAM-code, geen SMC, LD SP alleen in init.
- Fall-through 2:9FFx→3:A000. Dode code: 0:40F7 (Game Master, als seed meegenomen), 1:7B50.

## 5. Risico's / open vragen
1. Het spel draait in de ISR met EI (reentrant, geneste sound-IRQ).
2. De dump is ASCII8-gepatcht; leg de hash vast. Open: is er een originele dump?
3. Tabellengtes zijn heuristisch; verifiëren met een runtime-trace.
4. Dekking is alleen statisch.
5. Dezelfde adressen bestaan in meerdere banks: functies sleutelen op (bank,adres). Data-reads moeten de actuele mapping volgen.
6. HLE nodig voor 13 BIOS-routines, (0007h), 002Bh en de KEYINT-semantiek.
7. DI/EI rond bankwissels is alleen relevant bij preëmptieve IRQ-emulatie.
