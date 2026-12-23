"""Cross-check the adapters on a small reordered schema and conversion failures."""
import argparse
from pathlib import Path
import subprocess
import tempfile

from measure import reference, supports


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("--engines", nargs="+", default=[
        "cpp1", "cpp4", "cpp12", "callback1", "callback4", "callback12",
        "rust", "glaze", "rapidcsv", "zsv", "strasser"])
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "test.csv"
        source = (b'quantity,"Position",state,"Entity Name",extra\r\n'
                  b'001,"Job ""A""","N,Y",CA,\r\n1,,AZ,"CA",test\r\n')
        path.write_bytes(source)
        _, expected = reference(path, "quoted")
        expected.update(reference(path, "payroll")[1])
        for task, lines in expected.items():
            for engine in args.engines:
                if not supports(engine, task):
                    continue
                cmd = [args.exe, "--analyze", engine, task, path]
                output = subprocess.check_output(cmd, text=True, encoding="ascii")
                if output.splitlines()[1:] != lines:
                    raise ValueError(f"{engine} returned incorrect {task} results")
        for invalid in [b"", b"3x", b"-1", b"18446744073709551616"]:
            path.write_bytes(source.replace(b"001", invalid))
            for engine in args.engines:
                if not supports(engine, "quoted"):
                    continue
                cmd = [args.exe, "--analyze", engine, "quoted", path]
                result = subprocess.run(cmd, capture_output=True)
                if result.returncode != 1 or b"quantity" not in result.stderr:
                    raise ValueError(f"{engine} did not reject {invalid!r} as an invalid quantity")
    print("Verified field order, quotes, empty fields, frequency maps and numeric errors.")


if __name__ == "__main__":
    main()
