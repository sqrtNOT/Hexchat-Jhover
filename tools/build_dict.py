#!/usr/bin/env python3
"""Convert JMdict (JMdict_e.gz from EDRDG) into the two files jhover reads.

    python3 build_dict.py JMdict_e.gz OUTDIR

OUTDIR/jmdict.dat   one entry per line:
    kanji \t readings \t typemask \t rank \t senses
    lists are separated by \x1f, senses by \x1e,
    and each sense is  pos \x1d misc \x1d gloss; gloss; ...
OUTDIR/jmdict.idx   "key \t byte offset into jmdict.dat \t rank", sorted by key bytes.
    Keys are every kanji form and reading, with katakana folded to hiragana.
    rank is the frequency of that particular form (lower = more common).

JMdict is (c) the Electronic Dictionary Research and Development Group,
used under CC BY-SA 4.0: https://www.edrdg.org/edrdg/licence.html
"""

import gzip
import os
import re
import sys
import xml.etree.ElementTree as ET

# Word types used by the deinflector (must match dict.h).
T_V1, T_V5, T_ADJ_I, T_VK, T_VS, T_VS_NOUN = 1, 2, 4, 8, 16, 32

COMMON_PRI = {"news1", "ichi1", "spec1", "spec2", "gai1"}
XML_ENTITIES = {"amp", "lt", "gt", "quot", "apos"}
ENTITY_RE = re.compile(r"&([A-Za-z0-9][A-Za-z0-9\-]*);")


def type_mask(pos_codes):
    m = 0
    for p in pos_codes:
        if p in ("v1", "v1-s"):
            m |= T_V1
        elif p.startswith("v5"):
            m |= T_V5
        elif p in ("adj-i", "adj-ix"):
            m |= T_ADJ_I
        elif p == "vk":
            m |= T_VK
        elif p in ("vs-i", "vs-s"):
            m |= T_VS
        elif p == "vs":
            m |= T_VS_NOUN
    return m


def kata_to_hira(s):
    out = []
    for ch in s:
        c = ord(ch)
        if 0x30A1 <= c <= 0x30F6 or c in (0x30FD, 0x30FE):
            c -= 0x60
        out.append(chr(c))
    return "".join(out)


def clean(s):
    return re.sub(r"[\t\n\r\x1d\x1e\x1f]+", " ", s or "").strip()


def rank_of(pris):
    """Lower is more common. nfXX gives a frequency band; common words without one get 49."""
    best = 999
    for p in pris:
        if p.startswith("nf"):
            best = min(best, int(p[2:]))
        elif p in COMMON_PRI:
            best = min(best, 49)
    return best


def convert_entry(e):
    kanji, keys, pris = [], {}, []

    def add_key(form, form_pris):
        k = kata_to_hira(form)
        keys[k] = min(keys.get(k, 999), rank_of(form_pris))

    for k in e.findall("k_ele"):
        keb = k.findtext("keb")
        kp = [p.text for p in k.findall("ke_pri")]
        add_key(keb, kp)
        infs = [i.text for i in k.findall("ke_inf")]
        if "sK" not in infs:          # search-only forms are indexed but not shown
            kanji.append(keb)
        pris += kp
    readings = []
    for r in e.findall("r_ele"):
        reb = r.findtext("reb")
        rp = [p.text for p in r.findall("re_pri")]
        add_key(reb, rp)
        infs = [i.text for i in r.findall("re_inf")]
        if "sk" not in infs:
            readings.append(reb)
        pris += rp

    senses, all_pos, last_pos = [], set(), []
    for s in e.findall("sense"):
        pos = [p.text for p in s.findall("pos")] or last_pos   # pos carries over
        last_pos = pos
        all_pos.update(pos)
        misc = [m.text for m in s.findall("misc")]
        glosses = [clean(g.text) for g in s.findall("gloss") if g.text]
        if glosses:
            senses.append(",".join(pos) + "\x1d" + ",".join(misc) + "\x1d" + "; ".join(glosses))

    line = "\t".join([
        "\x1f".join(clean(k) for k in kanji),
        "\x1f".join(clean(r) for r in readings),
        str(type_mask(all_pos)),
        str(rank_of(pris)),
        "\x1e".join(senses),
    ])
    return line, keys


def parse(path):
    """Yield <entry> elements. Entities like &v5k; are turned into their bare
    names first, so we keep the short codes instead of the long descriptions."""
    parser = ET.XMLPullParser(events=("end",))
    in_doctype = False
    with gzip.open(path, "rt", encoding="utf-8") as f:
        for line in f:
            if line.startswith("<!DOCTYPE"):
                in_doctype = True
            if in_doctype:
                if line.startswith("]>"):
                    in_doctype = False
                continue
            line = ENTITY_RE.sub(lambda m: m.group(0) if m.group(1) in XML_ENTITIES else m.group(1), line)
            parser.feed(line)
            for _, el in parser.read_events():
                if el.tag == "entry":
                    yield el
                    el.clear()


def main():
    src, outdir = sys.argv[1], sys.argv[2]
    os.makedirs(outdir, exist_ok=True)
    dat_path = os.path.join(outdir, "jmdict.dat")
    idx = []
    n = 0
    with open(dat_path + ".tmp", "wb") as dat:
        for e in parse(src):
            line, keys = convert_entry(e)
            off = dat.tell()
            dat.write(line.encode("utf-8") + b"\n")
            for k, rank in keys.items():
                if k:
                    idx.append((k.encode("utf-8"), off, rank))
            n += 1
    idx.sort()
    with open(os.path.join(outdir, "jmdict.idx.tmp"), "wb") as f:
        for k, off, rank in idx:
            f.write(k + b"\t" + str(off).encode() + b"\t" + str(rank).encode() + b"\n")
    os.replace(dat_path + ".tmp", dat_path)
    os.replace(os.path.join(outdir, "jmdict.idx.tmp"), os.path.join(outdir, "jmdict.idx"))
    print(f"{n} entries, {len(idx)} index keys -> {outdir}")


if __name__ == "__main__":
    main()
