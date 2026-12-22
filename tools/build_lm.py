"""Builds data/dict/chinese.lm from the Chinese language model of libime (fcitx5).

usage: python tools/build_lm.py <downloads folder>

The file and its checksum are in data/extra/lm_source.json; download "url" to
<downloads folder>/<local>. It needs the Python package zstandard. Only words that are in
data/dict/pinyin.tsv are kept. Run tools/build_dicts.py first.

Format, little endian, read by core/src/lm.cpp:
  8 bytes   "MKLM0001"
  u32 x 5   words W, pairs P, contexts C, triples T, bytes of text B
  B bytes   the words in order of their UTF-8 bytes, each followed by a line feed
  u8 x W    back-off of each word
  u32 x W+1 where the pairs of each first word start
  u24 x P   second word, ascending for each first word
  u8 x P    probability of the pair
  u32 x C   the pairs that have triples, ascending
  u8 x C    back-off of these pairs
  u32 x C+1 where the triples of each of them start
  u24 x T   third word, ascending for each pair
  u8 x T    probability of the triple
A probability or back-off is stored as round(-log10(x) * 32), at most 255.
Probabilities of single words are not stored: the engine has better ones for each reading.
"""

from __future__ import annotations

import hashlib
import json
import os
import struct
import sys
import tarfile
import tempfile
from array import array
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "data" / "extra" / "lm_source.json"
PINYIN = ROOT / "data" / "dict" / "pinyin.tsv"
OUT = ROOT / "data" / "dict" / "chinese.lm"


def quantize(log10: float) -> int:
    return max(0, min(255, round(-log10 * 32)))


def u24(values: list[int]) -> bytes:
    out = bytearray(3 * len(values))
    for shift in range(3):
        out[shift::3] = bytes((v >> (8 * shift)) & 255 for v in values)
    return bytes(out)


def u32(values: list[int]) -> bytes:
    data = array("I", values)
    assert data.itemsize == 4
    if sys.byteorder != "little":
        data.byteswap()
    return data.tobytes()


def convert(lines, known: set[str]) -> bytes:
    backoff: dict[str, float] = {}
    ids: dict[str, int] = {}
    pairs: dict[int, tuple[int, float]] = {}
    triples: dict[int, dict[int, int]] = {}
    order = 0
    for line in lines:
        if line.startswith("\\"):
            order = int(line[1]) if line[1].isdigit() else 0
            if order == 2:
                ids = {w: i for i, w in enumerate(sorted(backoff, key=lambda w: w.encode("utf-8")))}
            continue
        f = line.split()
        if not f or order == 0:
            continue
        bow = float(f[order + 1]) if len(f) > order + 1 else 0.0
        if order == 1:
            if not f[1].startswith("<") and f[1] in known:
                backoff[f[1]] = bow
            continue
        words = [ids.get(w, -1) for w in f[1 : order + 1]]
        if min(words) < 0:
            continue
        key = words[0] << 24 | words[1]
        if order == 2:
            pairs[key] = (quantize(float(f[0])), bow)
        else:
            triples.setdefault(key, {})[words[2]] = quantize(float(f[0]))

    texts = sorted(backoff, key=lambda w: w.encode("utf-8"))
    keys = sorted(pairs)
    starts = [0] * (len(texts) + 1)
    for key in keys:
        starts[(key >> 24) + 1] += 1
    for i in range(len(texts)):
        starts[i + 1] += starts[i]
    contexts = [i for i, key in enumerate(keys) if key in triples]
    third: list[int] = []
    third_prob: list[int] = []
    third_start = [0]
    for i in contexts:
        for word, prob in sorted(triples[keys[i]].items()):
            third.append(word)
            third_prob.append(prob)
        third_start.append(len(third))
    text = "".join(w + "\n" for w in texts).encode("utf-8")
    print(f"words {len(texts)}, pairs {len(keys)}, with triples {len(contexts)}, triples {len(third)}")
    return b"".join(
        [
            b"MKLM0001",
            struct.pack("<5I", len(texts), len(keys), len(contexts), len(third), len(text)),
            text,
            bytes(quantize(backoff[w]) for w in texts),
            u32(starts),
            u24([key & 0xFFFFFF for key in keys]),
            bytes(pairs[key][0] for key in keys),
            u32(contexts),
            bytes(quantize(pairs[keys[i]][1]) for i in contexts),
            u32(third_start),
            u24(third),
            bytes(third_prob),
        ]
    )


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print(__doc__, file=sys.stderr)
        return 1
    import zstandard

    source = json.loads(SOURCE.read_text(encoding="utf-8"))
    path = Path(argv[1]) / source["local"]
    if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != source["sha256"]:
        print(f"missing or changed: {source['local']} ({source['url']})", file=sys.stderr)
        return 1
    with PINYIN.open(encoding="utf-8") as f:
        known = {line.split("\t", 1)[0] for line in f}
    with path.open("rb") as raw, zstandard.ZstdDecompressor().stream_reader(raw) as plain:
        with tarfile.open(fileobj=plain, mode="r|") as tar:
            for member in tar:
                if member.name == source["member"]:
                    data = convert((line.decode("utf-8") for line in tar.extractfile(member)), known)
                    break
            else:
                print(f"{source['member']} is not in the archive", file=sys.stderr)
                return 1
    fd, tmp = tempfile.mkstemp(dir=OUT.parent, prefix=".lm.", suffix=".tmp")
    with os.fdopen(fd, "wb") as f:
        f.write(data)
    os.replace(tmp, OUT)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
