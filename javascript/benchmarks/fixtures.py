"""Generate the two standard fixtures and two JS-specific profiles."""
import csv
import subprocess
import sys
from pathlib import Path

data = Path("build")
data.mkdir(exist_ok=True)
if "--materialize" in sys.argv:
    # Odd multiplication modulo 2^32 permutes the identifiers without duplicates.
    with (data / "unique.csv").open("w", encoding="ascii", newline="") as file:
        writer = csv.writer(file)
        for start in range(0, 800000, 8):
            writer.writerow(f"{(n * 2654435761) & 0xffffffff:08x}" for n in range(start, start + 8))

for profile in ("clean", "quoted"):
    subprocess.run([sys.executable, "../benchmarks/scripts/generate_8col_dataset.py",
                    data / f"{profile}.csv", "--profile", profile, "--rows", "200000", "--force"], check=True)

for name, count in (("unicode", 50000), ("mixed", 100000)):
    with (data / f"{name}.csv").open("w", encoding="utf8", newline="") as file:
        out = csv.writer(file)
        out.writerow(["id", "name", "category", "amount", "flag", "optional", "note", "value"])
        for i in range(count):
            if name == "unicode":
                out.writerow([i, "Zoë", "東京", f"{i}.25", "🦔", "नमस्ते", f'“café”, 台北 {i}', "αβγ"])
            else:
                out.writerow([i, f"item-{i}", i % 11, f"-{i}.25", "TRUE" if i % 2 else "false",
                              "" if i % 3 else i, "1.2e-5", ("text", "42", "true", "2025-06-18T00:00Z")[i % 4]])
