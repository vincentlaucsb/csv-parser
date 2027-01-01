"""Summarize equal-work pairs. Pair zero warms both executables."""
import csv
from collections import defaultdict
import json
from pathlib import Path
from statistics import median
import sys


def summarize(path, *, skip_short=False):
    pairs = defaultdict(lambda: defaultdict(dict))
    with open(path, newline='') as source:
        for row in csv.DictReader(source):
            if int(row['pair']):
                case = '/'.join(row[key] for key in ['backend', 'file', 'case', 'workers'])
                pairs[case][int(row['pair'])][row['build']] = int(row['bytes']) / int(row['ns'])
    for key, data in pairs.items():
        if skip_short and len(data) < 7:
            continue
        assert len(data) >= 7
        changes = [100 * (v['after'] / v['before'] - 1) for v in data.values()]
        yield key, [median(v[side] for v in data.values()) for side in ('before', 'after')] + [
            median(changes), min(changes), max(changes), median(changes[::2]), median(changes[1::2])]


def archive(paths):
    """Keep each case on one line with all original, ordered samples."""
    report = {}
    for path in paths:
        cases = {}
        with open(path, newline='') as source:
            for row in csv.DictReader(source):
                key = '/'.join(row[name] for name in ('backend', 'file', 'case', 'workers'))
                checks = {name: row[name] for name in ('bytes', 'sha256', 'rows', 'fields', 'checksum')}
                case = cases.setdefault(key, dict(checks, samples=[]))
                assert all(case[k] == v for k, v in checks.items())
                case['samples'].append([int(row['pair']), row['build'], int(row['ns']), int(row['chunks'])])
        for key, case in cases.items():
            report[Path(path).stem + '/' + key] = case
        # Keep exploratory samples without reporting underpowered comparisons.
        for key, values in summarize(path, skip_short=True):
            report[Path(path).stem + '/' + key]['rates_and_changes'] = [round(v, 4) for v in values]
    print('{')
    print(',\n'.join('  ' + json.dumps(key) + ': ' + json.dumps(case, separators=(',', ':'))
                      for key, case in report.items()))
    print('}')


if __name__ == '__main__':
    if sys.argv[1] == '--archive':
        archive(sys.argv[2:])
        sys.exit()
    results = dict(summarize(sys.argv[1]))
    if '--rerun' in sys.argv:
        print(','.join(k for k, v in results.items() if v[2] < 0))
    else:
        output = csv.writer(sys.stdout, lineterminator='\n')
        output.writerow(['case', 'before_GBps', 'after_GBps', 'change_pct', 'min', 'max', 'AB', 'BA'])
        for key, values in results.items():
            output.writerow([key, *(f'{v:.3f}' for v in values)])
