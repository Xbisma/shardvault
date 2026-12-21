"""Phase 6: draws the three diagrams of the report (architecture, upload sequence, blackout timeline)
and copies the six experiment plots into report/figures/.

    report/.venv/Scripts/python report/make_figures.py

The diagrams are schematic (not measured); the measured plots come from experiments/*/*.png.
"""
from __future__ import annotations

import shutil
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
from matplotlib.patches import FancyBboxPatch  # noqa: E402

HERE = Path(__file__).resolve().parent
FIG = HERE / "figures"
EXP = HERE.parent / "experiments"

BLUE, ORANGE, GREEN = "#257de0", "#f47230", "#2a9d5c"
TEXT, TEXT2, GRID = "#191919", "#666666", "#e6e6e6"
ZONE = {"A": "#dce9fb", "B": "#fde5d8", "C": "#dff1e6"}
ZONE_EDGE = {"A": BLUE, "B": ORANGE, "C": GREEN}

plt.rcParams.update({"font.size": 10, "figure.facecolor": "white", "savefig.dpi": 170})


def box(ax, x, y, w, h, text, fc="#ffffff", ec="#9a9a9a", fs=9, bold=False, lw=1.2):
    ax.add_patch(FancyBboxPatch((x, y), w, h, boxstyle="round,pad=0.02,rounding_size=0.08", fc=fc, ec=ec, lw=lw))
    ax.text(x + w / 2, y + h / 2, text, ha="center", va="center", fontsize=fs, color=TEXT,
            fontweight="bold" if bold else "normal", linespacing=1.25)


def arrow(ax, p, q, text="", color=TEXT2, style="-|>", ls="-", fs=8, off=(0, 0.08), both=False):
    ax.annotate("", xy=q, xytext=p, arrowprops=dict(arrowstyle="<|-|>" if both else style, color=color, lw=1.3, ls=ls,
                                                   shrinkA=0, shrinkB=0))
    if text:
        ax.text((p[0] + q[0]) / 2 + off[0], (p[1] + q[1]) / 2 + off[1], text, ha="center", va="bottom", fontsize=fs, color=color)


def architecture() -> None:
    fig, ax = plt.subplots(figsize=(9.2, 5.0))
    ax.set_xlim(0, 12.2)
    ax.set_ylim(0, 6.6)
    ax.axis("off")
    # left column: dashboard stack
    box(ax, 0.1, 4.7, 2.3, 1.1, "React dashboard\n(browser, :5173)", fs=9)
    box(ax, 0.1, 2.75, 2.3, 1.1, "FastAPI\n(Python, :8000)", fs=9)
    arrow(ax, (1.25, 4.7), (1.25, 3.85), "HTTP / JSON", off=(0.75, -0.1))
    # MPI region
    ax.add_patch(FancyBboxPatch((3.5, 0.25), 8.5, 6.1, boxstyle="round,pad=0.02,rounding_size=0.12", fc="#fafafa", ec="#bdbdbd", lw=1.2, ls="--"))
    ax.text(3.7, 6.12, "mpiexec -n 7: 7 separate processes,\nno shared memory", fontsize=8.5, color=TEXT2, va="center")
    box(ax, 3.75, 2.3, 3.1, 2.0, "Rank 0: Coordinator\nmetadata, placement, quorum\nheartbeat monitor, repair\npower schedule\nbridge threads",
        fc="#ffffff", ec=TEXT, fs=8.2, bold=False, lw=1.6)
    arrow(ax, (2.4, 3.3), (3.75, 3.3), "TCP\n:7070", off=(0, 0.1), both=True)
    # zones
    x0 = 7.6
    for i, (z, ranks) in enumerate([("A", (1, 2)), ("B", (3, 4)), ("C", (5, 6))]):
        y = 4.55 - i * 1.95
        ax.add_patch(FancyBboxPatch((x0, y), 4.1, 1.5, boxstyle="round,pad=0.02,rounding_size=0.08", fc=ZONE[z], ec=ZONE_EDGE[z], lw=1.4))
        ax.text(x0 + 0.12, y + 1.32, f"Zone {z}  ·  power line {i + 1}", fontsize=8.5, color=TEXT, va="center", fontweight="bold")
        for j, r in enumerate(ranks):
            box(ax, x0 + 0.2 + j * 1.95, y + 0.15, 1.75, 0.85, f"Rank {r}\nstorage node\ndata/node_{r}/", fs=8, fc="#ffffff", ec=ZONE_EDGE[z])
        arrow(ax, (6.85, 3.3), (x0, y + 0.75), "", color=TEXT2, both=True)
    ax.text(7.2, 3.5, "MPI", fontsize=8, color=TEXT2, ha="center")
    ax.text(0.1, 0.55, "Each chunk (1 MB, named by its SHA-256)\nhas one copy in each of the three zones.", fontsize=8.5, color=TEXT2, va="center")
    fig.savefig(FIG / "fig_architecture.png", bbox_inches="tight")
    plt.close(fig)


