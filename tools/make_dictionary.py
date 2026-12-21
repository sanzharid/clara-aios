#!/usr/bin/env python3
"""Builds assets/dictionary/wordnet.dict from a WordNet 3.0 "dict" folder.

    python tools/make_dictionary.py /usr/share/wordnet

The folder is what Debian's wordnet-base package installs. The result is compiled into
the app (src/core/Dictionary.cpp), so installs and updates need no extra file.

Format, little endian:
  "CLRDICT1", u32 number of blocks
  per block: u32 offset from the end of this table, u32 packed size, u32 size,
             u8 length and bytes of the block's first word
  blocks: raw deflate; each is lines of "word<TAB>text", sorted by the word's bytes.
          In the text, <VT> is a line break. A line "=word" stands for that word's entry.
"""
import re
import struct
import sys
import zlib
from collections import defaultdict
from pathlib import Path

OUT = Path(__file__).resolve().parents[1] / "assets" / "dictionary" / "wordnet.dict"
KINDS = {"noun": ("n", "noun"), "verb": ("v", "verb"), "adj": ("a", "adjective"), "adv": ("r", "adverb")}
MAX_SENSES = 6
BLOCK = 48 * 1024


# Regular endings, for words that have an entry of their own but are also a form of a verb
# ("stopped" is also an adjective about noses).
ENDINGS = [("ied", "y"), ("ed", "e"), ("ed", ""), ("ing", "e"), ("ing", "")]


def verb_of(word: str, verbs: set) -> str:
    for ending, replacement in ENDINGS:
        if word.endswith(ending) and len(word) > len(ending) + 2:
            stem = word[: -len(ending)]
            bases = [stem + replacement]
            if not replacement and stem[-1] == stem[-2]:
                bases.append(stem[:-1])
            for base in bases:
                if base in verbs:
                    return base
    return ""


def glosses(src: Path, kind: str) -> dict:
    out = {}
    for line in (src / f"data.{kind}").read_text("latin-1").splitlines():
        if line.startswith("  "):
            continue
        gloss = line.split("| ", 1)[1]
        # Definitions come first, then quoted examples.
        gloss = re.split(r';\s*"', gloss, maxsplit=1)[0].strip().rstrip(";")
        out[line.split(" ", 1)[0]] = gloss
    return out


def main() -> None:
    src = Path(sys.argv[1])
    uses = defaultdict(int)  # (word, kind number) -> how often it was seen in tagged text
    for line in (src / "cntlist.rev").read_text("latin-1").splitlines():
        sense, _, count = line.split(" ")
        word, rest = sense.split("%", 1)
        number = "3" if rest[0] == "5" else rest[0]
        uses[word, number] += int(count)

    entries = defaultdict(list)
    for number, kind in enumerate(("noun", "verb", "adj", "adv"), 1):
        gloss = glosses(src, kind)
        for line in (src / f"index.{kind}").read_text("latin-1").splitlines():
            if line.startswith("  "):
                continue
            f = line.split()
            word, count = f[0], int(f[2])
            texts = [gloss[o] for o in f[-count:]]
            entries[word.replace("_", " ")].append((-uses[word, str(number)], number, KINDS[kind][1], texts))

    lines = {}
    for word, groups in entries.items():
        parts = []
        for _, _, name, texts in sorted(groups):
            if len(texts) == 1:
                parts.append(f"{name}: {texts[0]}")
            else:
                parts.append(f"{name}:\v" + "\v".join(f"{i}. {t}" for i, t in enumerate(texts[:MAX_SENSES], 1)))
        lines[word] = "\v".join(parts)
    forms = {}
    for kind in KINDS:
        for line in (src / f"{kind}.exc").read_text("latin-1").splitlines():
            word, base = (w.replace("_", " ") for w in line.split()[:2])
            if word != base and base in entries:
                forms.setdefault(word, base)
    verbs = {w for w, groups in entries.items() if any(g[1] == 2 for g in groups)}
    for word in entries:
        if base := verb_of(word, verbs):
            forms.setdefault(word, base)
    for word, base in forms.items():
        if word not in entries:
            lines[word] = "=" + base
        elif any(-g[0] > 0 for g in entries[word]):
            lines[word] += "\v=" + base
        else:  # hardly used as a word of its own
            lines[word] = "=" + base + "\v" + lines[word]

    table, blocks, offset = [], [], 0
    rows = sorted((w.encode(), t.encode()) for w, t in lines.items())
    i = 0
    while i < len(rows):
        first, raw = rows[i][0], b""
        while i < len(rows) and len(raw) < BLOCK:
            raw += rows[i][0] + b"\t" + rows[i][1] + b"\n"
            i += 1
        z = zlib.compressobj(9, zlib.DEFLATED, -15)
        packed = z.compress(raw) + z.flush()
        table.append(struct.pack("<IIIB", offset, len(packed), len(raw), len(first)) + first)
        blocks.append(packed)
        offset += len(packed)
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_bytes(b"CLRDICT1" + struct.pack("<I", len(table)) + b"".join(table) + b"".join(blocks))
    print(f"{OUT}: {len(rows)} words, {len(table)} blocks, {OUT.stat().st_size / 1e6:.1f} MB")


if __name__ == "__main__":
    main()
