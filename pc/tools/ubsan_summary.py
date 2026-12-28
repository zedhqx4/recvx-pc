#!/usr/bin/env python3
"""Summarises UBSan reports (ubsan_report.<pid> files, or a log with the same lines).

    python3 pc/tools/ubsan_summary.py ubsan_report.*
    python3 pc/tools/ubsan_summary.py recvx.log --root /home/me/recvx-pc

One row per source location, most-repeated first, with the kind of problem, the values seen and the
caller on the next stack line. Locations are shown relative to --root when the path starts with it.
"""
import argparse
import re
import sys
from collections import OrderedDict

REPORT = re.compile(r'^(?P<loc>[^\s:][^:]*:\d+(?::\d+)?): runtime error: (?P<msg>.*)$')
VALUE = re.compile(r'^(?P<val>\S+(?: \S+)?) is outside the range of representable values of type \'(?P<type>[^\']+)\'')
FRAME = re.compile(r'^\s+#\d+ 0x[0-9a-f]+ in (?P<fn>\S+) (?P<where>\S+)')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('files', nargs='+')
    ap.add_argument('--root', default='', help='path prefix to strip from locations')
    ap.add_argument('--top', type=int, default=0, help='show only the first N rows')
    args = ap.parse_args()

    rows = OrderedDict()
    for name in args.files:
        try:
            lines = open(name, errors='replace').read().splitlines()
        except OSError as e:
            print(f'{name}: {e}', file=sys.stderr)
            continue
        cur = None
        for line in lines:
            m = REPORT.match(line)
            if m:
                loc = m.group('loc')
                if args.root and loc.startswith(args.root):
                    loc = loc[len(args.root):].lstrip('/')
                row = rows.setdefault(loc, {'n': 0, 'kinds': OrderedDict(), 'caller': ''})
                row['n'] += 1
                msg = m.group('msg')
                v = VALUE.match(msg)
                kind = f"-> {v.group('type')}" if v else msg[:70]
                vals = row['kinds'].setdefault(kind, [])
                if v and v.group('val') not in vals and len(vals) < 4:
                    vals.append(v.group('val'))
                cur = row
                continue
            if cur is not None and not cur['caller']:
                f = FRAME.match(line)
                if f:
                    cur['caller'] = f"{f.group('fn')} {f.group('where')}"
                    cur = None
    if not rows:
        print('No UBSan reports found.')
        return
    ordered = sorted(rows.items(), key=lambda kv: -kv[1]['n'])
    if args.top:
        ordered = ordered[:args.top]
    print(f'{len(rows)} locations, {sum(r["n"] for r in rows.values())} reports\n')
    for loc, r in ordered:
        kinds = '; '.join(f"{k}{' (' + ', '.join(v) + ')' if v else ''}" for k, v in r['kinds'].items())
        print(f"{r['n']:6d}  {loc}\n        {kinds}" + (f"\n        in {r['caller']}" if r['caller'] else ''))


if __name__ == '__main__':
    main()
