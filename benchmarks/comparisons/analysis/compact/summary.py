"""Summarize paired.py samples or the four-way prototype measurements."""
import argparse
import csv
from statistics import median


def summarize(records, modes, comparisons):
    rounds = {}
    for sample in records:
        if int(sample["round"]):
            group = rounds.setdefault(int(sample["round"]), {})
            if sample["mode"] in group:
                raise ValueError("Duplicate measurement")
            group[sample["mode"]] = sample
    if not rounds or any(set(group) != set(modes) for group in rounds.values()):
        raise ValueError("Incomplete measurements")
    for mode in modes:
        samples = [group[mode] for group in rounds.values()]
        rate = median(float(s["MBps"]) for s in samples)
        memory = ""
        if "RSS_KiB" in samples[0]:
            peak = median(float(s["RSS_KiB"]) for s in samples) / 1024
            memory = f", peak {peak:.1f} MiB"
        print(f"  {mode} {rate:.1f} MB/s{memory}")
    for baseline, candidate in comparisons:
        by_order = [[], []]
        for group in rounds.values():
            a, b = group[baseline], group[candidate]
            gain = 100 * (float(a["seconds"]) / float(b["seconds"]) - 1)
            by_order[int(a["position"]) > int(b["position"])].append(gain)
        first, second = by_order
        if not first or len(first) != len(second):
            raise ValueError("Unbalanced execution order")
        gains = first + second
        print(f"  {candidate} over {baseline} {median(gains):+.1f}%, "
              f"{sum(d > 0 for d in gains)}/{len(gains)} wins, "
              f"{baseline} first {median(first):+.1f}%, {candidate} first {median(second):+.1f}%")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files", nargs="+")
    for filename in parser.parse_args().files:
        with open(filename, newline="") as stream:
            groups = {}
            for row in csv.DictReader(stream):
                case = row.get("case", row.get("dataset"))
                groups.setdefault((case, int(row["workers"])), []).append(row)
        for (case, workers), rows in sorted(groups.items()):
            print(filename, case, workers or "libzsv")
            if "dataset" in rows[0]:
                summarize(rows, "MFPB", ["MF", "MP", "MB", "FB", "PB"])
            elif workers:
                summarize(rows, "MP", ["MP"])
            else:
                summarize(rows, "Z", [])


if __name__ == "__main__":
    main()
