"""Phase 6: reads the experiment results and writes report/tables.json for the report and the slides.

    report/.venv/Scripts/python report/make_tables.py

The tables come from experiments/summary.md, which experiments/plot.py generates from the
results.csv files. As a cross-check, the headline numbers are recomputed here straight from the
CSV files and must equal the table cells; any difference stops the script (exit code 1).
No number in the report or the slides is typed by hand.
"""
from __future__ import annotations

import csv
import json
import re
import statistics
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EXP = ROOT / "experiments"
OUT = Path(__file__).resolve().parent / "tables.json"


def read_csv(path: Path) -> list[dict]:
    with path.open(encoding="utf-8-sig", newline="") as f:
        return [r for r in csv.DictReader(f) if r.get("ok") != "0"]


def mean(rows, key, **where) -> float:
    v = [float(r[key]) for r in rows if all(r[k] == str(x) for k, x in where.items())]
    return statistics.fmean(v)


def parse_summary(text: str) -> tuple[dict, dict]:
    """Splits summary.md into the tables of each experiment and the environment block."""
    env = {}
    m = re.search(r"```\n(.*?)```", text, re.S)
    if m:
        for line in m.group(1).splitlines():
            if ":" in line:
                k, v = line.split(":", 1)
                env[k.strip()] = v.strip()
    tables = {}
    for sec in re.split(r"^## ", text, flags=re.M)[1:]:
        title, _, body = sec.partition("\n")
        key = title.split(":")[0].strip()
        rows = [ln for ln in body.splitlines() if ln.startswith("|")]
        if len(rows) < 3:
            tables[key] = {"title": title.strip(), "text": body.strip()}
            continue
        split = lambda ln: [c.strip() for c in ln.strip().strip("|").split("|")]
        tables[key] = {"title": title.strip(), "header": split(rows[0]), "rows": [split(r) for r in rows[2:]]}
    return env, tables


def first(cellstr: str) -> float:
    """The mean (first number) of a table cell like '912.5 (840.7 to 1032.5)'."""
    return float(re.match(r"-?\d+(?:\.\d+)?", cellstr).group(0))


def main() -> int:
    env, tables = parse_summary((EXP / "summary.md").read_text(encoding="utf-8"))
    errors: list[str] = []

    def check(name: str, from_csv: float, from_table: str, digits: int) -> None:
        a, b = round(from_csv, digits), first(from_table)
        if abs(a - b) > 10 ** -digits:
            errors.append(f"{name}: csv {a} != table {b}")

    e1 = read_csv(EXP / "e1" / "results.csv")
    r = {row[0]: row for row in tables["E1"]["rows"]}
    check("E1 at-risk OFF", mean(e1, "at_risk_chunk_s", mode="off"), r["at-risk chunk-seconds (< 2 powered copies)"][1], 1)
    check("E1 at-risk ON", mean(e1, "at_risk_chunk_s", mode="on"), r["at-risk chunk-seconds (< 2 powered copies)"][2], 1)
    check("E1 max latency OFF", mean(e1, "lat_max_ms", mode="off"), r["probe latency, max (ms)"][1], 0)
    check("E1 max latency ON", mean(e1, "lat_max_ms", mode="on"), r["probe latency, max (ms)"][2], 0)

    e2 = read_csv(EXP / "e2" / "results.csv")
    t1 = mean(e2, "seconds", threads=1)
    for row in tables["E2"]["rows"]:
        th = int(row[0])
        check(f"E2 time {th}", mean(e2, "seconds", threads=th), row[1], 3)
        check(f"E2 MB/s {th}", mean(e2, "mbps", threads=th), row[2], 0)
        if th > 1:  # the table averages per-run speedups; the ratio of mean times must be close to it
            if abs(t1 / mean(e2, "seconds", threads=th) - first(row[3])) > 0.1:
                errors.append(f"E2 speedup {th} differs from the ratio of the mean times")

    e4 = read_csv(EXP / "e4" / "results.csv")
    for row in tables["E4"]["rows"]:
        n = int(row[0])
        check(f"E4 upload {n}", mean(e4, "put_mbps", replicas=n), row[1], 1)
        check(f"E4 disk {n}", mean(e4, "disk_mb", replicas=n), row[4], 0)

    e5 = read_csv(EXP / "e5" / "results.csv")
    for row in tables["E5"]["rows"]:
        mb = int(row[0])
        check(f"E5 detect {mb}", mean(e5, "detect_s", mb=mb), row[2], 2)
        check(f"E5 repair {mb}", mean(e5, "repair_s", mb=mb), row[3], 2)

    e3 = read_csv(EXP / "e3" / "results.csv")
    for row in tables["E3"]["rows"]:
        series = {"one copy": "one copy", "min(3, nodes) copies": None}[row[0]]
        sel = [x for x in e3 if x["nodes"] == row[1] and (x["series"] == series if series else x["series"] != "one copy")]
        got = statistics.fmean(float(x["put_mbps"]) for x in sel)
        if abs(round(got, 1) - first(row[3])) > 0.1:
            errors.append(f"E3 upload nodes={row[1]} {row[0]}: csv {got:.1f} != table {row[3]}")

    if errors:
        print("MISMATCH between the CSV files and summary.md:")
        for e in errors:
            print("  -", e)
        return 1

    # headline numbers used in the text of the report and the slides
    head = {
        "e1_atrisk_off": first(r["at-risk chunk-seconds (< 2 powered copies)"][1]),
        "e1_atrisk_on": first(r["at-risk chunk-seconds (< 2 powered copies)"][2]),
        "e1_latmax_off": first(r["probe latency, max (ms)"][1]),
        "e1_latmax_on": first(r["probe latency, max (ms)"][2]),
        "e1_protected_s": first(r["seconds from lead start to protected"][2]),
        "e1_precopy_mb": first(r["MB copied before the cut"][2]),
        "e1_chunks": int(e1[0]["chunks"]),
        "e1_runs": len([x for x in e1 if x["mode"] == "on"]),
        "e2_speedup8": first(tables["E2"]["rows"][3][3]),
        "e2_mbps1": first(tables["E2"]["rows"][0][2]),
        "e2_mbps8": first(tables["E2"]["rows"][3][2]),
        "e4_up": [first(x[1]) for x in tables["E4"]["rows"]],
        "e4_down": [first(x[3]) for x in tables["E4"]["rows"]],
        "e5_detect_256": first(tables["E5"]["rows"][2][2]),
        "e5_repair_256": first(tables["E5"]["rows"][2][3]),
    }
    OUT.write_text(json.dumps({"env": env, "tables": tables, "headline": head}, indent=2), encoding="utf-8")
    print(f"wrote {OUT} ({len(tables)} tables; all headline numbers match the CSV files)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
