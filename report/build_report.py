"""Phase 6: builds report/ShardVault_Report.docx from report/tables.json and report/figures/.

    report/.venv/Scripts/python report/make_tables.py
    report/.venv/Scripts/python report/make_figures.py
    report/.venv/Scripts/python report/build_report.py

All measured numbers come from tables.json (made from the experiment CSV files). Text between
[[double brackets]] is a placeholder; it is highlighted yellow in the document.
"""
from __future__ import annotations

import json
import re
from pathlib import Path

from docx import Document
from docx.enum.section import WD_ORIENT  # noqa: F401
from docx.enum.table import WD_TABLE_ALIGNMENT
from docx.enum.text import WD_ALIGN_PARAGRAPH, WD_BREAK, WD_COLOR_INDEX
from docx.oxml import OxmlElement
from docx.oxml.ns import qn
from docx.shared import Cm, Pt, RGBColor

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
FIG = HERE / "figures"
D = json.loads((HERE / "tables.json").read_text(encoding="utf-8"))
T, H, ENV = D["tables"], D["headline"], D["env"]

BLUE = RGBColor(0x1F, 0x4E, 0x8C)
GREY = RGBColor(0x55, 0x55, 0x55)
FONT = "Calibri"


# ------------------------------------------------------------------ numbers from the tables
def first(s: str) -> float:
    return float(re.match(r"-?\d+(?:\.\d+)?", s).group(0))


def e1(name: str, col: int) -> str:
    return {r[0]: r for r in T["E1"]["rows"]}[name][col]


def lines(*globs: str) -> int:
    n = 0
    for g in globs:
        for p in ROOT.glob(g):
            if p.is_file() and "node_modules" not in p.parts and ".venv" not in p.parts and "__pycache__" not in p.parts:
                n += len(p.read_text(encoding="utf-8", errors="ignore").splitlines())
    return n


atrisk_off, atrisk_on = H["e1_atrisk_off"], H["e1_atrisk_on"]
chunks = H["e1_chunks"]
per_chunk_s = atrisk_off / chunks
e4_up, e4_down = H["e4_up"], H["e4_down"]
e4_ratio = e4_up[0] / e4_up[2]
e2_8 = H["e2_speedup8"]

# ------------------------------------------------------------------ document helpers
doc = Document()
sec = doc.sections[0]
sec.page_width, sec.page_height = Cm(21.0), Cm(29.7)
sec.left_margin = sec.right_margin = Cm(2.5)
sec.top_margin = Cm(2.3)
sec.bottom_margin = Cm(2.2)

st = doc.styles
st["Normal"].font.name = FONT
st["Normal"].font.size = Pt(11)
st["Normal"].element.rPr.rFonts.set(qn("w:eastAsia"), FONT)
st["Normal"].paragraph_format.space_after = Pt(6)
st["Normal"].paragraph_format.line_spacing = 1.12
for name, size, before, after in (("Heading 1", 17, 18, 8), ("Heading 2", 13, 12, 4), ("Heading 3", 11.5, 8, 3)):
    s = st[name]
    s.font.name = FONT
    s.font.size = Pt(size)
    s.font.bold = True
    s.font.color.rgb = BLUE
    s.element.rPr.rFonts.set(qn("w:eastAsia"), FONT)
    s.element.rPr.rFonts.set(qn("w:ascii"), FONT)
    s.element.rPr.rFonts.set(qn("w:hAnsi"), FONT)
    s.paragraph_format.space_before = Pt(before)
    s.paragraph_format.space_after = Pt(after)
    s.paragraph_format.keep_with_next = True
for name in ("List Bullet", "List Number"):
    st[name].font.name = FONT
    st[name].font.size = Pt(11)
    st[name].paragraph_format.space_after = Pt(3)

TOKEN = re.compile(r"(\*\*.+?\*\*|\[\[.+?\]\]|`.+?`|(?<!\*)\*[^*\s][^*]*?\*(?!\*))")


def runs(p, text: str, size=None, color=None, bold=None, italic=None):
    for part in TOKEN.split(text):
        if not part:
            continue
        if part.startswith("**"):
            r = p.add_run(part[2:-2].replace("`", ""))
            r.bold = True
        elif part.startswith("[["):
            r = p.add_run("[" + part[2:-2] + "]")
            r.font.highlight_color = WD_COLOR_INDEX.YELLOW
        elif part.startswith("*") and part.endswith("*") and len(part) > 2:
            r = p.add_run(part[1:-1])
            r.italic = True
        elif part.startswith("`"):
            r = p.add_run(part[1:-1])
            r.font.name = "Consolas"
            r._element.rPr.rFonts.set(qn("w:eastAsia"), "Consolas")
            r.font.size = Pt((size or 11) - 1)
        else:
            r = p.add_run(part)
        if size and not part.startswith("`"):
            r.font.size = Pt(size)
        if color is not None:
            r.font.color.rgb = color
        if bold is not None and not part.startswith("**"):
            r.bold = bold
        if italic:
            r.italic = True
    return p


def para(text: str, style=None, align=None, size=None, color=None, after=None, keep=False, italic=False, bold=None):
    p = doc.add_paragraph(style=style)
    runs(p, text, size=size, color=color, italic=italic, bold=bold)
    if align:
        p.alignment = align
    if after is not None:
        p.paragraph_format.space_after = Pt(after)
    if keep:
        p.paragraph_format.keep_with_next = True
    return p


