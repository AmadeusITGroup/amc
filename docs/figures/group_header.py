from figlib import *

fig, ax = new_fig(170, 66)
x0, cw, y0, ch = 13, 9.0, 45, 10
fps = ['91', '4A', '3C', 'D7', 'CC', '86', '63', 'BE', '6C', 'A8', '9A', '77']
for i in range(16):
    text(ax, x0 + i * cw + cw / 2, y0 + ch + 2.2, str(i), fs=6, color=GRAY, ha='center', mono=True)
text(ax, x0 - 1.5, y0 + ch + 2.2, 'byte', fs=6, color=GRAY, ha='right')
cells(ax, x0, y0, fps, cw, ch, fc=BLUE_T, ec=BLUE, fs=8, bold=True)
ctr = ['0', '0', '0', '1', '0', '0', '0', '0']
cells(ax, x0 + 12 * cw, y0, ctr, cw / 2, ch, fc=[AMBER_T] * 3 + [AMBER] + [AMBER_T] * 4, ec=AMBER, fs=8, bold=True,
      color=[TXT] * 3 + [WHITE] + [TXT] * 4)
for i in range(8):
    text(ax, x0 + 12 * cw + i * cw / 2 + cw / 4, y0 - 2.2, 'c%d' % i, fs=5.6, color=AMBER, ha='center', mono=True)
for i in range(12):
    text(ax, x0 + i * cw + cw / 2, y0 - 2.2, 'lane %d' % i, fs=5.6, color=BLUE, ha='center')
for i in range(1, 4):
    line(ax, [(x0 + (12 + i) * cw, y0), (x0 + (12 + i) * cw, y0 + ch)], color=TXT, lw=0.9)
ax.add_patch(Rectangle((x0, y0), 16 * cw, ch, fc='none', ec=TXT, lw=0.9, zorder=6))
line(ax, [(x0 + 12 * cw, y0 - 0.2), (x0 + 12 * cw, y0 + ch + 0.2)], color=TXT, lw=1.2, z=7)
text(ax, x0, y0 - 7.0, '12 fingerprints: one byte per slot, 0 = empty slot', fs=6.8, color=BLUE, bold=True)
text(ax, x0 + 16 * cw, y0 - 7.0, '8 overflow counters: 4 bits per class, saturate at 15', fs=6.8, color=AMBER, bold=True, ha='right')

ym = 14.5
text(ax, x0, ym + 9.8, 'matchFingerprint(0x6C)', fs=7.2, bold=True, mono=True)
text(ax, x0 + 36, ym + 9.8, 'one 16-byte load, one SIMD compare', fs=6.2)
bits = ['0'] * 16
bits[8] = '1'
cells(ax, x0, ym, bits, cw, 6.5, fc=[WHITE] * 8 + [CHERRY] + [WHITE] * 3 + [LGRAY] * 4, ec=[TXT] * 12 + [MGRAY] * 4, fs=7.5,
      color=[GRAY] * 8 + [WHITE] + [GRAY] * 3 + [MGRAY] * 4, bold=[False] * 8 + [True] + [False] * 7)
arrow(ax, (x0 + 8.5 * cw, y0 - 4.2), (x0 + 8.5 * cw, ym + 6.5), color=CHERRY, lw=0.9, ls=(0, (2, 1.5)))
text(ax, x0 + 14 * cw, ym - 2.6, 'counter bytes: masked out', fs=5.8, color=GRAY, ha='center')
text(ax, x0, ym - 2.8, 'bit mask of the matching lanes   →   candidate: lane 8   →   compare the key stored in that slot', fs=6.4)
text(ax, x0, 4.0, 'SSE2 on x86, NEON on ARM (4 mask bits per lane), two 8-byte integer words elsewhere. The same compare with 0 gives the empty lanes.',
     fs=6.0, color=GRAY, italic=True)
save(fig, 'hashmap_group_header')
