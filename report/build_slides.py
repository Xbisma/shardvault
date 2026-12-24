"""Builds report/ShardVault_Slides.pptx (14 slides, speaker notes) from report/tables.json and report/figures/.

    report/.venv/Scripts/python report/build_slides.py [output.pptx]

The look follows the dashboard: a night sky, amber windows, coral for "at risk" and green for "safe". Colours and
fonts are set once, in the theme. The slides_*.jpg pictures are photographs of the running dashboard without its labels.
"""
import json
import re
import sys
from pathlib import Path

from lxml import etree
from pptx import Presentation
from pptx.chart.data import CategoryChartData, XyChartData
from pptx.dml.color import RGBColor
from pptx.enum.chart import XL_CHART_TYPE, XL_LABEL_POSITION, XL_MARKER_STYLE
from pptx.enum.dml import MSO_LINE, MSO_THEME_COLOR as C
from pptx.enum.shapes import MSO_CONNECTOR, MSO_SHAPE
from pptx.enum.text import MSO_ANCHOR, PP_ALIGN
from pptx.opc.constants import RELATIONSHIP_TYPE as RT
from pptx.oxml import parse_xml
from pptx.oxml.ns import qn
from pptx.util import Inches, Pt

HERE = Path(__file__).resolve().parent
FIG = HERE / "figures"
D = json.loads((HERE / "tables.json").read_text(encoding="utf-8"))
T, H = D["tables"], D["headline"]
NS = 'xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" xmlns:p="http://schemas.openxmlformats.org/presentationml/2006/main"'

NOTES = [
    'Introduce the team and the project in one sentence: ShardVault is a small distributed file store that uses the published load-shedding schedule to copy data before a power cut instead of reacting after it. About 12 minutes plus a live demo.',
    'Storage systems keep copies so they survive a failed machine. They react: silence, then timeout, then repair. For load shedding this is the wrong tool: the cut is announced, many nodes vanish at the same moment, and the data is exposed during the repair. The schedule exists, but nobody uses it.',
    "Three copies of every chunk on three power lines. The administrator enters the schedule. A lead time before the cut, the zone's nodes become LEAVING: they still answer reads but no longer count as copies, and the repair engine we already had copies every chunk to nodes that will stay on. After the power returns the surplus is trimmed. The point is that planned outages reuse the same machinery as crashes.",
    'Rank 0 is the coordinator: metadata, placement, quorum, heartbeat monitor, repair, power schedule. Ranks 1 to 6 are storage nodes, two per zone. The dashboard talks to FastAPI, FastAPI to the coordinator through a local TCP bridge. Bridge threads never call MPI; only the main thread does (MPI_THREAD_FUNNELED). Crashes and power cuts are simulated: the node process stays alive but goes silent.',
    'Walk through the cards: MPI for all communication, non-blocking sends for large chunks, OpenMP for hashing, a hybrid design where the coordinator hashes with threads and then sends with MPI, quorum for consistency, heartbeats for failure detection, content addressing for integrity. Mention the practical lesson that MS-MPI busy-waits in blocking calls, so nodes poll with MPI_Iprobe.',
    'A file is cut into 1 MB chunks, 32 at a time to bound memory. OpenMP hashes the batch; the hash is the chunk id. Each chunk goes to three live nodes, one per zone. It is committed when two of three acknowledge, so a silent node does not block the upload; every request waits at most 2 s. A read asks two replicas and uses the first whose hash matches.',
    'Heartbeat every second; dead after more than three seconds. Repair is node to node, fewest copies first, four at a time; the data does not pass through the coordinator. The stall guard came from an experiment: when the coordinator itself did not look for more than 1.5 s, every node looked silent at once. It now gives everyone a fresh timeout instead of declaring all nodes dead.',
    'The power simulator always runs: it executes the schedule by sending ordinary crash and restore messages. The policy, pre-copy on or off, decides whether the coordinator also reads the schedule. With it off, the same blackout happens and the coordinator only learns from silence. That makes E1 a fair comparison of one variable.',
    'Run the demo script in docs/demo-script.md. Pre-flight: AC power, ports 7070, 8000 and 5173 free, a 200 MB test file ready, dashboard open. Order: upload; crash a node and watch repair; schedule a 20 s cut of zones B and C with pre-copy off, then on; delete. Backup: demo_blackout.ps1 in the terminal, or the recorded video.',
    '256 MB, zones B and C off for 60 s, lead time 30 s, five runs per mode, all numbers are means. Without pre-copy the chunks spent about 912 chunk-seconds with a single powered copy and worst read took about 2 seconds, because it hit a silent node and waited for the timeout. With pre-copy both are essentially zero: every chunk was protected about 2.4 s after the lead window started. Be honest: nothing was ever lost in either mode, three zones already survive two zone losses. The feature removes exposure and slow reads.',
    'SHA-256 of 256 MB in 1 MB chunks, 1, 2, 4 and 8 threads, without MPI or disk. Speedup 1.84, 3.25 and 3.97. The laptop has four physical cores, so the last four threads are hyper-threads that share execution units; memory bandwidth also limits the gain. Inside an upload, hashing is only part of the time.',
    'E3: with one copy per chunk the upload speed rises with the number of nodes, the download does not; all nodes share one laptop, so this is protocol behaviour, not cluster scaling. E4: three copies cost about 2.5 times the upload time of one and exactly three times the disk. E5: detection about 2.4 s, repair proportional to the data on the node, about 100 MB/s.',
    'The first runs exposed three problems in our own system: all nodes declared dead at once (stall guard), aborted uploads leaving stray chunk files (cleanup), and unexplained long pauses of the machine in one E1 run (runner repeats disturbed runs; cause not found). Then the limits: one laptop, simulated faults, single coordinator, no background check of stored copies, no authentication, schedule typed by hand. A final review then found six data-safety bugs; all six are fixed and have a test (safetytest.ps1).',
    'Summarise: knowing the schedule is worth something measurable; the mechanism is the existing repair engine; the experiments also improved the system. Open question: the single coordinator. Then take questions.',
]