def bullets(items, style="List Bullet"):
    for it in items:
        para(it, style=style)


def h1(t): doc.add_heading(t, level=1)
def h2(t): doc.add_heading(t, level=2)
def h3(t): doc.add_heading(t, level=3)


def shade(cell, fill: str):
    tcPr = cell._element.get_or_add_tcPr()
    shd = OxmlElement("w:shd")
    shd.set(qn("w:val"), "clear")
    shd.set(qn("w:color"), "auto")
    shd.set(qn("w:fill"), fill)
    tcPr.append(shd)


def cell_margins(table, top=40, bottom=40, left=80, right=80):
    tblPr = table._element.tblPr
    m = OxmlElement("w:tblCellMar")
    for k, v in (("top", top), ("left", left), ("bottom", bottom), ("right", right)):
        e = OxmlElement(f"w:{k}")
        e.set(qn("w:w"), str(v))
        e.set(qn("w:type"), "dxa")
        m.append(e)
    tblPr.append(m)


def repeat_header(row):
    trPr = row._tr.get_or_add_trPr()
    e = OxmlElement("w:tblHeader")
    e.set(qn("w:val"), "true")
    trPr.append(e)


def no_split(row):
    trPr = row._tr.get_or_add_trPr()
    e = OxmlElement("w:cantSplit")
    e.set(qn("w:val"), "true")
    trPr.append(e)


counters = {"fig": 0, "tab": 0}


def caption(kind: str, text: str, before=False):
    counters[kind] += 1
    label = "Figure" if kind == "fig" else "Table"
    p = doc.add_paragraph()
    r = p.add_run(f"{label} {counters[kind]}. ")
    r.bold = True
    r.font.size = Pt(9.5)
    r.font.color.rgb = GREY
    runs(p, text, size=9.5, color=GREY)
    p.paragraph_format.space_after = Pt(10) if kind == "fig" else Pt(3)
    p.paragraph_format.space_before = Pt(0) if kind == "fig" else Pt(8)
    if kind == "tab":
        p.paragraph_format.keep_with_next = True
    return p


def table(header, rows, widths_cm, size=9, align_first_left=True, caption_text=None, bold_first_col=False, left_cols=()):
    if caption_text:
        caption("tab", caption_text)
    t = doc.add_table(rows=1, cols=len(header))
    t.style = "Table Grid"
    t.alignment = WD_TABLE_ALIGNMENT.CENTER
    t.autofit = False
    cell_margins(t)
    hdr = t.rows[0]
    repeat_header(hdr)
    for i, h in enumerate(header):
        c = hdr.cells[i]
        c.width = Cm(widths_cm[i])
        shade(c, "1F4E8C")
        c.paragraphs[0].paragraph_format.space_after = Pt(0)
        r = c.paragraphs[0].add_run(h)
        r.bold = True
        r.font.size = Pt(size)
        r.font.color.rgb = RGBColor(255, 255, 255)
        c.paragraphs[0].alignment = WD_ALIGN_PARAGRAPH.LEFT if ((i == 0 and align_first_left) or i in left_cols) else WD_ALIGN_PARAGRAPH.CENTER
        c.paragraphs[0].paragraph_format.keep_with_next = True
    for ri, row in enumerate(rows):
        cells = t.add_row()
        no_split(cells)
        for i, v in enumerate(row):
            c = cells.cells[i]
            c.width = Cm(widths_cm[i])
            if ri % 2 == 1:
                shade(c, "F1F5FA")
            p = c.paragraphs[0]
            p.paragraph_format.space_after = Pt(0)
            runs(p, str(v), size=size, bold=True if (bold_first_col and i == 0) else None)
            p.alignment = WD_ALIGN_PARAGRAPH.LEFT if ((i == 0 and align_first_left) or i in left_cols) else WD_ALIGN_PARAGRAPH.CENTER
            if ri < len(rows) - 1:
                p.paragraph_format.keep_with_next = True
    doc.add_paragraph().paragraph_format.space_after = Pt(4)
    return t


def figure(name: str, width_cm: float, text: str):
    p = doc.add_paragraph()
    p.alignment = WD_ALIGN_PARAGRAPH.CENTER
    p.paragraph_format.keep_with_next = True
    p.paragraph_format.space_after = Pt(2)
    p.add_run().add_picture(str(FIG / name), width=Cm(width_cm))
    c = caption("fig", text)
    c.alignment = WD_ALIGN_PARAGRAPH.CENTER


def page_break():
    doc.add_paragraph().add_run().add_break(WD_BREAK.PAGE)


def add_field(run, instr: str):
    for kind, txt in (("begin", None), (None, instr), ("end", None)):
        if kind:
            e = OxmlElement("w:fldChar")
            e.set(qn("w:fldCharType"), kind)
        else:
            e = OxmlElement("w:instrText")
            e.set(qn("xml:space"), "preserve")
            e.text = txt
        run._r.append(e)


# footer with page number
fp = sec.footer.paragraphs[0]
fp.alignment = WD_ALIGN_PARAGRAPH.CENTER
fr = fp.add_run("ShardVault  |  page ")
fr.font.size = Pt(9)
fr.font.color.rgb = GREY
pr = fp.add_run()
pr.font.size = Pt(9)
pr.font.color.rgb = GREY
add_field(pr, "PAGE")
sec.different_first_page_header_footer = True

