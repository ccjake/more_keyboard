"""Builds data/dict/bigram.tsv from the Google Books Ngram Chinese (simplified) 2-grams.

usage: python tools/build_bigrams.py <downloads folder>

The files and their checksums are listed in data/extra/bigram_sources.json; download each
"url" to <downloads folder>/<local>. Only pairs of two words that are both in
data/dict/pinyin.tsv are kept, counted from books printed in 1980 or later. The weight of a
pair is how many times more often it occurs than chance would have it, in tenths; the pairs
that tell the most are written. Run tools/build_dicts.py first.
"""

from __future__ import annotations

import gzip
import hashlib
import json
import math
import os
import sys
import tempfile
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCES = ROOT / "data" / "extra" / "bigram_sources.json"
PINYIN = ROOT / "data" / "dict" / "pinyin.tsv"
OUT = ROOT / "data" / "dict" / "bigram.tsv"

FIRST_YEAR = 1980
MIN_COUNT = 20
MIN_WEIGHT = 1.5
RARE = 50  # added to the expected count, so that a few chance hits do not weigh much
MAX_PAIRS = 300_000


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def load_words() -> set[str]:
    words = set()
    with PINYIN.open(encoding="utf-8") as f:
        for line in f:
            text = line.split("\t", 1)[0]
            if text:
                words.add(text)
    return words


def count_pairs(paths: list[Path], words: set[str]) -> dict[tuple[str, str], int]:
    pairs: dict[tuple[str, str], int] = defaultdict(int)
    for path in paths:
        print(f"reading {path.name}", flush=True)
        with gzip.open(path, "rt", encoding="utf-8", errors="replace") as f:
            for line in f:
                ngram, _, rest = line.partition("\t")
                parts = ngram.split(" ")
                if len(parts) != 2:
                    continue
                a, b = parts  # tagged copies ("中国_NOUN") count the same text again: never words
                if a not in words or b not in words:
                    continue
                total = 0
                for field in rest.split("\t"):
                    year, _, tail = field.partition(",")
                    if len(year) == 4 and int(year) >= FIRST_YEAR:
                        total += int(tail.partition(",")[0])
                if total:
                    pairs[(a, b)] += total
    return pairs


def weigh(pairs: dict[tuple[str, str], int]) -> list[tuple[str, str, int]]:
    first: dict[str, int] = defaultdict(int)
    second: dict[str, int] = defaultdict(int)
    for (a, b), count in pairs.items():
        first[a] += count
        second[b] += count
    total = sum(first.values())
    rows = []
    for (a, b), count in pairs.items():
        if count < MIN_COUNT:
            continue
        weight = count / (first[a] * second[b] / total + RARE)
        if weight >= MIN_WEIGHT:
            rows.append((count * math.log(weight), a, b, min(65535, round(weight * 10))))
    rows.sort(key=lambda r: (-r[0], r[1], r[2]))
    return sorted((a, b, weight) for _, a, b, weight in rows[:MAX_PAIRS])


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print(__doc__, file=sys.stderr)
        return 1
    downloads = Path(argv[1])
    sources = json.loads(SOURCES.read_text(encoding="utf-8"))
    paths = []
    bad = False
    for source in sources:
        local = downloads / source["local"]
        if not local.is_file() or sha256_file(local) != source["sha256"].lower():
            print(f"missing or changed: {source['local']} ({source['url']})", file=sys.stderr)
            bad = True
        paths.append(local)
    if bad:
        return 1

    words = load_words()
    pairs = count_pairs(paths, words)
    rows = weigh(pairs)

    fd, tmp = tempfile.mkstemp(dir=OUT.parent, prefix=".bigram.", suffix=".tmp")
    with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as f:
        for a, b, weight in rows:
            f.write(f"{a}\t{b}\t{weight}\n")
    os.replace(tmp, OUT)
    print(f"pairs seen: {len(pairs)}, written: {len(rows)}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
