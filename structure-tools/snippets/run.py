"""Build and run paired workloads in separate processes."""

import argparse
import csv
import hashlib
import json
import os
import platform
import random
import shlex
import subprocess
import sys
from pathlib import Path


SOURCE = Path(__file__).resolve().parent
PAIRS = ("data-small", "data-medium", "data-large", "pages", "instruction-pages",
         "direction", "indirect", "frontend")
METRICS = ("operations", "elapsed_ns", "checksum", "footprint_bytes", "timer_median_ns",
           "timer_p99_ns", "warmup_checksum", "code_entry_pages")


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True, help="empty output directory")
    parser.add_argument("--pairs", nargs="+", choices=PAIRS, default=PAIRS)
    parser.add_argument("--repeats", type=int, default=6, help="fresh process pairs per case")
    parser.add_argument("--seed", type=int, default=1119, help="block-order seed")
    parser.add_argument("--aa", action="store_true", help="run compact in both arms")
    parser.add_argument("--build-only", action="store_true")
    args = parser.parse_args()
    if args.repeats < 1 or len(set(args.pairs)) != len(args.pairs):
        parser.error("choose distinct pairs and positive repeats")
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    if any(out.iterdir()):
        parser.error(f"output directory must be empty: {out}")

    cc = shlex.split(os.environ.get("CC", "cc"))
    page = os.sysconf("SC_PAGE_SIZE")
    sources = sorted(SOURCE.glob("*.c"))
    binary = out / "structure-demo"
    command = cc + ["-std=c11", "-O2", "-fno-unroll-loops", "-fno-lto", "-Wall", "-Wextra",
                    "-Werror", f"-DDEMO_PAGE_BYTES={page}"] + [str(p) for p in sources] + ["-o", str(binary)]
    subprocess.run(command, check=True)
    dependencies = [SOURCE / "workload.h", Path(__file__)]
    if sys.platform == "linux":
        dependencies.append(SOURCE.parent / "linux" / "perf-region.h")
    metadata = {
        "command": sys.argv, "platform": platform.platform(), "machine": platform.machine(),
        "base_page_bytes": page, "build": command, "environment": {
            "CC": os.environ.get("CC", "cc"), "CFLAGS": "explicit command flags"
        },
        "compiler": subprocess.check_output(cc + ["--version"], text=True).splitlines()[0],
        "binary_sha256": sha256(binary),
        "source_sha256": {p.name: sha256(p) for p in sources + dependencies},
        "seed": args.seed, "repeats": args.repeats, "pairs": args.pairs, "aa": args.aa,
    }
    (out / "metadata.json").write_text(json.dumps(metadata, ensure_ascii=False, indent=2) + "\n")
    if args.build_only:
        return

    rng = random.Random(args.seed)
    # Balance which member starts each successive pair of process replicates.
    initial_order = {pair: rng.randrange(2) for pair in args.pairs}
    with (out / "samples.csv").open("x", newline="") as result:
        writer = csv.DictWriter(result, fieldnames=("pair", "repeat", "order", "arm", "variant", *METRICS))
        writer.writeheader()
        for repeat in range(args.repeats):
            pairs = list(args.pairs)
            rng.shuffle(pairs)
            for pair in pairs:
                arms = ("B", "A") if (initial_order[pair] + repeat) % 2 else ("A", "B")
                checks = []
                for order, arm in enumerate(arms, 1):
                    variant = "compact" if args.aa or arm == "A" else "wide"
                    stdout = subprocess.check_output([str(binary), pair, variant], text=True)
                    numbers = [int(v) for v in stdout.strip().split(",")]
                    if len(numbers) != len(METRICS) or numbers[1] <= 0:
                        raise RuntimeError(f"invalid result for {pair} {variant}: {stdout}")
                    row = dict(zip(METRICS, numbers))
                    checks.append((row["operations"], row["checksum"]))
                    writer.writerow(dict(pair=pair, repeat=repeat + 1, order=order, arm=arm,
                                         variant=variant, **row))
                result.flush()
                if checks[0] != checks[1]:
                    raise RuntimeError(f"unequal completed work/output in {pair}: {checks}")


if __name__ == "__main__":
    main()
