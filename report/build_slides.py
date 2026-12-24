"""Phase 6: builds report/ShardVault_Slides.pptx (14 slides, speaker notes) from report/tables.json and report/figures/.

    report/.venv/Scripts/python report/build_slides.py

Text between [[double brackets]] is a placeholder and is highlighted in the deck.
"""
from __future__ import annotations

import json
import re
from pathlib import Path

from PIL import Image
from pptx import Presentation
from pptx.dml.color import RGBColor
from pptx.enum.shapes import MSO_SHAPE
from pptx.enum.text import MSO_ANCHOR, PP_ALIGN
from pptx.util import Emu, Inches, Pt

HERE = Path(__file__).resolve().parent
FIG = HERE / "figures"
D = json.loads((HERE / "tables.json").read_text(encoding="utf-8"))
T, H = D["tables"], D["headline"]

BLUE = RGBColor(0x1F, 0x4E, 0x8C)
ACCENT = RGBColor(0x25, 0x7D, 0xE0)
ORANGE = RGBColor(0xF4, 0x72, 0x30)
GREEN = RGBColor(0x2A, 0x9D, 0x5C)
INK = RGBColor(0x19, 0x19, 0x19)
GREY = RGBColor(0x66, 0x66, 0x66)
LIGHT = RGBColor(0xF1, 0xF5, 0xFA)
YELLOW = RGBColor(0xFF, 0xF2, 0x7A)
FONT = "Calibri"

prs = Presentation()
prs.slide_width, prs.slide_height = Inches(13.333), Inches(7.5)
BLANK = prs.slide_layouts[6]
SW, SH = 13.333, 7.5


def first(s: str) -> float:
    return float(re.match(r"-?\d+(?:\.\d+)?", s).group(0))


def style_run(r, size, bold=False, color=INK, italic=False):
    r.font.name = FONT
    r.font.size = Pt(size)
    r.font.bold = bold
    r.font.italic = italic
    r.font.color.rgb = color


def add_runs(p, text, size, color=INK, bold=False):
    for part in re.split(r"(\*\*.+?\*\*|\[\[.+?\]\])", text):
        if not part:
            continue
        if part.startswith("**"):
            r = p.add_run()
            r.text = part[2:-2]
            style_run(r, size, True, color)
        elif part.startswith("[["):
            r = p.add_run()
            r.text = "[" + part[2:-2] + "]"
            style_run(r, size, bold, INK)
            rPr = r._r.get_or_add_rPr()
            hl = rPr.makeelement("{http://schemas.openxmlformats.org/drawingml/2006/main}highlight", {})
            clr = hl.makeelement("{http://schemas.openxmlformats.org/drawingml/2006/main}srgbClr", {"val": "FFF27A"})
            hl.append(clr)
            rPr.append(hl)
        else:
            r = p.add_run()
            r.text = part
            style_run(r, size, bold, color)


def textbox(slide, x, y, w, h, paras, size=20, color=INK, bold=False, align=PP_ALIGN.LEFT, anchor=MSO_ANCHOR.TOP, space=8, bullet=False):
    tb = slide.shapes.add_textbox(Inches(x), Inches(y), Inches(w), Inches(h))
    tf = tb.text_frame
    tf.word_wrap = True
    tf.vertical_anchor = anchor
    tf.margin_left = tf.margin_right = Inches(0.05)
    for i, t in enumerate(paras if isinstance(paras, list) else [paras]):
        p = tf.paragraphs[0] if i == 0 else tf.add_paragraph()
        p.alignment = align
        p.space_after = Pt(space)
        if bullet:
            t = "•  " + t
        add_runs(p, t, size, color, bold)
    return tb


def slide_with_title(title, notes, subtitle=None):
    s = prs.slides.add_slide(BLANK)
    bar = s.shapes.add_shape(MSO_SHAPE.RECTANGLE, 0, 0, Inches(0.22), prs.slide_height)
    bar.fill.solid()
    bar.fill.fore_color.rgb = BLUE
    bar.line.fill.background()
    textbox(s, 0.6, 0.35, 12.2, 0.9, title, size=32, color=BLUE, bold=True, anchor=MSO_ANCHOR.MIDDLE)
    if subtitle:
        textbox(s, 0.6, 1.2, 12.2, 0.5, subtitle, size=18, color=GREY)
    s.notes_slide.notes_text_frame.text = notes
    n = len(prs.slides)
    textbox(s, 12.0, 7.0, 1.2, 0.35, f"{n}", size=11, color=GREY, align=PP_ALIGN.RIGHT)
    return s