def upload_sequence() -> None:
    fig, ax = plt.subplots(figsize=(9.2, 5.3))
    ax.set_xlim(0, 10)
    ax.set_ylim(0, 8.4)
    ax.axis("off")
    lanes = [("Client\n(API)", 0.9), ("Coordinator\n(rank 0)", 3.3), ("OpenMP\nthreads", 5.2), ("Nodes in zones\nA, B, C", 8.2)]
    for name, x in lanes:
        box(ax, x - 0.85, 7.55, 1.7, 0.7, name, fs=8.5, fc="#f2f2f2")
        ax.plot([x, x], [0.2, 7.55], color="#bdbdbd", lw=1, ls=(0, (4, 3)))
    X = dict(zip("cpom", [l[1] for l in lanes]))

    def msg(y, a, b, text, color=TEXT, ls="-"):
        ax.annotate("", xy=(X[b], y), xytext=(X[a], y), arrowprops=dict(arrowstyle="-|>", color=color, lw=1.3, ls=ls))
        ax.text((X[a] + X[b]) / 2, y + 0.1, text, ha="center", va="bottom", fontsize=8, color=color, bbox=dict(fc="white", ec="none", pad=1.2))

    msg(6.8, "c", "p", "put file")
    ax.text(X["p"] + 0.25, 6.2, "cut into 1 MB chunks", fontsize=8, color=TEXT2, va="center", bbox=dict(fc="white", ec="none", pad=1.2))
    msg(5.6, "p", "o", "hash chunks in parallel", color=BLUE)
    msg(5.0, "o", "p", "SHA-256 per chunk (= chunk id)", color=BLUE)
    msg(4.2, "p", "m", "PUT_CHUNK to 3 live nodes (one per zone)")
    ax.text(X["m"] - 0.1, 3.6, "each node verifies the hash,\nwrites the file, replies", fontsize=8, color=TEXT2, va="center", ha="center", bbox=dict(fc="white", ec="none", pad=1.2))
    msg(2.85, "m", "p", "PUT_ACK (2 of 3 is enough: W = 2)", color=GREEN)
    ax.text(X["p"] + 0.25, 2.2, "commit the chunk in the metadata", fontsize=8, color=TEXT2, va="center", bbox=dict(fc="white", ec="none", pad=1.2))
    msg(1.4, "p", "c", "upload done when every chunk is committed", color=GREEN)
    fig.savefig(FIG / "fig_upload_sequence.png", bbox_inches="tight")
    plt.close(fig)


def blackout() -> None:
    fig, axes = plt.subplots(2, 1, figsize=(9.2, 5.6), sharex=True)
    t0, t1 = -30, 60  # lead window starts at -30, cut at 0, power back at +60 (scale in seconds)
    for ax, mode in zip(axes, ("off", "on")):
        ax.set_xlim(-35, 66)
        ax.set_ylim(0, 3.4)
        ax.axis("off")
        ax.add_patch(plt.Rectangle((0, 0.2), 60, 2.4, fc="#eeeeee", ec="none"))
        ax.text(30, 2.45, "zones B and C without power", ha="center", va="center", fontsize=8.5, color=TEXT2)
        ax.axvline(0, color=TEXT, lw=1)
        ax.text(0, 3.05, "cut starts", ha="center", fontsize=8.5, color=TEXT, bbox=dict(fc="white", ec="none", pad=1.5))
        ax.axvline(60, color=TEXT, lw=1, ls=":")
        ax.text(60, 3.05, "power back", ha="center", fontsize=8.5, color=TEXT, bbox=dict(fc="white", ec="none", pad=1.5))
        if mode == "off":
            ax.set_title("Pre-copy OFF: the coordinator learns about the cut only from silence", loc="left", fontsize=10, fontweight="bold")
            ax.add_patch(plt.Rectangle((0, 0.45), 3, 0.7, fc=ORANGE, ec="none"))
            ax.text(1.5, 0.8, "", ha="center")
            ax.text(5, 0.8, "AT RISK: only 1 powered copy; a read that hits a silent node\n"
                            "waits for a 2 s timeout (node declared dead after 3 s, then repair)", fontsize=8.5, va="center", color=TEXT)
            ax.text(-33, 1.9, "nothing happens\nbefore the cut", fontsize=8.5, color=TEXT2, va="center")
        else:
            ax.set_title("Pre-copy ON: the schedule is known, chunks are copied before the cut", loc="left", fontsize=10, fontweight="bold")
            ax.add_patch(plt.Rectangle((-30, 0.45), 2.4, 0.7, fc=BLUE, ec="none"))
            ax.add_patch(plt.Rectangle((-27.6, 0.45), 87.6, 0.7, fc=GREEN, ec="none"))
            ax.text(-34, 1.3, "lead window starts: zones B and C\nbecome LEAVING; every chunk is copied\nto the staying zone (about 2.4 s for 256 MB)", fontsize=8.5, va="bottom", color=TEXT)
            ax.text(30, 0.8, "protected: 2 powered copies of every chunk; no at-risk time, no timeouts",
                    ha="center", va="center", fontsize=8.5, color="white", fontweight="bold")
    axes[1].set_ylim(0, 3.4)
    fig.text(0.5, 0.01, "time (not to scale; the experiment uses a 30 s lead window and a 60 s cut)", ha="center", fontsize=8.5, color=TEXT2)
    fig.tight_layout(rect=(0, 0.03, 1, 1))
    fig.savefig(FIG / "fig_blackout_schematic.png", bbox_inches="tight")
    plt.close(fig)


def copy_plots() -> None:
    for p in sorted(EXP.glob("e?/*.png")):
        shutil.copy2(p, FIG / p.name)
        print("  copied", p.name)


if __name__ == "__main__":
    FIG.mkdir(exist_ok=True)
    architecture()
    upload_sequence()
    blackout()
    copy_plots()
    print("figures in", FIG)