# ------------------------------------------------------------------ title page
for _ in range(5):
    doc.add_paragraph()
para("ShardVault", align=WD_ALIGN_PARAGRAPH.LEFT, size=40, color=BLUE, bold=True, after=2)
para("Cloud storage that gets ready before the electricity goes", size=16, color=GREY, after=18)
para("Design and Implementation of a Fault-Tolerant Distributed Cloud Storage System using MPI and OpenMP", size=14, after=30)
para("Course: [[COURSE CODE AND NAME]]", size=12, after=2)
para("Instructor: [[INSTRUCTOR NAME]]", size=12, after=2)
para("Institution: [[UNIVERSITY]]", size=12, after=24)
para("**Team**", size=12, after=2)
for n in ("Bisma Maheen", "Jawad Mansoor", "Tania Khawar"):
    para(n, size=12, after=0)
para("", after=18)
para("December 2026", size=12, color=GREY)
page_break()

# ------------------------------------------------------------------ abstract
h1("Abstract")
para(
    "In many regions electricity is cut on a published schedule (load shedding). A storage system normally treats such an outage like a "
    "random failure: it notices the silence of a node after a timeout and only then starts to rebuild lost copies. ShardVault uses the "
    "schedule instead. It is a distributed file store of one coordinator and six storage nodes (seven MPI processes) split into three power "
    "zones. Files are cut into 1 MB chunks that are hashed in parallel with OpenMP and kept in three copies, one per zone, with a "
    "write quorum of two. Before a zone goes dark the coordinator copies the zone's chunks to the zones that stay on."
)
para(
    f"In a 256 MB blackout experiment (zones B and C off for 60 s, five runs per mode) the chunks spent on average "
    f"{atrisk_off:.0f} chunk-seconds with fewer than two powered copies without the feature and **{atrisk_on:.0f}** with it. "
    f"The slowest read took {H['e1_latmax_off']:.0f} ms without it and {H['e1_latmax_on']:.0f} ms with it. "
    f"OpenMP hashing reaches a {e2_8:.2f}x speedup on eight threads. All measurements come from one laptop with simulated crashes and power cuts."
)

# ------------------------------------------------------------------ 1 introduction
h1("1. Introduction")
h2("1.1 Problem")
para(
    "A cloud storage service keeps several copies of every piece of data so that it survives the loss of a machine. The usual design reacts: "
    "when a machine stops answering, the system declares it dead after a timeout and starts to copy its data somewhere else. This is the right "
    "response to a random crash, but not to a planned blackout. When a whole power line is switched off on a published timetable, many nodes disappear "
    "at the same moment, all copies that lived in that zone vanish together, and the data that was kept in few places is exposed until the repair "
    "has finished. The schedule was known in advance, yet the system used it for nothing."
)
h2("1.2 Idea and objectives")
para(
    "ShardVault places the three copies of every chunk on three different power lines (zones) and lets the administrator enter the load-shedding "
    "schedule. A configurable lead time before a cut (30 s in the experiments) the coordinator copies every chunk that lives in the affected zone to nodes that "
    "will stay on, so that the data is already safe when the power goes. After the power returns the surplus copies are removed. The objectives were:"
)
bullets([
    "store files as replicated chunks over several MPI processes with a quorum for reads and writes;",
    "detect failed nodes through heartbeats and repair the lost copies automatically;",
    "use OpenMP to compute the SHA-256 fingerprints of many chunks in parallel;",
    "replicate before a scheduled outage, and compare this with the reactive behaviour in a measured experiment;",
    "offer a dashboard to operate and observe the system, and measure speedup, scaling, replication overhead and recovery time (experiments E1 to E5).",
])
h2("1.3 Contributions")
para(
    "The contributions are a working system of about "
    f"{lines('core/src/*.cpp', 'core/include/shardvault/*.hpp'):,} lines of C++17 (plus tests, a FastAPI bridge and a React dashboard); a design in which the "
    "failure-handling machinery is reused for planned outages and the schedule only changes which copies count; and a measured comparison that shows what "
    "knowing the schedule is worth. We also report problems that the experiments uncovered in our own system (Section 5.8)."
)

# ------------------------------------------------------------------ 2 background
h1("2. Background")
para("The project is built around concepts of parallel and distributed computing. Table 1 shows where each one is used.")
table(
    ["Concept", "Where it is used in ShardVault"],
    [
        ["MPI point-to-point messages", "All traffic between the coordinator and the storage nodes: `PUT_CHUNK`, `GET_CHUNK`, acknowledgements, heartbeats, repair and delete orders. Seven processes, no shared memory."],
        ["Non-blocking MPI", "`MPI_Isend` for large chunk transfers; `MPI_Iprobe` polling on the nodes (MS-MPI busy-waits in blocking calls, which would distort the OpenMP measurements)."],
        ["OpenMP", "`parallel for` with dynamic scheduling over the chunks of a batch to compute SHA-256 in parallel (experiment E2)."],
        ["Hybrid MPI + OpenMP", "The coordinator hashes with OpenMP threads, then sends with MPI; MPI is initialised with `MPI_THREAD_FUNNELED` and only the main thread calls it."],
        ["Replication and quorum", "N = 3 copies, write quorum W = 2, read quorum R = 2, so R + W > N: a read always meets the newest write."],
        ["Failure detection", "A heartbeat every 1 s; a node silent for more than 3 s is declared dead. Timeouts of 2 s on every request."],
        ["Content addressing", "A chunk is named by its SHA-256. A copy whose bytes do not match its name is detectably bad, and a copy that matches is by construction the right one."],
        ["Fault tolerance and recovery", "Automatic repair with at most 4 copies in flight, node to node; planned replication before a power cut; trimming of surplus copies afterwards."],
    ],
    [4.2, 11.8], size=9, caption_text="PDC concepts and their place in the system.", bold_first_col=True, left_cols=(1,),
)
para(
    "For contrast: Dynamo [1] and the Google File System [2] also replicate data in chunks or partitions over many machines. Systems with strong "
    "consistency use consensus protocols such as Paxos [3] or Raft [4] to agree on one order of updates. ShardVault keeps a single coordinator "
    "instead (Section 6); in return it needs no consensus and the failure handling stays easy to follow and measure."
)

