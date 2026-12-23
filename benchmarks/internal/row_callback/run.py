"""Matched CSVReader and for_each_row profiles. Run from the repository root."""
import argparse
import csv
import ctypes
import hashlib
import os
from pathlib import Path
import random
import runpy
from statistics import median
import subprocess
import sys


def affinity():
    if sys.platform == 'win32':
        kernel = ctypes.windll.kernel32
        mask, system = ctypes.c_size_t(), ctypes.c_size_t()
        process = ctypes.c_void_p(-1)
        if not kernel.GetProcessAffinityMask(process, ctypes.byref(mask), ctypes.byref(system)):
            raise ctypes.WinError()

        def pin(cpu):
            value = mask.value if cpu is None else 1 << cpu
            if not kernel.SetProcessAffinityMask(process, ctypes.c_size_t(value)):
                raise ctypes.WinError()
        return pin
    if hasattr(os, 'sched_getaffinity'):
        default = os.sched_getaffinity(0)
        return lambda cpu: os.sched_setaffinity(0, default if cpu is None else {cpu})
    return lambda cpu: None


def sample(exe, mode, workers, path, expected):
    run = subprocess.run([exe, mode, str(workers), path], check=True, capture_output=True, text=True)
    timing, *lines = run.stdout.splitlines()
    if lines != expected:
        raise ValueError('Decoded profile mismatch')
    seconds, chunks = timing.split()
    if (int(chunks) > 0) != (workers > 1):
        raise ValueError('Unexpected speculative chunk count')
    return float(seconds), chunks


def measure(args):
    reference = runpy.run_path('benchmarks/comparisons/analysis/measure.py')['reference']
    pin = affinity()
    rng = random.Random(511)
    failed = False
    with args.output.open('x', newline='') as output:
        writer = csv.writer(output, lineterminator='\n')
        writer.writerow('fixture,bytes,sha256,workers,round,order,mode,seconds,chunks'.split(','))
        for fixture in ['clean', 'multiline', 'quoted']:
            path = args.data / (fixture + '.csv')
            size = path.stat().st_size
            with path.open('rb') as stream:
                digest = hashlib.file_digest(stream, 'sha256').hexdigest()
            _, expected = reference(path, 'quoted')
            for workers in [1, 4, 12]:
                pin(args.cpu if workers == 1 else None)
                order = ['reader', args.mode]
                times = {mode: [] for mode in order}
                valid = True
                for repeat in range(-1, args.rounds):
                    if repeat % 2 == 0:
                        rng.shuffle(order)
                    elif repeat > 0:
                        order.reverse()
                    for position, mode in enumerate(order):
                        try:
                            seconds, chunks = sample(args.exe, mode, workers, path, expected['profile'])
                            if repeat >= 0:
                                times[mode].append(seconds)
                        except Exception as error:
                            print('INVALID', fixture, workers, mode, error, file=sys.stderr)
                            valid, failed = False, True
                            seconds, chunks = 'INVALID', ''
                        writer.writerow([fixture, size, digest, workers, repeat, position, mode, seconds, chunks])
                        output.flush()
                if valid:
                    rates = [median(size / t / 1e6 for t in times[mode]) for mode in times]
                    gains = [100 * (a / b - 1) for a, b in zip(times['reader'], times[args.mode])]
                    print(f'{fixture} {workers}: {rates[0]:.1f} -> {rates[1]:.1f} MB/s '
                          f'{median(gains):+.1f}% [{min(gains):+.1f}, {max(gains):+.1f}]', flush=True)
    return failed


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('exe', type=Path)
    parser.add_argument('data', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--cpu', type=int, default=6)
    parser.add_argument('--mode', default='callback',
                        choices=['callback', 'bool', 'error', 'stop100', 'stop10000'])
    parser.add_argument('--rounds', type=int, default=8)
    sys.exit(measure(parser.parse_args()))
