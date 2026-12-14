from figlib import *

fig, ax = new_fig(170, 106)

# ------------------------------------------------------------------ left: dense
X0, W = 2, 81
box(ax, X0, 2, W, 102, '', fc=WHITE, ec=BLUE, lw=0.9, r=1.5)
box(ax, X0, 96, W, 8, 'HashMap: dense storage', fc=BLUE, ec=BLUE, fs=9, color=WHITE, bold=True, r=1.5)

box(ax, X0 + 4, 82, 30, 10, '', fc=LGRAY, ec=GRAY, r=0.8)
text(ax, X0 + 19, 89.3, 'HashMap object', fs=7.2, ha='center', bold=True)
text(ax, X0 + 19, 85.3, '48 bytes', fs=6.8, ha='center', color=GRAY)
box(ax, X0 + 38, 87.6, 18, 4.4, 'pSlots', fc=WHITE, ec=GRAY, fs=6.5, mono=True, r=0.5)
box(ax, X0 + 38, 82, 18, 4.4, '_pGroups', fc=WHITE, ec=GRAY, fs=6.5, mono=True, r=0.5)
line(ax, [(X0 + 34, 89.8), (X0 + 38, 89.8)], color=GRAY)
line(ax, [(X0 + 34, 84.2), (X0 + 38, 84.2)], color=GRAY)

text(ax, X0 + 4, 75.6, 'INDEX', fs=7.5, bold=True, color=BLUE)
text(ax, X0 + 15.5, 75.6, '2^k buckets of 64 bytes (1 cache line each)', fs=6.6, color=GRAY)
bx, by, bw, bh = X0 + 4, 65.5, 17.5, 7
for i, lab in enumerate(['bucket 0', 'bucket 1', 'bucket 2', 'bucket 3']):
    box(ax, bx + i * bw, by, bw, bh, lab, fc=BLUE_T if i != 1 else BLUE, ec=BLUE, fs=6.8, r=0,
        color=TXT if i != 1 else WHITE, bold=(i == 1))
arrow(ax, (X0 + 56, 84.2), (bx + 3.6 * bw, by + bh), color=BLUE, rad=-0.30, lw=1.0)
line(ax, [(bx + bw, by), (X0 + 4, 58.5)], color=BLUE, lw=0.5, ls=(0, (3, 2)))
line(ax, [(bx + 2 * bw, by), (X0 + 4 + 70, 58.5)], color=BLUE, lw=0.5, ls=(0, (3, 2)))
box(ax, X0 + 4, 49.5, 26, 9, '', fc=BLUE_T, ec=BLUE, r=0)
text(ax, X0 + 17, 56.0, 'group header', fs=6.8, ha='center', bold=True)
text(ax, X0 + 17, 52.2, '12 fingerprints + counters', fs=5.6, ha='center')
box(ax, X0 + 30, 49.5, 44, 9, '', fc=WHITE, ec=BLUE, r=0)
text(ax, X0 + 52, 56.0, '12 positions', fs=6.8, ha='center', bold=True)
text(ax, X0 + 52, 52.2, 'one 32-bit position per slot', fs=6.0, ha='center')
dim(ax, X0 + 4, X0 + 30, 46.8, '16 bytes', above=False)
dim(ax, X0 + 30, X0 + 74, 46.8, '48 bytes', above=False)

text(ax, X0 + 4, 37.0, 'ELEMENTS', fs=7.5, bold=True, color=LBLUE)
text(ax, X0 + 20.5, 37.0, 'in allocation order', fs=6.6, color=GRAY)
ex, ey, ew, eh = X0 + 4, 25.5, 8.75, 8
labs = ['e0', 'e1', 'e2', 'hole', 'e4', 'e5', 'free', 'free']
for i, lab in enumerate(labs):
    fc = LBLUE_T if lab.startswith('e') else (LGRAY if lab == 'hole' else WHITE)
    box(ax, ex + i * ew, ey, ew, eh, lab, fc=fc, ec=LBLUE if lab.startswith('e') else MGRAY, fs=6.5, r=0,
        color=TXT if lab.startswith('e') else GRAY, ls='-' if lab != 'free' else (0, (2, 1.5)))
for i, v in enumerate(['1', '1', '1', '0', '1', '1', '2', '0']):
    box(ax, ex + i * ew, ey - 4.6, ew, 4.2, v, fc=AMBER_T if v != '0' else WHITE, ec=AMBER, fs=6.3, mono=True, r=0, lw=0.4)