def picture(slide, name, x, y, w, h):
    """Places the picture inside the box (x, y, w, h), keeping its aspect ratio, centred."""
    iw, ih = Image.open(FIG / name).size
    scale = min(w / iw, h / ih)
    pw, ph = iw * scale, ih * scale
    slide.shapes.add_picture(str(FIG / name), Inches(x + (w - pw) / 2), Inches(y + (h - ph) / 2), Inches(pw), Inches(ph))


def card(slide, x, y, w, h, big, small, color=BLUE, big_size=44):
    box = slide.shapes.add_shape(MSO_SHAPE.ROUNDED_RECTANGLE, Inches(x), Inches(y), Inches(w), Inches(h))
    box.adjustments[0] = 0.06
    box.fill.solid()
    box.fill.fore_color.rgb = LIGHT
    box.line.color.rgb = RGBColor(0xD0, 0xDA, 0xE8)
    textbox(slide, x + 0.15, y + 0.12, w - 0.3, h * 0.55, big, size=big_size, color=color, bold=True, align=PP_ALIGN.CENTER, anchor=MSO_ANCHOR.MIDDLE, space=0)
    textbox(slide, x + 0.15, y + h * 0.58, w - 0.3, h * 0.4, small, size=15, color=GREY, align=PP_ALIGN.CENTER, space=0)


# numbers
atrisk_off, atrisk_on = H["e1_atrisk_off"], H["e1_atrisk_on"]
e2_8 = H["e2_speedup8"]
e4_up = H["e4_up"]
e5_total = T["E5"]["rows"][2][4].split(" (")[0]

# ---------------------------------------------------------------- 1 title
s = prs.slides.add_slide(BLANK)
bg = s.shapes.add_shape(MSO_SHAPE.RECTANGLE, 0, 0, prs.slide_width, prs.slide_height)
bg.fill.solid()
bg.fill.fore_color.rgb = BLUE
bg.line.fill.background()
textbox(s, 0.9, 1.7, 11.5, 1.3, "ShardVault", size=66, color=RGBColor(255, 255, 255), bold=True)
textbox(s, 0.9, 3.0, 11.5, 0.8, "Cloud storage that gets ready before the electricity goes", size=28, color=RGBColor(0xDC, 0xE9, 0xFB))
textbox(s, 0.9, 4.0, 11.5, 1.0, "Fault-tolerant distributed storage with MPI and OpenMP", size=20, color=RGBColor(255, 255, 255))
textbox(s, 0.9, 5.4, 11.5, 1.4, ["Bisma Maheen  ·  Jawad Mansoor  ·  Tania Khawar", "[[COURSE CODE AND NAME]]  ·  [[INSTRUCTOR]]  ·  December 2026"], size=18, color=RGBColor(255, 255, 255))
s.notes_slide.notes_text_frame.text = (
    "Introduce the team and the project in one sentence: ShardVault is a small distributed file store that uses the published load-shedding schedule "
    "to copy data before a power cut instead of reacting after it. About 12 minutes plus a live demo."
)

# ---------------------------------------------------------------- 2 problem
s = slide_with_title(
    "The problem: planned blackouts look like random failures",
    "Storage systems keep copies so they survive a failed machine. They react: silence, then timeout, then repair. For load shedding this is the wrong tool: "
    "the cut is announced, many nodes vanish at the same moment, and the data is exposed during the repair. The schedule exists, but nobody uses it.",
)
textbox(s, 0.6, 1.6, 6.3, 4.8, [
    "Load shedding is **scheduled**, per zone, on a timetable.",
    "A normal system treats it as a crash: it notices the silence after a timeout and **only then** rebuilds copies.",
    "Many nodes disappear at once, so chunks that lived in that zone are exposed until repair finishes.",
    "Reads that hit a silent node wait for a **timeout**.",
], size=22, bullet=True, space=14)
card(s, 7.4, 1.8, 5.3, 1.9, "known in advance", "the schedule is published, yet the system ignores it", color=ORANGE, big_size=32)
card(s, 7.4, 4.0, 5.3, 1.9, "react after", "timeout, then repair: exposure and slow reads", color=GREY, big_size=32)