# ---------------------------------------------------------------- theme, master and layouts
THEME = {"dk1": "0A2630", "lt1": "F6F5EC", "dk2": "12404E", "lt2": "B7CACC", "accent1": "FFC85A", "accent2": "FF8F75",
         "accent3": "4CCB9C", "accent4": "86BFDB", "accent5": "C39AD3", "accent6": "1D5868", "hlink": "FFC85A", "folHlink": "C39AD3"}
TEXT, NIGHT, PANEL, MUTED = C.TEXT_1, C.BACKGROUND_1, C.BACKGROUND_2, C.TEXT_2
AMBER, RISK, SAFE, BLUE, LINE = C.ACCENT_1, C.ACCENT_2, C.ACCENT_3, C.ACCENT_4, C.ACCENT_6
LEFT, MID, RIGHT = PP_ALIGN.LEFT, PP_ALIGN.CENTER, PP_ALIGN.RIGHT

prs = Presentation()
prs.slide_width, prs.slide_height = Inches(13.333), Inches(7.5)
master = prs.slide_masters[0]
theme = master.part.part_related_by(RT.THEME)
xml = theme.blob.decode("utf-8")
scheme = "".join(f'<a:{k}><a:srgbClr val="{v}"/></a:{k}>' for k, v in THEME.items())
xml = re.sub(r"<a:clrScheme.*?</a:clrScheme>", f'<a:clrScheme name="ShardVault night">{scheme}</a:clrScheme>', xml, flags=re.S)
xml = re.sub(r'(<a:majorFont>\s*<a:latin typeface=")[^"]*', r"\1Segoe UI Semibold", xml)
xml = re.sub(r'(<a:minorFont>\s*<a:latin typeface=")[^"]*', r"\1Segoe UI", xml)
theme._blob = xml.encode("utf-8")
clr_map = master.element.find(qn("p:clrMap"))
for k, v in {"bg1": "dk1", "tx1": "lt1", "bg2": "dk2", "tx2": "lt2"}.items():
    clr_map.set(k, v)
c_sld = master.element.cSld
if c_sld.find(qn("p:bg")) is not None:
    c_sld.remove(c_sld.find(qn("p:bg")))
c_sld.insert(0, parse_xml(f'<p:bg {NS}><p:bgPr><a:gradFill><a:gsLst><a:gs pos="0"><a:schemeClr val="bg1"/></a:gs><a:gs pos="100000"><a:schemeClr val="bg1">'
                          '<a:lumMod val="85000"/><a:lumOff val="6000"/></a:schemeClr></a:gs></a:gsLst><a:lin ang="5400000"/></a:gradFill><a:effectLst/></p:bgPr></p:bg>'))
COVER, PLAIN = prs.slide_layouts[0], prs.slide_layouts[5]
COVER.name, PLAIN.name = "City picture", "Title and content"
for layout in list(prs.slide_layouts):
    if layout not in (COVER, PLAIN):
        prs.slide_layouts.remove(layout)


def place(shape, x, y, w, h):
    shape.left, shape.top, shape.width, shape.height = (Inches(v) for v in (x, y, w, h))


for holder in (master, COVER, PLAIN):
    for sh in list(holder.placeholders):
        kind = sh.placeholder_format.type
        if "TITLE" in str(kind) and "SUB" not in str(kind):
            place(sh, 0.7, 0.75 if holder is COVER else 0.45, 11.93, 1.2 if holder is COVER else 0.85)
        elif holder is COVER and "SUBTITLE" in str(kind):
            place(sh, 0.7, 1.95, 11.0, 0.6)
        elif holder is not master:
            sh._element.getparent().remove(sh._element)   # date, footer, old slide number
        elif "BODY" in str(kind):
            place(sh, 0.7, 2.1, 11.93, 4.6)
title_style = master.element.find(qn("p:txStyles")).find(qn("p:titleStyle")).find(qn("a:lvl1pPr"))
title_style.set("algn", "l")
title_style.find(qn("a:defRPr")).set("sz", "3400")
for holder, size in ((COVER, 7200), (PLAIN, 3400)):
    for sh in holder.placeholders:
        big = "SUB" not in str(sh.placeholder_format.type)
        body = sh.text_frame._txBody
        body.bodyPr.set("anchor", "ctr" if big else "t")
        for k in ("lIns", "rIns", "tIns", "bIns"):
            body.bodyPr.set(k, "0")
        for old in body.bodyPr:
            body.bodyPr.remove(old)
        style = body.find(qn("a:lstStyle"))
        for old in list(style):
            style.remove(old)
        colour = "tx1" if big else "accent1"
        style.append(parse_xml(f'<a:lvl1pPr {NS} marL="0" indent="0" algn="l"><a:buNone/><a:defRPr sz="{size if big else 2600}" b="0"><a:solidFill><a:schemeClr val="{colour}"/></a:solidFill></a:defRPr></a:lvl1pPr>'))