text(ax, ex, ey - 7.6, 'occupancy bytes: 1 = element, 0 = hole or unused, 2 = end of the used positions', fs=5.6, color=GRAY)
# pSlots -> elements (right lane)
arrow(ax, (X0 + 56, 89.8), (X0 + 78.3, 70), color=LBLUE, rad=-0.42, lw=1.0, style='-')
line(ax, [(X0 + 78.3, 70.2), (X0 + 78.3, 29.5)], color=LBLUE, lw=1.0)
arrow(ax, (X0 + 78.3, 29.5), (ex + 8 * ew, 29.5), color=LBLUE, lw=1.0)
# position -> element
arrow(ax, (X0 + 46.5, 49.5), (ex + 4.5 * ew, ey + eh), color=CHERRY, lw=1.0)
text(ax, X0 + 47.5, 40.4, 'position 4', fs=6.6, color=CHERRY, bold=True)
takeaway(ax, X0 + 3, 4.5, W - 6, 11, 'Hit = 1 index line, then 1 element line (dependent).\nGrowing the index never moves an element.', fs=7.0)

# ------------------------------------------------------------------ right: flat
X1 = 87
box(ax, X1, 2, W, 102, '', fc=WHITE, ec=LBLUE, lw=0.9, r=1.5)
box(ax, X1, 96, W, 8, 'FlatHashMap: flat storage', fc=LBLUE, ec=LBLUE, fs=9, color=WHITE, bold=True, r=1.5)
box(ax, X1 + 4, 82, 30, 10, '', fc=LGRAY, ec=GRAY, r=0.8)
text(ax, X1 + 19, 89.3, 'FlatHashMap object', fs=7.2, ha='center', bold=True)
text(ax, X1 + 19, 85.3, '32 bytes', fs=6.8, ha='center', color=GRAY)
box(ax, X1 + 38, 87.6, 18, 4.4, 'pSlots', fc=WHITE, ec=GRAY, fs=6.5, mono=True, r=0.5)
box(ax, X1 + 38, 82, 18, 4.4, '_pGroups', fc=WHITE, ec=GRAY, fs=6.5, mono=True, r=0.5)
line(ax, [(X1 + 34, 89.8), (X1 + 38, 89.8)], color=GRAY)
line(ax, [(X1 + 34, 84.2), (X1 + 38, 84.2)], color=GRAY)

text(ax, X1 + 4, 75.6, 'ONE ALLOCATION', fs=7.5, bold=True, color=LBLUE)
text(ax, X1 + 29.5, 75.6, 'headers, then rows of slots', fs=6.6, color=GRAY)
hx, hy, hw, hh = X1 + 4, 65.5, 14.0, 7
for i, lab in enumerate(['header 0', 'header 1', 'header 2', 'header 3', 'sentinel']):
    sel = (i == 0)
    box(ax, hx + i * hw, hy, hw, hh, lab, fc=(BLUE if sel else BLUE_T) if i < 4 else LGRAY, ec=BLUE if i < 4 else GRAY,
        fs=6.4, r=0, color=WHITE if sel else (TXT if i < 4 else GRAY), bold=sel)
dim(ax, hx + 3 * hw, hx + 4 * hw, 63.2, '16 bytes', above=False)
arrow(ax, (X1 + 56, 84.2), (hx + 4.6 * hw, hy + hh), color=BLUE, rad=-0.30, lw=1.0)

rx, rw, rh = X1 + 14, 60, 7
for i in range(4):
    y = 48 - i * 8.2
    sel = (i == 0)
    text(ax, X1 + 4, y + rh / 2, 'row %d' % i, fs=6.6, color=TXT if sel else GRAY, bold=sel)
    for j in range(12):
        box(ax, rx + j * rw / 12, y, rw / 12, rh, str(j) if sel else '', fc=LBLUE_T, ec=LBLUE, r=0, lw=0.8 if sel else 0.4,
            fs=5.6, color=GRAY, mono=True)
text(ax, rx, 19.6, '12 element slots per row (lanes 0 … 11)', fs=6.0, color=GRAY)
arrow(ax, (X1 + 56, 89.8), (X1 + 78.3, 70), color=LBLUE, rad=-0.42, lw=1.0, style='-')
line(ax, [(X1 + 78.3, 70.2), (X1 + 78.3, 51.5)], color=LBLUE, lw=1.0)
arrow(ax, (X1 + 78.3, 51.5), (rx + rw, 51.5), color=LBLUE, lw=1.0)
# header 0 <-> row 0
line(ax, [(hx + 0.5 * hw, hy), (hx + 0.5 * hw, 59.0), (rx + 2.5 * rw / 12, 59.0)], color=CHERRY, lw=1.0)
arrow(ax, (rx + 2.5 * rw / 12, 59.0), (rx + 2.5 * rw / 12, 48 + rh), color=CHERRY, lw=1.0)
text(ax, rx + 4.2 * rw / 12, 58.6, 'lane i of header g  =  slot i of row g', fs=6.6, color=CHERRY, bold=True)
text(ax, rx, 16.4, 'No stored position: the lane of an element is its place in memory.', fs=6.0, color=GRAY)
takeaway(ax, X1 + 3, 4.5, W - 6, 11, 'Hit = header line + slot line (asked for together\nin large tables). A rehash moves every element.', fs=7.0)
save(fig, 'hashmap_storages')
