"""Run from the repository root. Keep the before executables across builds."""
import argparse
import csv
import hashlib
from pathlib import Path
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument('output')
parser.add_argument('--pairs', type=int, default=0)
parser.add_argument('--candidate', default='after')
parser.add_argument('--only', default='')
args = parser.parse_args()


def fixtures():
    for name, count, sep in [('short', 500000, ','), ('quoted', 500000, ','),
                             ('wide', 45000, '\t'), ('small', 128, ',')]:
        path = Path('build', name + '.csv')
        with path.open('wb') as out:
            out.write(sep.join(['id', 'skip', 'text']).encode())
            for i in range(count):
                value = str(i + 3) if name == 'short' else f'"a{sep}{i % 77}""s"'
                if name == 'wide':
                    value = '"line\n' + 'z' * 260 + value[1:]
                out.write(('\r\n' + sep.join([str(i), str(i % 99), value])).encode())
        yield name, path, count, sep


with open(args.output, 'w', newline='') as log:
    write = csv.writer(log, lineterminator='\n').writerow
    write(['backend', 'file', 'bytes', 'sha256', 'case', 'workers', 'pair', 'build',
           'ns', 'rows', 'fields', 'checksum', 'chunks'])
    for name, path, count, sep in fixtures():
        size = path.stat().st_size
        sha = hashlib.sha256(path.read_bytes()).hexdigest()
        modes = 'chunk one batch sparse view dense vector rows callback stop'.split()
        if name == 'short':
            modes.append('numeric')
        results = {}
        for mode in modes:
            for workers in ([1] if mode in modes[:3] or name == 'small' else [1, 4]):
                for backend in ['simd', 'scalar']:
                    if args.only and f'{backend}/{name}/{mode}/{workers}' not in args.only.split(','):
                        continue
                    for pair in range(args.pairs + 1):
                        builds = ['before', 'after'] if args.pairs else ['before']
                        for version in builds[::-1] if pair % 2 == 0 else builds:
                            folder = Path('build', (args.candidate if version == 'after' else version) + '-' + backend)
                            exe = next(folder.rglob('csv_parser_resume.exe'))
                            output = subprocess.check_output([exe, path, mode, str(workers),
                                                              str(count), sep], text=True).split()
                            group = ('bound' if mode in ['dense', 'view', 'vector', 'sparse'] else
                                     'rows' if mode in ['rows', 'stop', 'callback'] else mode)
                            if results.setdefault(group, output[1:4]) != output[1:4]:
                                raise RuntimeError((name, backend, mode, workers, output, results))
                            write([backend, name, size, sha, mode, workers, pair, version, *output])
                            log.flush()
