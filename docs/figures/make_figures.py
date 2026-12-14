#!/usr/bin/env python3
"""Draws the diagrams of the hash tables in docs/hashtables.md and docs/containers.md (docs/hashmap_*.svg).

    python3 docs/figures/make_figures.py                  all the figures, SVG with real <text> elements, into docs/
    python3 docs/figures/make_figures.py lookups          one figure (storages, group_header, lookups, erasures)
    python3 docs/figures/make_figures.py --text path      SVG with the text converted to outlines (same rendering everywhere)
    python3 docs/figures/make_figures.py --fmt png        PNG at 300 dpi (also: pdf)
    python3 docs/figures/make_figures.py --out DIR        another output directory

Needs matplotlib (the stored figures come from matplotlib 3.11.2). The output is reproducible (no date, stable
identifiers): a regenerated figure only differs when its drawing differs.

The labels which quote the code (names, sizes, constants) are strings of the scripts: update them with the code. The
worked examples (lookups, erasures) are computed by amc_model.py, a transcription in Python of the hash function, the
salts, the groups and the dense and flat storages of hashtable.hpp and hashtabledetails.hpp (it does not model the salts
given to the sources of merges): when one of them changes, change the model, then regenerate.

The labels ask for Carlito or Calibri (same metrics), then Arial, and DejaVu Sans Mono, Menlo or Consolas for the code:
the layout leaves room for the wider Arial of the machines which have neither Carlito nor Calibri.
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
FIGURES = ('storages', 'group_header', 'lookups', 'erasures')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('figures', nargs='*', metavar='FIGURE', help='figures to draw (default: all): ' + ', '.join(FIGURES))
    ap.add_argument('--fmt', default='svg', choices=('svg', 'png', 'pdf'))
    ap.add_argument('--text', default='text', choices=('text', 'path'),
                    help='SVG only. text: real <text> elements (small, editable, rendered with the fonts of the viewer); '
                         'path: outlines (larger, identical everywhere)')
    ap.add_argument('--out', default=os.path.dirname(HERE), help='output directory (default: docs/)')
    a = ap.parse_args()
    unknown = [f for f in a.figures if f not in FIGURES]
    if unknown:
        ap.error('unknown figure(s): %s' % ', '.join(unknown))
    env = dict(os.environ, AMC_FIG_OUT=os.path.abspath(a.out), AMC_FIG_FMT=a.fmt, AMC_FIG_TEXT=a.text,
               PYTHONDONTWRITEBYTECODE='1')
    failed = []
    for name in a.figures or FIGURES:
        r = subprocess.run([sys.executable, os.path.join(HERE, name + '.py')], cwd=HERE, env=env,
                           stdout=subprocess.DEVNULL)
        print('%-14s %s' % (name, 'ok' if r.returncode == 0 else 'FAILED'))
        if r.returncode:
            failed.append(name)
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
