"""Phase 5: turns experiments/<exp>/results.csv into PNG plots and experiments/summary.md.

    experiments/.venv/Scripts/python experiments/plot.py [experiments-folder]

Each plot shows the mean of the runs; whiskers span the minimum to the maximum run.
Experiments whose CSV is missing are skipped.
"""
from __future__ import annotations

import csv
import statistics
import sys
from collections import defaultdict
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

# Reference palette (dataviz skill), light mode. Slot 1 blue, slot 2 orange; text in neutral inks.
BLUE, ORANGE = "#257de0", "#f47230"
TEXT, TEXT2, GRID, SURFACE = "#191919", "#666666", "#e6e6e6", "#ffffff"
SHADE_LEAD, SHADE_CUT = "#f3f3f3", "#e2e2e2"

plt.rcParams.update({
    "figure.dpi": 110, "savefig.dpi": 150, "font.size": 10,
    "axes.edgecolor": "#bdbdbd", "axes.labelcolor": TEXT, "axes.titlesize": 11, "axes.titleweight": "bold",
    "axes.titlecolor": TEXT, "axes.titlelocation": "left", "axes.grid": True, "axes.axisbelow": True,
    "axes.spines.top": False, "axes.spines.right": False, "grid.color": GRID, "grid.linewidth": 0.8,
    "xtick.color": TEXT2, "ytick.color": TEXT2, "legend.frameon": False, "figure.facecolor": SURFACE,
    "lines.linewidth": 2, "lines.markersize": 7,
})


def read(path: Path) -> list[dict]:
    if not path.exists():
        return []
    with path.open(encoding="utf-8-sig", newline="") as f:
        rows = list(csv.DictReader(f))
    bad = [r for r in rows if r.get("ok") == "0"]  # a failed run must never be averaged in
    if bad:
        print(f"  WARNING: {len(bad)} failed run(s) in {path} are ignored")
    return [r for r in rows if r.get("ok") != "0"]


def num(v) -> float:
    try:
        return float(v)
    except (TypeError, ValueError):
        return float("nan")


def stats(values: list[float]) -> tuple[float, float, float]:
    v = [x for x in values if x == x]
    if not v:
        return float("nan"), float("nan"), float("nan")
    return statistics.fmean(v), min(v), max(v)


def cell(values: list[float], digits: int = 2) -> str:
    m, lo, hi = stats(values)
    if m != m:
        return "n/a"
    if len(values) == 1 or lo == hi:
        return f"{m:.{digits}f}"
    return f"{m:.{digits}f} ({lo:.{digits}f} to {hi:.{digits}f})"


def whiskers(groups: list[list[float]]):
    means, lo, hi = [], [], []
    for g in groups:
        m, a, b = stats(g)
        means.append(m)
        lo.append(m - a)
        hi.append(b - m)
    return means, [lo, hi]


def bars(ax, labels, groups, colors, fmt="{:.1f}", unit=""):
    means, err = whiskers(groups)
    x = range(len(labels))
    ax.bar(x, means, width=0.55, color=colors, edgecolor=SURFACE, linewidth=2, zorder=2)
    ax.errorbar(x, means, yerr=err, fmt="none", ecolor=TEXT2, elinewidth=1.2, capsize=5, zorder=3)
    top = max((m + e) for m, e in zip(means, err[1]) if m == m) if any(m == m for m in means) else 1
    for i, m in enumerate(means):  # direct labels (orange is below 3:1 contrast: labels carry the value)
        if m == m:
            ax.text(i, m + err[1][i] + 0.02 * top, fmt.format(m) + unit, ha="center", va="bottom", color=TEXT, fontsize=9)
    ax.set_xticks(list(x), labels)
    ax.set_ylim(0, top * 1.18 if top > 0 else 1)
    ax.grid(axis="x", visible=False)


def note(fig, text):
    fig.text(0.01, 0.005, text, color=TEXT2, fontsize=8, ha="left", va="bottom")


def save(fig, path: Path):
    fig.tight_layout(rect=(0, 0.04, 1, 1))
    fig.savefig(path, facecolor=SURFACE)
    plt.close(fig)
    print(f"  wrote {path}")