# ------------------------------------------------------------------ 3 design
h1("3. System design")
h2("3.1 Architecture")
para(
    "One MPI process (rank 0) is the **coordinator**. It owns the metadata (which file consists of which chunks, and which nodes hold each chunk), chooses the placement, "
    "runs the quorum logic, monitors the heartbeats, plans repairs and executes the power schedule. Six processes (ranks 1 to 6) are **storage nodes**; they store "
    "chunks as files in `data/node_<rank>/`, verify hashes, send heartbeats and copy chunks to other nodes on request. Ranks 1-2 form zone A, 3-4 zone B and 5-6 zone C; "
    "each zone stands for one power line. A FastAPI server and a React dashboard control the system through a local TCP bridge."
)
figure("fig_architecture.png", 14.5, "Architecture. The dashboard talks to FastAPI, FastAPI to the coordinator through a TCP bridge, the coordinator to the nodes with MPI.")

h2("3.2 Data model and placement")
para(
    "A file is cut into chunks of 1 MB. The id of a chunk is the SHA-256 hash of its bytes and the node stores it as `<hash>.chunk`. The metadata is a JSON file with a "
    "global table of chunks (hash, size, holders) and a list of chunk ids per file. Because ids are content hashes, two files with the same chunk share it, and a "
    "chunk can never be stale: overwriting a file creates new chunk ids. Placement takes one live node per zone for each chunk (the least loaded one); if fewer than "
    "three copies result because zones are down, it adds the least loaded other live nodes, so a file stored during a blackout still gets two copies."
)

h2("3.3 Writing and reading with a quorum")
para(
    "An upload moves 32 chunks (32 MB) at a time, which bounds memory and gives OpenMP 32 independent chunks to hash. The coordinator reads a batch, hashes it in parallel, sends each "
    "chunk to its three nodes and collects acknowledgements. A chunk is committed when two of three nodes acknowledge (Figure 2). Every request has a global id and waits at most 2 s without "
    "any reply, so a node that has silently crashed does not block an upload; it is skipped and the write succeeds with the remaining copies. A download asks two replicas, uses the first "
    "reply whose SHA-256 matches the chunk id and falls back to other replicas otherwise. One live copy gives a degraded read; no live copy is an error."
)
figure("fig_upload_sequence.png", 13.5, "Upload of a file: chunking, parallel hashing, replicated write with a write quorum of two.")

h2("3.4 Failure detection and repair")
para(
    "Every node sends a heartbeat each second. The coordinator's main loop (`poll_events`) drains the heartbeats and declares a node dead when it has been silent for more than three seconds; "
    "it is alive again at its next heartbeat. For every chunk with fewer live copies than `min(3, live nodes)` the coordinator orders a **node-to-node copy** from a live holder to a live node that does not "
    "hold the chunk yet, preferring a zone that has no copy. The data never passes through the coordinator. Chunks with the fewest copies come first, and at most four repairs run at once. "
    "A repair that involves a node that dies in the meantime is cancelled and planned again immediately. A node that returns keeps its chunks; because chunks never change, no stale copy can exist."
)
para(
    "A stall guard protects against a false alarm of a different kind. If the coordinator itself did not look at the heartbeats for more than 1.5 s (half the timeout), or the whole machine was "
    "frozen, every node would look silent at the same moment. In this case the coordinator gives every live node a fresh timeout and logs a `coordinator_stall` event instead of declaring "
    "all nodes dead (Section 5.8)."
)

h2("3.5 Pre-emptive replication before a power cut")
para(
    "The administrator enters cuts as (zone, start, duration). The design keeps the **world** and the **policy** apart. The *power simulator* always runs: at the start of a cut it sends the "
    "ordinary crash control message to every node of the zone and at the end the restore message, so the nodes have no special behaviour for planned outages. The *policy* (`precopy on`) "
    "additionally reads the schedule. At `start - lead time` the nodes of the zone become **LEAVING**: they still answer reads, but they no longer count as copies and receive no new writes. The unchanged repair engine "
    "then copies every chunk to nodes that stay on until each chunk has `min(3, staying nodes)` copies there; this is announced by a `protected` event. At the start of the cut the nodes are "
    "marked OFF at once; when the power returns they become ALIVE at their next heartbeat, and after ten quiet seconds the surplus copies are trimmed with a `DELETE` message."
)
para(
    "With `precopy off` the same physical blackout happens, but the coordinator only learns of it through missing heartbeats, exactly as with a crash. This is the baseline of experiment E1, "
    "so the two modes differ in one variable only. The metrics use the **physical** state of the nodes, not what the failure detector believes, so the two or three seconds that a blind coordinator "
    "spends not knowing are counted."
)
figure("fig_blackout_schematic.png", 15.0, "Schematic of one blackout with and without pre-copy (not to scale).")

