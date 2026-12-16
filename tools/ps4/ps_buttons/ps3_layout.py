# Rewrites a Portal 2 .res so the PC build shows the PS3 controller layout:
#  - "key" "v" [$PS3] / [!$PS3] pairs     -> the $PS3 value, unconditional
#  - "key" "v" [!$GAMECONSOLE]            -> the value of the same key under
#    [$PS3 && $GAMECONSOLEHIDEF] (or [$PS3 && !$INPUTSWAPAB && $GAMECONSOLEHIDEF])
#    in the same block, when there is one
# Everything else is kept byte for byte.
import re, sys
src, dst = sys.argv[1], sys.argv[2]
lines = open(src, encoding='utf-8-sig', newline='').read().split('\n')
rx = re.compile(r'^(\s*)"([^"]+)"(\s+)"([^"]*)"(\s*)\[([^\]]+)\](.*)$')
PS3_HIDEF = ('$PS3 && $GAMECONSOLEHIDEF', '$PS3 && !$INPUTSWAPAB && $GAMECONSOLEHIDEF')
# split into blocks at braces (keys are per innermost block)
blocks, stack, cur = {}, [], 0
owner = []
nb = 0
for i, l in enumerate(lines):
    s = l.strip()
    if s.startswith('{'): nb += 1; stack.append(cur); cur = nb
    owner.append(cur)
    if s.startswith('}'): cur = stack.pop() if stack else 0
vals = {}
for i, l in enumerate(lines):
    m = rx.match(l)
    if m: vals.setdefault((owner[i], m.group(2).lower(), m.group(6).strip()), m.group(4))
out, changed = [], 0
for i, l in enumerate(lines):
    m = rx.match(l)
    if not m: out.append(l); continue
    ind, key, sp, val, sp2, cond, rest = m.groups(); cond = cond.strip(); k = (owner[i], key.lower())
    if cond == '!$PS3' and (k + ('$PS3',)) in vals:
        changed += 1; continue                                   # drop the non-PS3 variant
    if cond == '$PS3':
        out.append('%s"%s"%s"%s"%s' % (ind, key, sp, val, rest.rstrip('\r') + ('\r' if l.endswith('\r') else ''))); changed += 1; continue
    if cond == '!$GAMECONSOLE':
        for c in PS3_HIDEF:
            if (k + (c,)) in vals:
                nv = vals[k + (c,)]
                if nv != val: changed += 1
                l = '%s"%s"%s"%s"%s[%s]%s' % (ind, key, sp, nv, sp2, m.group(6), rest); break
    out.append(l)
open(dst, 'w', encoding='utf-8', newline='').write('\n'.join(out))
print(dst, 'changed', changed)
