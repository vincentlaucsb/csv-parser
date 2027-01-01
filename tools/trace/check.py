"""Run after generate.py --check. Keeps user-file captures in build/."""
import csv
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
BUILD = HERE.parents[1] / 'build'


def capture(source, output, *flags):
    subprocess.run([sys.executable, HERE / 'generate.py', source, '--output', output,
                    '--check', '--no-build', *flags], check=True)
    html = output.read_text(encoding='utf-8')
    payload = html.split('<script id="capture" type="application/json">')[1].split('</script>')[0]
    data = json.loads(payload)
    sample = data['samples'][0]
    for key, code in data['sources'].items():
        path, line = key.rsplit(':', 1)
        original = (HERE.parents[1] / path).read_text(encoding='utf-8').splitlines()
        assert int(line) in dict(code)
        for number, text in code:
            assert text == original[number - 1]
            assert 'CSV_TRACE_CAPTURE' not in text and 'trace.' not in text
    for run in sample['runs']:
        for event in run['events'] + run['index']:
            key = event['site']
            active = dict(data['sources'][key])[int(key.rsplit(':', 1)[1])]
            assert key != event['hook']
            if event['kind'] == 'publish':
                assert 'commit_bound_value' in active
            if event['kind'] == 'reuse':
                assert 'cursor->separators' in active
            if 'handoff' in event:
                assert event['handoff'] in data['sources']
    for run in sample['runs']:
        assert sum(run['totals']) == sample['size'] == source.stat().st_size
        assert run['consumed'] == sum(run['totals'][:7])
        assert run['count'] == 0 or run['width']
    return sample['runs']


with TemporaryDirectory(dir=BUILD) as temp:
    path, out = Path(temp, 'example.csv'), Path(temp, 'example.html')
    simd, scalar = capture(HERE / 'orchard.csv', out)
    with (HERE / 'orchard.csv').open(newline='') as file:
        expected = [(row['id'], row['name']) for row in csv.DictReader(file)]
    for run in (simd, scalar):
        actual = [e['detail'].split(' ') for e in run['events'] if e['kind'] == 'publish']
        assert [(i, bytes.fromhex(s).decode()) for i, s in actual] == expected
        decoded = next(e for e in run['events'] if e['row'] == 4 and e['kind'] == 'decoded')
        assert (decoded['a'], decoded['b'], bytes.fromhex(decoded['detail'])) == (50, 54, b'A"B')
    events = simd['events']
    assert [e['row'] for e in events if e['kind'] == 'load' and e['a'] == 21] == [2]
    assert any(e['kind'] == 'reuse' and e['row'] == 3 and e['a'] == 36 for e in events)
    assert any(e['row'] == 3 and e['kind'] == 'number' and 'bound_row.hpp:' in e['site']
               for e in events)
    assert simd['reused'] and simd['count'] and not scalar['blocks']
    if simd['width'] == 64:
        assert [f['a'] for f in simd['index']] == [84, 94, 105]
        assert simd['totals'] == [127, 33, 9, 27, 0, 12, 0, 0, 0]
        assert int(simd['index'][-1]['masks'].split()[3]) >> 63 == 1
    for run in capture(HERE / 'orchard.csv', out, '--rows'):
        packed = [e for e in run['events'] if e['kind'] == 'packed']
        reads = [e for e in run['events'] if e['kind'] == 'read']
        assert len(packed) == len(reads) == len(expected)
        assert [(e['row'], e['a']) for e in packed] == [(e['row'], e['a']) for e in reads]
        with (HERE / 'orchard.csv').open(newline='') as file:
            records = csv.reader(file)
            next(records)
            for event, record in zip(packed, records):
                raw = bytes.fromhex(event['detail'])
                header = 4 * (event['col'] + 2)
                words = [int.from_bytes(raw[i:i+4], sys.byteorder) for i in range(0, header, 4)]
                assert words[:2] == [0, 0] and header + words[-1] == len(raw)
                assert [raw[header+a:header+b].decode() for a, b in zip(words[1:], words[2:])] == record
        if run['width'] == 64:
            assert [(e['row'], e['a'], e['b']) for e in run['index']] == [(8, 84, 208)]
    capped = capture(HERE / 'orchard.csv', BUILD / 'capped.html', '--cap', '2')[0]
    assert capped['truncated'] and capped['index'] == simd['index']
    assert capped['totals'] == simd['totals']
    for run in capture(HERE / 'dense.csv', out):
        assert run['totals'][4] and not run['count']
    path.write_bytes(b'')
    capture(path, out)
    path.write_bytes(b'id,lot,name\n1,a,x\nno,b,y\n3,c,z\n')
    for run in capture(path, out):
        assert run['error'] and run['rows'] == 1 and run['totals'][-1] == 6
    path.write_bytes(b'id,lot,name\n1,a,x\n2,b\n3,c,z\n')
    assert capture(path, out)[0]['error']
    path.write_bytes(b'\xef\xbb\xbfid,lot,name\r\n' + '1,a,é</script><script>alert(1)</script>\r\n'.encode()*20)
    for run in capture(path, BUILD / 'hostile.html'):
        assert not run['count'] and run['totals'][6] == 3 and run['rows'] == 20
    path.write_bytes(b'id\tname\n1\tone\n2\ttwo')
    assert capture(path, out, '--delimiter', r'\t')[0]['rows'] == 2
    # The first row outgrows the preview. Only the retry can publish it.
    path.write_bytes(b'id,skip,name\n1,x,' + b'a' * 500000 + b'\n')
    retry = capture(path, BUILD / 'retry.html', '--window', '512000', '--cap', '30')[0]
    assert sum(e['kind'] == 'number' for e in retry['events']) == 2
    assert retry['rows'] == 1
    path.write_bytes(b'id,lot,name\n' + b'1,a,x\r\n'*80000)
    for run in capture(path, out, '--window', '512000', '--cap', '8'):
        assert run['totals'][6] >= 1  # CR ends the file preview at byte 499999.
        assert run['rows'] == 80000 and run['truncated'] and not run['count']
    path.write_bytes(b'id,lot,name\n' + b'1,a,a"b\n'*400)
    first = capture(path, out, '--cap', '3')[0]
    second = capture(path, out, '--cap', '3', '--page', '1')[0]
    assert len(first['index']) == 256
    assert len(second['index']) == first['count'] - 256
    assert first['index'][-1]['a'] < second['index'][0]['a']
print('Native trace checks passed.')