# ---------------------------------------------------------------- 3 idea
s = slide_with_title(
    "The idea: copy the data before the cut",
    "Three copies of every chunk on three power lines. The administrator enters the schedule. A lead time before the cut, the zone's nodes become LEAVING: "
    "they still answer reads but no longer count as copies, and the repair engine we already had copies every chunk to nodes that will stay on. "
    "After the power returns the surplus is trimmed. The point is that planned outages reuse the same machinery as crashes.",
)
steps = [
    ("1", "Spread", "3 copies of every chunk, one in each power zone"),
    ("2", "Know", "the administrator enters the load-shedding schedule"),
    ("3", "Prepare", "lead time before a cut: copy the zone's chunks to zones that stay on"),
    ("4", "Cut", "zone goes dark: data is already safe, reads stay fast"),
    ("5", "Clean up", "power back: surplus copies are trimmed"),
]
for i, (n, head, body) in enumerate(steps):
    x = 0.6 + i * 2.45
    box = s.shapes.add_shape(MSO_SHAPE.ROUNDED_RECTANGLE, Inches(x), Inches(2.0), Inches(2.3), Inches(3.3))
    box.adjustments[0] = 0.05
    box.fill.solid()
    box.fill.fore_color.rgb = LIGHT
    box.line.color.rgb = RGBColor(0xD0, 0xDA, 0xE8)
    textbox(s, x + 0.1, 2.1, 2.1, 0.8, n, size=36, color=ACCENT if i != 3 else ORANGE, bold=True, align=PP_ALIGN.CENTER)
    textbox(s, x + 0.1, 2.95, 2.1, 0.5, head, size=22, color=BLUE, bold=True, align=PP_ALIGN.CENTER)
    textbox(s, x + 0.15, 3.5, 2.0, 2.0, body, size=16, color=INK, align=PP_ALIGN.CENTER)
textbox(s, 0.6, 6.0, 12, 0.6, "Same repair engine for crashes and planned cuts: the schedule only changes **which copies count**.", size=20, color=GREY)

# ---------------------------------------------------------------- 4 architecture
s = slide_with_title(
    "Architecture: 7 MPI processes, 3 power zones",
    "Rank 0 is the coordinator: metadata, placement, quorum, heartbeat monitor, repair, power schedule. Ranks 1 to 6 are storage nodes, two per zone. "
    "The dashboard talks to FastAPI, FastAPI to the coordinator through a local TCP bridge. Bridge threads never call MPI; only the main thread does (MPI_THREAD_FUNNELED). "
    "Crashes and power cuts are simulated: the node process stays alive but goes silent.",
)
picture(s, "fig_architecture.png", 0.5, 1.4, 8.2, 5.4)
textbox(s, 8.9, 1.7, 4.2, 4.8, [
    "**Coordinator** (rank 0): metadata, placement, quorum, repair, schedule",
    "**6 storage nodes**: chunks as files named by SHA-256",
    "**Zones A, B, C** = power lines",
    "React → FastAPI → TCP bridge → MPI",
    "Faults are **simulated** on one laptop",
], size=19, bullet=True, space=12)

