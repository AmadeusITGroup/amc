"""Drawing helpers of the diagrams of docs/hashtables.md (matplotlib, coordinates in millimetres)."""
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
from matplotlib import font_manager as fm
from matplotlib.patches import FancyBboxPatch, Rectangle, FancyArrowPatch, Polygon

import glob
import os

# ---- settings (environment variables, set by make_figures.py) --------------------------------------------------------
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.environ.get('AMC_FIG_OUT', os.path.dirname(HERE))          # output folder (docs/)
FMT = os.environ.get('AMC_FIG_FMT', 'svg')                          # svg, png or pdf
TEXT = os.environ.get('AMC_FIG_TEXT', 'text')                       # SVG only: 'text' = real <text>, 'path' = outlines

# ---- fonts: Carlito (metric-compatible with Calibri) and DejaVu Sans Mono (Menlo has its metrics), with fallbacks ----
_SANS = ['Carlito', 'Calibri', 'Arial', 'DejaVu Sans']
_MONO = ['DejaVu Sans Mono', 'Menlo', 'Consolas', 'Liberation Mono']


def _register_fonts():
    known = {f.name for f in fm.fontManager.ttflist}
    wanted = {'Carlito': 'Carlito-*.ttf', 'DejaVu Sans Mono': 'DejaVuSansMono*.ttf'}
    roots = ['/usr/share/fonts', '/usr/local/share/fonts', os.path.expanduser('~/.fonts'),
             os.path.expanduser('~/.local/share/fonts'), '/Library/Fonts', os.path.expanduser('~/Library/Fonts'),
             os.path.join(HERE, 'fonts')]
    for family, pattern in wanted.items():
        if family in known:
            continue
        for root in roots:
            for path in glob.glob(os.path.join(root, '**', pattern), recursive=True):
                try:
                    fm.fontManager.addfont(path)
                except Exception:
                    pass
    known = {f.name for f in fm.fontManager.ttflist}
    if 'Carlito' not in known and 'Calibri' not in known:
        print('figlib: neither Carlito nor Calibri was found (Ubuntu: package fonts-crosextra-carlito); '
              'another sans-serif font is used, labels may be slightly wider or narrower.')


_register_fonts()
SANS, MONO = 'sans-serif', 'monospace'
plt.rcParams['font.sans-serif'] = _SANS
plt.rcParams['font.monospace'] = _MONO
plt.rcParams['font.family'] = SANS
plt.rcParams['pdf.fonttype'] = 42
plt.rcParams['svg.fonttype'] = 'none' if TEXT == 'text' else 'path'

# Amadeus palette + accents
BLUE, LBLUE, CHERRY = '#005EB8', '#00A9E0', '#CE0058'
BLUE_T, LBLUE_T, CHERRY_T = '#D9E7F5', '#DDF3FB', '#FBE1EC'
AMBER, AMBER_T = '#E08A00', '#FCEFD2'
GREEN, GREEN_T = '#2E8540', '#DFF1E3'
TXT, GRAY, MGRAY, LGRAY, WHITE = '#1F2933', '#6B7785', '#C5CCD4', '#EEF1F4', '#FFFFFF'


def new_fig(w=170.0, h=80.0, bottom=0.0, right=0.0):
    """Canvas of w x h mm; 'bottom' and 'right' add a margin below y = 0 and beyond x = w."""
    fig = plt.figure(figsize=((w + right) / 25.4, (h + bottom) / 25.4), dpi=300)
    ax = fig.add_axes([0, 0, 1, 1])
    ax.set_xlim(0, w + right)
    ax.set_ylim(-bottom, h)
    ax.axis('off')
    return fig, ax


def text(ax, x, y, s, fs=8.0, color=TXT, ha='left', va='center', bold=False, mono=False, italic=False, rot=0, z=5,
         ls=1.15):
    if va == 'center' and '\n' not in s and rot == 0:
        va = 'center_baseline'
    return ax.text(x, y, s, fontsize=fs, color=color, ha=ha, va=va, rotation=rot, zorder=z, linespacing=ls,
                   fontfamily=MONO if mono else SANS, fontweight='bold' if bold else 'normal',
                   fontstyle='italic' if italic else 'normal')


