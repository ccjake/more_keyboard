#!/usr/bin/env python3
"""Build data/dict/pinyin.tsv and data/dict/german.tsv from downloaded sources."""

from __future__ import annotations

import hashlib
import math
import json
import os
import sys
import tempfile
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EXTRA = ROOT / "data" / "extra"
DICT_DIR = ROOT / "data" / "dict"

CAPITAL_SUFFIXES = ("", "s", "es", "e", "en", "n", "er", "ern", "se", "sen", "nen")
LOWER_SUFFIXES = ("e", "en", "er", "es", "em", "t", "st", "est", "te", "ten", "ere", "eren")
STEM_SUFFIXES = ("t", "st", "te", "ten", "e")
UMLAUT = {"a": "ä", "o": "ö", "u": "ü"}
TOP_DUAL = 2000


# Characters, common words, and the long tail of rarer words, from rime-ice.
RIME_FILES = ["8105.dict.yaml", "base.dict.yaml"]


def repo_paths() -> tuple[Path, Path, Path]:
    return EXTRA / "sources.json", DICT_DIR / "pinyin.tsv", DICT_DIR / "german.tsv"


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def read_text(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def extra_lines(path: Path) -> list[str]:
    lines: list[str] = []
    for raw in read_text(path).splitlines():
        if not raw or raw.startswith("#"):
            continue
        stripped = raw.strip()
        if stripped:
            lines.append(stripped)
    return lines


def verify_sources(downloads: Path) -> list[dict] | None:
    sources = json.loads(read_text(EXTRA / "sources.json"))
    failed = False
    for source in sources:
        local = downloads / source["local"]
        expected = str(source["sha256"]).lower()
        if not local.is_file() or sha256_file(local) != expected:
            print(source["local"])
            print(source["url"])
            failed = True
    if failed:
        return None
    return sources


def source_path(downloads: Path, sources: list[dict], file_name: str) -> Path:
    for source in sources:
        local = str(source["local"]).replace("\\", "/")
        remote = str(source["file"]).replace("\\", "/")
        if local.endswith(file_name) or remote.endswith(file_name) or Path(local).name == file_name:
            return downloads / source["local"]
    raise KeyError(file_name)


def convert_pinyin(pinyin: str) -> str:
    return pinyin.replace("v", "ü")


def raise_zero(count: int) -> int:
    return 1 if count == 0 else count


def parse_rime(path: Path) -> dict[tuple[str, str], int]:
    entries: dict[tuple[str, str], int] = defaultdict(int)
    seen_body = False
    for raw in read_text(path).splitlines():
        if not seen_body:
            if raw.strip() == "...":
                seen_body = True
            continue
        if not raw or raw.startswith("#"):
            continue
        parts = raw.split("\t")
        if len(parts) < 3:
            continue
        text, pinyin, count_s = parts[0], parts[1], parts[2]
        if not text or not pinyin:
            continue
        key = (text, convert_pinyin(pinyin))
        entries[key] += raise_zero(int(count_s))
    return entries


def parse_pinyin_extra(path: Path) -> dict[tuple[str, str], int]:
    extras: dict[tuple[str, str], int] = {}
    for raw in extra_lines(path):
        parts = raw.split("\t")
        if len(parts) < 3:
            continue
        text, pinyin, count_s = parts[0], parts[1], parts[2]
        key = (text, convert_pinyin(pinyin))
        count = raise_zero(int(count_s))
        prev = extras.get(key)
        extras[key] = count if prev is None else max(prev, count)
    return extras


def blend_weights(
    ice: dict[tuple[str, str], int], simp: dict[tuple[str, str], int]
) -> dict[tuple[str, str], int]:
    """rime-ice brings the words, rime-pinyin-simp keeps everyday words in their old order.

    rime-ice weights are about a hundred times larger and rank some everyday words low
    (你好 under 你会), so they are scaled to the old range first. A word in both lists gets
    the geometric mean of the two; a word in only one list keeps its own weight. The old range
    also keeps Chinese and German counts comparable.
    """
    shared = [key for key in ice if key in simp and ice[key] > 100 and simp[key] > 100]
    ratios = sorted(ice[key] / simp[key] for key in shared)
    scale = ratios[len(ratios) // 2] if ratios else 1.0
    merged: dict[tuple[str, str], int] = {}
    for key, weight in ice.items():
        scaled = weight / scale
        if key in simp:
            scaled = math.sqrt(scaled * simp[key])
        merged[key] = max(1, round(scaled))
    for key, weight in simp.items():
        merged.setdefault(key, weight)
    return merged


def build_pinyin(rime_paths: list[Path], simp_path: Path) -> list[tuple[str, str, int]]:
    ice: dict[tuple[str, str], int] = {}
    for rime_path in rime_paths:  # the same word in two files keeps the higher weight
        for key, count in parse_rime(rime_path).items():
            ice[key] = max(ice.get(key, 0), count)
    merged = blend_weights(ice, parse_rime(simp_path))
    for key, extra_count in parse_pinyin_extra(EXTRA / "pinyin_extra.tsv").items():
        if key in merged:
            merged[key] = max(merged[key], extra_count)
        else:
            merged[key] = extra_count
    rows = [(text, pinyin, count) for (text, pinyin), count in merged.items()]
    rows.sort(key=lambda row: (row[1], -row[2], row[0]))
    return rows


def parse_frequencies(path: Path) -> dict[str, int]:
    counts: dict[str, int] = defaultdict(int)
    for raw in read_text(path).splitlines():
        line = raw.strip()
        if not line:
            continue
        word, count_s = line.rsplit(" ", 1)
        counts[word.lower()] += int(count_s)
    return counts


def parse_wordlist(path: Path) -> dict[str, set[str]]:
    grouped: dict[str, set[str]] = defaultdict(set)
    for raw in read_text(path).splitlines():
        word = raw.strip()
        if not word:
            continue
        grouped[word.lower()].add(word)
    return grouped


def parse_capitalized(path: Path) -> dict[str, str]:
    chosen: dict[str, str] = {}
    for word in extra_lines(path):
        chosen[word.lower()] = word
    return chosen


def is_lowercase_spelling(spelling: str) -> bool:
    return spelling == spelling.lower()


def has_both_spellings(spellings: set[str]) -> bool:
    has_lower = any(is_lowercase_spelling(s) for s in spellings)
    has_capital = any(not is_lowercase_spelling(s) for s in spellings)
    return has_lower and has_capital


def only_capitalized(spellings: set[str] | None) -> bool:
    if not spellings:
        return False
    return all(not is_lowercase_spelling(s) for s in spellings)


def only_lowercase(spellings: set[str] | None) -> bool:
    if not spellings:
        return False
    return all(is_lowercase_spelling(s) for s in spellings)


def umlaut_variant(word: str) -> str | None:
    for index in range(len(word) - 1, -1, -1):
        letter = word[index]
        if letter not in UMLAUT:
            continue
        if letter == "u" and index > 0 and word[index - 1] == "a":
            return word[: index - 1] + "äu" + word[index + 1 :]
        return word[:index] + UMLAUT[letter] + word[index + 1 :]
    return None


def pick_lowercase(spellings: set[str], key: str) -> str:
    lowers = sorted(s for s in spellings if is_lowercase_spelling(s))
    if lowers:
        return lowers[0]
    if key in spellings:
        return key
    return sorted(spellings)[0]


def pick_capitalized(spellings: set[str], key: str) -> str:
    preferred = key[:1].upper() + key[1:] if key else key
    capitals = [s for s in spellings if not is_lowercase_spelling(s)]
    if preferred in capitals:
        return preferred
    if capitals:
        return sorted(capitals)[0]
    return pick_lowercase(spellings, key)


def split_counts(total: int, spellings: list[str], main: str) -> list[tuple[str, int]]:
    if len(spellings) == 1:
        return [(spellings[0], max(1, total))]
    others = sorted(s for s in spellings if s != main)
    main_count = max(1, (total * 85) // 100)
    rest = total - main_count
    n_others = len(others)
    base = rest // n_others
    remainder = rest % n_others
    rows = [(main, main_count)]
    for index, spelling in enumerate(others):
        count = base + (1 if index < remainder else 0)
        rows.append((spelling, max(1, count)))
    return rows


def capital_evidence(
    word: str, wordlist: dict[str, set[str]], frequencies: dict[str, int]
) -> int:
    bases = [word]
    variant = umlaut_variant(word)
    if variant is not None and variant != word:
        bases.append(variant)
    seen: set[str] = set()
    total = 0
    for base in bases:
        for suffix in CAPITAL_SUFFIXES:
            form = base + suffix
            if form == word or form in seen:
                continue
            seen.add(form)
            if only_capitalized(wordlist.get(form)):
                total += frequencies.get(form, 0)
    return total


def lowercase_evidence(
    word: str, wordlist: dict[str, set[str]], frequencies: dict[str, int]
) -> int:
    forms: set[str] = {word + suffix for suffix in LOWER_SUFFIXES}
    if word.endswith("en") and len(word) > 2:
        stem = word[: -2]
        forms.update(stem + suffix for suffix in STEM_SUFFIXES)
    forms.discard(word)
    total = 0
    for form in forms:
        if only_lowercase(wordlist.get(form)):
            total += frequencies.get(form, 0)
    return total


def choose_main_spelling(
    key: str,
    spellings: set[str],
    count: int,
    handmade: dict[str, str],
    dual_rank: dict[str, int],
    wordlist: dict[str, set[str]],
    frequencies: dict[str, int],
) -> tuple[str, str]:
    listed = handmade.get(key)
    if listed is not None:
        if listed in spellings:
            return listed, "handmade"
        for spelling in sorted(spellings):
            if spelling.lower() == listed.lower():
                return spelling, "handmade"
        return pick_capitalized(spellings, key), "handmade"

    rank = dual_rank.get(key)
    if rank is not None and rank > TOP_DUAL:
        cap_score = capital_evidence(key, wordlist, frequencies)
        low_score = lowercase_evidence(key, wordlist, frequencies)
        if cap_score > low_score and cap_score * 50 > count:
            return pick_capitalized(spellings, key), "rule"
        return pick_lowercase(spellings, key), "rule"

    return pick_lowercase(spellings, key), "default"


def build_german(
    freq_path: Path, words_path: Path
) -> tuple[list[tuple[str, int]], dict[str, int]]:
    frequencies = parse_frequencies(freq_path)
    wordlist = parse_wordlist(words_path)
    handmade = parse_capitalized(EXTRA / "german_capitalized.txt")

    kept: dict[str, int] = {}
    for key, count in frequencies.items():
        if count < 5 or len(key) <= 1 or key not in wordlist:
            continue
        kept[key] = count

    dual_keys = [
        key
        for key, count in kept.items()
        if has_both_spellings(wordlist[key])
    ]
    dual_keys.sort(key=lambda key: (-kept[key], key))
    dual_rank = {key: index + 1 for index, key in enumerate(dual_keys)}

    decided = {"handmade": 0, "rule": 0, "default": 0}
    emitted: dict[str, int] = {}

    for key, count in kept.items():
        spellings = wordlist[key]
        if len(spellings) == 1:
            spelling = next(iter(spellings))
            emitted[spelling] = emitted.get(spelling, 0) + count
            continue
        main, reason = choose_main_spelling(
            key, spellings, count, handmade, dual_rank, wordlist, frequencies
        )
        if has_both_spellings(spellings):
            decided[reason] += 1
        if main not in spellings:
            main = pick_lowercase(spellings, key)
        ordered = sorted(spellings)
        for spelling, spelling_count in split_counts(count, ordered, main):
            emitted[spelling] = emitted.get(spelling, 0) + spelling_count

    for extra in extra_lines(EXTRA / "german_extra.txt"):
        key = extra.lower()
        for spelling in list(emitted):
            if spelling.lower() == key:
                del emitted[spelling]
        emitted[extra] = max(frequencies.get(key, 0), 50)

    rows = [(word, count) for word, count in emitted.items()]
    rows.sort(key=lambda row: (-row[1], row[0]))
    return rows, decided


def format_pinyin(rows: list[tuple[str, str, int]]) -> str:
    return "".join(f"{text}\t{pinyin}\t{count}\n" for text, pinyin, count in rows)


def format_german(rows: list[tuple[str, int]]) -> str:
    return "".join(f"{word}\t{count}\n" for word, count in rows)


def write_temp(directory: Path, prefix: str, text: str) -> str:
    fd, tmp_name = tempfile.mkstemp(prefix=prefix, suffix=".tmp", dir=str(directory))
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as handle:
            handle.write(text)
    except Exception:
        try:
            os.unlink(tmp_name)
        except OSError:
            pass
        raise
    return tmp_name


def atomic_write_pair(pinyin_path: Path, pinyin_text: str, german_path: Path, german_text: str) -> None:
    pinyin_path.parent.mkdir(parents=True, exist_ok=True)
    german_path.parent.mkdir(parents=True, exist_ok=True)
    pinyin_tmp = write_temp(pinyin_path.parent, pinyin_path.name + ".", pinyin_text)
    german_tmp = None
    try:
        german_tmp = write_temp(german_path.parent, german_path.name + ".", german_text)
        os.replace(pinyin_tmp, pinyin_path)
        pinyin_tmp = ""
        os.replace(german_tmp, german_path)
        german_tmp = ""
    finally:
        for leftover in (pinyin_tmp, german_tmp):
            if leftover:
                try:
                    os.unlink(leftover)
                except OSError:
                    pass


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print("usage: python tools/build_dicts.py <downloads folder>", file=sys.stderr)
        return 1

    downloads = Path(argv[1])
    sources = verify_sources(downloads)
    if sources is None:
        return 1

    rime_paths = [source_path(downloads, sources, name) for name in RIME_FILES]
    freq_path = source_path(downloads, sources, "de_full.txt")
    words_path = source_path(downloads, sources, "words")

    simp_path = source_path(downloads, sources, "pinyin_simp.dict.yaml")
    pinyin_rows = build_pinyin(rime_paths, simp_path)
    german_rows, decided = build_german(freq_path, words_path)

    _, pinyin_out, german_out = repo_paths()
    atomic_write_pair(
        pinyin_out,
        format_pinyin(pinyin_rows),
        german_out,
        format_german(german_rows),
    )

    print(f"pinyin entries: {len(pinyin_rows)}")
    print(f"german entries: {len(german_rows)}")
    print(
        "german words decided by hand-made list: {handmade}, "
        "by the rule: {rule}, by default: {default}".format(**decided)
    )
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