h2("3.6 Simulated crashes and power cuts")
para(
    "All processes run on one machine. A crashed or powered-off node stays alive as a process but stops answering and stops sending heartbeats; this makes experiments repeatable and the node can be "
    "restored without restarting `mpiexec`. (Killing a rank would abort the whole MS-MPI job.) A heartbeat that was already in flight when its zone lost power is dropped, so it cannot revive a node that is off."
)

h2("3.7 Bridge and dashboard")
para(
    "MPI processes cannot be called directly from Python, so the coordinator runs a small TCP server on 127.0.0.1 that speaks newline-delimited JSON. Its threads only handle sockets and a queue and make "
    "no MPI calls; the coordinator's main thread runs every request. Quick operations (snapshot, crash, restore, cuts) are answered inside `poll_events`, so the dashboard stays live during a 256 MB upload; heavy "
    "ones (put, get, delete, shutdown) run one at a time. FastAPI keeps one connection to the bridge and moves files by local path rather than through the socket. The React dashboard polls a snapshot once per second "
    "and draws the system as a city: each node is a house, each lit window is a chunk stored on that node, and each planned cut is a dark block that comes down over its zone as time passes. Below the street are the files with upload progress, the number of copies that will stay on with a two-minute chart, the planned cuts, an event log and the totals. The bridge is bound to the loopback address and has no "
    "authentication; it is a local demonstration tool. Figures 4 to 7 show the dashboard during a planned cut of zone B."
)
figure("dashboard_copying.png", 14.0, "Dashboard before a cut. Zone B goes dark in 13 s, so its chunks are being copied to nodes in zones A and C (the flying labels). The dashed line is the lead time, here 15 s.")
figure("dashboard_dark.png", 14.0, "Dashboard during the cut. Nodes 3 and 4 have no power, and every chunk still has three copies on the other four nodes.")
figure("dashboard_files.png", 13.0, "Files and copies during the cut. Each lit box is one stored copy; the outlined boxes in zone B are copies without power.")
figure("dashboard_cuts.png", 14.0, "Planned cuts, event log and totals during the cut. No chunk was unprotected when the cut began.")

# ------------------------------------------------------------------ 4 implementation
h1("4. Implementation")
h2("4.1 Components")
n_core = lines("core/src/*.cpp", "core/include/shardvault/*.hpp")
n_core_t = lines("core/tests/*.cpp")
n_be = lines("dashboard/backend/app/*.py")
n_be_t = lines("dashboard/backend/tests/*.py")
n_fe = lines("dashboard/frontend/src/**/*.ts", "dashboard/frontend/src/**/*.tsx", "dashboard/frontend/src/**/*.css")
table(
    ["Component", "Technology", "Lines"],
    [
        ["Coordinator, storage node, protocol, bridge, health tracker, repair planner, schedule, chunk store, SHA-256", "C++17, MS-MPI, OpenMP", f"{n_core:,}"],
        ["Core unit tests (6 programs)", "C++17, CTest", f"{n_core_t:,}"],
        ["API and bridge client", "Python, FastAPI, asyncio", f"{n_be:,}"],
        ["API tests", "pytest", f"{n_be_t:,}"],
        ["Dashboard", "React, TypeScript, Vite, plain CSS and SVG", f"{n_fe:,}"],
        ["Scripts and experiment tools", "PowerShell, Python, matplotlib", f"{lines('scripts/*.ps1', 'experiments/plot.py'):,}"],
    ],
    [9.2, 5.0, 1.8], size=9, caption_text="Size of the code base (physical lines, counted by the report script).", left_cols=(1,),
)
para(
    "Third-party C++ code is header-only and vendored (nlohmann/json and a small SHA-256). The toolchain is MSYS2 g++ with `-fopenmp` and Microsoft MPI 10.1, which implements MPI 2.x; MPI-3-only calls such as `MPI_Mprobe` are avoided."
)
h2("4.2 Design decisions that mattered")
bullets([
    "**Nodes poll instead of block** (`MPI_Iprobe` and a 100 microsecond sleep): MS-MPI busy-waits inside blocking calls, so six idle nodes would use all cores and spoil the speedup measurement. "
    "A node does not sleep while a non-blocking send is in flight; without this, 256 MB downloads fell from 200 to 33 MB/s.",
    "**Only the coordinator's main thread calls MPI** (`MPI_THREAD_FUNNELED`); the stdin reader and the bridge threads communicate with it through queues.",
    "**Repairs are node-to-node** so that data never passes through the coordinator.",
    "**One definition of usable** (`up`, `staying`, `powered`) is used for placement, reads, repair and metrics, so the rules cannot drift apart.",
    "**Metadata changes first on delete and trimming**: a lost message then leaves a harmless stray file, never a missing copy.",
])
h2("4.3 Testing")
para("Everything runs with one command (`scripts\\test.ps1`). The checks are:")
bullets([
    "**Six C++ unit tests** without MPI: SHA-256 vectors, chunk store, health tracker (including the stall guard), repair planner, schedule and the bridge (split and merged packets).",
    "**`selftest`** (7 MPI ranks): upload, check three replicas in three different zones, download and compare byte by byte, damage one stored copy and read again.",
    "**`faulttest`** with six scenarios: one crash; two crashes in different zones; loss of two whole zones; a crash in the middle of an upload; a simulated machine freeze (nobody may be declared dead); an upload that fails half-way must leave no stray chunk files.",
    "**`cuttest`**: one blackout with pre-copy on and off, checking that the schedule runs on time, nothing is ever unavailable, and the feature on has far less at-risk time.",
    "**Bridge end-to-end test** (real cluster driven through FastAPI) and 20 backend tests against a fake coordinator; the frontend is built and linted.",
])
para(
    "Two of the faulttest scenarios were added after experiments exposed a defect. Both were written first and checked against the old code: with the fix disabled, the freeze scenario "
    "declares six nodes dead and the failed-upload scenario leaves 41 stray files; with the fix both pass."
)