number = parse_xml(f'<p:sp {NS}><p:nvSpPr><p:cNvPr id="90" name="Slide number"/><p:cNvSpPr txBox="1"/><p:nvPr userDrawn="1"/></p:nvSpPr><p:spPr><a:xfrm><a:off x="{Inches(11.63)}" y="{Inches(6.98)}"/>'
                   f'<a:ext cx="{Inches(1.0)}" cy="{Inches(0.3)}"/></a:xfrm><a:prstGeom prst="rect"><a:avLst/></a:prstGeom></p:spPr><p:txBody><a:bodyPr lIns="0" rIns="0" tIns="0" bIns="0"/><a:lstStyle/><a:p><a:pPr algn="r"/>'
                   '<a:fld id="{B6F15528-21DE-4FAA-801E-634DDDAF4B2B}" type="slidenum"><a:rPr lang="en-GB" sz="1200"><a:solidFill><a:schemeClr val="tx2"/></a:solidFill></a:rPr><a:t>‹#›</a:t></a:fld></a:p></p:txBody></p:sp>')
PLAIN.shapes._spTree.append(number)


# ---------------------------------------------------------------- helpers
def first(s):
    return float(re.match(r"-?\d+(?:\.\d+)?", s).group(0))


def paint(target, colour):
    target.solid()
    target.fore_color.theme_color = colour


def text(s, x, y, w, h, paras, size=18, colour=TEXT, bold=False, align=LEFT, anchor=MSO_ANCHOR.TOP, space=6, head=False):
    """Text box; **stars** make a word bold."""
    box = s.shapes.add_textbox(*(Inches(v) for v in (x, y, w, h)))
    fill_text(box.text_frame, paras, size, colour, bold, align, anchor, space, head)
    return box


def fill_text(tf, paras, size, colour, bold=False, align=LEFT, anchor=MSO_ANCHOR.MIDDLE, space=0, head=False):
    tf.word_wrap, tf.vertical_anchor = True, anchor
    tf.margin_left = tf.margin_right = tf.margin_top = tf.margin_bottom = 0
    for i, line in enumerate(paras if isinstance(paras, list) else [paras]):
        p = tf.paragraphs[0] if i == 0 else tf.add_paragraph()
        p.alignment, p.space_after = align, Pt(space)
        for part in re.split(r"(\*\*.+?\*\*)", line):
            if part:
                r = p.add_run()
                r.text = part.strip("*") if part.startswith("**") else part
                r.font.size, r.font.bold = Pt(size), bold or part.startswith("**")
                r.font.color.theme_color = colour
                if head:
                    r.font.name = "+mj-lt"


def shape(s, kind, x, y, w, h, fill=PANEL, line=None, radius=None, name=None, width=1.25):
    sh = s.shapes.add_shape(kind, *(Inches(v) for v in (x, y, w, h)))
    if fill is None:
        sh.fill.background()
    else:
        paint(sh.fill, fill)
    if line is None:
        sh.line.fill.background()
    else:
        sh.line.color.theme_color, sh.line.width = line, Pt(width)
    sh.shadow.inherit = False
    if radius is not None:
        sh.adjustments[0] = min(0.5, radius / min(w, h))
    if name:
        sh.name = name
    return sh


def panel(s, x, y, w, h, fill=PANEL, line=None):
    return shape(s, MSO_SHAPE.ROUNDED_RECTANGLE, x, y, w, h, fill, line, 0.12, "Panel")


def window(s, x, y, size, label="", lit=True, font=None, w=None):
    """The motif of the deck: a lit (or dark) window of the city."""
    sh = shape(s, MSO_SHAPE.ROUNDED_RECTANGLE, x, y, w or size, size, AMBER if lit else NIGHT, None if lit else MUTED, 0.06, "Window")
    fill_text(sh.text_frame, label, font or size * 34, NIGHT if lit else MUTED, True, MID)
    return sh


def line(s, x1, y1, x2, y2, colour=MUTED, width=2.0, arrow=False, dash=False):
    c = s.shapes.add_connector(MSO_CONNECTOR.STRAIGHT, *(Inches(v) for v in (x1, y1, x2, y2)))
    c.line.color.theme_color, c.line.width = colour, Pt(width)
    if dash:
        c.line.dash_style = MSO_LINE.DASH
    if arrow:
        c.line._get_or_add_ln().append(parse_xml(f'<a:tailEnd {NS} type="triangle" w="med" len="med"/>'))
    return c


def picture(s, name, x, y, w, h, alt, radius=None, back=False):
    pic = s.shapes.add_picture(str(FIG / name), *(Inches(v) for v in (x, y, w, h)))
    pic._element.nvPicPr.cNvPr.set("descr", alt)
    if radius:
        geom = pic._element.spPr.find(qn("a:prstGeom"))
        geom.set("prst", "roundRect")
        av = geom.find(qn("a:avLst"))
        if av is None:
            av = etree.SubElement(geom, qn("a:avLst"))
        etree.SubElement(av, qn("a:gd"), name="adj", fmla=f"val {int(radius / min(w, h) * 100000)}")
    if back:
        tree = s.shapes._spTree
        tree.remove(pic._element)
        tree.insert(2, pic._element)
    return pic


