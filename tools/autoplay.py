#!/usr/bin/env python3
"""Generate automated input scripts (tests/recordings/auto_*.txt) that drive Penguin Adventure through most of the game.

usage: python3 -I tools/autoplay.py [--rom ROM] [--bin build/penguin] [--out tests/recordings] [--list] [NAME...]

The generator plays closed-loop: it runs the emulator headless (`penguin --watch`) on the script built so far, reads the
watched RAM variables and decides the next inputs/pokes.  The emitted scripts contain only "<frame> <key> down|up" and
"<frame> poke <addr> <val>" lines (no ROM data), so they can be committed and replayed without this tool.
Needs a built `penguin` and the ROM.  Scripts are deterministic for a given ROM/emulator; regenerate after emulator
timing changes.

RAM map used (see the phase-3 report for the full table):
  E000 game state (0 logo, 1 title, 2 demo, 3 level select/start, 4 stage intro, 5 play, 6 stage clear, 7 boss,
       8-C holes/bonus/shop areas, D pause, E miss, F game over)   E001 sub-step
  E006 input edge (b0 up b1 down b2 left b3 right b4 space b5 M/trigB b6 F5 b7 F1)
  E082 level (0 = LEVEL 1, 1 = LEVEL 2)   E08B/E08C time (BCD, lo/hi)   E08D/E08E distance (BCD lo/hi)
  E090 lives (BCD)   E091 stage (BCD)  E092 stage (1..24)  E093 stage-in-group 1..3 (3 = boss stage)
  E097 player alive   E0A0 paused   E0A2 area (0 course, 1.. holes/shop)   E0DE pause counter (ending variant)
  E203 player action   E530 boss state (1 fighting, 2 beaten)   F0F7 FE/FF = continue enabled (NORIKO/KAZUMI)
"""
import os, subprocess, sys, tempfile, random

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WATCH = ["E000", "E001", "E092", "E093", "E090", "E097", "E530", "E0A2", "E203", "E08E", "E08D", "E082", "F0F7", "E0A0", "E08C", "E215"]
MAXF = 30000


