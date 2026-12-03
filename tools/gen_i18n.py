#!/usr/bin/env python3
"""Genera source/i18n.c traducendo le stringhe inglesi di L(it, en).

Le traduzioni vengono chieste a Google Translate (endpoint pubblico, senza chiave)
e salvate in /tmp/i18n_cache.json, così una nuova esecuzione riprende da dove si
era fermata. Il file generato è committato: la build PS3 non ha bisogno di rete.

Uso:  python3 tools/gen_i18n.py [es pt ru fr]
"""
import concurrent.futures
import json
import os
import re
import sys
import threading
import time
import urllib.parse
import urllib.request

LANGS = [("es", "es"), ("pt", "pt"), ("ru", "ru"), ("fr", "fr")]
CACHE = "/tmp/i18n_cache.json"
API = "https://translate.googleapis.com/translate_a/single?client=gtx&sl=en&tl={}&dt=t&q={}"
SIG = re.compile(r'L\(\s*"((?:[^"\\]|\\.)*)"\s*,\s*"((?:[^"\\]|\\.)*)"\s*\)')

lock = threading.Lock()

# Correzioni per traduzioni ambigue ("cover" non è "coverage", ecc.).
OVERRIDES = {
    ("es", "No cover"): "Sin portada",
    ("pt", "No cover"): "Sem capa",
    ("ru", "No cover"): "Нет обложки",
    ("fr", "No cover"): "Pas de couverture",
    ("es", "Download"): "Descargas",
    ("pt", "Download"): "Downloads",
    ("ru", "Download"): "Загрузки",
    ("fr", "Download"): "Téléchargements",
}


def unescape(s):
    out, i = [], 0
    while i < len(s):
        if s[i] == "\\" and i + 1 < len(s):
            n = s[i + 1]
            if n == "n":
                out.append("\n")
                i += 2
                continue
            if n == "t":
                out.append("\t")
                i += 2
                continue
            if n in ('"', "\\"):
                out.append(n)
                i += 2
                continue
        out.append(s[i])
        i += 1
    return "".join(out)


def c_quote(s):
    s = s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n").replace("\t", "\\t")
    s = s.replace("\r", "")
    return '"' + s + '"'


def load_pairs():
    pairs = {}
    src = os.path.join(os.path.dirname(__file__), "..", "source")
    for name in sorted(os.listdir(src)):
        if not name.endswith((".c", ".h")):
            continue
        text = open(os.path.join(src, name), encoding="utf-8").read()
        for m in SIG.finditer(text):
            it, en = unescape(m.group(1)), unescape(m.group(2))
            if en:
                pairs.setdefault(en, it)
    return pairs


def fetch(text, lang):
    for attempt in range(5):
        try:
            url = API.format(lang, urllib.parse.quote(text))
            with urllib.request.urlopen(url, timeout=20) as r:
                data = json.load(r)
            out = "".join(seg[0] for seg in data[0])
            return out
        except Exception:
            time.sleep(1.5 * (attempt + 1))
    return None


def main():
    pairs = load_pairs()
    keys = sorted(pairs)
    cache = {}
    if os.path.exists(CACHE):
        try:
            cache = json.load(open(CACHE))
        except Exception:
            cache = {}

    wanted = [l for l, _ in LANGS if not sys.argv[1:] or l in sys.argv[1:]]
    jobs = []
    for lang, _ in LANGS:
        if lang not in wanted:
            continue
        for en in keys:
            if "%" in en or (lang, en) in OVERRIDES:
                continue
            ck = lang + "\t" + en
            if ck not in cache:
                jobs.append((lang, en))

    if jobs:
        print("da tradurre:", len(jobs), "stringhe")
        done = [0]

        def work(job):
            lang, en = job
            tr = fetch(en, lang)
            if tr:
                with lock:
                    cache[lang + "\t" + en] = tr.strip("\n")
            with lock:
                done[0] += 1
                if done[0] % 40 == 0:
                    print("  ", done[0], "/", len(jobs))
                    json.dump(cache, open(CACHE, "w"), ensure_ascii=False)

        with concurrent.futures.ThreadPoolExecutor(max_workers=6) as ex:
            list(ex.map(work, jobs))
        json.dump(cache, open(CACHE, "w"), ensure_ascii=False)

    tables = {}
    missing = {}
    for lang, _ in LANGS:
        rows = []
        miss = 0
        for en in keys:
            if "%" in en:
                continue
            tr = OVERRIDES.get((lang, en)) or cache.get(lang + "\t" + en)
            if not tr:
                miss += 1
                continue
            rows.append((en, tr))
        rows.sort(key=lambda r: r[0])
        tables[lang] = rows
        missing[lang] = miss

    out = ["/* File generato da tools/gen_i18n.py - non modificare a mano.",
           " * Traduzioni delle stringhe dell'interfaccia (chiave: testo inglese). */",
           '#include "i18n.h"', "#include <string.h>", "",
           "typedef struct { const char *key, *val; } loc_entry_t;", ""]
    for lang, _ in LANGS:
        out.append("static const loc_entry_t loc_%s[] = {" % lang)
        for en, tr in tables[lang]:
            out.append("    { %s, %s }," % (c_quote(en), c_quote(tr)))
        out.append("};")
        out.append("")
    out.append("static const loc_entry_t *const loc_tables[] = {")
    out.append("    NULL, NULL, loc_es, loc_pt, loc_ru, loc_fr };")
    out.append("static const int loc_counts[] = {")
    out.append("    0, 0, %d, %d, %d, %d };" % tuple(len(tables[l]) for l, _ in LANGS))
    out.append("")
    out.append("/* La ricerca binaria è veloce: la tabella è ordinata per stringa inglese. */")
    out.append("const char *loc_lookup(int lang, const char *it, const char *en)")
    out.append("{")
    out.append("    if (lang <= 0) return it;")
    out.append("    if (lang == 1) return en;")
    out.append("    if (lang < 2 || lang > 5) return en;")
    out.append("    const loc_entry_t *t = loc_tables[lang];")
    out.append("    int n = loc_counts[lang];")
    out.append("    int lo = 0, hi = n - 1;")
    out.append("    while (lo <= hi) {")
    out.append("        int mid = (lo + hi) / 2;")
    out.append("        int c = strcmp(en, t[mid].key);")
    out.append("        if (!c) return t[mid].val;")
    out.append("        if (c < 0) hi = mid - 1; else lo = mid + 1;")
    out.append("    }")
    out.append("    return en;")
    out.append("}")
    path = os.path.join(os.path.dirname(__file__), "..", "source", "i18n.c")
    open(path, "w", encoding="utf-8").write("\n".join(out) + "\n")
    print("stringhe:", len(keys), "mancanti:", missing, "->", path)


if __name__ == "__main__":
    main()
