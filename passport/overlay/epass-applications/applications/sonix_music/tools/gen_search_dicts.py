"""Generate SD-card search dictionaries (jp.dict, zh.dict, en.dict) and the
compact built-in C fallback table (src/library/search_fallback.inc).

Sources (cached under --src-dir, downloaded if missing):
  - Unicode 17.0 Unihan_Readings.txt (Unicode License v3)
  - EDRDG KANJIDIC2, JMdict_e, JMnedict (CC-BY-SA 4.0)
  - CC-CEDICT (CC-BY-SA 4.0) & pypinyin (MIT)
  - alkana / CMUDict (MIT / BSD)
"""

import argparse
import gzip
import json
import re
import struct
import unicodedata
import urllib.request
import xml.etree.ElementTree as ET
import zipfile
from collections import defaultdict
from pathlib import Path

KANA_MAP = {
    'ぁ': 'a', 'あ': 'a', 'ぃ': 'i', 'い': 'i', 'ぅ': 'u', 'う': 'u', 'ぇ': 'e', 'え': 'e', 'ぉ': 'o', 'お': 'o',
    'か': 'ka', 'が': 'ga', 'き': 'ki', 'ぎ': 'gi', 'く': 'ku', 'ぐ': 'gu', 'け': 'ke', 'げ': 'ge', 'こ': 'ko', 'ご': 'go',
    'さ': 'sa', 'ざ': 'za', 'し': 'shi', 'じ': 'ji', 'す': 'su', 'ず': 'zu', 'せ': 'se', 'ぜ': 'ze', 'そ': 'so', 'ぞ': 'zo',
    'た': 'ta', 'だ': 'da', 'ち': 'chi', 'ぢ': 'ji', 'つ': 'tsu', 'づ': 'zu', 'て': 'te', 'で': 'de', 'と': 'to', 'ど': 'do',
    'な': 'na', 'に': 'ni', 'ぬ': 'nu', 'ね': 'ne', 'の': 'no',
    'は': 'ha', 'ば': 'ba', 'ぱ': 'pa', 'ひ': 'hi', 'び': 'bi', 'ぴ': 'pi', 'ふ': 'fu', 'ぶ': 'bu', 'ぷ': 'pu',
    'へ': 'he', 'べ': 'be', 'ぺ': 'pe', 'ほ': 'ho', 'ぼ': 'bo', 'ぽ': 'po',
    'ま': 'ma', 'み': 'mi', 'む': 'mu', 'め': 'me', 'も': 'mo',
    'ゃ': 'ya', 'や': 'ya', 'ゅ': 'yu', 'ゆ': 'yu', 'ょ': 'yo', 'よ': 'yo',
    'ら': 'ra', 'り': 'ri', 'る': 'ru', 'れ': 're', 'ろ': 'ro',
    'ゎ': 'wa', 'わ': 'wa', 'ゐ': 'wi', 'ゑ': 'we', 'を': 'o', 'ん': 'n', 'ゔ': 'vu', 'ゕ': 'ka', 'ゖ': 'ke',
}

DIGRAPHS = {
    'きゃ': 'kya', 'きゅ': 'kyu', 'きょ': 'kyo', 'ぎゃ': 'gya', 'ぎゅ': 'gyu', 'ぎょ': 'gyo',
    'しゃ': 'sha', 'しゅ': 'shu', 'しょ': 'sho', 'じゃ': 'ja', 'じゅ': 'ju', 'じょ': 'jo',
    'ちゃ': 'cha', 'ちゅ': 'chu', 'ちょ': 'cho', 'ぢゃ': 'ja', 'ぢゅ': 'ju', 'ぢょ': 'jo',
    'にゃ': 'nya', 'にゅ': 'nyu', 'にょ': 'nyo',
    'ひゃ': 'hya', 'ひゅ': 'hyu', 'ひょ': 'hyo', 'びゃ': 'bya', 'びゅ': 'byu', 'びょ': 'byo',
    'ぴゃ': 'pya', 'ぴゅ': 'pyu', 'ぴょ': 'pyo',
    'みゃ': 'mya', 'みゅ': 'myu', 'みょ': 'myo', 'りゃ': 'rya', 'りゅ': 'ryu', 'りょ': 'ryo',
    'ふぁ': 'fa', 'ふぃ': 'fi', 'ふぇ': 'fe', 'ふぉ': 'fo', 'ふゅ': 'fyu',
    'てぃ': 'ti', 'でぃ': 'di', 'てゅ': 'tyu', 'でゅ': 'dyu', 'とぅ': 'tu', 'どぅ': 'du',
    'うぃ': 'wi', 'うぇ': 'we', 'うぉ': 'wo',
    'ゔぁ': 'va', 'ゔぃ': 'vi', 'ゔぇ': 've', 'ゔぉ': 'vo', 'ゔゅ': 'vyu',
    'しぇ': 'she', 'じぇ': 'je', 'ちぇ': 'che',
    'つぁ': 'tsa', 'つぃ': 'tsi', 'つぇ': 'tse', 'つぉ': 'tso',
    'くぁ': 'kwa', 'くぃ': 'kwi', 'くぇ': 'kwe', 'くぉ': 'kwo', 'ぐぁ': 'gwa',
    'ゐぇ': 'we', 'うぁ': 'wa',
}


