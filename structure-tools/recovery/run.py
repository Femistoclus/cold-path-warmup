"""Build the recovery example and save raw pairs plus per-process summaries."""
import argparse
import csv
import gzip
import hashlib
import io
import json
import os
import platform
import shutil
import statistics
import subprocess
import tempfile
from collections import defaultdict
from pathlib import Path

SOURCE = Path(__file__).resolve().parent
FLAGS = ["-std=c11", "-O2", "-fno-lto", "-Wall", "-Wextra", "-Werror"]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def median_effects(rows):
    cells = defaultdict(dict)
    per_mode = defaultdict(list)
    for row in rows:
        key = (row["seed"], row["pair"], row["comparison"], row["mode"])
        cells[key][row["arm"]] = row
    for (seed, _, comparison, mode), arms in cells.items():
        a, b = arms["0"], arms["1"]
        if a["checksum"] != b["checksum"]:
            raise ValueError("checksum mismatch")
        delta = int(b["elapsed_ns"]) - int(a["elapsed_ns"])
        gap = int(b["gap_ns"]) - int(a["gap_ns"])
        per_mode[seed, comparison, mode].append((delta, gap, int(a["elapsed_ns"]), int(b["elapsed_ns"])))
    return [
        dict(seed=int(seed), comparison=comparison, mode=mode, pairs=len(values),
             delta_ns=statistics.median(v[0] for v in values),
             gap_delta_ns=statistics.median(v[1] for v in values),
             arm0_ns=statistics.median(v[2] for v in values),
             arm1_ns=statistics.median(v[3] for v in values))
        for (seed, comparison, mode), values in sorted(per_mode.items())
    ]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True, help="new output directory")
    parser.add_argument("--processes", type=int, default=9)
    parser.add_argument("--gap-us", type=int, default=0, help="minimum active interval including background work")
    parser.add_argument("--pairs", type=int, default=40)
    parser.add_argument("--cc", default=os.getenv("CC", "cc"))
    args = parser.parse_args()
    if not (1 <= args.pairs <= 10000 and 1 <= args.processes <= 100000):
        parser.error("pairs must be 1..10000 and processes 1..100000")
    if not 0 <= args.gap_us <= 100000:
        parser.error("gap-us must be 0..100000")
    cc = shutil.which(args.cc)
    if not cc:
        parser.error(f"compiler not found: {args.cc}")
    args.out.mkdir(parents=True, exist_ok=False)
    files = [SOURCE / "recovery.c", SOURCE / "kernel.c"]
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "recovery"
        subprocess.run([cc, *FLAGS, *files, "-o", exe], check=True)
        manifest = {
            "compiler": subprocess.check_output([cc, "--version"], text=True).splitlines()[0],
            "cc": cc, "flags": FLAGS, "machine": platform.machine(), "os": platform.platform(),
            "page_bytes": os.sysconf("SC_PAGE_SIZE"), "processes": args.processes, "pairs": args.pairs,
            "minimum_gap_us": args.gap_us,
            "binary_sha256": digest(exe), "source_sha256": {p.name: digest(p) for p in [*files, Path(__file__)]}
        }
        summaries = []
        with gzip.open(args.out / "pairs.csv.gz", "wt", newline="") as raw:
            for seed in range(1, args.processes + 1):
                completed = subprocess.run([exe, str(args.pairs), str(seed), str(args.gap_us)], text=True,
                                           check=True, capture_output=True)
                result = completed.stdout
                clock, resolution = completed.stderr.strip().split()
                manifest["clock"] = clock
                manifest["clock_resolution_ns"] = int(resolution)
                rows = list(csv.DictReader(io.StringIO(result)))
                if len(rows) != args.pairs * 16:
                    raise ValueError("incomplete process")
                process = median_effects(rows)
                if len(process) != 8 or any(cell["pairs"] != args.pairs for cell in process):
                    raise ValueError("missing or duplicate observation")
                summaries.extend(process)
                header, body = result.split("\n", 1)
                if seed == 1:
                    raw.write(header + "\n")
                raw.write(body)
        (args.out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
        with (args.out / "by-process.csv").open("w", newline="") as report:
            writer = csv.DictWriter(report, fieldnames=summaries[0], lineterminator="\n")
            writer.writeheader()
            writer.writerows(summaries)


if __name__ == "__main__":
    main()