# ------------------------------------------------------------------ 5 experiments
h1("5. Experiments")
h2("5.1 Setup and method")
env_rows = [
    ["Machine", f"{ENV['cpu']}; {ENV['cores']}; {ENV['ram']}"],
    ["Operating system", ENV["os"]],
    ["Power", ENV["power"]],
    ["Software", f"{ENV['compiler'].split(',')[0].replace('.exe', '')} 16.2 (MSYS2), {ENV['mpi'].split('[')[0].strip()} 10.1"],
    ["Code version", f"commit `{ENV['commit']}`, clean working tree"],
    ["Method", "1 MB chunks; all MPI ranks on this one machine; every configuration on a fresh data folder; 5 runs per configuration; tables show the mean and, in brackets, the minimum to the maximum run"],
]
table(["Item", "Value"], env_rows, [3.2, 12.8], size=9, caption_text="Experimental setup (from `experiments/env.txt`).", bold_first_col=True, left_cols=(1,))
para(
    "The experiment runner refuses a full run on battery power or with uncommitted changes, because the CPU is throttled on battery and the recorded commit would not describe the code that ran. "
    "A run during which the coordinator paused for more than 5 s (normal pauses are below 0.4 s) would be classed as disturbed, kept apart and repeated; in the final run **no run was disturbed**."
)

h2("5.2 E1: the blackout (main experiment)")
para(
    f"A 256 MB file and a 4 MB probe file are stored ({chunks} chunks in total). Zones B and C are switched off for 60 s; with the feature on, the lead time is 30 s. While the cut runs, a small file is read once per second "
    "(the probe). We measure the *at-risk chunk-seconds* (time that chunks spend with fewer than two powered copies, the headline number), the *unavailable chunk-seconds* (no powered copy), and the "
    "probe results. Five runs for each mode."
)
sub = {"ok", "with a timeout", "degraded", "failed"}
rows = [[("of which " + r[0]) if r[0] in sub else r[0], r[1], r[2]] for r in T["E1"]["rows"]]
table(["metric", "pre-copy OFF", "pre-copy ON"], rows, [7.6, 4.4, 4.0], size=8.5, caption_text="E1 results (mean, minimum to maximum).")
figure("e1_comparison.png", 14.0, "E1: pre-copy off versus on (bars: mean of five runs; whiskers: minimum to maximum).")
para(
    f"**Result.** Without pre-copy the chunks spent {atrisk_off:.0f} chunk-seconds with a single powered copy, that is about {per_chunk_s:.1f} s per chunk, which is the period in which the coordinator did not yet know about the cut (2 to 3 s of heartbeat silence) "
    f"plus the time until the repairs finished. With pre-copy the at-risk time is {atrisk_on:.0f} in every run: all {chunks} chunks were copied before the cut and {H['e1_precopy_mb']:.0f} MB were moved, and "
    f"every chunk was protected {H['e1_protected_s']:.1f} s after the lead window began, far inside the 30 s of lead time. For the user the difference shows in the probe reads: without pre-copy one to two of the "
    f"reads in each run met a silent node and waited for the 2 s timeout (worst read {H['e1_latmax_off']:.0f} ms), with pre-copy none did (worst read {H['e1_latmax_on']:.0f} ms). No chunk was ever unavailable and no read failed in either mode, which "
    "shows that the baseline is not weak: three copies in three zones already survive the loss of two zones. The feature does not rescue data that would otherwise be lost; it removes the exposure and the slow reads."
)
para(
    "The row \"chunk-seconds below 3 copies\" is almost the same in both modes. This is expected: while two zones are off only the two nodes of zone A are powered, so at most two copies can exist in either mode. "
    "Pre-copy makes sure that both exist before the cut instead of after it."
)
figure("e1_timeline.png", 14.0, "E1 timeline of run 1: number of chunks per count of powered copies, second by second; the lead window and the cut are shaded.")

h2("5.3 E2: OpenMP hashing")
para("SHA-256 of 256 MB in 1 MB chunks with 1, 2, 4 and 8 threads, without MPI and without disk (a separate program that uses the same `parallel for schedule(dynamic)` loop as the upload). Every parallel result is compared with a sequential pass.")
table(["threads", "time (s)", "MB/s", "speedup", "efficiency"], T["E2"]["rows"], [2.2, 3.8, 3.0, 3.6, 3.4], size=9, caption_text="E2 results.")
figure("e2_speedup.png", 12.5, "E2: speedup against the number of threads, with the ideal line.")
para(
    f"The speedup is {first(T['E2']['rows'][1][3]):.2f}x on two, {first(T['E2']['rows'][2][3]):.2f}x on four and {e2_8:.2f}x on eight threads. Efficiency falls from "
    f"{first(T['E2']['rows'][1][4]):.2f} to {first(T['E2']['rows'][3][4]):.2f}. The laptop has four physical cores; the last four threads are hyper-threads that share the execution units, so a speedup near four on eight threads is what to expect, "
    "and memory bandwidth also limits the gain. In an upload, hashing is only one part of the time; it runs alongside disk reads and MPI sends."
)

