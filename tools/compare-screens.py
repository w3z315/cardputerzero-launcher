#!/usr/bin/env python3
"""Compare two folders of screenshots (from tools/screen-tour.sh) and write before|after images.

    tools/compare-screens.py BEFORE_DIR AFTER_DIR OUT_DIR

Writes OUT_DIR/<name> with the old screen on the left and the new one on the right for every
screen that changed, and prints a Markdown summary (CI appends it to the job summary).
Exit code 0 either way: a changed screen is information, not a failure. Needs Pillow.
"""
import os
import sys

from PIL import Image


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    before, after, out = sys.argv[1:]
    os.makedirs(out, exist_ok=True)
    names = sorted(set(os.listdir(before)) | set(os.listdir(after)))
    rows = []
    for n in (n for n in names if n.endswith(".png")):
        b, a = os.path.join(before, n), os.path.join(after, n)
        if not os.path.exists(b):
            rows.append((n, "new"))
            continue
        if not os.path.exists(a):
            rows.append((n, "removed"))
            continue
        ib, ia = Image.open(b).convert("RGB"), Image.open(a).convert("RGB")
        if ib.size == ia.size and ib.tobytes() == ia.tobytes():
            continue
        gap = 12
        w, h = ib.width + gap + ia.width, max(ib.height, ia.height)
        sheet = Image.new("RGB", (w, h), (255, 255, 255))
        sheet.paste(ib, (0, 0))
        sheet.paste(ia, (ib.width + gap, 0))
        sheet.save(os.path.join(out, n))
        rows.append((n, "changed"))
    if not rows:
        print("No screen in the tour changed.")
        return 0
    print("Screens that differ from the base branch (artifact `screens`, folder `compare/`: before left, after right):\n")
    print("| Screen | |\n|---|---|")
    for n, what in rows:
        print("| %s | %s |" % (n, what))
    print("\nA pull request that changes the UI shows these screens in its description. See CONTRIBUTING.md.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