def box(ax, x, y, w, h, s='', fc=WHITE, ec=TXT, lw=0.6, fs=8.0, color=TXT, bold=False, mono=False, r=1.0,
        ha='center', va='center', pad=1.5, z=2, ls='-', italic=False, tls=1.15):
    style = 'round,pad=0,rounding_size=%.2f' % r if r > 0 else 'square,pad=0'
    ax.add_patch(FancyBboxPatch((x, y), w, h, boxstyle=style, fc=fc, ec=ec, lw=lw, zorder=z, linestyle=ls))
    if s:
        tx = x + w / 2 if ha == 'center' else (x + pad if ha == 'left' else x + w - pad)
        ty = y + h / 2 if va == 'center' else (y + h - pad if va == 'top' else y + pad)
        text(ax, tx, ty, s, fs=fs, color=color, ha=ha, va=va, bold=bold, mono=mono, italic=italic, z=z + 1, ls=tls)


def cells(ax, x, y, labels, cw, ch, fc=WHITE, ec=TXT, lw=0.5, fs=6.5, color=TXT, mono=True, bold=False, z=2):
    """Row of square-cornered cells. fc / color / ec may be lists (one per cell)."""
    for i, lab in enumerate(labels):
        f = fc[i] if isinstance(fc, (list, tuple)) else fc
        c = color[i] if isinstance(color, (list, tuple)) else color
        e = ec[i] if isinstance(ec, (list, tuple)) else ec
        b = bold[i] if isinstance(bold, (list, tuple)) else bold
        ax.add_patch(Rectangle((x + i * cw, y), cw, ch, fc=f, ec=e, lw=lw, zorder=z))
        if lab != '':
            text(ax, x + i * cw + cw / 2, y + ch / 2, str(lab), fs=fs, color=c, ha='center', mono=mono, bold=b, z=z + 1)


def arrow(ax, p1, p2, color=TXT, lw=0.9, rad=0.0, style='-|>', ls='-', ms=7, z=6, shrinkA=0, shrinkB=0):
    ax.add_patch(FancyArrowPatch(p1, p2, arrowstyle=style, mutation_scale=ms, color=color, lw=lw, zorder=z,
                                 connectionstyle='arc3,rad=%.3f' % rad, shrinkA=shrinkA, shrinkB=shrinkB,
                                 linestyle=ls, joinstyle='miter', capstyle='butt'))


def line(ax, pts, color=TXT, lw=0.7, ls='-', z=4):
    xs, ys = zip(*pts)
    ax.plot(xs, ys, color=color, lw=lw, linestyle=ls, zorder=z, solid_capstyle='butt')


def dim(ax, x1, x2, y, s, color=GRAY, fs=6.5, tick=1.0, above=True, mono=False):
    """Horizontal dimension line with end ticks and a centred label."""
    line(ax, [(x1, y), (x2, y)], color=color, lw=0.5)
    line(ax, [(x1, y - tick), (x1, y + tick)], color=color, lw=0.5)
    line(ax, [(x2, y - tick), (x2, y + tick)], color=color, lw=0.5)
    text(ax, (x1 + x2) / 2, y + (1.8 if above else -1.8), s, fs=fs, color=color, ha='center', mono=mono)


def badge(ax, x, y, s, fc=CHERRY, color=WHITE, r=2.2, fs=7.0):
    """Numbered step marker."""
    ax.add_patch(plt.Circle((x, y), r, fc=fc, ec='none', zorder=8))
    text(ax, x, y - 0.05, s, fs=fs, color=color, ha='center', bold=True, z=9)


def takeaway(ax, x, y, w, h, s, fs=7.5):
    """'Key point' box (cherry rule on the left)."""
    box(ax, x, y, w, h, '', fc=CHERRY_T, ec='none', r=0.6, z=1)
    ax.add_patch(Rectangle((x, y), 1.1, h, fc=CHERRY, ec='none', zorder=2))
    text(ax, x + 3.0, y + h / 2, s, fs=fs, color=TXT, ha='left', z=3)


def save(fig, name):
    """Writes OUT/name.FMT. The output is reproducible (no date, stable identifiers): it can be committed and compared."""
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, '%s.%s' % (name, FMT))
    meta = {}
    if FMT == 'svg':
        plt.rcParams['svg.hashsalt'] = name          # identifiers depend on the figure only: unique across figures
        meta = {'Date': None}
    elif FMT == 'pdf':
        meta = {'CreationDate': None}
    fig.savefig(path, dpi=300, metadata=meta)
    plt.close(fig)
    return path
