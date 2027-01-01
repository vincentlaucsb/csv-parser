"""Build two native readers and package their observations for file:// replay."""
import argparse
from functools import lru_cache
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
TEMPLATE = ROOT / 'docs/assets/trace.html'
PAGE = 256
PREVIEW = 64 * 1024
BUILD = ROOT / 'build/trace'


def build(mode, control):
    folder = BUILD / mode
    subprocess.run(['cmake', '-S', ROOT, '-B', folder, '-DCSV_DEVELOPER=OFF',
                    '-DCSV_BUILD_TRACE_EXPLORER=ON', '-DCSV_ENABLE_THREADS=OFF',
                    '-DCSV_NO_SIMD=' + ('ON' if mode == 'scalar' else 'OFF'),
                    '-DCMAKE_BUILD_TYPE=Release'], check=True)
    targets = ['csv_trace', 'csv_trace_control'] if control else ['csv_trace']
    subprocess.run(['cmake', '--build', folder, '--config', 'Release', '--parallel', '4',
                    '--target', *targets], check=True)


def executable(mode, target):
    folder = BUILD / mode / 'tools/trace'
    name = target + ('.exe' if os.name == 'nt' else '')
    for path in [folder / 'Release' / name, folder / name]:
        if path.exists():
            return path
    raise SystemExit(f'Build {mode} first by omitting --no-build.')


