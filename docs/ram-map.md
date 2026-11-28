# Penguin Adventure — RAM map (found by phase 3.1b autoplay work)

| addr | meaning |
|---|---|
| E000 | game state: 0 logo, 1 title, 2 demo, 3 level select/new game, 4 stage intro, 5 course, 6 stage clear (+ ending at stage 0x19), 7 boss, 8 hole/menu area, 9 bonus end, A warp/bonus hole entry, B course switch, C shop (BARTER), D miss request, E miss/restart, F game over/continue |
| E001 | sub-step of the state |
| E003 | frame counter |
| E006 | key edges: b0 up, b1 down, b2 left, b3 right, b4 space, b5 M, b6 F5, b7 F1 |
| E082 | 0 = LEVEL 1, 1 = LEVEL 2 |
| E083–E085 | score (BCD) |
| E086 | hi score |
| E089 | fish (BCD) |
| E08B/E08C | time (BCD lo/hi) |
| E08D/E08E | distance (BCD lo/hi); 0 means goal or boss |
| E090 | lives (BCD) |
| E091 / E092 / E093 | stage (BCD) / stage 1–24, 0x19 = ending / position in group 1–3, 3 = boss stage |
| E096 | event bits from the course: 01 clear, 02→8, 04→9, 08→A, 10→B, 20→C |
| E097 | player alive |
| E0A0 | paused (F1) |
| E0A2 | area: 0 course, 1–3 bonus/warp, 4 shop |
| E0A3 | warp index (table 3:B79B) |
| E0DE | pause counter (&3 picks the ending variant) |
| E0DF | continue taken |
| E203 | player action (04 = in a crevasse, 12/11 = dropping into a hole, 15/16 = miss) |
| E205 | player x |
| E215 | hole kind under the player; down while in a crevasse enters it |
| E530 | boss: 1 fighting, 2 beaten (poke 02 during 7/3) |
| E537 | boss position 0–4 |
| F0F6 | demo index (table 1:7EF6) |
| F0F7 | FE/FF = continue enabled by typing NORIKO / KAZUMI at level select |
| F0F8–FD | typed-code buffer |

## Safe ways in (for test scripts)
- **Start at stage N:** cut stage 1 short with a distance poke, then during state 6/1 poke E092=N-1, E091=BCD(N-1), E093=((N-2)%3)+1.
- **Keep alive:** poke E08B/E08C (time) and E090 (lives); skip the time poke inside bonus areas, because a bonus course ends when its time runs out.
- Poke distance to 0040 (not 0002) before a boss, otherwise the course events that load the boss graphics are skipped.

## Lockstep coverage (2026-11-28)
3942/4762 native block labels (82.8%) over tests/recordings/auto_*.txt, 0 divergences.
Uncovered: shop menu 1:781E (other shop variant), rare player actions (2:96FC table targets 9809, 9ADB, 9B74, 9C80, 9E1E, 9EAD), state 8 (2:84E1, 3:B5E1), 2:8AEC, natural boss kill 3:AE6A, 3:B36B, dead Game Master path 0:40F7.
