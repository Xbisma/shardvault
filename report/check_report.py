"""Phase 6 check: every row of every experiment table in experiments/summary.md must appear,
cell for cell, in a table of report/ShardVault_Report.docx.   Exit code 0 = identical.

    report/.venv/Scripts/python report/check_report.py [file.docx]
"""
import json, sys
from pathlib import Path
from docx import Document

here = Path(__file__).resolve().parent
docx_path = Path(sys.argv[1]) if len(sys.argv) > 1 else here / "ShardVault_Report.docx"
tables = json.loads((here / "tables.json").read_text(encoding="utf-8"))["tables"]
doc_rows = {tuple(c.text.strip() for c in r.cells) for t in Document(docx_path).tables for r in t.rows}
bad = 0
for key, t in tables.items():
    for row in t.get("rows", []):
        row = [c.replace("`", "") for c in row]
        # E1 sub-rows are prefixed "of which " in the report
        if not any(tuple(row) == r or (len(r) == len(row) and r[0] == "of which " + row[0] and tuple(r[1:]) == tuple(row[1:])) for r in doc_rows):
            print("MISSING in report:", key, row); bad += 1
print("report tables match summary.md" if not bad else f"{bad} row(s) differ")
sys.exit(1 if bad else 0)