def slide(title, lead=None, layout=PLAIN):
    s = prs.slides.add_slide(layout)
    s.shapes.title.text = title
    s.notes_slide.notes_text_frame.text = NOTES[len(prs.slides) - 1]
    if lead:
        text(s, 0.7, 1.3, 11.93, 0.45, lead, 18, MUTED)
    return s


def tidy(chart, y_title=None, x_title=None, top=None, grid=True):
    """One look for every chart."""
    chart.has_legend, chart.has_title = False, False
    chart.font.size, chart.font.name = Pt(14), "+mn-lt"
    chart.font.color.theme_color = MUTED
    v, c = chart.value_axis, chart.category_axis
    v.has_major_gridlines, c.has_major_gridlines, v.minimum_scale = grid, False, 0
    if top:
        v.maximum_scale = top
    if grid:
        v.major_gridlines.format.line.color.theme_color, v.major_gridlines.format.line.width = LINE, Pt(0.75)
    v.visible = grid
    v.format.line.fill.background()
    c.format.line.color.theme_color = MUTED
    for axis, label in ((v, y_title), (c, x_title)):
        if label:
            axis.has_title = True
            tf = axis.axis_title.text_frame
            tf.text = label
            f = tf.paragraphs[0].runs[0].font
            f.size, f.bold, f.name = Pt(14), False, "+mn-lt"
            f.color.theme_color = MUTED


def bars(s, x, y, w, h, names, values, colours, fmt, alt, x_title=None, top=None, gap=55):
    data = CategoryChartData()
    data.categories = names
    data.add_series("value", values)
    frame = s.shapes.add_chart(XL_CHART_TYPE.COLUMN_CLUSTERED, *(Inches(v) for v in (x, y, w, h)), data)
    frame._element.nvGraphicFramePr.cNvPr.set("descr", alt)
    chart = frame.chart
    tidy(chart, x_title=x_title, top=top or max(values) * 1.18, grid=False)
    plot = chart.plots[0]
    plot.gap_width, plot.has_data_labels = gap, True
    lab = plot.data_labels
    lab.number_format, lab.number_format_is_linked, lab.position = fmt, False, XL_LABEL_POSITION.OUTSIDE_END
    lab.font.size, lab.font.bold = Pt(16), True
    lab.font.color.theme_color = TEXT
    for i, colour in enumerate(colours):
        paint(plot.series[0].points[i].format.fill, colour)
    return chart


# numbers, all from tables.json
atrisk_off, atrisk_on = H["e1_atrisk_off"], H["e1_atrisk_on"]
read_off, read_on = H["e1_latmax_off"], H["e1_latmax_on"]
speedup = {int(r[0]): first(r[3]) for r in T["E2"]["rows"]}
upload_nodes = [first(r[3]) for r in T["E3"]["rows"] if r[0] == "one copy"]
recovery = {r[0]: (first(r[2]), first(r[3]), first(r[4])) for r in T["E5"]["rows"]}
risk_text = f"{int(atrisk_off)} → {atrisk_on:.0f}"

# ---------------------------------------------------------------- 1 title
s = slide("ShardVault", layout=COVER)
s.placeholders[1].text = "Cloud storage that gets ready before the power goes"
picture(s, "slides_city_copy.jpg", 0, 0, 13.333, 7.5, "Six houses at night with lit windows. A dark block comes down over two of them while copies fly to the others.", back=True)
text(s, 0.7, 2.55, 11, 0.4, "Distributed storage with MPI and OpenMP", 18, MUTED)
text(s, 0.7, 3.3, 11, 0.9, ["Bisma Maheen 232429     Jawad Mansoor 232414     Tania Khawar 232378", "Parallel and Distributed Computing, Sir Saeed Akbar"], 16, space=4)

# ---------------------------------------------------------------- 2 problem
s = slide("The problem: storage only reacts", "Load shedding is planned, but a storage system treats it like a sudden crash.")
steps = [("Power goes", "Many nodes stop together", PANEL, TEXT), ("Silence", "The system waits 3 seconds", RISK, NIGHT), ("Nodes lost", "Now it knows they are gone", RISK, NIGHT), ("New copies", "Only now it starts to copy", RISK, NIGHT)]
for i, (big, small, fill, ink) in enumerate(steps):
    a = shape(s, MSO_SHAPE.PENTAGON if i == 0 else MSO_SHAPE.CHEVRON, 0.7 + i * 2.97, 2.15, 3.02, 1.35, fill, None, 0.3, f"Step {big}")
    a.text_frame.word_wrap = True
    text(s, 0.95 + i * 2.97 + (0.3 if i else 0), 2.36, 2.35, 0.95, [f"**{big}**", small], 16, ink, anchor=MSO_ANCHOR.MIDDLE, space=2)
line(s, 3.75, 3.78, 12.5, 3.78, RISK, 2.5)
text(s, 3.75, 3.88, 8.75, 0.4, "Data is at risk here, and reading a file is slow", 18, RISK, True, MID)
for i, (big, small) in enumerate([("We know the time", "Load shedding follows a timetable, zone by zone."), ("The system ignores it", "The times are public, but storage does not use them."), ("Many copies go at once", "Every copy in that zone disappears together.")]):
    x = 0.7 + i * 4.08
    panel(s, x, 4.75, 3.77, 1.85)
    text(s, x + 0.3, 5.0, 3.2, 1.4, [f"**{big}**", small], 18, space=6)

