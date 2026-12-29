#!/usr/bin/env python3
"""The texts of the program, in English, for src/lang.  texts.py: checks the languages (exit 1 when one is wrong).
texts.py --missing CODE: prints what that language lacks, one JSON string per line."""
import glob, json, os, re, sys

os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
STR = r'"(?:[^"\\]|\\.)*"'
LIT = rf'((?:{STR}\s*)+)'
CALL = re.compile(rf'(?:\btr|\btl|\bT|QT_TR_NOOP)\(\s*{LIT}')
BRANCH = re.compile(rf'\btl\([^;{{}}]*?\?\s*{LIT}:\s*{LIT}')
# texts that go through a helper: names of steps to undo, titles of commands, tables of {"group.command", "Text"}
OTHER = [re.compile(p + LIT) for p in (
    r'\b(?:edit|editMap|editPattern|editPicked|editFx|clipEdit|cutOut|act|src|number|onSlot|onSend)\((?:[^"()]*\?\s*)?', r'\b(?:edit|editPattern)\([^"()]*\?\s*"[^"]*"\s*:\s*',
    r'\b(?:add|notes)\("[a-z]+\.[A-Za-z.]+",\s*', r'\breg\([^"()]*"[a-z.A-Za-z]+",\s*"[A-Za-z]+",\s*',
    r'\{"[a-z]+\.[A-Za-z.]+",\s*(?:Ico::\w+,\s*)?', r'\bbtn\("[^"]*",[^,"]*,\s*', r'\bbutton\([^,"]*,\s*', r'new Card\(', r'\bsendRack\(\w+,\s*',
    r'cmdButton\([^"]*"[^"]*",[^"]*,\s*', r'\{(?:-?\d+|Meter::\w+),\s*')]
TABLES = re.compile(r'(?:kNames\[4\] =|fixed\{|kTemplates\[\] =|std::pair\{"Active"|std::pair\{"Recall|std::pair\{Meter|std::pair\{0, "No|std::pair\{"Grid")')
GROUPS = "Transport Tools Snap Grid View Event Edit Track Marker Audio Note Editor Mixer Live Macros File Help Off Read Touch Latch Write Trim".split()
SKIP = {"Media", "OpenStudio", "Del", "Return", "Bad Request"}


def text(lits):
    return "".join(json.loads(x.replace("\\'", "'")) for x in re.findall(STR, lits))


def sources():
    out = set(GROUPS)
    for f in glob.glob("src/**/*.cpp", recursive=True) + glob.glob("src/**/*.h", recursive=True):
        s = "\n".join("" if re.match(r"\s*(//|#include)", l) else l for l in open(f, encoding="utf-8"))
        for m in CALL.finditer(s): out.add(text(m[1]))
        for m in BRANCH.finditer(s): out |= {text(m[1]), text(m[2])}
        if "/ui/" not in f and "director" not in f: continue
        for p in OTHER: out |= {text(m[1]) for m in p.finditer(s)}
        for m in TABLES.finditer(s):
            out |= {text(x) for x in re.findall(STR, s[m.end() - 12:s.index(";" if "[" in m[0] else ")", m.end())])}
    word = re.compile(r"[A-Za-z]{2}")
    return {t for t in out if word.search(t) and t not in SKIP and not re.fullmatch(r"[a-z]+(\.[A-Za-z.]+)+|[A-Z_]{3,}|[a-z]+[A-Z]\w*|(Ctrl|Shift|Alt)\+.*|\S*/\S*\.\w+", t)}


def main():
    want = sources()
    if len(sys.argv) > 2 and sys.argv[1] == "--missing":
        f = f"src/lang/{sys.argv[2]}.json"
        have = json.load(open(f, encoding="utf-8")) if os.path.exists(f) else {}
        for t in sorted(want - set(have)): print(json.dumps(t, ensure_ascii=False))
        return 0
    bad = 0
    for f in sorted(glob.glob("src/lang/*.json")):
        have = json.load(open(f, encoding="utf-8"))
        for k, v in have.items():
            if sorted(re.findall(r"%\w", k)) != sorted(re.findall(r"%\w", v)) or not v.strip() or k.endswith("...") != v.endswith("..."):
                bad += 1; print(f"{f}: {k!r} -> {v!r}")
        lack = want - set(have)
        print(f"{f}: {len(want) - len(lack)} of {len(want)}, {len(set(have) - want)} no longer used")
        bad += len(lack) > len(want) // 20  # a few new texts may wait in English
    return bad > 0


if __name__ == "__main__": sys.exit(main())