h2("5.4 E3: scaling with the number of nodes")
para("Upload and download of a 256 MB file with one to six storage nodes, in two series: one copy per chunk (pure spreading) and the normal min(3, nodes) copies.")
table(["series", "nodes", "copies", "upload MB/s", "download MB/s"], T["E3"]["rows"], [4.2, 1.8, 1.8, 4.1, 4.1], size=8.5, caption_text="E3 results.")
figure("e3_scaling.png", 14.0, "E3: throughput against the number of storage nodes.")
para(
    "With one copy per chunk the upload speed rises from "
    f"{first(T['E3']['rows'][0][3]):.0f} MB/s (one node) to {first(T['E3']['rows'][5][3]):.0f} MB/s (six nodes), which fits the coordinator being able to write to several nodes at once. The download speed does not rise "
    "(about 310 to 370 MB/s). With the normal replication, the upload is slower (about 60 to 75 MB/s from three nodes on) because every chunk is sent three times. "
    "**This experiment must be read with care:** all processes share the four cores, memory and disk of one laptop, so more nodes add no hardware. It shows the behaviour of the protocol and the limit set by the coordinator "
    "and the shared machine, not the scaling of a real cluster."
)

h2("5.5 E4: the cost of replication")
table(["copies N", "upload MB/s", "upload s", "download MB/s", "disk MB"], T["E4"]["rows"], [2.4, 3.4, 3.2, 3.6, 3.0], size=9, caption_text="E4 results (256 MB, six nodes).")
figure("e4_replication.png", 12.5, "E4: upload time and throughput for one, two and three copies.")
para(
    f"Three copies make an upload {e4_ratio:.1f} times slower than one copy ({e4_up[2]:.0f} against {e4_up[0]:.0f} MB/s) and use exactly three times the disk space (768 against 256 MB). "
    f"The download rate drops from {e4_down[0]:.0f} to about {e4_down[1]:.0f} MB/s as soon as there are two or more copies, which fits the read quorum of two: the coordinator asks two replicas of each chunk. "
    "This is the price of fault tolerance, and the disk figures confirm that the cleanup after a failed upload (Section 5.8) leaves no stray files."
)

h2("5.6 E5: recovery after a node crash")
para("Node 3 crashes while it holds part of a 64, 128 or 256 MB file. We measure the time from the crash until the node is declared dead (detection) and from then until every chunk is back to three copies (repair).")
table(["file MB", "chunks on node", "detection (s)", "repair (s)", "total (s)", "repair MB/s"], T["E5"]["rows"], [1.9, 2.6, 3.0, 2.7, 2.7, 3.1], size=9, caption_text="E5 results.")
figure("e5_recovery.png", 12.5, "E5: detection and repair time against the amount of data on the failed node.")
para(
    f"Detection takes about {H['e5_detect_256']:.1f} s regardless of the size. This matches the design: the timeout is 3 s, measured from the node's last heartbeat, which was up to a second old when it crashed. "
    f"Repair time grows in proportion to the data on the node (about 100 MB/s, {H['e5_repair_256']:.2f} s for 128 chunks), so that the whole recovery of the largest case takes about " + T["E5"]["rows"][2][4].split(" (")[0] + " s on average."
)

h2("5.7 Threats to validity")
bullets([
    "**One machine.** Seven processes share four cores, memory and one disk, so there is no network latency and no real parallel hardware; E3 in particular says little about a cluster. The relative comparison in E1 is not affected, because both modes run on the same machine.",
    "**Simulation.** Crashes and power cuts are commands, not real faults. A real node would also lose its memory and could fail while writing to disk.",
    "**Small samples.** Five runs per configuration; the minimum to maximum range is shown, but no confidence intervals are computed.",
    "**Machine noise.** Earlier runs on battery power were disturbed and are not used; the final run was on AC power with nothing else running. Windows can still pause processes (Section 5.8).",
    "**Fixed parameters.** One file size, one cut length and one lead time; the lead time needed grows with the amount of data and was not varied.",
])

h2("5.8 Problems found by the experiments")
para("The first runs of E3 and E1 exposed three defects or weaknesses of our own system, which we fixed or documented:")
bullets([
    "**All nodes declared dead at once.** In E3 (three nodes, three copies) two of five uploads failed because every node was declared dead at the same instant and alive again 0.8 s later. Fifteen repeat runs "
    "did not reproduce it, and the evidence points to a pause of the whole machine rather than to a node problem. The stall guard (Section 3.4) now gives every node a fresh timeout when the coordinator was not looking; a real crash after such a stall is still detected in about 3 s.",
    "**Aborted uploads left data behind.** The failed uploads left 191 and 479 MB of chunk files that no metadata entry referred to, which also distorted later disk measurements. "
    "A failed upload now deletes the copies it wrote (cleanup test: 41 stray files before, none after).",
    "**Unexplained long pauses.** In one run of E1 the coordinator paused for 283 s and 126 s in the middle of a cut. The stall guard held (no false deaths), but the runs measured nothing. The cause was not found, "
    "and we could not prove that it is external. The runner now classes such runs as disturbed, repeats them and lists them. The final run had none.",
])

