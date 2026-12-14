from figlib import *
import example as ex

t = ex.dense()
fig, ax = new_fig(170, 98)
PW_, PH = 82.0, 41.0
FWc, CWc, RHc = 4.3, 1.95, 5.6


def row(x0, y, g, hit=None, ctr=None, ctr_col=AMBER, hit_col=GREEN):
    text(ax, x0 + 1.5, y + RHc / 2, 'group %d' % g, fs=6.0, bold=True)
    for l in range(12):
        b = t.idx.fp[g * 12 + l]
        fc = hit_col if l == hit else (BLUE_T if b else WHITE)
        box(ax, x0 + 13 + l * FWc, y, FWc, RHc, '%02X' % b if b else '', fc=fc, ec=BLUE, lw=0.35, r=0, fs=4.9, mono=True,
            color=WHITE if l == hit else TXT, bold=(l == hit))
    for c in range(8):
        v = t.idx.ctr[g * 8 + c]
        sel = (c == ctr)
        box(ax, x0 + 65.8 + c * CWc, y, CWc, RHc, '%X' % v, fc=ctr_col if sel else AMBER_T, ec=AMBER, lw=0.35, r=0, fs=4.6,
            mono=True, color=WHITE if sel else GRAY, bold=sel)


def panel(x0, y0, call, sub, col, verdict, vcol):
    box(ax, x0, y0, PW_, PH, '', fc=WHITE, ec=col, lw=0.8, r=1.2)
    box(ax, x0, y0 + PH - 6.5, PW_, 6.5, '', fc=col, ec=col, r=1.2)
    text(ax, x0 + 2.5, y0 + PH - 3.3, call, fs=7.6, color=WHITE, bold=True, mono=True)
    text(ax, x0 + PW_ - 2.5, y0 + PH - 3.3, sub, fs=6.6, color=WHITE, ha='right')
    box(ax, x0 + PW_ - 36, y0 + 1.8, 34, 5.4, verdict, fc=vcol, ec=vcol, fs=6.6, color=WHITE, bold=True, r=1.0)


Y1, Y2 = 55.0, 11.0
# A: hit at home
panel(2, Y1, 'find(32)', 'fingerprint 6C · class 4', BLUE, 'HIT · 1 group read', GREEN)
row(2, Y1 + 26.5, 1, hit=8)
text(ax, 4, Y1 + 21.5, '①  one fingerprint matches: lane 8  →  position 8', fs=6.2)
text(ax, 4, Y1 + 17.0, '②  the key stored at position 8 is 32: equal', fs=6.2)
text(ax, 4, Y1 + 12.5, 'The counters are not even looked at.', fs=6.2, color=GRAY, italic=True)
# B: hit past home
panel(86, Y1, 'find(47)', 'fingerprint B3 · class 3', BLUE, 'HIT · 2 groups read', GREEN)
row(86, Y1 + 26.5, 1, ctr=3)
row(86, Y1 + 19.5, 2, hit=0)
text(ax, 88, Y1 + 14.8, '①  group 1: no match, but c3 = 1: a class-3 key went past', fs=6.2)
text(ax, 88, Y1 + 10.4, '②  group 2: lane 0 matches  →  position 12  →  key 47: equal', fs=6.2)
# C: miss at home
panel(2, Y2, 'find(51)', 'fingerprint EE · class 6', GRAY, 'MISS · 1 group read', CHERRY)
row(2, Y2 + 26.5, 1, ctr=6, ctr_col=CHERRY)
text(ax, 4, Y2 + 21.5, '①  group 1: no fingerprint equals EE', fs=6.2)
text(ax, 4, Y2 + 17.0, '②  c6 = 0: no class-6 key is stored beyond this group', fs=6.2)
text(ax, 4, Y2 + 12.5, 'Proven absent without reading any element.', fs=6.2, color=GRAY, italic=True)
# D: miss past home
panel(86, Y2, 'find(89)', 'fingerprint 1B · class 3', GRAY, 'MISS · 2 groups read', CHERRY)
row(86, Y2 + 26.5, 1, ctr=3)
row(86, Y2 + 19.5, 2, ctr=3, ctr_col=CHERRY)
text(ax, 88, Y2 + 14.8, '①  group 1: no match, but c3 = 1  →  must look further', fs=6.2)
text(ax, 88, Y2 + 10.4, '②  group 2: no match and c3 = 0  →  stop', fs=6.2)
text(ax, 2, 6.2, 'A fingerprint may match another key (about 1 chance in 255 per occupied slot): find(737) matches lane 3 (D7), compares the keys,', fs=6.2, color=GRAY)
text(ax, 2, 2.6, 'finds them different, then stops on c7 = 0. Cost: one useless key comparison (and, for a HashMap, one element cache line).', fs=6.2, color=GRAY)
save(fig, 'hashmap_lookups')
