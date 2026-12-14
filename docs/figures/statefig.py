"""Draws the state of a table of the model: dense (index + element array) and flat (headers + rows of slots)."""
from figlib import *
import amc_model as m

DARK = (CHERRY, BLUE, AMBER, LBLUE, GREEN, GRAY)
XF, FW, CW, PW, RH, PITCH = 15.0, 5.7, 2.9, 4.9, 6.0, 7.0
XC = XF + 12 * FW + 1.6
XP = XC + 8 * CW + 1.6
EW = 9.4


def _tc(fc):
    return WHITE if fc in DARK else TXT


def dense_row_y(y, g):
    return y - 6.0 - RH - g * PITCH


def draw_dense(ax, t, y, hl=None, links=(), elem_note=True, stale=None):
    """y: top of the drawing. Returns (y of the bottom, y of the top of the element cells)."""
    hl = hl or {}
    n = t.idx.n
    text(ax, XF + 6 * FW, y - 2.6, 'fingerprints  (lanes 0 … 11)', fs=6.2, color=BLUE, ha='center', bold=True)
    text(ax, XC + 4 * CW, y - 2.6, 'counters c0 … c7', fs=6.2, color=AMBER, ha='center', bold=True)
    text(ax, XP + 6 * PW, y - 2.6, 'positions  (lanes 0 … 11)', fs=6.2, color=GRAY, ha='center', bold=True)
    for g in range(n):
        yy = dense_row_y(y, g)
        full = t.idx.fulls(g)
        text(ax, 2.0, yy + RH / 2, 'group %d' % g, fs=6.4, bold=bool(full), color=TXT if full else GRAY)
        for l in range(12):
            b = t.idx.fp[g * 12 + l]
            fc = hl.get(('fp', g, l), BLUE_T if b else WHITE)
            box(ax, XF + l * FW, yy, FW, RH, '%02X' % b if b else '', fc=fc, ec=BLUE, lw=0.4, r=0, fs=5.6, mono=True,
                color=_tc(fc), bold=fc in DARK)
        for c in range(8):
            v = t.idx.ctr[g * 8 + c]
            fc = hl.get(('ctr', g, c), AMBER if v else AMBER_T)
            box(ax, XC + c * CW, yy, CW, RH, '%X' % v, fc=fc, ec=AMBER, lw=0.4, r=0, fs=5.4, mono=True, color=_tc(fc),
                bold=bool(v) or fc in DARK)
        for l in range(12):
            b = t.idx.fp[g * 12 + l]
            fc = hl.get(('pos', g, l), LGRAY if b else WHITE)
            if stale and (g, l) in stale:
                # position left in the bucket by an erasure: not rewritten, ignored since the fingerprint is 0
                box(ax, XP + l * PW, yy, PW, RH, str(stale[(g, l)]), fc=WHITE, ec=GRAY, lw=0.4, r=0, fs=5.4, mono=True,
                    color=MGRAY)
                continue
            box(ax, XP + l * PW, yy, PW, RH, str(t.pos_of[g * 12 + l]) if b else '', fc=fc, ec=GRAY, lw=0.4, r=0, fs=5.4,
                mono=True, color=_tc(fc), bold=fc in DARK)
    ye = dense_row_y(y, n - 1) - 15.5            # bottom of the element cells
    EH = 7.0
    for p in range(t.cap):
        a = t.alive[p]
        used = p < t.end
        key = t.slots[p]
        fc = hl.get(('elem', p), LBLUE_T if a == m.ALIVE else (LGRAY if used else WHITE))
        lab = str(key) if a == m.ALIVE else ('hole' if used else '')
        box(ax, XF + p * EW, ye, EW, EH, lab, fc=fc, ec=LBLUE if a == m.ALIVE else MGRAY, lw=0.5, r=0, fs=6.4,
            mono=(a == m.ALIVE), color=_tc(fc) if a == m.ALIVE else GRAY, bold=fc in DARK,
            ls='-' if used else (0, (2, 1.5)))
        text(ax, XF + p * EW + EW / 2, ye + EH + 1.7, str(p), fs=5.4, color=GRAY, ha='center', mono=True)
    for p in range(t.cap + 1):
        a = t.alive[p]
        fc = hl.get(('alive', p), AMBER_T if a else WHITE)
        if p < t.cap:
            box(ax, XF + p * EW, ye - 4.4, EW, 4.0, str(a), fc=fc, ec=AMBER, lw=0.4, r=0, fs=5.8, mono=True, color=_tc(fc),
                bold=fc in DARK)
    text(ax, 2.0, ye + EH / 2, 'elements', fs=6.4, bold=True, color=LBLUE)
    text(ax, 2.0, ye - 2.4, 'occupancy', fs=6.0, color=AMBER)
    text(ax, XF - 0.2, ye + EH + 1.7, 'position', fs=5.4, color=GRAY, ha='right')
    if elem_note:
        fh = 'none' if t.free_head == m.NONE32 else str(t.free_head)
        text(ax, XF, ye - 7.6, '_size = %d     _end = %d  (byte 2 marks it)     first = %d     _freeHead = %s     capacity = %d'
             % (t.size, t.end, t.first, fh, t.cap), fs=6.2, mono=True, color=TXT)
    for g, l, col in links:
        p = t.pos_of[g * 12 + l]
        arrow(ax, (XP + l * PW + PW / 2, dense_row_y(y, g)), (XF + p * EW + EW / 2, ye + EH + 3.2), color=col, lw=0.9,
              rad=0.0)
    return ye - 9.5, ye + EH