# ---------------------------------------------------------------- 5 PDC concepts
s = slide_with_title(
    "Where the parallel and distributed concepts are used",
    "Walk through the table: MPI for all communication, non-blocking sends for large chunks, OpenMP for hashing, a hybrid design where the coordinator hashes with threads and then sends with MPI, "
    "quorum for consistency, heartbeats for failure detection, content addressing for integrity. Mention the practical lesson that MS-MPI busy-waits in blocking calls, so nodes poll with MPI_Iprobe.",
)
rows = [
    ("MPI messages", "all coordinator ↔ node traffic: chunks, acks, heartbeats, repairs"),
    ("Non-blocking MPI", "MPI_Isend for large chunks; nodes poll with MPI_Iprobe"),
    ("OpenMP", "parallel SHA-256 of the chunks of a batch (parallel for, dynamic)"),
    ("Hybrid MPI + OpenMP", "hash with threads, send with MPI (THREAD_FUNNELED)"),
    ("Quorum", "N = 3, W = 2, R = 2, so R + W > N"),
    ("Heartbeats", "1 s interval, dead after 3 s of silence, 2 s request timeout"),
    ("Content addressing", "chunk id = SHA-256: integrity check and stale-proof"),
    ("Recovery", "node-to-node repair, pre-copy before a cut, trimming"),
]
for i, (a, b) in enumerate(rows):
    y = 1.5 + i * 0.66
    r = s.shapes.add_shape(MSO_SHAPE.RECTANGLE, Inches(0.6), Inches(y), Inches(12.1), Inches(0.6))
    r.fill.solid()
    r.fill.fore_color.rgb = LIGHT if i % 2 == 0 else RGBColor(255, 255, 255)
    r.line.fill.background()
    textbox(s, 0.7, y + 0.04, 3.5, 0.5, a, size=19, color=BLUE, bold=True, anchor=MSO_ANCHOR.MIDDLE, space=0)
    textbox(s, 4.3, y + 0.04, 8.3, 0.5, b, size=18, anchor=MSO_ANCHOR.MIDDLE, space=0)

# ---------------------------------------------------------------- 6 data path
s = slide_with_title(
    "Data path: chunk, hash in parallel, write with a quorum",
    "A file is cut into 1 MB chunks, 32 at a time to bound memory. OpenMP hashes the batch; the hash is the chunk id. "
    "Each chunk goes to three live nodes, one per zone. It is committed when two of three acknowledge, so a silent node does not block the upload; every request waits at most 2 s. "
    "A read asks two replicas and uses the first whose hash matches.",
)
picture(s, "fig_upload_sequence.png", 0.5, 1.4, 8.4, 5.4)
textbox(s, 9.1, 1.8, 4.0, 4.6, [
    "1 MB chunks, 32 per batch",
    "**OpenMP** SHA-256 = chunk id",
    "3 copies, one per zone",
    "Commit at **2 of 3** acks",
    "Read: first replica whose hash matches",
], size=19, bullet=True, space=12)

# ---------------------------------------------------------------- 7 failure handling
s = slide_with_title(
    "Failure handling: detect, repair, and do not panic",
    "Heartbeat every second; dead after more than three seconds. Repair is node to node, fewest copies first, four at a time; the data does not pass through the coordinator. "
    "The stall guard came from an experiment: when the coordinator itself did not look for more than 1.5 s, every node looked silent at once. It now gives everyone a fresh timeout instead of declaring all nodes dead.",
)
card(s, 0.6, 1.7, 3.9, 2.2, "2.4 s", "average time to detect a crashed node (timeout 3 s)", color=ACCENT)
card(s, 4.7, 1.7, 3.9, 2.2, f"{first(T['E5']['rows'][2][3]):.2f} s", "repair of a node holding 128 chunks (256 MB file)", color=GREEN)
card(s, 8.8, 1.7, 3.9, 2.2, "0", "false deaths during a machine stall (stall guard)", color=ORANGE)
textbox(s, 0.6, 4.3, 12.1, 2.4, [
    "**Repair:** fewest copies first, 4 at a time, node to node, prefer a zone without a copy",
    "**Reads and writes:** only live nodes; a silent node is skipped after 2 s",
    "**Stall guard:** if the coordinator did not look for 1.5 s, nobody is blamed (found by experiment E3)",
], size=21, bullet=True, space=12)

# ---------------------------------------------------------------- 8 power-cut feature
s = slide_with_title(
    "The power-cut feature: world and policy are separate",
    "The power simulator always runs: it executes the schedule by sending ordinary crash and restore messages. The policy, pre-copy on or off, decides whether the coordinator also reads the schedule. "
    "With it off, the same blackout happens and the coordinator only learns from silence. That makes E1 a fair comparison of one variable.",
)
picture(s, "fig_blackout_schematic.png", 0.5, 1.4, 8.3, 5.4)
textbox(s, 9.0, 1.7, 4.2, 4.8, [
    "Nodes of the zone become **LEAVING** at start − lead time",
    "Repair engine copies chunks to zones that stay on",
    "**protected** event, then the zone goes **OFF**",
    "Power back: surplus copies trimmed after 10 s",
    "Pre-copy **off** = same cut, blind coordinator",
], size=18, bullet=True, space=12)

