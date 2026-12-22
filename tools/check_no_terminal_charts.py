#!/usr/bin/env python3
"""The application consumes backend-owned charts, never terminal chart details."""
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[1]
forbidden = re.compile(
    r"\b(?:cellCharts|terminalCharts|chartsFor|drawCellSparkline|drawCellTrace|"
    r"drawCellWaveformRow|kGlyphStepsPerRow|cell_meters)\b"
    r"|\.(?:sextants|octants)\b|cellui/term/(?:CellCharts|GlyphMeter|SubcellGlyphs)\.h"
)
bad = []
for path in (root / "src").rglob("*"):
    if path.suffix not in {".cpp", ".h"}:
        continue
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if forbidden.search(line):
            bad.append(f"{path.relative_to(root)}:{number}: {line}")
if bad:
    print("\n".join(bad), file=sys.stderr)
    sys.exit(1)