XL, LW, HH, SH = 22.0, 9.4, 6.0, 8.0
XK = XL + 12 * LW + 2.7
KW = 3.4
GP = 23.0


def flat_y(y, g):
    """(y of the header strip, y of the row of slots) of group g."""
    yh = y - 6.0 - HH - g * GP
    return yh, yh - 1.0 - SH


def draw_flat(ax, t, y, hl=None, blocks=True):
    hl = hl or {}
    n = t.idx.n
    text(ax, XL + 6 * LW, y - 2.6, 'lanes 0 … 11', fs=6.2, color=BLUE, ha='center', bold=True)
    text(ax, XK + 4 * KW, y - 2.6, 'counters c0 … c7', fs=6.2, color=AMBER, ha='center', bold=True)
    for g in range(n):
        yh, ys = flat_y(y, g)
        text(ax, 2.0, yh + HH / 2, 'header %d' % g, fs=6.4, bold=True)
        text(ax, 2.0, ys + SH / 2, 'row %d' % g, fs=6.4, bold=True, color=LBLUE)
        for l in range(12):
            b = t.idx.fp[g * 12 + l]
            fc = hl.get(('fp', g, l), BLUE_T if b else WHITE)
            box(ax, XL + l * LW, yh, LW, HH, '%02X' % b if b else '', fc=fc, ec=BLUE, lw=0.4, r=0, fs=6.0, mono=True,
                color=_tc(fc), bold=fc in DARK)
            k = t.slots[g * 12 + l]
            fc = hl.get(('slot', g, l), LBLUE_T if b else WHITE)
            box(ax, XL + l * LW, ys, LW, SH, str(k) if b else '', fc=fc, ec=LBLUE if b else MGRAY, lw=0.5, r=0, fs=6.6,
                mono=True, color=_tc(fc), bold=fc in DARK)
        for c in range(8):
            v = t.idx.ctr[g * 8 + c]
            fc = hl.get(('ctr', g, c), AMBER if v else AMBER_T)
            box(ax, XK + c * KW, yh, KW, HH, '%X' % v, fc=fc, ec=AMBER, lw=0.4, r=0, fs=5.6, mono=True, color=_tc(fc),
                bold=bool(v) or fc in DARK)
        if blocks:
            for b in (4, 8):
                line(ax, [(XL + b * LW, ys - 0.4), (XL + b * LW, yh + HH + 0.4)], color=TXT, lw=1.1, z=6)
            for b in range(3):
                text(ax, XL + (b * 4 + 2) * LW, ys - 2.2, 'block %d' % b, fs=5.8, color=GRAY, ha='center')
    return flat_y(y, n - 1)[1] - 4.5