# ---------------------------------------------------------------- E1
def e1(root: Path, md: list[str]):
    rows = read(root / "e1" / "results.csv")
    if not rows:
        return
    by = {m: [r for r in rows if r["mode"] == m] for m in ("off", "on")}
    col = lambda mode, k: [num(r[k]) for r in by[mode]]
    r0 = rows[0]
    title = f"{r0['mb']} MB, zones B and C off for {r0['cut_s']} s, lead time {r0['lead_s']} s"
    runs = f"{len(by['off'])} run(s) OFF, {len(by['on'])} run(s) ON"

    fig, axes = plt.subplots(1, 3, figsize=(11, 3.8))
    labels = ["pre-copy OFF\n(repair after)", "pre-copy ON\n(copy before)"]
    for ax, key, ttl, unit, f in [
        (axes[0], "at_risk_chunk_s", "At-risk chunk-seconds\n(fewer than 2 powered copies)", "", "{:.1f}"),
        (axes[1], "lat_max_ms", "Worst probe read latency (ms)", "", "{:.0f}"),
        (axes[2], "probe_timeouts", "Probe reads with a timeout", "", "{:.1f}"),
    ]:
        bars(ax, labels, [col("off", key), col("on", key)], [ORANGE, BLUE], fmt=f, unit=unit)
        ax.set_title(ttl)
    fig.suptitle(f"E1: pre-emptive replication vs reactive repair ({title})", x=0.01, ha="left",
                 fontweight="bold", color=TEXT)
    note(fig, f"Bars: mean; whiskers: min to max over {runs}. Copies counted on physically powered nodes.")
    save(fig, root / "e1" / "e1_comparison.png")

    tl = read(root / "e1" / "timeline.csv")
    if tl:
        run1 = min(int(r["run"]) for r in tl)
        fig, ax = plt.subplots(figsize=(10, 3.8))
        lead, cut = num(r0["lead_s"]), num(r0["cut_s"])
        ax.axvspan(-lead, 0, color=SHADE_LEAD, zorder=0)
        ax.axvspan(0, cut, color=SHADE_CUT, zorder=0)
        total = 0
        for mode, color, name in (("off", ORANGE, "pre-copy OFF"), ("on", BLUE, "pre-copy ON")):
            pts = [r for r in tl if r["mode"] == mode and int(r["run"]) == run1]
            if not pts:
                continue
            t = [num(r["t"]) for r in pts]
            risk = [num(r["c0"]) + num(r["c1"]) for r in pts]
            total = max(total, sum(num(pts[0][c]) for c in ("c0", "c1", "c2", "c3")))
            ax.step(t, risk, where="post", color=color, label=name, zorder=3 if mode == "off" else 4)
        ax.set_xlim(-lead - 5, cut + 9)
        ax.set_ylim(-0.03 * max(total, 1), max(total, 1) * 1.12)  # a line at 0 stays visible
        ymax = ax.get_ylim()[1]
        ax.text(-lead / 2, ymax * 0.97, "lead window", ha="center", va="top", color=TEXT2, fontsize=9)
        ax.text(cut / 2, ymax * 0.97, "zones B and C without power", ha="center", va="top", color=TEXT2, fontsize=9)
        ax.set_xlabel("seconds from the start of the power cut")
        ax.set_ylabel("chunks with < 2 powered copies")
        ax.set_title(f"E1 timeline, run {run1}: chunks at risk during the blackout ({total:.0f} chunks in total)")
        ax.legend(loc="center right")
        note(fig, "Sampled once per second by the coordinator; the samples pause while a probe read waits for a timeout.")
        save(fig, root / "e1" / "e1_timeline.png")

    md += [f"## E1: blackout ({title}; {runs})", "",
           "| metric | pre-copy OFF | pre-copy ON |", "|---|---|---|"]
    for key, name, dg in [
        ("at_risk_chunk_s", "at-risk chunk-seconds (< 2 powered copies)", 1),
        ("unavail_chunk_s", "unavailable chunk-seconds (0 copies)", 1),
        ("under3_chunk_s", "chunk-seconds below 3 copies", 1),
        ("probes", "probe reads", 1), ("probes_ok", "  ok", 1), ("probe_timeouts", "  with a timeout", 1),
        ("probe_degraded", "  degraded", 1), ("probe_failed", "  failed", 1),
        ("lat_avg_ms", "probe latency, average (ms)", 0), ("lat_max_ms", "probe latency, max (ms)", 0),
        ("precopy_copies", "copies made before the cut", 0), ("precopy_mb", "MB copied before the cut", 1),
        ("protected_s", "seconds from lead start to protected", 2), ("trimmed", "surplus copies trimmed", 0),
    ]:
        off = "n/a" if key == "protected_s" else cell(col("off", key), dg)  # OFF never protects
        on = cell(col("on", key), dg)
        md.append(f"| {name} | {off} | {on} |")
    md.append("")