# ---------------------------------------------------------------- 3 idea
s = slide("The idea: copy before the power goes", "The system knows the schedule, so it can prepare.")
line(s, 1.2, 2.95, 11.0, 2.95, AMBER, 3)
steps = [("Spread", "Three copies of every chunk, one in each power zone"), ("Know", "We enter the load shedding time"), ("Prepare", "Before the cut, copy the zone's chunks to zones that stay on"), ("Cut", "The zone goes dark. The data is already safe"), ("Clean up", "Power is back. Extra copies are removed")]
for i, (big, small) in enumerate(steps):
    x = 0.7 + i * 2.45
    window(s, x, 2.45, 1.0, str(i + 1), lit=i != 3)
    text(s, x, 3.75, 2.13, 0.45, big, 22, head=True)
    text(s, x, 4.25, 2.1, 1.5, small, 16, MUTED)
panel(s, 0.7, 5.85, 11.93, 0.8)
text(s, 1.0, 5.85, 11.3, 0.8, "Crashes and planned cuts use the same repair system. Only **which copies count** changes.", 18, anchor=MSO_ANCHOR.MIDDLE)

# ---------------------------------------------------------------- 4 architecture
s = slide("How it is built: 7 programs, 3 zones", "One manager and six storage nodes, started together with MPI.")
for x, w, big, small in ((0.7, 2.75, "Dashboard", "React, in the browser"), (4.25, 2.75, "API", "Python, FastAPI"), (7.8, 4.83, "Manager (rank 0)", "File list, copies, heartbeats, schedule")):
    panel(s, x, 2.0, w, 1.05, line=AMBER if w > 4 else None)
    text(s, x + 0.2, 2.0, w - 0.4, 1.05, [f"**{big}**", small], 16, align=MID, anchor=MSO_ANCHOR.MIDDLE, space=1)
for x, label in ((3.45, "HTTP"), (7.0, "TCP")):
    line(s, x + 0.06, 2.65, x + 0.74, 2.65, MUTED, 2, arrow=True)
    text(s, x, 2.25, 0.8, 0.3, label, 13, MUTED, align=MID)
line(s, 10.2, 3.05, 10.2, 3.42, AMBER, 2.5)
line(s, 2.55, 3.42, 10.78, 3.42, AMBER, 2.5)
for i, z in enumerate("abc"):
    x = 0.7 + i * 4.115
    line(s, x + 1.85, 3.42, x + 1.85, 3.83, AMBER, 2.5, arrow=True)
    picture(s, f"slides_zone_{z}.jpg", x, 3.85, 3.7, 2.255, f"Zone {z.upper()}: two houses, nodes {2 * i + 1} and {2 * i + 2}", 0.12)
    text(s, x, 6.2, 3.7, 0.35, f"**Zone {z.upper()}** has its own power line", 16, align=MID)
text(s, 2.62, 3.12, 1.8, 0.28, "MPI messages", 13, AMBER)
text(s, 0.7, 6.95, 10, 0.35, "Everything runs on one laptop. Crashes and power cuts are simulated.", 13, MUTED)

# ---------------------------------------------------------------- 5 concepts
s = slide("Parallel and distributed ideas we use", "What we learned in the course, and where it is in the project.")
cards = [("MPI messages", "All talk between manager and nodes: chunks, replies, heartbeats, repairs"), ("Non-blocking MPI", "MPI_Isend for large chunks. Nodes check for work with MPI_Iprobe"),
         ("OpenMP", "Fingerprints (SHA-256) of many chunks at once, with a parallel for"), ("MPI + OpenMP", "Threads do the hashing, then one thread sends (THREAD_FUNNELED)"),
         ("Quorum", "3 copies. A write needs 2 and a read asks 2, so they always overlap"), ("Heartbeats", "Every second. A node is lost after 3 seconds of silence"),
         ("Content addressing", "A chunk is named by its SHA-256, so damage is always noticed"), ("Recovery", "Nodes copy to each other, after a crash or before a planned cut")]
for i, (big, small) in enumerate(cards):
    x, y = 0.7 + i % 4 * 3.03, 2.1 + i // 4 * 2.35
    panel(s, x, y, 2.84, 2.15)
    text(s, x + 0.22, y + 0.2, 2.45, 0.4, big, 18, AMBER, head=True)
    text(s, x + 0.22, y + 0.67, 2.45, 1.4, small, 16)

# ---------------------------------------------------------------- 6 data path
s = slide("Saving a file: cut, fingerprint, copy", "Every file becomes small pieces called chunks.")
codes = ["8ff9", "51e7", "da43", "c60d", "4035", "f09e"]
stages = [("1  File", "You upload one file"), ("2  Cut", "Into 1 MB chunks, 32 at a time"), ("3  Fingerprint", "OpenMP makes a SHA-256 code for each chunk"), ("4  Copy", "Three copies with MPI, one in each zone")]
for i, (big, small) in enumerate(stages):
    x = 0.7 + i * 3.06
    panel(s, x, 2.05, 2.75, 2.35)
    text(s, x, 4.6, 2.75, 0.4, big, 20, AMBER, head=True)
    text(s, x, 5.02, 2.7, 0.75, small, 16)
    if i:
        shape(s, MSO_SHAPE.RIGHT_ARROW, x - 0.27, 3.08, 0.23, 0.28, AMBER, name="Arrow")