# ---------------------------------------------------------------- 9 demo
s = slide_with_title(
    "Live demo",
    "Run the demo script in docs/demo-script.md. Pre-flight: AC power, ports 7070, 8000 and 5173 free, a 200 MB test file ready, dashboard open. "
    "Order: upload; crash a node and watch repair; schedule a 20 s cut of zones B and C with pre-copy off, then on; delete. Backup: demo_blackout.ps1 in the terminal, or the recorded video.",
)
demo = [
    ("1", "Upload a file", "dashboard shows 3 copies in 3 zones"),
    ("2", "Crash a node", "dead after about 3 s, automatic repair"),
    ("3", "Cut zones B and C, pre-copy OFF", "at-risk chunks, slow read"),
    ("4", "Same cut, pre-copy ON", "LEAVING, protected, then OFF; reads stay fast"),
    ("5", "Delete the file", "chunks removed from all nodes"),
]
for i, (n, a, b) in enumerate(demo):
    y = 1.6 + i * 1.0
    textbox(s, 0.7, y, 0.8, 0.8, n, size=34, color=ACCENT, bold=True, anchor=MSO_ANCHOR.MIDDLE, space=0)
    textbox(s, 1.6, y, 5.6, 0.8, a, size=22, color=BLUE, bold=True, anchor=MSO_ANCHOR.MIDDLE, space=0)
    textbox(s, 7.2, y, 5.6, 0.8, b, size=19, color=GREY, anchor=MSO_ANCHOR.MIDDLE, space=0)
textbox(s, 0.7, 6.55, 12, 0.5, "Fallback: scripts\\demo_blackout.ps1 (text mode) or the recorded video", size=16, color=GREY)

# ---------------------------------------------------------------- 10 E1
s = slide_with_title(
    "E1: pre-copy removes the exposure",
    "256 MB, zones B and C off for 60 s, lead time 30 s, five runs per mode, all numbers are means. Without pre-copy the chunks spent about 912 chunk-seconds with a single powered copy and worst read took about 2 seconds, "
    "because it hit a silent node and waited for the timeout. With pre-copy both are essentially zero: every chunk was protected about 2.4 s after the lead window started. "
    "Be honest: nothing was ever lost in either mode, three zones already survive two zone losses. The feature removes exposure and slow reads.",
)
card(s, 0.6, 1.55, 3.9, 1.9, f"{atrisk_off:.0f} → {atrisk_on:.0f}", "at-risk chunk-seconds, pre-copy off → on", color=ORANGE, big_size=40)
card(s, 0.6, 3.65, 3.9, 1.9, f"{H['e1_latmax_off']:.0f} → {H['e1_latmax_on']:.0f} ms", "worst probe read, off → on", color=ORANGE, big_size=34)
card(s, 0.6, 5.75, 3.9, 1.2, f"{H['e1_protected_s']:.1f} s", "until every chunk is protected (30 s lead)", color=GREEN, big_size=28)
picture(s, "e1_comparison.png", 4.8, 1.5, 8.2, 3.2)
picture(s, "e1_timeline.png", 4.8, 4.75, 8.2, 2.3)

# ---------------------------------------------------------------- 11 E2
s = slide_with_title(
    "E2: OpenMP hashing speedup",
    "SHA-256 of 256 MB in 1 MB chunks, 1, 2, 4 and 8 threads, without MPI or disk. Speedup 1.84, 3.25 and 3.97. The laptop has four physical cores, so the last four threads are hyper-threads that share execution units; "
    "memory bandwidth also limits the gain. Inside an upload, hashing is only part of the time.",
)
picture(s, "e2_speedup.png", 0.5, 1.4, 7.4, 5.5)
card(s, 8.3, 1.7, 4.5, 2.1, f"{e2_8:.2f}x", "speedup on 8 threads (efficiency 0.50)", color=ACCENT, big_size=48)
textbox(s, 8.3, 4.1, 4.6, 2.6, [
    f"{first(T['E2']['rows'][0][2]):.0f} MB/s on 1 thread, {first(T['E2']['rows'][3][2]):.0f} MB/s on 8",
    "4 physical cores, 8 hardware threads",
    "3.25x on 4 threads (efficiency 0.81)",
], size=18, bullet=True, space=10)