# ---------------------------------------------------------------- E2
def e2(root: Path, md: list[str]):
    rows = read(root / "e2" / "results.csv")
    if not rows:
        return
    t1 = {r["run"]: num(r["seconds"]) for r in rows if r["threads"] == "1"}
    by = defaultdict(lambda: {"s": [], "sp": [], "mbps": []})
    for r in rows:
        p = int(r["threads"])
        by[p]["s"].append(num(r["seconds"]))
        by[p]["mbps"].append(num(r["mbps"]))
        if r["run"] in t1:
            by[p]["sp"].append(t1[r["run"]] / num(r["seconds"]))
    ps = sorted(by)
    means, err = whiskers([by[p]["sp"] for p in ps])
    fig, ax = plt.subplots(figsize=(6.4, 4.2))
    ax.plot(ps, ps, linestyle="--", color=TEXT2, linewidth=1.2, label="ideal (speedup = threads)")
    ax.errorbar(ps, means, yerr=err, color=BLUE, marker="o", capsize=4, label="measured")
    for p, m in zip(ps, means):
        ax.annotate(f"{m:.2f}x", (p, m), textcoords="offset points", xytext=(8, -12), color=TEXT, fontsize=9)
    ax.set_xticks(ps)
    ax.set_xlabel("OpenMP threads")
    ax.set_ylabel("speedup  T1 / Tp")
    ax.set_title(f"E2: SHA-256 hashing of {rows[0]['mb']} MB in 1 MB chunks")
    ax.legend(loc="upper left")
    note(fig, f"Mean; whiskers min to max over {len(t1)} run(s). See env.txt for cores; threads above the core count share cores.")
    save(fig, root / "e2" / "e2_speedup.png")

    md += [f"## E2: OpenMP hashing ({rows[0]['mb']} MB, {len(t1)} run(s))", "",
           "| threads | time (s) | MB/s | speedup | efficiency |", "|---|---|---|---|---|"]
    for p in ps:
        eff = [s / p for s in by[p]["sp"]]
        md.append(f"| {p} | {cell(by[p]['s'], 3)} | {cell(by[p]['mbps'], 0)} | {cell(by[p]['sp'], 2)} | {cell(eff, 2)} |")
    md.append("")


# ---------------------------------------------------------------- E3
def e3(root: Path, md: list[str]):
    rows = read(root / "e3" / "results.csv")
    if not rows:
        return
    series = list(dict.fromkeys(r["series"] for r in rows))
    colors = {s: c for s, c in zip(series, (BLUE, ORANGE))}
    fig, axes = plt.subplots(1, 2, figsize=(11, 4), sharey=False)
    for ax, key, ttl in ((axes[0], "put_mbps", "Upload (MB/s)"), (axes[1], "get_mbps", "Download (MB/s)")):
        for s in series:
            nodes = sorted({int(r["nodes"]) for r in rows if r["series"] == s})
            groups = [[num(r[key]) for r in rows if r["series"] == s and int(r["nodes"]) == n] for n in nodes]
            means, err = whiskers(groups)
            ax.errorbar(nodes, means, yerr=err, color=colors[s], marker="o", capsize=4, label=s)
        ax.set_xticks(range(1, 7))
        ax.set_xlabel("storage nodes")
        ax.set_title(ttl)
        ax.set_ylim(bottom=0)
    axes[0].legend(loc="lower left")
    fig.suptitle(f"E3: throughput vs number of storage nodes ({rows[0]['mb']} MB file)", x=0.01, ha="left",
                 fontweight="bold", color=TEXT)
    note(fig, "Mean; whiskers min to max. All ranks share one machine's CPU, memory and disk (see env.txt).")
    save(fig, root / "e3" / "e3_scaling.png")

    md += [f"## E3: scaling with storage nodes ({rows[0]['mb']} MB)", "",
           "| series | nodes | copies | upload MB/s | download MB/s |", "|---|---|---|---|---|"]
    for s in series:
        for n in sorted({int(r["nodes"]) for r in rows if r["series"] == s}):
            g = [r for r in rows if r["series"] == s and int(r["nodes"]) == n]
            md.append(f"| {s} | {n} | {g[0]['replicas']} | {cell([num(r['put_mbps']) for r in g], 1)} | "
                      f"{cell([num(r['get_mbps']) for r in g], 1)} |")
    md.append("")


# ---------------------------------------------------------------- E4
def e4(root: Path, md: list[str]):
    rows = read(root / "e4" / "results.csv")
    if not rows:
        return
    ns = sorted({int(r["replicas"]) for r in rows})
    g = lambda n, k: [num(r[k]) for r in rows if int(r["replicas"]) == n]
    labels = [f"N = {n}" for n in ns]
    fig, axes = plt.subplots(1, 3, figsize=(11, 3.8))
    bars(axes[0], labels, [g(n, "put_mbps") for n in ns], [BLUE] * len(ns))
    axes[0].set_title("Upload (MB/s)")
    bars(axes[1], labels, [g(n, "get_mbps") for n in ns], [BLUE] * len(ns))
    axes[1].set_title("Download (MB/s)")
    bars(axes[2], labels, [g(n, "disk_mb") for n in ns], [BLUE] * len(ns), fmt="{:.0f}")
    axes[2].set_title("Disk used (MB)")
    fig.suptitle(f"E4: cost of replication, {rows[0]['mb']} MB file on 6 nodes (N = copies per chunk)", x=0.01,
                 ha="left", fontweight="bold", color=TEXT)
    note(fig, "Mean; whiskers min to max. Write quorum W = min(2, N).")
    save(fig, root / "e4" / "e4_replication.png")

    md += [f"## E4: replication overhead ({rows[0]['mb']} MB, 6 nodes)", "",
           "| copies N | upload MB/s | upload s | download MB/s | disk MB |", "|---|---|---|---|---|"]
    for n in ns:
        md.append(f"| {n} | {cell(g(n, 'put_mbps'), 1)} | {cell(g(n, 'put_s'), 2)} | {cell(g(n, 'get_mbps'), 1)} | "
                  f"{cell(g(n, 'disk_mb'), 0)} |")
    md.append("")


