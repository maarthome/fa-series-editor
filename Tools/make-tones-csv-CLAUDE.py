#!/usr/bin/env python3
"""Build a local tones.csv for FANTOM-0 Editor from your own Sound List PDF.

Roland's factory tone names are not distributed with this project. This script
reads the FANTOM-06/07/08 Sound List PDF that came with your instrument and
writes the local overlay file the editor reads, so the tone browser shows real
names instead of numeric slot labels. The output stays on your machine.

Usage:
    python make-tones-csv-CLAUDE.py "FANTOM-06_07_08_SoundList.pdf"
    python make-tones-csv-CLAUDE.py "SoundList.pdf" -o somewhere\\tones.csv

Needs pdfplumber:  pip install pdfplumber
"""

import argparse
import csv
import os
import re
import sys

# Bank | No. | Tone Name | MSB | LSB | PC | Category, two column groups per line.
ROW = re.compile(
    r"(?P<bank>[A-Z][A-Z0-9\-]{1,7})\s+"
    r"(?P<no>\d{1,4})\s+"
    r"(?P<name>\S.*?)\s+"
    r"(?P<msb>\d{1,3})\s+"
    r"(?P<lsb>\d{1,3})\s+"
    r"(?P<pc>\d{1,3})\s+"
    r"(?P<cat>\d{1,2}:[^\d]{1,24}|[A-Za-z][A-Za-z0-9 /.\-]{0,23})"
)


def bar(done, total, width=40):
    filled = width if total == 0 else int(width * done / total)
    return "[" + "#" * filled + "." * (width - filled) + "]"


def default_output():
    local = os.environ.get("LOCALAPPDATA")
    if local:
        return os.path.join(local, "FANTOM-0 Editor", "tones.csv")
    return os.path.join(os.path.expanduser("~"), ".fantom0-editor", "tones.csv")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pdf", help="path to the FANTOM-06/07/08 Sound List PDF")
    parser.add_argument("-o", "--output", default=None,
                        help="where to write tones.csv (defaults to the editor's folder)")
    args = parser.parse_args()

    try:
        import pdfplumber
    except ImportError:
        print("ERROR: pdfplumber is not installed. Run:  pip install pdfplumber")
        return 2

    if not os.path.isfile(args.pdf):
        print("ERROR: no such file: %s" % args.pdf)
        return 2

    output = args.output or default_output()
    print("Reading   : %s" % args.pdf)
    print("Writing to: %s" % output)
    print()

    rows = {}
    skipped = 0
    with pdfplumber.open(args.pdf) as pdf:
        total = len(pdf.pages)
        print("Scanning %d pages for tone rows..." % total)
        for index, page in enumerate(pdf.pages, start=1):
            text = page.extract_text() or ""
            for line in text.splitlines():
                for match in ROW.finditer(line):
                    msb = int(match.group("msb"))
                    lsb = int(match.group("lsb"))
                    pc = int(match.group("pc"))
                    # The Sound List prints Program Change 1-based; the editor
                    # and MIDI itself use 0-based.
                    if not (0 <= msb <= 127 and 0 <= lsb <= 127 and 1 <= pc <= 128):
                        skipped += 1
                        continue
                    name = " ".join(match.group("name").split())
                    category = " ".join(match.group("cat").split())
                    rows.setdefault((msb, lsb, pc - 1), (name, category))
            if index % 5 == 0 or index == total:
                sys.stdout.write("\r  %s %d/%d pages, %d tones so far"
                                 % (bar(index, total), index, total, len(rows)))
                sys.stdout.flush()
    print()
    print()

    if not rows:
        print("ERROR: no tone rows recognised. The PDF layout may differ from the")
        print("       one this script expects. Send a page of extracted text and")
        print("       the pattern can be adjusted.")
        return 1

    folder = os.path.dirname(output)
    if folder and not os.path.isdir(folder):
        os.makedirs(folder, exist_ok=True)
        print("Created folder: %s" % folder)

    print("Writing %d unique tone entries..." % len(rows))
    with open(output, "w", newline="", encoding="utf-8") as handle:
        writer = csv.writer(handle)
        writer.writerow(["msb", "lsb", "program", "name", "category"])
        for (msb, lsb, program), (name, category) in sorted(rows.items()):
            writer.writerow([msb, lsb, program, name, category])

    print()
    print("Done. %d entries written, %d malformed rows ignored." % (len(rows), skipped))
    print("Restart the editor (or reload the plug-in) to pick the names up.")
    print("Entries whose MSB/LSB/PC are outside the editor's bank list are")
    print("reported as unmatched and simply left out - that is harmless.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