doc = shape(s, MSO_SHAPE.FOLDED_CORNER, 1.55, 2.5, 1.1, 1.45, BLUE, name="File")
fill_text(doc.text_frame, "video", 16, NIGHT, True, MID)
for k in range(6):
    dx, dy = k % 3 * 0.76, k // 3 * 0.76
    shape(s, MSO_SHAPE.ROUNDED_RECTANGLE, 4.05 + dx, 2.52 + dy, 0.64, 0.64, BLUE, None, 0.06, "Chunk")
    window(s, 7.11 + dx, 2.52 + dy, 0.64, codes[k], font=13)
for k, z in enumerate("ABC"):
    text(s, 10.1, 2.25 + k * 0.7, 0.9, 0.55, f"Zone {z}", 14, MUTED, anchor=MSO_ANCHOR.MIDDLE)
    window(s, 10.98, 2.25 + k * 0.7, 0.55, "8ff9", font=12, w=0.62)
    window(s, 11.72, 2.25 + k * 0.7, 0.55, "51e7", font=12, w=0.62)
panel(s, 0.7, 5.95, 11.93, 0.8)
text(s, 1.0, 5.95, 11.4, 0.8, "**Saving** is done when 2 of the 3 nodes answer. **Reading** uses the first copy whose fingerprint matches.", 18, anchor=MSO_ANCHOR.MIDDLE)

# ---------------------------------------------------------------- 7 failure
s = slide("When a node stops: notice, then repair", "Every node says “I am alive” once per second. We call it a heartbeat.")
panel(s, 0.7, 2.05, 11.93, 1.95)


def pulse(points, colour):
    b = s.shapes.build_freeform(Inches(points[0][0]), Inches(points[0][1]))
    b.add_line_segments([(Inches(x), Inches(y)) for x, y in points[1:]], close=False)
    sh = b.convert_to_shape()
    sh.fill.background()
    sh.line.color.theme_color, sh.line.width, sh.name = colour, Pt(3), "Heartbeat"
    sh.shadow.inherit = False


beat, base = [(1.0, 2.95)], 2.95
for k in range(4):
    x = 1.35 + k * 0.85
    beat += [(x, base), (x + 0.1, base - 0.5), (x + 0.22, base + 0.35), (x + 0.32, base)]
beat.append((4.75, base))
pulse(beat, SAFE)
pulse([(4.75, base), (8.35, base)], RISK)
for k in range(5):
    window(s, 8.65 + k * 0.74, base - 0.3, 0.6, codes[k], font=12)
for x, w, label, colour in ((1.0, 3.7, "Node is alive", SAFE), (4.75, 3.6, "Silent for 3 seconds: node is lost", RISK), (8.65, 3.6, "Lost copies are made again", AMBER)):
    text(s, x, 3.47, w, 0.35, label, 16, colour, True)
for i, (big, small, colour) in enumerate([("2.4 s", "to notice a crashed node, on average", AMBER), (f"{H['e5_repair_256']:.2f} s", "to repair 128 chunks. Nodes copy directly to each other, 4 chunks at a time", AMBER), ("0", "false alarms when the whole laptop pauses. A stall guard gives every node a new chance", SAFE)]):
    x = 0.7 + i * 4.08
    panel(s, x, 4.3, 3.77, 2.35)
    text(s, x + 0.3, 4.42, 3.2, 0.9, big, 48, colour, head=True, anchor=MSO_ANCHOR.MIDDLE)
    text(s, x + 0.3, 5.4, 3.2, 1.15, small, 16)

# ---------------------------------------------------------------- 8 power cut
s = slide("Before a power cut: act early", "The same power cut, with and without our idea.")
for y, name in ((2.45, "Without our idea"), (3.95, "With our idea")):
    text(s, 0.7, y, 2.1, 0.95, name, 18, TEXT, True, anchor=MSO_ANCHOR.MIDDLE)
shape(s, MSO_SHAPE.RECTANGLE, 6.6, 2.25, 4.6, 2.85, NIGHT, None, name="Dark time")
text(s, 6.6, 1.9, 4.6, 0.32, "Power is off", 14, MUTED, align=MID)
for x, w, y, label, fill, ink in ((2.95, 3.65, 2.45, "Nothing happens", PANEL, MUTED), (6.6, 2.0, 2.45, "At risk", RISK, NIGHT), (8.6, 2.6, 2.45, "Safe, but late", BLUE, NIGHT), (11.2, 1.43, 2.45, "Normal", PANEL, MUTED),
                                  (2.95, 1.75, 3.95, "Normal", PANEL, MUTED), (4.7, 1.9, 3.95, "Copy early", AMBER, NIGHT), (6.6, 4.6, 3.95, "Safe the whole time", SAFE, NIGHT), (11.2, 1.43, 3.95, "Normal", PANEL, MUTED)):
    b = shape(s, MSO_SHAPE.RECTANGLE, x, y, w - 0.04, 0.95, fill, None, name=label)
    fill_text(b.text_frame, label, 17, ink, fill != PANEL, MID)
for x, label in ((6.58, "Power goes"), (11.18, "Power is back")):
    line(s, x, 2.25, x, 5.1, TEXT, 1.75, dash=True)
    text(s, x - 1, 5.14, 2, 0.3, label, 14, TEXT, align=MID)
