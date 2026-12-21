"""Small deterministic CPFEED1 recording for replay and prefetch-ab smoke tests."""

import csv
import json
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


def fixture(path):
    def message(kind, symbol, body):
        data = struct.pack(">cHH6x", kind, symbol, 0) + body
        return struct.pack(">H", len(data)) + data

    def stock(symbol):
        return [b"BTCUSD  ", b"LTCBTC  "][symbol - 1]

    def add(symbol, ref, side, price):
        return message(b"A", symbol, struct.pack(">QcI8sI", ref, side, 5, stock(symbol), price))

    def packet(seq, symbol, data):
        return struct.pack("<QQHH", seq * 2_000_000, seq, symbol, len(data)) + data

    data = bytearray(b'CPFEED1\n{"pairs":["btcusd","ltcbtc"]}\n')
    for symbol in (1, 2):
        directory = message(
            b"R", symbol, stock(symbol) + b"QN" + struct.pack(">I", 1) + b"NZZ PN 1N" + bytes(4) + b"N"
        )
        data += packet(
            0, symbol, directory + add(symbol, 10 * symbol, b"B", 10) + add(symbol, 10 * symbol + 1, b"S", 12)
        )
    for i in range(8):
        symbol = 1 + i % 2
        data += packet(2 * i + 1, symbol, add(symbol, 100 + i, b"B", 11))
        data += packet(2 * i + 2, symbol, message(b"D", symbol, struct.pack(">Q", 100 + i)))
    data += struct.pack("<QQHH", 0, 2**64 - 1, 0, 0)
    path.write_bytes(data)


def test(replay, benchmark, tmp):
    path = tmp / "feed.pkt"
    fixture(path)
    command = [replay, "--recording", path]
    modes = ["spin", "dynamic", "lazy", "shadow", "hybrid", "replay"]
    cpus = sorted(os.sched_getaffinity(0)) if hasattr(os, "sched_getaffinity") else []
    for scope in ("all", "one"):
        base = None
        for mode in modes:
            args = [*command, "--mode", mode, "--scope", scope]
            audit = json.loads(subprocess.check_output([*args, "--audit"]))
            assert audit["rare"] == 8 and audit["packets"] == (8 if scope == "one" else 16)
            assert audit["signals"] > 0 and audit["backlog"] == 0
            if base is None:
                base = audit
            assert all(audit[k] == base[k] for k in ("orders", "signals", "trace"))
            if mode == "lazy":
                assert 0 < audit["builds"] < audit["runs"]
            if mode == "replay":
                assert audit["runs"] == 8
            if len(cpus) >= 2:
                out = tmp / "samples.csv"
                row = json.loads(
                    subprocess.check_output(
                        [*args, "--producer", str(cpus[0]), "--consumer", str(cpus[1]), "--out", out]
                    )
                )
                assert all(row[k] == base[k] for k in ("orders", "signals", "packets"))
                with out.open() as f:
                    samples = list(csv.DictReader(f))
                assert [int(r["id"]) for r in samples] == [
                    i for i in range(1, 17) if scope == "all" or (i - 1) % 4 >= 2
                ]
                assert row["p99_ns"] >= row["p95_ns"] > 0
    if len(cpus) >= 2:
        # Neither the copies in the cache nor the reads of the memory may change the answers.
        pair = ["--producer", str(cpus[0]), "--consumer", str(cpus[1]), "--out", tmp / "samples.csv"]
        for extra in (["--fresh"], ["--wake-dram-us", "500"]):
            row = json.loads(subprocess.check_output([*command, "--scope", "one", *pair, *extra]))
            assert row["packets"] == 8 and row["backlog"] == 0
            assert all(row[k] == audit[k] for k in ("orders", "signals"))
    for extra in (["--block", "2"], ["--mode", "invalid"], ["--watch", "unknown"]):
        result = subprocess.run([*command, "--audit", *extra], check=False, capture_output=True)
        assert result.returncode == 1 and result.stderr
    if cpus and benchmark:
        for eviction in ("stream", "flush"):
            out = tmp / "ab.csv"
            subprocess.run(
                [
                    benchmark,
                    "--recording",
                    path,
                    "--cpu",
                    str(cpus[0]),
                    "--out",
                    out,
                    "--trials",
                    "2",
                    "--evict",
                    eviction,
                ],
                check=True,
            )
            with out.open() as f:
                rows = list(csv.DictReader(f))
            assert len(rows) == 18
            for rep in ("0", "1"):
                assert {r["arm"] for r in rows if r["rep"] == rep} == {
                    "A",
                    "B",
                    "C",
                    "D",
                    "hot",
                    "spin",
                    "tick",
                    "copy",
                    "copy_pf",
                }
    alias = tmp / "output.csv"
    alias.symlink_to(path)
    for binary in filter(None, (replay, benchmark)):
        result = subprocess.run(
            [binary, "--recording", path, "--out", alias], check=False, capture_output=True
        )
        assert result.returncode == 1 and b"overwrite" in result.stderr
    path.write_bytes(path.read_bytes()[:-1])
    assert subprocess.run([*command, "--audit"], check=False, capture_output=True).returncode == 1


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as work:
        test(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else None, Path(work))