def to_hiragana(s: str) -> str:
    out = []
    for ch in s:
        o = ord(ch)
        if 0x30A1 <= o <= 0x30F6:
            out.append(chr(o - 0x60))
        elif ch in ('-', '‐', '−'):
            continue
        else:
            out.append(ch)
    return "".join(out)


def kana_to_romaji(s: str, keep_long: bool = False) -> str:
    h = to_hiragana(s)
    out = []
    i = 0
    n = len(h)
    while i < n:
        ch = h[i]
        if ch == 'っ':
            if i + 1 < n:
                nxt = kana_to_romaji(h[i + 1:i + 3], keep_long)
                if nxt:
                    c = 't' if nxt.startswith('ch') else nxt[0]
                    if c.isalpha():
                        out.append(c)
            i += 1
            continue
        if ch == 'ー':
            if keep_long and out and out[-1] in 'aeiou':
                out.append(out[-1])
            i += 1
            continue
        if i + 1 < n and h[i:i + 2] in DIGRAPHS:
            out.append(DIGRAPHS[h[i:i + 2]])
            i += 2
            continue
        if ch in KANA_MAP:
            out.append(KANA_MAP[ch])
        elif ch.isascii() and ch.isalnum():
            out.append(ch.lower())
        i += 1
    return "".join(out)


def is_kanji(ch: str) -> bool:
    o = ord(ch)
    return (0x4E00 <= o <= 0x9FFF) or (0x3400 <= o <= 0x4DBF) or (0xF900 <= o <= 0xFAFF) or ch == '々'


def is_kana(ch: str) -> bool:
    o = ord(ch)
    return (0x3041 <= o <= 0x3096) or (0x30A1 <= o <= 0x30F6) or ch == 'ー'


def norm_py(s: str) -> str:
    s = unicodedata.normalize("NFD", s.lower())
    s = "".join(c for c in s if unicodedata.category(c) != "Mn")
    s = s.replace("ü", "v").replace("u:", "v")
    return "".join(c for c in s if 'a' <= c <= 'z')


def ensure_sources(src_dir: Path) -> None:
    src_dir.mkdir(parents=True, exist_ok=True)
    urls = {
        "Unihan.zip": "https://www.unicode.org/Public/17.0.0/ucd/Unihan.zip",
        "kanjidic2.xml.gz": "https://www.edrdg.org/kanjidic/kanjidic2.xml.gz",
        "JMdict_e.gz": "https://www.edrdg.org/pub/Nihongo/JMdict_e.gz",
        "JMnedict.xml.gz": "https://www.edrdg.org/pub/Nihongo/JMnedict.xml.gz",
        "cedict.txt.gz": "https://www.mdbg.net/chinese/export/cedict/cedict_1_0_ts_utf-8_mdbg.txt.gz",
        "cmudict.dict": "https://raw.githubusercontent.com/cmusphinx/cmudict/master/cmudict.dict",
    }
    for name, url in urls.items():
        p = src_dir / name
        if not p.exists():
            print(f"Downloading {name}...")
            req = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0"})
            p.write_bytes(urllib.request.urlopen(req, timeout=120).read())


def write_dict(path: Path, flags: int, mapping: dict) -> None:
    items = []
    max_k = 0
    for k in sorted(mapping.keys(), key=lambda x: x.encode("utf-8")):
        vals = sorted(v for v in mapping[k] if v)
        if not vals:
            continue
        kb = k.encode("utf-8")
        if len(kb) > max_k:
            max_k = len(kb)
        vb = "|".join(vals).encode("utf-8")
        items.append(kb + b"\x00" + vb + b"\x00")
    off = 0
    offsets = []
    for it in items:
        offsets.append(off)
        off += len(it)
    offsets.append(off)
    hdr = struct.pack("<8sIIII", b"SNDICT01", 1, flags, len(items), max_k)
    idx = struct.pack(f"<{len(offsets)}I", *offsets)
    path.write_bytes(hdr + idx + b"".join(items))
    print(f"Wrote {path.name}: {len(items)} entries, max_key={max_k}, "
          f"size={path.stat().st_size / (1024 * 1024):.2f} MiB")


