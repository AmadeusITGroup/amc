from statefig import *
import example as ex

t = ex.dense()
t.erase_key(17)
t.erase_key(92)
t.check()
fig, ax = new_fig(170, 92)
text(ax, 2, 89.5, 'AFTER  erase(17)  AND  erase(92)', fs=7.5, bold=True, color=CHERRY)
text(ax, 55, 89.5, 'changed bytes in pink; nothing else was written, no element moved', fs=6.6, color=GRAY)
text(ax, XP + 12 * PW, 24.2, 'pale positions 4 and 12: stale values, never rewritten (their lanes are empty)', fs=5.8, color=GRAY, ha='right', italic=True)
hl = {('fp', 1, 4): CHERRY_T, ('ctr', 1, 3): CHERRY_T, ('fp', 2, 0): CHERRY_T,
      ('elem', 4): CHERRY_T, ('alive', 4): CHERRY_T, ('elem', 12): CHERRY_T, ('alive', 12): CHERRY_T, ('alive', 13): CHERRY_T}
Y = 87.5
yb, yt = draw_dense(ax, t, Y, hl=hl, stale={(1, 4): 4, (2, 0): 12})
ye = yt - 7.0
badge(ax, XF + 4 * FW + FW, dense_row_y(Y, 1) + RH, '1', r=1.5, fs=5.6)
badge(ax, XF + 4 * EW + EW, ye + 7.0, '2', r=1.5, fs=5.6)
badge(ax, XF + FW, dense_row_y(Y, 2) + RH, '3', r=1.5, fs=5.6)
badge(ax, XC + 3 * CW + CW, dense_row_y(Y, 1) + RH, '3', r=1.5, fs=5.6)
badge(ax, XF + 12 * EW + EW, ye + 7.0, '4', r=1.5, fs=5.6)
lines = [('1', 'erase(17): found at home (group 1, lane 4). Its fingerprint byte is cleared; no counter changes.'),
         ('2', 'Position 4 becomes a hole: occupancy byte 0; the dead slot stores the link to the next hole; _freeHead = 4.'),
         ('3', 'erase(92): found in group 2, one group after its home. Fingerprint cleared, and c3 of group 1 goes back to 0.'),
         ('4', 'Position 12 was the last used one: no hole is left, the end marker simply moves back (_end 13 → 12).')]
for i, (b, s) in enumerate(lines):
    y = 20.5 - i * 4.4
    badge(ax, 3.6, y, b, r=1.5, fs=5.6)
    text(ax, 7.0, y, s, fs=6.4)
text(ax, 2, 2.6, 'Next insert(57): home group 1, first empty lane 4; the element is built in the hole at position 4, so it iterates between 14 and 22.',
     fs=6.4, color=BLUE, bold=True)
save(fig, 'hashmap_erasures')
