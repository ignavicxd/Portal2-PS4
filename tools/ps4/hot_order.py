#!/usr/bin/env python3
"""PS4 fork: link order of the generated functions from a guest profile.

Reads one or more P2_GUEST_PROFILE ".hot" files ("eip count" per line: guest
addresses sampled on every thread, runtime/guest_profile.c) and the symbol
table of a game.so built with -ffunction-sections, maps every sampled address
to the generated function containing it (fn_<guest address>, the largest start
at or below the address), and writes those functions hottest first, one name
per line, for lld's --symbol-ordering-file (build_ps4.py P2_PS4_SYMBOL_ORDER).
Unsampled functions keep the default order after them.

    python3 tools/ps4/hot_order.py GAME.so OUT.txt PROFILE.hot [PROFILE.hot...]
"""
import bisect
import collections
import subprocess
import sys


def functions(game_so):
    """(guest address, size, symbol) of every generated function, sorted by guest address."""
    out = subprocess.run(['llvm-nm-21', '--defined-only', '-S', game_so], capture_output=True, text=True,
                         check=True).stdout
    found = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) != 4 or parts[2] not in 'Tt' or not parts[3].startswith('fn_'):
            continue
        name = parts[3]
        core = name[3:].split('_')[0]   # fn_<hex> or fn_<hex>_guest (native overrides)
        try:
            guest = int(core, 16)
        except ValueError:
            continue
        found.setdefault(guest, []).append((int(parts[1], 16), name))
    table = []
    for guest in sorted(found):
        for size, name in found[guest]:
            table.append((guest, size, name))
    return table


def main(game_so, out, profiles):
    table = functions(game_so)
    starts = [entry[0] for entry in table]
    weight = collections.Counter()
    total = mapped = 0
    for profile in profiles:
        for line in open(profile):
            if line.startswith('#'):
                continue
            eip, count = line.split()
            eip, count = int(eip, 16), int(count)
            total += count
            if eip >= 0xf0000000:   # imports and bridged functions: runtime code, not in game.so
                continue
            i = bisect.bisect_right(starts, eip) - 1
            if i < 0:
                continue
            guest = starts[i]
            for j in range(i, -1, -1):   # every symbol of that guest function (override + _guest)
                if table[j][0] != guest:
                    break
                weight[table[j][2]] += count
            mapped += count
    ordered = [name for name, _ in weight.most_common()]
    size = {entry[2]: entry[1] for entry in table}
    with open(out, 'w') as f:
        f.write('\n'.join(ordered) + '\n')
    acc = 0
    covered = 0
    for k, (name, count) in enumerate(weight.most_common(), 1):
        acc += count
        covered += size[name]
        if k in (100, 500, 1000, 2000, 5000) or k == len(ordered):
            print(f'  top {k}: {100 * acc / max(1, mapped):.1f}% of the translated-code samples, {covered / 2**20:.1f} MiB')
    print(f'{len(ordered)} functions ordered ({mapped} of {total} samples in translated code) -> {out}')


if __name__ == '__main__':
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2], sys.argv[3:])
