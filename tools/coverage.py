#!/usr/bin/env python3
"""Merge native block-label coverage files written by `penguin --headless --coverage-out FILE`.

usage: python3 -I tools/coverage.py [--missing] FILE_OR_DIR...
Prints executed/total labels overall and per ROM bank. With --missing the unexecuted labels are listed as `bank pc`.
Files are the "# labels N" / "# bank B total N" / "E <bank> <pc>" format; directories are searched for *.cov.
"""
import sys, glob, os

def main(argv):
    show_missing = "--missing" in argv
    paths = []
    for a in argv:
        if a.startswith("--"):
            continue
        paths += sorted(glob.glob(os.path.join(a, "*.cov"))) if os.path.isdir(a) else [a]
    if not paths:
        print(__doc__)
        return 2
    totals, hit, allm = {}, set(), set()
    for p in paths:
        with open(p) as f:
            for line in f:
                w = line.split()
                if line.startswith("# bank") and len(w) >= 5:
                    totals[int(w[2])] = int(w[4])
                elif w and w[0] == "E" and len(w) == 3:
                    hit.add((int(w[1], 16), int(w[2], 16)))
                elif w and w[0] == "M" and len(w) == 3:
                    allm.add((int(w[1], 16), int(w[2], 16)))
    total = sum(totals.values())
    print(f"files merged: {len(paths)}")
    print(f"executed labels: {len(hit)} of {total} ({100.0 * len(hit) / total:.1f}%)" if total else f"executed labels: {len(hit)}")
    print("bank  executed  total      %")
    for b in sorted(totals):
        n = sum(1 for x in hit if x[0] == b)
        print(f"{b:4d}  {n:8d}  {totals[b]:5d}  {100.0 * n / totals[b]:5.1f}")
    if show_missing:
        miss = sorted(allm - hit)
        if not miss and total > len(hit):
            print("(coverage files have no M lines: rebuild penguin to list missing labels)")
        for b, pc in miss:
            print(f"{b:X} {pc:04X}")
    return 0

if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