# ------------------------------------------------------------------ 6 limitations
h1("6. Limitations and future work")
bullets([
    "**Single coordinator.** If rank 0 fails, the system stops; there is no election or standby. A Raft-style replicated coordinator would remove this single point of failure.",
    "**Metadata in a JSON file** on the coordinator's disk, rewritten on change; it will not scale to millions of chunks.",
    "**No background check of stored copies.** Damage is found when a chunk is read or copied; a file that nobody reads is not checked.",
    "**The schedule is entered by hand.** Downloading the real load-shedding timetable of a utility is not implemented.",
    "**The bridge has no authentication** and listens only on the loopback address; the API and the coordinator must share a disk.",
    "**Single machine.** Running the nodes on several computers would need a network-aware test of failure detection and a different timeout policy.",
    "**Lead time is fixed by the administrator.** It could be computed from the amount of data and the measured copy rate.",
])

# ------------------------------------------------------------------ 7 conclusion
h1("7. Conclusion")
para(
    "ShardVault shows that a storage system gains from knowing the load-shedding schedule. By reusing its repair engine to copy data before a planned outage, it reduced the time chunks spend with fewer than two "
    f"powered copies from {atrisk_off:.0f} chunk-seconds to {atrisk_on:.0f} and removed the slow reads that a blind coordinator causes, while using the same placement, quorum and recovery mechanisms as for random failures. "
    f"OpenMP hashing reached a {e2_8:.2f}x speedup on eight threads, recovering from the crash of a node holding 256 MB took about {T["E5"]["rows"][2][4].split(" (")[0]} s on average, and three copies cost {e4_ratio:.1f} times the upload time of one. "
    "The experiments also helped to find and remove real defects in the failure detector and in upload cleanup. The limits of the study are the single machine and the simulated faults; its main open "
    "design question is the single coordinator."
)

# ------------------------------------------------------------------ references
h1("References")
refs = [
    "G. DeCandia et al., \"Dynamo: Amazon's Highly Available Key-value Store,\" in Proc. 21st ACM SOSP, 2007.",
    "S. Ghemawat, H. Gobioff, S.-T. Leung, \"The Google File System,\" in Proc. 19th ACM SOSP, 2003.",
    "L. Lamport, \"Paxos Made Simple,\" ACM SIGACT News, vol. 32, no. 4, 2001.",
    "D. Ongaro, J. Ousterhout, \"In Search of an Understandable Consensus Algorithm (Raft),\" in Proc. USENIX ATC, 2014.",
    "Message Passing Interface Forum, \"MPI: A Message-Passing Interface Standard, Version 2.2,\" 2009.",
    "OpenMP Architecture Review Board, \"OpenMP Application Programming Interface,\" specification.",
    "Microsoft, \"Microsoft MPI\" (MS-MPI) documentation.",
    "National Institute of Standards and Technology, \"Secure Hash Standard (SHS),\" FIPS PUB 180-4, 2015.",
]
for i, r in enumerate(refs, 1):
    p = para(f"[{i}]  {r}", size=10, after=2)
    p.paragraph_format.left_indent = Cm(0.9)
    p.paragraph_format.first_line_indent = Cm(-0.9)

# ------------------------------------------------------------------ appendix
h1("Appendix A: how to run")
para("Windows with MSYS2 g++, MS-MPI, CMake, Python and Node.js. From the project folder, in PowerShell:", keep=True)
table(
    ["Task", "Command"],
    [
        ["Build the core", "`scripts\\build.ps1`"],
        ["All checks", "`scripts\\test.ps1`  (add `-Quick` to skip the long scenarios)"],
        ["Interactive cluster shell", "`scripts\\run_cluster.ps1`  (commands: `put`, `get`, `ls`, `status`, `crash`, `restore`, `cut`, `precopy`, `health`, `rm`, `quit`)"],
        ["Blackout demo in text mode", "`scripts\\demo_blackout.ps1`"],
        ["Dashboard", "`scripts\\start_dashboard.ps1`  (coordinator, API on :8000 and the web interface on :5173)"],
        ["All experiments", "`scripts\\experiments.ps1`  (about 30 min, on AC power from a clean commit)"],
        ["Report tables and figures", "`report\\.venv\\Scripts\\python report\\make_tables.py`, then `make_figures.py`, then `build_report.py`"],
    ],
    [4.6, 11.4], size=9, bold_first_col=True, left_cols=(1,),
)

h1("Appendix B: team contributions")
table(
    ["Member", "Contribution"],
    [
        ["Bisma Maheen", "[[TO CONFIRM: areas of the work]]"],
        ["Jawad Mansoor", "[[TO CONFIRM: areas of the work]]"],
        ["Tania Khawar", "[[TO CONFIRM: areas of the work]]"],
    ],
    [4.6, 11.4], size=9, bold_first_col=True, left_cols=(1,),
)
para(
    "The project was developed with AI assistance (Claude Code). Planning, design decisions, review and all git operations were done by the team; the decisions are recorded in `docs/decisions.md` and the work sessions in `docs/progress-log.md`. "
    "[[TO CONFIRM: the course's rules for stating AI assistance]]", size=10
)

out = HERE / "ShardVault_Report.docx"
doc.save(out)
print("wrote", out)