# ---------------------------------------------------------------- 12 E3-E5
s = slide_with_title(
    "E3 to E5: scaling, replication cost, recovery",
    "E3: with one copy per chunk the upload speed rises with the number of nodes, the download does not; all nodes share one laptop, so this is protocol behaviour, not cluster scaling. "
    "E4: three copies cost about 2.5 times the upload time of one and exactly three times the disk. E5: detection about 2.4 s, repair proportional to the data on the node, about 100 MB/s.",
)
picture(s, "e4_replication.png", 0.4, 1.5, 7.6, 5.4)
card(s, 8.3, 1.5, 4.6, 1.7, f"{e4_up[0]:.0f} → {e4_up[2]:.0f} MB/s", "E4: upload with 1 → 3 copies; disk exactly ×3", color=ORANGE, big_size=34)
card(s, 8.3, 3.4, 4.6, 1.7, f"{e5_total} s", "E5: crash of a node holding 256 MB until 3 copies again", color=GREEN, big_size=34)
card(s, 8.3, 5.3, 4.6, 1.7, "one laptop", "E3: upload grows with nodes (1 copy), download does not; protocol behaviour, not cluster scaling", color=BLUE, big_size=30)

# ---------------------------------------------------------------- 13 limitations
s = slide_with_title(
    "What the experiments found, and the limits",
    "The first runs exposed three problems in our own system: all nodes declared dead at once (stall guard), aborted uploads leaving stray chunk files (cleanup), and unexplained long pauses of the machine in one E1 run (runner repeats disturbed runs; cause not found). "
    "Then the limits: one laptop, simulated faults, single coordinator, no background check of stored copies, no authentication, schedule typed by hand.",
)
textbox(s, 0.6, 1.5, 6.1, 0.5, "Found by experiments", size=24, color=BLUE, bold=True)
textbox(s, 0.6, 2.1, 6.0, 4.6, [
    "All nodes declared dead at once → **stall guard**",
    "Failed uploads left stray chunk files → **cleanup**",
    "Unexplained long machine pauses → disturbed runs are **repeated and reported**",
], size=24, bullet=True, space=20)
textbox(s, 6.9, 1.5, 6.0, 0.5, "Limits", size=24, color=BLUE, bold=True)
textbox(s, 6.9, 2.1, 6.0, 4.6, [
    "One laptop, **simulated** crashes and cuts",
    "**Single coordinator** (no election)",
    "Metadata in JSON files; no background check of copies",
    "Schedule typed by hand; no bridge authentication",
], size=24, bullet=True, space=20)

# ---------------------------------------------------------------- 14 conclusion
s = slide_with_title(
    "Conclusion",
    "Summarise: knowing the schedule is worth something measurable; the mechanism is the existing repair engine; the experiments also improved the system. "
    "Open question: the single coordinator. Then take questions.",
)
textbox(s, 0.6, 1.6, 7.2, 4.5, [
    "A storage system gains from **knowing the load-shedding schedule**",
    f"At-risk time **{atrisk_off:.0f} → {atrisk_on:.0f}** chunk-seconds, no slow reads",
    f"OpenMP hashing **{e2_8:.2f}x** on 8 threads",
    f"Crash recovery in about **{e5_total} s** (256 MB node)",
    "Experiments found and fixed real defects",
    "Next: replicated coordinator, real schedules, several machines",
], size=26, bullet=True, space=20)
card(s, 8.4, 2.0, 4.3, 2.4, "Questions?", "thank you", color=BLUE, big_size=40)

out = HERE / "ShardVault_Slides.pptx"
prs.save(out)
print("wrote", out, f"({len(prs.slides)} slides)")