def write_fallback_inc(path: Path, char_map: dict) -> None:
    entries = []
    pool = bytearray()
    for ch in sorted(char_map.keys(), key=ord):
        cp = ord(ch)
        vals = sorted(v for v in char_map[ch] if v)
        if not vals:
            continue
        off = len(pool)
        pool.extend(("|".join(vals) + "\x00").encode("ascii"))
        entries.append((cp, off))
    lines = [
        "/* Auto-generated multi-reading CJK fallback (KANJIDIC2 + Unihan). */",
        "#include <stdint.h>",
        "typedef struct { uint32_t cp; uint32_t off; } search_fb_entry_t;",
        "static const search_fb_entry_t search_fb_entries[] = {",
    ]
    for cp, off in entries:
        lines.append(f"    {{0x{cp:X}u, {off}u}},")
    lines.append("};")
    lines.append("static const unsigned char search_fb_pool[] = {")
    for i in range(0, len(pool), 20):
        chunk = ", ".join(f"{b}" for b in pool[i:i + 20])
        lines.append(f"    {chunk},")
    lines.append("};")
    path.write_text("\n".join(lines) + "\n", encoding="ascii")
    print(f"Wrote {path.name}: {len(entries)} chars, pool={len(pool) / 1024:.1f} KiB")


def main() -> None:
    repo_root = Path(__file__).resolve().parents[1]
    ap = argparse.ArgumentParser()
    ap.add_argument("--src-dir", type=Path,
                    default=repo_root.parents[3] / "build/dict-src")
    ap.add_argument("--dict-dir", type=Path,
                    default=repo_root.parents[3] / "build/dict-out")
    ap.add_argument("--fallback", type=Path,
                    default=repo_root / "src/library/search_fallback.inc")
    ap.add_argument("--skip-dicts", action="store_true")
    args = ap.parse_args()

    ensure_sources(args.src_dir)
    args.dict_dir.mkdir(parents=True, exist_ok=True)

    # Valid English vocabulary from CMUDict to prune truncated alkana typos like "worl"
    cmu_words = set()
    for line in (args.src_dir / "cmudict.dict").read_text(encoding="utf-8", errors="ignore").splitlines():
        if not line or line.startswith(";;;"):
            continue
        w = line.split(" ", 1)[0].split("(", 1)[0].lower()
        if w.isascii() and w.isalpha():
            cmu_words.add(w)
    print(f"CMUDict English words: {len(cmu_words)}")

    jp_map = defaultdict(set)
    fb_map = defaultdict(set)  # Single-char multi-reading fallback (JP + ZH)

    with gzip.open(args.src_dir / "kanjidic2.xml.gz", "rb") as f:
        tree = ET.parse(f)
    for ch in tree.getroot().findall("character"):
        lit = ch.findtext("literal")
        if not lit:
            continue
        for rm in ch.findall("./reading_meaning/rmgroup/reading"):
            rt = rm.get("r_type")
            if rt in ("ja_on", "ja_kun") and rm.text:
                raw = rm.text.lstrip("-")
                base = raw.split("-")[0]
                if "." in base:
                    stem, suf = base.split(".", 1)
                    cands = [stem, stem + suf.rstrip("-")]
                else:
                    cands = [base]
                for p in cands:
                    r = kana_to_romaji(p, False)
                    if r:
                        jp_map[lit].add(r)
                        fb_map[lit].add(r)
        for n in ch.findall("./reading_meaning/nanori"):
            if n.text:
                r = kana_to_romaji(n.text, False)
                if r:
                    jp_map[lit].add(r)
                    fb_map[lit].add(r)

    zh_map = defaultdict(set)
    with zipfile.ZipFile(args.src_dir / "Unihan.zip") as z:
        for line in z.read("Unihan_Readings.txt").decode("utf-8").splitlines():
            if not line.startswith("U+"):
                continue
            pt, key, val = line.split("\t", 2)
            ch = chr(int(pt[2:], 16))
            if key in ("kJapaneseOn", "kJapaneseKun"):
                if ch not in jp_map:
                    for tok in val.split():
                        r = "".join(c for c in tok.split(".")[0].lower() if 'a' <= c <= 'z')
                        if r and len(r) <= 12:
                            jp_map[ch].add(r)
                            fb_map[ch].add(r)
            elif key in ("kMandarin", "kHanyuPinyin"):
                for tok in val.split():
                    if ":" in tok:
                        tok = tok.split(":", 1)[1]
                    for sub in tok.split(","):
                        r = norm_py(sub)
                        if r and len(r) <= 10:
                            zh_map[ch].add(r)
                            fb_map[ch].add(r)

    if args.skip_dicts:
        write_fallback_inc(args.fallback, fb_map)
        return

    en_map = defaultdict(set)
    with gzip.open(args.src_dir / "JMdict_e.gz", "rb") as f:
        for _, elem in ET.iterparse(f, events=("end",)):
            if elem.tag == "entry":
                kebs = [k.text for k in elem.findall("./k_ele/keb") if k.text]
                rebs = [r.text for r in elem.findall("./r_ele/reb") if r.text]
                for k in kebs:
                    if len(k) <= 12 and any(is_kanji(c) for c in k):
                        for r in rebs:
                            rs = kana_to_romaji(r, False)
                            rl = kana_to_romaji(r, True)
                            if rs:
                                jp_map[k].add(rs)
                                if len(k) == 1:
                                    fb_map[k].add(rs)
                            if rl and rl != rs:
                                jp_map[k].add(rl)
                if not kebs:
                    glosses = [g.text.strip().lower() for g in elem.findall("./sense/gloss") if g.text]
                    en_gloss = [g for g in glosses if g.isascii() and g.isalpha() and 3 <= len(g) <= 20]
                    if 1 <= len(en_gloss) <= 3:
                        for r in rebs:
                            if all(is_kana(c) for c in r) and len(r) >= 3:
                                ks = kana_to_romaji(r, False)
                                kl = kana_to_romaji(r, True)
                                for g in en_gloss:
                                    if ks and len(ks) >= 4:
                                        en_map[g].add(ks)
                                        en_map["~" + ks].add(g)
                                    if kl and kl != ks and len(kl) >= 4:
                                        en_map[g].add(kl)
                                        en_map["~" + kl].add(g)
                elem.clear()

    with gzip.open(args.src_dir / "JMnedict.xml.gz", "rb") as f:
        for _, elem in ET.iterparse(f, events=("end",)):
            if elem.tag == "entry":
                kebs = [k.text for k in elem.findall("./k_ele/keb") if k.text]
                rebs = [r.text for r in elem.findall("./r_ele/reb") if r.text]
                for k in kebs:
                    if 2 <= len(k) <= 12 and any(is_kanji(c) for c in k):
                        for r in rebs:
                            rs = kana_to_romaji(r, False)
                            rl = kana_to_romaji(r, True)
                            if rs:
                                jp_map[k].add(rs)
                            if rl and rl != rs:
                                jp_map[k].add(rl)
                elem.clear()

    py_whls = sorted(args.src_dir.glob("pypinyin-*.whl"))
    if py_whls:
        with zipfile.ZipFile(py_whls[-1]) as z:
            p_chars = json.loads(z.read("pypinyin/pinyin_dict.json"))
            p_phrases = json.loads(z.read("pypinyin/phrases_dict.json"))
        for k_str, val in p_chars.items():
            ch = chr(int(k_str))
            for syl in val.split(","):
                r = norm_py(syl)
                if r:
                    zh_map[ch].add(r)
                    fb_map[ch].add(r)
        for phrase, syls in p_phrases.items():
            if 2 <= len(phrase) <= 10:
                parts = [norm_py(item[0]) if item else "" for item in syls]
                if all(parts):
                    zh_map[phrase].add("'".join(parts))

    with gzip.open(args.src_dir / "cedict.txt.gz", "rt", encoding="utf-8", errors="ignore") as f:
        for line in f:
            if not line or line.startswith("#"):
                continue
            m = re.match(r'^(\S+)\s+(\S+)\s+\[([^\]]+)\]', line)
            if not m:
                continue
            trad, simp, py = m.group(1), m.group(2), m.group(3)
            syls = [norm_py(re.sub(r'[1-5]$', '', t)) for t in py.split()]
            if all(syls) and 2 <= len(simp) <= 8:
                joined = "'".join(syls)
                if any(c >= '\u4e00' for c in simp):
                    zh_map[simp].add(joined)
                if trad != simp and any(c >= '\u4e00' for c in trad):
                    zh_map[trad].add(joined)

    alk_whls = sorted(args.src_dir.glob("alkana-*.whl"))
    if alk_whls:
        with zipfile.ZipFile(alk_whls[-1]) as z:
            txt = z.read("alkana/data.py").decode("utf-8")
        for m in re.finditer(r'^\s*"([a-z]+)":\s*\'([^\']+)\'', txt, re.M):
            ew, kata = m.group(1).lower(), m.group(2)
            if ew not in cmu_words:
                continue
            ks = kana_to_romaji(kata, False)
            kl = kana_to_romaji(kata, True)
            if len(ew) >= 2 and ks:
                en_map[ew].add(ks)
                if kl and kl != ks:
                    en_map[ew].add(kl)
                if len(kata) >= 3 and len(ks) >= 4:
                    en_map["~" + ks].add(ew)
                    if kl and kl != ks:
                        en_map["~" + kl].add(ew)

    write_fallback_inc(args.fallback, fb_map)
    write_dict(args.dict_dir / "jp.dict", 1, jp_map)
    write_dict(args.dict_dir / "zh.dict", 2, zh_map)
    write_dict(args.dict_dir / "en.dict", 3, en_map)


if __name__ == "__main__":
    main()
