"""Join the per-chunk bitstreams into one film.

Every chunk is encoded with identical parameters on a different machine, so the
SPS/PPS are byte-identical and each chunk opens on an IDR frame. That makes the
Annex-B streams concatenable and the frame index a simple append.
"""
import glob
import os
import re
import sys
from pathlib import Path

root = sys.argv[1] if len(sys.argv) > 1 else "chunks"
dirs = [d for d in glob.glob(os.path.join(root, "chunk-*")) if os.path.isdir(d)]
dirs.sort(key=lambda d: int(re.search(r"(\d+)$", d).group(1)))
if not dirs:
    sys.exit("no chunk-* directories under " + root)

idx = []
sps = pps = None
total = 0
with open("frames.bin", "wb") as out:
    for d in dirs:
        rows = Path(d, "frames.txt").read_text().splitlines()
        if sps is None:
            sps, pps = rows[0], rows[1]
            idx += [sps, pps]
        elif rows[0] != sps or rows[1] != pps:
            sys.exit("encoder headers differ in " + d)
        idx += rows[2:]
        with open(os.path.join(d, "frames.bin"), "rb") as f:
            while True:
                block = f.read(1 << 20)
                if not block:
                    break
                out.write(block)
        total += len(rows) - 2
        print(f"{d}: {len(rows)-2} frames")

Path("frames.txt").write_text("\n".join(idx) + "\n")
print(f"merged {total} frames from {len(dirs)} chunks")