for i, (big, small) in enumerate([("Mark", "The zone's nodes are leaving. Their copies no longer count"), ("Copy", "The repair system copies their chunks to zones that stay on"), ("Clean", "10 s after the power is back, extra copies are removed")]):
    x = 0.7 + i * 4.08
    window(s, x, 5.85, 0.62, str(i + 1), font=20)
    text(s, x + 0.8, 5.75, 3.0, 0.95, [f"**{big}**", small], 15, space=1)
text(s, 0.7, 6.95, 10, 0.35, "Times are not to scale.", 13, MUTED)

# ---------------------------------------------------------------- 9 demo
s = slide("Live demo")
for i, (big, small) in enumerate([("Upload a file", "Three copies, one in each zone"), ("Crash a node", "Lost after about 3 s, then repaired"), ("Cut zones B and C, copying off", "Data is at risk, and reads can be slow"), ("Same cut, copying on", "Copied first, so nothing is at risk"), ("Delete the file", "Its chunks leave every node")]):
    y = 1.65 + i * 1.0
    window(s, 0.7, y, 0.68, str(i + 1), font=22)
    text(s, 1.62, y - 0.05, 4.4, 0.85, [f"**{big}**", small], 17, space=1)
picture(s, "dashboard_copying.png", 6.23, 1.65, 6.4, 4.756, "The dashboard while chunks of zone B are copied before a power cut", 0.12)
text(s, 0.7, 6.95, 10.5, 0.35, r"If it fails: scripts\demo_blackout.ps1 in the terminal, or the recorded video.", 13, MUTED)

# ---------------------------------------------------------------- 10 E1
s = slide("Result: the risk goes to zero", "Zones B and C lose power for 60 seconds. Five runs without our idea, five runs with it.")
panel(s, 0.7, 2.05, 3.77, 4.6)
text(s, 1.0, 2.2, 3.3, 0.95, risk_text, 48, AMBER, head=True, anchor=MSO_ANCHOR.MIDDLE)
text(s, 1.0, 3.15, 3.2, 3.4, ["**chunk-seconds at risk**", f"Without our idea, each chunk had only one working copy for about {atrisk_off / H['e1_chunks']:.1f} s.", f"With our idea, every chunk was safe {H['e1_protected_s']:.1f} s after copying began.", "No file was lost in any run."], 16, space=9)
for x, head, vals, fmt, alt in ((4.78, "Time at risk (chunk-seconds)", (int(atrisk_off), atrisk_on), "0", "At-risk time: 912 without, 0 with"), (8.86, "Slowest read (ms)", (read_off, read_on), "0", "Slowest read: 2073 ms without, 78 ms with")):
    panel(s, x, 2.05, 3.77, 4.6)
    text(s, x + 0.3, 2.25, 3.3, 0.4, head, 16, TEXT, True)
    bars(s, x + 0.2, 2.7, 3.37, 3.85, ["Without", "With"], vals, (RISK, SAFE), fmt, alt)
text(s, 0.7, 6.95, 10, 0.35, "Experiment E1: 256 MB file, 30 s lead time. The numbers are averages of 5 runs.", 13, MUTED)

# ---------------------------------------------------------------- 11 E2
s = slide("OpenMP: almost 4 times faster", "Making the fingerprints of 256 MB of chunks with 1, 2, 4 and 8 threads.")
panel(s, 0.7, 2.05, 7.85, 4.6)
data = XyChartData()
for name, pts in (("Perfect", [(1, 1), (8, 8)]), ("Measured", sorted(speedup.items()))):
    ser = data.add_series(name)
    for a, b in pts:
        ser.add_data_point(a, b)
frame = s.shapes.add_chart(XL_CHART_TYPE.XY_SCATTER_LINES, Inches(0.85), Inches(2.2), Inches(7.5), Inches(4.35), data)
frame._element.nvGraphicFramePr.cNvPr.set("descr", "Speedup against threads: 1.00, 1.84, 3.25 and 3.97 for 1, 2, 4 and 8 threads, below the perfect line")
chart = frame.chart
tidy(chart, "Speedup", "Threads", top=9)
chart.value_axis.major_unit = chart.category_axis.major_unit = 2
chart.category_axis.minimum_scale, chart.category_axis.maximum_scale = 0, 8.6
perfect, measured = chart.plots[0].series
for ser, colour, width in ((perfect, MUTED, 1.75), (measured, AMBER, 3.5)):
    ser.smooth = False
    ser.format.line.color.theme_color, ser.format.line.width = colour, Pt(width)
perfect.format.line.dash_style = MSO_LINE.DASH
perfect.marker.style = XL_MARKER_STYLE.NONE
measured.marker.style, measured.marker.size = XL_MARKER_STYLE.CIRCLE, 11
paint(measured.marker.format.fill, AMBER)
measured.marker.format.line.fill.background()


def point_label(ser, i, label, pos, colour):
    dl = ser.points[i].data_label
    tf = dl.text_frame
    tf.text = label
    f = tf.paragraphs[0].runs[0].font
    f.size, f.bold = Pt(16), True
    f.color.theme_color = colour
    dl.position = pos


for i, v in enumerate(v for _, v in sorted(speedup.items())):
    if i:
        point_label(measured, i, f"{v:.2f}x", XL_LABEL_POSITION.BELOW, TEXT)
