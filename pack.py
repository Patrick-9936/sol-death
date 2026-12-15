"""Mux the raw H.264 frames written by render.c into a plain MP4.

No ffmpeg, no external muxer: the ISO-BMFF boxes are written by hand.
"""
from pathlib import Path
from struct import pack
from shutil import copyfileobj
from os import stat, environ

OUT = environ.get("OUT", "Sun-Death.mp4")
W = int(environ.get("W", "1280"))
H = int(environ.get("H", "720"))
FPS = int(environ.get("FPS", "30"))
NF = int(environ.get("NFRAMES", "1440"))


def u(*x):
    return pack(">" + len(x) * "I", *x)


def h(*x):
    return pack(">" + len(x) * "H", *x)


def box(name, *items):
    data = b"".join(items)
    return u(8 + len(data)) + name.encode() + data


def full(name, *items, flags=0):
    return box(name, u(flags), *items)


idx = Path("frames.txt").read_text().splitlines()
sps, pps = map(bytes.fromhex, idx[:2])
assert sps[0] & 31 == 7 and pps[0] & 31 == 8, "missing SPS/PPS"
rows = [tuple(map(int, i.split())) for i in idx[2:]]
sizes = [a for a, b in rows]
sync = [j + 1 for j, (a, b) in enumerate(rows) if b]
n = len(rows)
L = sum(sizes)
fps = FPS
assert n == NF, f"expected {NF} frames, got {n}"
assert stat("frames.bin").st_size == L, "frame index does not match byte count"
assert sync and sync[0] == 1, "first frame must be a keyframe"

matrix = u(65536, 0, 0, 0, 65536, 0, 0, 0, 1 << 30)
ftyp = box("ftyp", b"isom", u(512), b"isomiso2avc1mp41")
# movie timescale is 1000, so the movie duration is milliseconds
dur = n * 1000 // fps
mvhd = full("mvhd", u(0, 0, 1000, dur, 65536), h(256, 0), u(0, 0), matrix, bytes(24), u(2))
tkhd = full("tkhd", u(0, 0, 1, 0, dur), bytes(16), matrix, u(W << 16, H << 16), flags=7)
mdhd = full("mdhd", u(0, 0, fps * 1000, n * 1000), h(0x55C4, 0))
hdlr = full("hdlr", u(0), b"vide", bytes(12), b"Video\0")
vmhd = full("vmhd", bytes(8), flags=1)
dinf = box("dinf", full("dref", u(1), full("url ", flags=1)))
avcc = box("avcC", b"\x01", sps[1:4], b"\xff\xe1", h(len(sps)), sps, b"\x01", h(len(pps)), pps)
avc1 = box(
    "avc1", bytes(6), h(1), bytes(16), h(W, H),
    u(72 << 16, 72 << 16, 0), h(1), bytes(32), h(24, 65535), avcc,
)
tables = (
    full("stsd", u(1), avc1)
    + full("stts", u(1, n, 1000))
    + full("stss", u(len(sync), *sync))
    + full("stsc", u(1, 1, n, 1))
    + full("stsz", u(0, n, *sizes))
)


def movie(off):
    stbl = box("stbl", tables, full("stco", u(1, off)))
    return box("moov", mvhd, box("trak", tkhd, box("mdia", mdhd, hdlr, box("minf", vmhd, dinf, stbl))))


moov = movie(len(ftyp) + len(movie(0)) + 8)
with open(OUT, "wb") as f, open("frames.bin", "rb") as raw:
    f.write(ftyp + moov + u(L + 8) + b"mdat")
    copyfileobj(raw, f, 65536)
print(f"{OUT}: {n} frames, {L} bytes of h264, {Path(OUT).stat().st_size} bytes total")