# ---------------------------------------------------------------- E5
def e5(root: Path, md: list[str]):
    rows = read(root / "e5" / "results.csv")
    if not rows:
        return
    sizes = sorted({int(r["mb"]) for r in rows})
    g = lambda m, k: [num(r[k]) for r in rows if int(r["mb"]) == m]
    det = [stats(g(m, "detect_s"))[0] for m in sizes]
    rep = [stats(g(m, "repair_s"))[0] for m in sizes]
    tot_means, tot_err = whiskers([g(m, "total_s") for m in sizes])
    fig, ax = plt.subplots(figsize=(7, 4.2))
    x = list(range(len(sizes)))
    ax.bar(x, det, width=0.55, color=BLUE, edgecolor=SURFACE, linewidth=2, label="detection (heartbeat timeout)", zorder=2)
    ax.bar(x, rep, width=0.55, bottom=det, color=ORANGE, edgecolor=SURFACE, linewidth=2, label="repair (copying)", zorder=2)
    ax.errorbar(x, tot_means, yerr=tot_err, fmt="none", ecolor=TEXT2, capsize=5, zorder=3)
    for i, m in enumerate(sizes):
        ax.text(i, tot_means[i] + tot_err[1][i] + 0.08, f"{det[i]:.2f} + {rep[i]:.2f} s", ha="center", va="bottom",
                color=TEXT, fontsize=9)
    chunks = [stats(g(m, "chunks_on_node"))[0] for m in sizes]
    ax.set_xticks(x, [f"{m} MB\n({c:.0f} chunks on node 3)" for m, c in zip(sizes, chunks)])
    ax.set_ylabel("seconds after the crash")
    ax.set_ylim(0, max(t + e for t, e in zip(tot_means, tot_err[1])) * 1.25)
    ax.grid(axis="x", visible=False)
    ax.set_title("E5: crash of node 3 until every chunk is back at 3 copies")
    ax.legend(loc="upper left")
    note(fig, "Bars: mean detection + mean repair; whiskers: min to max of the total.")
    save(fig, root / "e5" / "e5_recovery.png")

    md += ["## E5: crash recovery time (node 3)", "",
           "| file MB | chunks on node | detection (s) | repair (s) | total (s) | repair MB/s |", "|---|---|---|---|---|---|"]
    for m in sizes:
        md.append(f"| {m} | {cell(g(m, 'chunks_on_node'), 0)} | {cell(g(m, 'detect_s'))} | {cell(g(m, 'repair_s'))} | "
                  f"{cell(g(m, 'total_s'))} | {cell(g(m, 'repair_mbps'), 1)} |")
    md.append("")


def main() -> int:
    root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent
    md = ["# ShardVault experiment results", "",
          "Values are the mean, with the minimum to the maximum run in brackets. Machine: see `env.txt`.", ""]
    env = root / "env.txt"
    if env.exists():
        md += ["```", env.read_text(encoding="utf-8-sig").strip(), "```", ""]
    for f in (e1, e2, e3, e4, e5):
        f(root, md)
    disturbed = [(d.name, r) for d in sorted(root.glob("e?")) for r in read(d / "disturbed.csv")]
    md += ["## Disturbed runs", "",
           "A run is disturbed when the coordinator paused for more than 5 s (normal: below 0.4 s), because the machine "
           "paused a process. Such runs are kept here, repeated, and not used in the tables above.", ""]
    if disturbed:
        md += ["| experiment | run | longest pause of the coordinator (s) |", "|---|---|---|"]
        md += [f"| {e.upper()} | {r['what']} | {r['max_poll_gap_s']} |" for e, r in disturbed]
    else:
        md.append("None: every run had a coordinator pause below 5 s.")
    md.append("")
    (root / "summary.md").write_text("\n".join(md) + "\n", encoding="utf-8")
    print(f"  wrote {root / 'summary.md'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