point_label(perfect, 1, "Perfect", XL_LABEL_POSITION.ABOVE, MUTED)
panel(s, 8.86, 2.05, 3.77, 4.6)
text(s, 9.16, 2.2, 3.3, 0.95, f"{speedup[8]:.2f}x", 48, AMBER, head=True, anchor=MSO_ANCHOR.MIDDLE)
text(s, 9.16, 3.15, 3.2, 3.4, ["**speedup with 8 threads**", f"{H['e2_mbps1']:.0f} MB/s with 1 thread, {H['e2_mbps8']:.0f} MB/s with 8.", "The laptop has only 4 real cores, so 8 threads cannot give 8x.", "Efficiency: 0.81 with 4 threads, 0.50 with 8."], 16, space=9)
text(s, 0.7, 6.95, 10, 0.35, "Experiment E2: average of 5 runs, without MPI and disk.", 13, MUTED)

# ---------------------------------------------------------------- 12 E3 to E5
s = slide("Speed, cost and recovery", "Three more experiments, all on the same laptop.")
for i, (head, unit, names, vals, fmt, colour, x_title, note) in enumerate((
        ("More nodes, faster upload", "Upload speed (MB/s)", [str(n) for n in range(1, 7)], upload_nodes, "0", BLUE, "Storage nodes", "One copy per chunk. Download did not get faster. All nodes share one laptop."),
        ("Three copies cost time", "Upload speed (MB/s)", ["1", "2", "3"], H["e4_up"], "0", AMBER, "Copies of each chunk", "Three copies also need exactly three times the disk space."),
        ("Recovery takes seconds", "Crash to fully repaired (s)", list(recovery), [r[2] for r in recovery.values()], "0.00", SAFE, "File size (MB)", "About 2.4 s to notice the crash. The rest is copying."))):
    x = 0.7 + i * 4.08
    panel(s, x, 2.05, 3.77, 4.6)
    text(s, x + 0.3, 2.22, 3.3, 0.4, head, 18, TEXT, True)
    text(s, x + 0.3, 2.62, 3.3, 0.3, unit, 14, MUTED)
    bars(s, x + 0.15, 2.95, 3.47, 2.65, names, vals, [colour] * len(vals), fmt, f"{head}. {unit}: " + ", ".join(f"{n}: {v}" for n, v in zip(names, vals)), x_title, gap=40)
    text(s, x + 0.3, 5.68, 3.25, 0.9, note, 14, MUTED)
text(s, 0.7, 6.95, 10, 0.35, "Experiments E3, E4 and E5: averages of 5 runs. E3 and E4 use a 256 MB file.", 13, MUTED)

# ---------------------------------------------------------------- 13 found, limits
s = slide("What we found, and what is missing", "Testing showed us real problems in our own system.")
for x, head, colour, rows in ((0.7, "Found by testing", SAFE, [("All nodes looked dead at once", "Added a stall guard"), ("Failed uploads left files behind", "They are now cleaned up"), ("The laptop paused for minutes", "Cause not proven. Those runs are repeated"), ("Six data-safety bugs in the final review", "All fixed and covered by a test")]),
                              (6.82, "Limits", RISK, [("One laptop", "Crashes and power cuts are simulated"), ("Only one manager", "If it stops, the system stops"), ("The file list is a JSON file", "No background check of stored copies"), ("The schedule is typed by hand", "The local bridge has no login")])):
    panel(s, x, 2.05, 5.81, 4.6)
    text(s, x + 0.35, 2.22, 5.1, 0.45, head, 22, colour, head=True)
    for k, (big, small) in enumerate(rows):
        y = 2.87 + k * 0.92
        mark = shape(s, MSO_SHAPE.ROUNDED_RECTANGLE, x + 0.35, y + 0.06, 0.42, 0.42, colour if colour == SAFE else None, colour, 0.06, "Mark", 2)
        fill_text(mark.text_frame, "✓" if colour == SAFE else "", 16, NIGHT, True, MID)
        text(s, x + 1.0, y, 4.6, 0.8, [f"**{big}**", small], 16, space=0)

# ---------------------------------------------------------------- 14 conclusion
s = slide("Save the data before, not after", layout=COVER)
s.shapes.title.text_frame.paragraphs[0].runs[0].font.size = Pt(50)
s.placeholders[1].text = "If we know the power is going, storage can be ready."
picture(s, "slides_city_dark.jpg", 0, 0, 13.333, 7.5, "The same city during the cut: two houses are dark, the other four still have every chunk.", back=True)
for i, (big, small) in enumerate([(risk_text, "chunk-seconds at risk"), (f"{speedup[8]:.2f}x", "hashing speedup, 8 threads"), (f"{recovery['256'][2]:.2f} s", "to recover from a crash (256 MB)")]):
    x = 0.7 + i * 3.55
    text(s, x, 2.65, 3.4, 0.75, big, 38, TEXT, head=True, anchor=MSO_ANCHOR.MIDDLE)
    text(s, x, 3.38, 3.3, 0.35, small, 16, MUTED)
text(s, 0.7, 4.1, 11.9, 0.4, "**Next:** a second manager, real schedules, several machines.     **Thank you. Questions?**", 18)

out = Path(sys.argv[1]) if len(sys.argv) > 1 else HERE / "ShardVault_Slides.pptx"
prs.core_properties.title, prs.core_properties.author = "ShardVault", "Bisma Maheen, Jawad Mansoor, Tania Khawar"
prs.save(out)
print("wrote", out, f"({len(prs.slides)} slides)")