class Session:
    def __init__(self, name, rom, binary, seed=1):
        self.name, self.rom, self.bin = name, rom, binary
        self.ev = []          # (frame, order, text)
        self.rng = random.Random(seed)
        self.held = set()
        self.cache = None     # (n_events, frames, rows)
        self.notes = []
        self.warps = []       # hole kinds to poke into the next crevasses (dive mode)

    # ---- script building -------------------------------------------------------------------------------------
    def add(self, f, text):
        self.ev.append((int(f), len(self.ev), text))
        self.cache = None

    def down(self, f, k):
        self.add(f, f"{k} down"); self.held.add(k)

    def up(self, f, k):
        self.add(f, f"{k} up"); self.held.discard(k)

    def tap(self, f, k, n=4):
        self.add(f, f"{k} down"); self.add(f + n, f"{k} up")
        return f + n

    def poke(self, f, addr, val):
        self.add(f, f"poke {addr:04X} {val:02X}")

    def truncate(self, f):
        """drop scheduled events after frame f (the open-loop bot overshot a state change); keys stay as they were at f."""
        keep = [e for e in self.ev if e[0] <= f]
        held = set()
        for fr, _, t in sorted(keep):
            w = t.split()
            if len(w) == 2 and w[1] == "down": held.add(w[0])
            elif len(w) == 2 and w[1] == "up": held.discard(w[0])
        self.ev, self.held, self.cache = keep, held, None

    def release_all(self, f):
        for k in sorted(self.held):
            self.up(f, k)

    def text(self, header):
        lines = [f"# {l}" for l in header] + [f"{f} {t}" for f, _, t in sorted(self.ev)]
        return "\n".join(lines) + "\n"

    # ---- observation -----------------------------------------------------------------------------------------
    def run(self, frames):
        frames = min(frames, MAXF + 2000)
        if self.cache and self.cache[0] == len(self.ev) and self.cache[1] >= frames:
            return self.cache[2]
        with tempfile.TemporaryDirectory() as d:
            inp, w = os.path.join(d, "in.txt"), os.path.join(d, "w.txt")
            open(inp, "w").write(self.text([]))
            subprocess.run([self.bin, "--rom", self.rom, "--headless", "--frames", str(frames), "--input", inp,
                            "--watch", w + ":" + ",".join(WATCH)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
            rows = []
            for line in open(w):
                p = line.split()
                rows.append((int(p[0]), {a: int(x, 16) for a, x in zip(WATCH, p[1:])}))
        self.cache = (len(self.ev), frames, rows)
        return rows

    def state_at(self, f):
        rows = self.run(f + 1)
        cur = rows[0][1]
        for fr, v in rows:
            if fr > f:
                break
            cur = v
        return cur

    def wait(self, pred, start, limit=6000):
        """first frame >= start at which pred(vars) holds (vars = RAM after that frame), or None within limit."""
        if start is None:
            return None
        rows = self.run(start + limit)
        cur = None
        for fr, v in rows:
            if fr <= start:
                cur = v
            elif cur is not None and pred(cur):
                return start
            else:
                break
        if cur is not None and pred(cur):
            return start
        for fr, v in rows:
            if fr > start and pred(v):
                return fr
        return None


def _debug(self, a, b):
    prev = None
    for fr, v in self.run(b):
        k = tuple(v[x] for x in ("E000", "E001", "E092", "E093", "E530", "E097", "E0A2", "E203"))
        if a <= fr and k[:4] != (prev or k)[:4] or (a <= fr and prev is None):
            print("  ", fr, " ".join(f"{x:02X}" for x in k), file=sys.stderr)
        prev = k


Session.debug = _debug


def st(n, sub=None):
    return lambda v: v["E000"] == n and (sub is None or v["E001"] == sub)


def bcd(n):
    return (n // 10) * 16 + n % 10


# ---- behaviour building blocks -----------------------------------------------------------------------------------
def boot_to_select(s, cheat=None, f0=0):
    """logo -> title -> level select (state 3). Returns the frame the select menu is interactive."""
    f = s.wait(st(1), f0, 4000)
    f = s.tap(f + 40, "space")
    f = s.wait(st(3, 4), f, 2000) or f + 300
    f += 20
    if cheat:
        for ch in cheat:
            f = s.tap(f, ch, 3) + 6
    return f


def start_game(s, f, level=0, stage=1):
    """at the level select: choose LEVEL 1/2 and press space.  To start at a later `stage`, stage 1 is cut short
    (distance poke) and the stage counters are poked during its stage-clear screen, before they are incremented."""
    if level:
        f = s.tap(f, "down", 3) + 8
    f = s.tap(f + 4, "space")
    f = s.wait(st(5), f, 3000)
    if stage > 1 and f is not None:
        s.poke(f + 30, 0xE08E, 0x00); s.poke(f + 30, 0xE08D, 0x01)
        g = s.wait(st(6, 1), f, 2000)
        n = stage - 1
        s.poke(g, 0xE092, n); s.poke(g, 0xE091, bcd(n)); s.poke(g, 0xE093, (n - 1) % 3 + 1)
        f = s.wait(lambda v: v["E000"] == 5 and v["E092"] == stage, g, 3000)
    return f


def play(s, f, frames, style="run"):
    """open-loop 'bot' input for `frames` frames.  style "run": hold right, jump at random intervals, sometimes
    up/down/left/shoot.  style "steer": hold up (speed), steer left/right in random bursts so the penguin crosses the
    whole track (needed to drop into holes / shops), jump now and then."""
    end = f + frames
    if style == "steer":
        if "joy_right" in s.held:
            s.up(f, "joy_right")
        if "joy_up" not in s.held:
            s.down(f, "joy_up")
        t = f + s.rng.randint(5, 30)
        while t < end - 40:
            r = s.rng.random()
            if r < 0.4:
                s.tap(t, s.rng.choice(("joy_left", "joy_right")), s.rng.randint(4, 30))
            elif r < 0.55:
                s.tap(t, "joy_down", 4)      # down while in a crevasse enters it if it is a warp/bonus hole
            elif r < 0.8:
                s.tap(t, "space", s.rng.choice((3, 6)))
            elif r < 0.85:
                s.up(t, "joy_up"); s.tap(t, "joy_down", s.rng.randint(8, 30)); s.down(t + 32, "joy_up")
                t += 32
            elif r < 0.92:
                s.tap(t, "m", 4)
            t += s.rng.randint(15, 60)
        return end
    if "joy_up" in s.held:
        s.up(f, "joy_up")
    if "joy_right" not in s.held:
        s.down(f, "joy_right")
    t = f + s.rng.randint(10, 40)
    while t < end - 12:
        r = s.rng.random()
        if r < 0.55:
            s.tap(t, "space", s.rng.choice((3, 6, 12)))
        elif r < 0.68:
            s.tap(t, "joy_up", s.rng.randint(8, 40))
        elif r < 0.80:
            s.tap(t, "joy_down", s.rng.randint(8, 30))
        elif r < 0.88:
            s.tap(t, "m", 4)
        elif r < 0.94 and style != "safe":
            s.up(t, "joy_right"); s.tap(t, "joy_left", s.rng.randint(5, 25)); s.down(t + 30, "joy_right")
            t += 30
        t += s.rng.randint(15, 70)
    return end


def keep_alive(s, f):
    s.poke(f, 0xE08B, 0x50); s.poke(f, 0xE08C, 0x02); s.poke(f, 0xE090, 0x05)


def shop(s, f):
    """state C (BARTER shop, entered through a hole): give the penguin 99 fish, buy every item, leave via END."""
    f = s.wait(st(0x0C, 4), f, 1500)
    if f is None:
        return None
    s.poke(f, 0xE089, 0x99)
    t = f + 40
    for i in range(6):
        t = s.tap(t, "space", 4) + 90
        t = s.tap(t, "joy_right", 4) + 30
    for i in range(3):
        t = s.tap(t, "space", 4) + 60
    return s.wait(lambda v: v["E000"] not in (0x0C,), f, 4000)


def area(s, f):
    """holes/bonus areas (states 8-B): jump and wiggle until the course (state 5) is back."""
    end = s.wait(lambda v: v["E000"] in (5, 6, 0x0E, 0x0F), f, 1)
    t = f
    while end is None and t < f + 6000:
        t = play(s, t, 300, "run")
        end = s.wait(lambda v: v["E000"] in (5, 6, 0x0E, 0x0F), f, t - f)
    return end


def play_stage(s, f, frames, style, dive=False):
    """play `frames` frames of course in chunks; divert into the shop / area handlers when the game enters them.
    dive: when the penguin falls into a crevasse that is a warp/bonus hole (E203=4, E215!=0), press down to enter."""
    end = f + frames
    bonus_poked = False
    while f is not None and (f < end or (s.state_at(f)["E0A2"] != 0 and f < end + 6000)):   # finish a bonus course
        n = min(150 if dive else 300, max(end - f, 150))
        if s.state_at(f)["E0A2"] == 0:    # a bonus course ends when its time runs out: no time pokes there
            keep_alive(s, f)
            bonus_poked = False
        elif not bonus_poked:              # ...and that takes ~48 frames per time unit: shorten it to 30
            s.poke(f, 0xE08C, 0x00); s.poke(f, 0xE08B, 0x30)
            bonus_poked = True
        g = play(s, f, n, style)
        x = s.wait(lambda v: v["E000"] != 5, f, n)
        if dive:
            want = (lambda v: v["E000"] == 5 and v["E203"] == 4) if s.warps else \
                   (lambda v: v["E000"] == 5 and v["E203"] == 4 and v["E215"] != 0)
            h = s.wait(want, f, n)
            if h is not None and (x is None or h < x):
                s.truncate(h)
                s.release_all(h)
                if s.warps and s.state_at(h)["E215"] == 0:    # plain crevasse: make it a warp/bonus hole of kind k
                    s.poke(h + 1, 0xE215, s.warps.pop(0))
                s.tap(h + 2, "joy_down", 6)
                s.notes.append(f"warp hole {s.state_at(h)['E215']:02X} in stage {s.state_at(h)['E092']} at {h}")
                f = h + 10
                continue
        if x is None:
            f = g
            continue
        s.truncate(x)
        s.release_all(x)
        cur = s.state_at(x)["E000"]
        s.notes.append(f"stage {s.state_at(x)['E092']}: state {cur:X} at {x}") if cur in (8, 9, 10, 11, 12) else None
        if cur == 0x0C:
            f = shop(s, x)
        elif cur in (8, 9, 10, 11):
            f = area(s, x)
        else:
            f = s.wait(st(5), x, 2000)    # miss etc.
        if f is not None:
            f = s.wait(st(5), f, 2000)
    return f


def finish_stage(s, f, play_frames, boss="poke", style="run", alive=True, dive=False):
    """play the current stage (state 5) for play_frames, then shorten the distance; handle the boss; wait for the
    next stage's play state (or None)."""
    stage = s.state_at(f)["E092"]
    if alive:
        keep_alive(s, f)
    f = play_stage(s, f, play_frames, style, dive)
    if f is None:
        return None
    if alive:
        keep_alive(s, f)
    for attempt in range(4):         # a miss on the way restores the distance: poke again
        s.truncate(f)
        s.poke(f, 0xE08E, 0x00); s.poke(f, 0xE08D, 0x40)   # 40 m left: the end-of-course events (boss graphics) run normally
        play(s, f, 3500, "run")          # keep moving (a penguin stuck in a crevasse needs jumps)
        g = s.wait(lambda v: v["E000"] in (6, 7, 0x0E, 0x0F) or (v["E000"] == 5 and v["E092"] != stage), f, 5000)
        if g is None:
            return None
        s.truncate(g)
        s.release_all(g)
        if s.state_at(g)["E000"] != 0x0E:
            break
        f = s.wait(st(5), g, 3000)
        if f is None:
            return None
        keep_alive(s, f)
    b = s.wait(st(7), g, 60)     # a boss stage passes through state 6 sub 0 into state 7
    if b is not None:
        g = b
    v = s.state_at(g)
    if v["E000"] == 7:
        h = s.wait(st(7, 3), g, 2000)
        if boss == "die":     # let the boss win once (miss path inside a boss fight), then beat it
            d = s.wait(st(0x0E), h, 3000)
            h = s.wait(st(7, 3), d, 3000) if d else h
        s.poke(h, 0xE090, 0x05)
        s.poke(h + 30, 0xE530, 0x02)
        g = s.wait(st(6), h, 3000)
    if v["E000"] in (0x0E,):
        return s.wait(st(5), g, 3000)
    return s.wait(lambda v: v["E000"] == 5 and v["E092"] != stage, g, 4000)


# ---- scenarios ----------------------------------------------------------------------------------------------------
def sc_attract(s):
    """no input: konami logo, title and the demo loop (8 demo stages)."""
    f = 28600                 # 8 demos (all entries of the demo table)
    s.tap(f, "space")         # interrupt the demo with space -> title
    return f + 600


def sc_course(first, last, level=0, play_frames=700, seed=0, die_boss=False, pause=False, style="run", dive=False,
              warps=()):
    def run(s):
        s.warps = list(warps)
        f = boot_to_select(s)
        f = start_game(s, f, level, first)
        last_f = f
        for n in range(first, last + 1):
            if f is None or f > MAXF - 3000:
                s.notes.append(f"stopped before stage {n} at frame {f if f is not None else last_f}")
                if os.environ.get("AUTOPLAY_DEBUG"):
                    s.debug(last_f, last_f + 6000)
                break
            last_f = f
            if pause and n == first:
                s.tap(f + 200, "f1"); s.tap(f + 420, "f1")
            f = finish_stage(s, f, play_frames, boss="die" if die_boss else "poke", style=style, dive=dive)
        return f if f is not None else last_f + 4000
    return run


def sc_gameover(s):
    """natural play without pokes until the lives run out (misses by obstacles/time), game over, title again;
    second game with the NORIKO continue code: game over -> F5 continue."""
    f = boot_to_select(s)
    f = start_game(s, f)
    s.poke(f, 0xE090, 0x00)          # last life: game over comes quickly
    end = s.wait(st(0x0F), f, 1)
    g = f
    while end is None and g < 12000:
        g = play(s, g, 600, "run")
        end = s.wait(st(0x0F), f, g - f + 600)
    if end is None:
        s.notes.append("no game over reached")
        return g
    s.release_all(end)
    f = boot_to_select(s, "noriko", end)
    f = start_game(s, f, 0, 4)
    s.poke(f, 0xE090, 0x00)
    s.poke(f, 0xE08C, 0x00); s.poke(f, 0xE08B, 0x20)   # time runs out -> miss -> game over
    s.down(f, "joy_right")
    go = s.wait(st(0x0F), f, 4000)
    if go is None:
        s.notes.append("no game over with continue")
        return f + 3000
    for k in range(0, 300, 20):
        s.tap(go + 30 + k, "f5", 4)
    c = s.wait(st(5), go, 3000)
    if c is None:
        s.notes.append("continue did not restart play")
        return go + 2000
    f = play(s, c, 600)
    return f + 200


def sc_ending(variant):
    def run(s):
        f = boot_to_select(s)
        f = start_game(s, f, 0, 23)
        f = finish_stage(s, f, 400)
        if f is None:
            s.notes.append("stage 24 not reached")
            return MAXF - 2000
        s.poke(f, 0xE0DE, variant)
        keep_alive(s, f)
        f = play(s, f, 400)
        s.poke(f, 0xE08E, 0x00); s.poke(f, 0xE08D, 0x40)
        play(s, f, 3500, "run")
        g = s.wait(st(7, 3), f, 5000)
        s.truncate(g)
        s.release_all(g)
        if g is not None:
            s.poke(g + 30, 0xE530, 0x02)
            f = g + 30
        s.release_all(f + 200)
        e = s.wait(lambda v: v["E000"] in (0, 1), f, 20000)
        return (e or f + 15000) + 600
    return run


SCENARIOS = {
    "attract": sc_attract,
    "l1_stages01_08": sc_course(1, 8, 0, 900, die_boss=True, pause=True),
    "l1_stages09_16": sc_course(9, 16, 0, 900),
    "l1_stages17_24": sc_course(17, 23, 0, 900, die_boss=True),
    "l2_stages01_08": sc_course(1, 8, 1, 900),
    "l2_stages09_16": sc_course(9, 16, 1, 900, die_boss=True),
    "l2_stages17_24": sc_course(17, 23, 1, 900),
    "steer_a": sc_course(1, 6, 0, 1500, style="steer"),
    "steer_b": sc_course(9, 14, 0, 1500, style="steer"),
    "steer_c": sc_course(17, 22, 1, 1500, style="steer"),
    "holes_a": sc_course(1, 8, 0, 1500, style="steer", dive=True, warps=(1, 2, 3, 4, 5)),
    "holes_b": sc_course(9, 16, 1, 1500, style="steer", dive=True, warps=(4, 5, 2, 1)),
    "gameover_continue": sc_gameover,
    "ending_a": sc_ending(1),
    "ending_b": sc_ending(2),
}


def main(argv):
    rom = None
    binary = os.path.join(ROOT, "build", "penguin")
    out = os.path.join(ROOT, "tests", "recordings")
    names = []
    it = iter(argv)
    for a in it:
        if a == "--rom": rom = next(it)
        elif a == "--bin": binary = next(it)
        elif a == "--out": out = next(it)
        elif a == "--list":
            for n, fn in SCENARIOS.items():
                print(n)
            return 0
        else: names.append(a)
    if rom is None:
        roms = [p for p in os.listdir(ROOT) if p.endswith(".rom")]
        if not roms:
            print("no ROM: pass --rom", file=sys.stderr)
            return 2
        rom = os.path.join(ROOT, roms[0])
    for n in names or list(SCENARIOS):
        s = Session(n, rom, binary, seed=sum(map(ord, n)))
        end = SCENARIOS[n](s)
        end = min(int(end), MAXF)
        s.truncate(end)             # drop bot input scheduled past the end
        s.add(end, "space up")      # marks the end of the script (the ctest runs to the last event + 300)
        hdr = [f"auto_{n}: generated by tools/autoplay.py (closed-loop bot + RAM pokes; input timings only, no game data).",
               "Regenerate: python3 -I tools/autoplay.py " + n] + s.notes
        path = os.path.join(out, f"auto_{n}.txt")
        open(path, "w").write(s.text(hdr))
        print(f"{path}: {end} frames, {len(s.ev)} events" + ("; " + "; ".join(s.notes) if s.notes else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