def fingerprint(path):
    with path.open('rb') as source:
        digest = hashlib.sha256()
        for chunk in iter(lambda: source.read(1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


# Match the statement that did the work. The hook often runs several
# lines later, or (for publication) after the reader returned to main.
OPERATIONS = {
    'header': 'window_parser_->parse_header(',
    'window': 'parser.parse_chunk(chunk, window.owner, parser.output(), options)',
    'packed': 'auto record = arena_.finish(width)',
    'read': 'while (reader->try_read_row(row, error))',
    'startup': 'bound_scanner_->parse_prefix(',
    'resume': 'bound_scanner_->resume_prefix(',
    'dense': 'plan.read_record(',
    'load': 'const auto low = load_lane(',
    'candidates': 'const auto special = pair_bits(',
    'parity': 'const auto quoted = quote_parity(',
    'masks': 'separators &= ~((crlf << 1)',
    'pause': 'if (--budget->remaining == 0)',
    'reuse': 'separators = static_cast<Mask>(cursor->separators);',
    'fallback': 'while (this->data_pos_ < in.size())',
    'tail': 'while (this->data_pos_ < in.size())',
    'scan': '++data_pos_;',
    'ordinary': 'while (data_pos_ < in.size() && compound_parse_flag',
    'delimiter': 'case ParseFlags::DELIMITER:',
    'newline': 'case ParseFlags::NEWLINE:',
    'crlf': 'else if (parse_flag(in[this->data_pos_ + 1]) == ParseFlags::NEWLINE)',
    'escape': 'data_pos_ += 2;',
    'pending': 'this->pending_quote_ = true;',
    'eof': 'this->data_pos_ = this->bytes_.size();',
    'pendingCR': 'this->pending_linefeed_ = true;',
    'open': 'if (this->field_length_ == 0)',
    'close': 'if (next_ch >= ParseFlags::DELIMITER)',
    'literal': 'switch (compound_parse_flag(',
    'advance': 'start = next + 1;',
    'boundary': 'const auto end = base + bit;',
    'commit': 'arena_.commit(column, n);',
    'prefix': 'const ParserChunkOptions options({}, window.offset + skip);',
    'attempt': 'plan.read_record(',
    'retry': 'if (!consumed) return false;',
    'separator': 'return pos != end && *pos++ == expected;',
    'integer': 'const bool success = classify_scalar::parse_integer_prefix(pos, end, parsed)',
    'text': 'while (pos != end && flags[*pos]',
    'vector': 'pos = base + simd::find_next_non_special(',
    'marker': 'const char marker = *pos++;',
    'search': 'std::memchr(pos, marker,',
    'terminator': 'return static_cast<size_t>(cursor.pos - bytes.data()) + 1;',
    'skip': 'data_pos_ = simd::find_next_non_special(',
    'number': 'next = read(sink.record,',
    'ignore': 'if (!selected(column)) return;',
    'slice': 'sink_->field(sink_->context,',
    'decoded': 'simd::compact_doubled_quotes(',
    'stage': 'sink_->row(sink_->context,',
    'publish': 'internals::commit_bound_value(internals::bound_destination(',
    'error': 'return code != CSVErrorCode::None;',
}


def excerpt(lines, at):
    # Skip instrumentation, retaining original line numbers across each gap.
    # Stop at other preprocessor branches to avoid showing both alternatives.
    visible = []
    recording = False
    for n, line in enumerate(lines, 1):
        if line == '#ifdef CSV_TRACE_CAPTURE':
            recording = True
        elif recording:
            if line in ('#endif', '#else'):
                recording = False
        elif line.strip():
            visible.append((n, line))
    center = next(i for i, (n, _) in enumerate(visible) if n == at)
    lo = hi = center
    while lo > 0 and center - lo < 3 and not visible[lo - 1][1].startswith('#'):
        lo -= 1
    while hi + 1 < len(visible) and hi - center < 3 and not visible[hi + 1][1].startswith('#'):
        hi += 1
    return visible[lo:hi + 1]


@lru_cache(maxsize=None)
def operation(file, line, kind):
    path = Path(file).resolve()
    hook = path.read_text(encoding='utf-8').splitlines()[int(line) - 1]
    if 'CSV_TRACE_CAPTURE(' not in hook and not (kind == 'error' and 'trace.failure(' in hook):
        raise ValueError(f'Stale {kind} capture at {path.name}:{line}. Rebuild without --no-build.')
    if kind == 'prefix' and 'CSV_TRACE_CAPTURE(bom,' in hook:
        anchor = 'window_.bytes.remove_prefix(window_.offset)'
    elif kind == 'reject':
        anchor = ('if (state.previous_close) return' if 'Text after' in hook
                  else 'if (!state.boundaries(')
    else:
        anchor = OPERATIONS[kind]
    if kind in ('publish', 'error'):
        path = ROOT / 'include/internal' / ('csv_binding.hpp' if kind == 'publish' else 'csv_error.hpp')
    lines = path.read_text(encoding='utf-8').splitlines()
    matches = [n for n, text in enumerate(lines, 1) if anchor in text]
    if len(matches) != 1:
        raise ValueError(f'Expected one source statement for {kind} in {path.name}, found {matches}')
    name = path.relative_to(ROOT).as_posix()
    return f'{name}:{matches[0]}', excerpt(lines, matches[0])


def site(sources, file, line, kind):
    key, code = operation(file, line, kind)
    sources[key] = code
    return key


def run(mode, path, args, sources):
    flags = [path, args.id, args.name, args.delimiter, args.quote, str(args.cap),
             str(args.page), str(args.window), "rows" if args.rows else "bound"]
    data = subprocess.check_output([executable(mode, 'csv_trace'), *flags]).decode().splitlines()
    backend, *values = data[0].split(' ')
    if (backend == 'Scalar') != (mode == 'scalar'):
        raise SystemExit(f'Expected {mode}, got {backend}. Check the compiler flags.')
    width, blocks, reused, rows, count, skipped, truncated, consumed, digest = map(int, values[:-1])
    error = bytes.fromhex(values[-1])
    if args.check:
        control = subprocess.check_output([executable(mode, 'csv_trace_control'), *flags])
        stats, message = control.replace(b'\r\n', b'\n').split(b'\n', 1)
        if stats.decode() != f'{rows} {digest}' or message[:160] != error:
            raise SystemExit(f'{mode} disagrees with the stock reader.')
    totals = list(map(int, data[1].split()))
    size = path.stat().st_size
    if sum(totals) != consumed or consumed > size:
        raise SystemExit('Native coverage does not match the driver offsets.')
    totals.extend([size - consumed if not error else 0, size - consumed if error else 0])
    events, index = [], []
    with path.open('rb') as source:
        for line in data[2:]:
            stream, file, number, kind, *fields, state, detail = line.split('\t')
            start, end, row, col, window, limit = map(int, fields)
            event = dict(kind=kind, a=start, b=end, row=row, col=col, w=window, z=limit,
                         site=site(sources, file, number, kind), detail=detail,
                         hook=f'{Path(file).resolve().relative_to(ROOT).as_posix()}:{number}')
            if state:
                event['state'] = dict(pair.split('=', 1) for pair in state.split())
            if stream == 'E':
                events.append(event)
            else:
                masks, reason, file, number = detail.split('|')
                base = int(masks.split()[0])
                source.seek(base)
                block = source.read(width).hex()
                source.seek(start)
                index.append(dict(event, detail=reason, masks=masks, block=block,
                                  excerpt=source.read(80).hex(), handoff=site(sources, file, number, 'fallback')))
    return dict(backend=backend, width=width, blocks=blocks, reused=reused, rows=rows,
                count=count, skipped=skipped, truncated=truncated, consumed=consumed,
                digest=str(digest), error=error.decode(errors='replace'), totals=totals,
                events=events, index=index)


def capture(path, args, sources):
    sha = fingerprint(path)
    if args.sha256 and sha != args.sha256:
        raise SystemExit('The file has changed. Use the original input for this replay.')
    runs = [run(mode, path, args, sources) for mode in ('simd', 'scalar')]
    if fingerprint(path) != sha:
        raise SystemExit('Input changed while recording.')
    for key in ('digest', 'rows', 'error'):
        if runs[0][key] != runs[1][key]:
            raise SystemExit(f'SIMD and scalar disagree on {key}.')
    commands = []
    if runs[0]['count'] > PAGE:
        for page in [args.page - 1, args.page + 1]:
            if 0 <= page * PAGE < runs[0]['count']:
                tokens = ['python', 'tools/trace/generate.py', str(path), '--sha256', sha,
                          '--page', str(page), '--cap', str(args.cap), '--window', str(args.window),
                          '--id=' + args.id, '--name=' + args.name, '--delimiter=' + args.delimiter,
                          '--quote=' + args.quote]
                if args.rows:
                    tokens.append('--rows')
                if os.name == 'nt':
                    commands.append('python ' + ' '.join("'" + t.replace("'", "''") + "'" for t in tokens[1:]))
                else:
                    commands.append(shlex.join(tokens))
    with path.open('rb') as source:
        return dict(file=path.name, size=path.stat().st_size, sha=sha, bytes=source.read(PREVIEW).hex(),
                    rows=args.rows, littleEndian=sys.byteorder == 'little', delimiter=args.delimiter, quote=args.quote, window=args.window,
                    runs=runs, page=args.page, commands=commands, id=args.id, name=args.name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('file', type=Path, nargs='?')
    parser.add_argument('--output', type=Path, default=ROOT / 'build/trace.html')
    parser.add_argument('--rows', action='store_true', help='Read every field into CSVRow')
    parser.add_argument('--id', default='id')
    parser.add_argument('--name', default='name')
    parser.add_argument('--delimiter', default=',')
    parser.add_argument('--quote', default='"')
    parser.add_argument('--window', type=int, default=10000000)
    parser.add_argument('--page', type=int, default=0)
    parser.add_argument('--cap', type=int, default=2000)
    parser.add_argument('--sha256')
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    if args.delimiter == r'\t':
        args.delimiter = '\t'
    if len(args.delimiter.encode()) != 1 or len(args.quote.encode()) > 1:
        parser.error('Use one ASCII delimiter and one quote character or an empty quote.')
    if not 1 <= args.cap <= 10000 or args.page < 0 or args.window < 512000:
        parser.error('Use 1–10000 events, a nonnegative page and at least 512000 window bytes.')
    if args.file and args.output.resolve() in (TEMPLATE, args.file.resolve()):
        parser.error('Choose a separate output file outside the demo.')
    print('Traces contain input and field values. Keep private traces local.', file=sys.stderr)
    if not args.no_build:
        for mode in ('simd', 'scalar'):
            build(mode, args.check)
    sources = {}
    files = [args.file] if args.file else [HERE / 'orchard.csv', HERE / 'dense.csv']
    samples = [capture(path, args, sources) for path in files]
    if not args.file and not args.rows:
        args.rows = True
        samples.append(capture(files[0], args, sources))
    revision = subprocess.check_output(['git', 'log', '-1', '--format=%H', '--', 'include',
                                        'tools/trace/main.cpp', 'tools/trace/recorder.hpp'],
                                       cwd=ROOT, text=True).strip()
    bundle = dict(samples=samples, sources=sources, revision=revision, custom=bool(args.file))
    payload = json.dumps(bundle, separators=(',', ':')).replace('<', r'\u003c')
    html = TEMPLATE.read_text(encoding='utf-8')
    head, tail = html.split('<script id="capture" type="application/json">')
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(head + '<script id="capture" type="application/json">' + payload +
                           '</script>' + tail.split('</script>', 1)[1], encoding='utf-8', newline='\n')
    print(args.output)


if __name__ == '__main__':
    main()
