#!/usr/bin/env python3
"""Replace the upstream product name in user-visible text with BRAND_NAME from brand.env.

Touches only text the user reads: C/C++ string literals, <string> in .ui files, <source>/<translation> in .ts files.
File names, resource paths, wire formats (throne://, throne-route-profile, THRN backups), env vars (THRONE_*),
identifiers and comments are left alone. Code and .ts sources change together, so translations keep matching.

Re-run after merging upstream:  python3 script/rebrand_text.py [--check] [paths...]
--check  only report, exit 1 if anything would change (for CI).
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
UPSTREAM = "Throne"

# The bare word, not part of a path, file name, identifier or compound id.
WORD = re.compile(
    r"(?<![\w/\\:.-])" + UPSTREAM +
    r"(?![\w/\\-])"
    r"(?!\.(?:exe|png|zip|app|Config|desktop|ico|icns|qrc|dmp|pdb|debug|dSYM|db)\b)"
    r"(?! ?Core\b)(?! AutoRun\b)(?! headless\b)(?!Proj\b)"
)

# The core binary's name, also inside paths such as "...\ThroneCore.exe": that is the shipped file name now.
CORE_WORD = re.compile(r"(?<![\w-])" + UPSTREAM + r"Core(?![\w/-])")

CPP_LITERAL = re.compile(r'"(?:[^"\\\n]|\\.)*"')
UI_STRING = re.compile(r"(<string(?:\s[^>]*)?>)(.*?)(</string>)", re.S)
TS_TEXT = re.compile(r"(<(?:source|translation)(?:\s[^>]*)?>)(.*?)(</(?:source|translation)>)", re.S)

# Literals that are identities or protocol labels, not prose, even though they hold the bare word.
SKIP_LITERALS = {
    '"Throne"',  # handled through Brand:: where it is an identity; prose uses longer strings
}


def brand_value(key: str) -> str:
    for line in (ROOT / "brand.env").read_text(encoding="utf-8").splitlines():
        if line.startswith(key + "="):
            return line.split("=", 1)[1].strip()
    sys.exit(f"{key} missing in brand.env")


def brand_name() -> str:
    return brand_value("BRAND_NAME")


def rebrand_words(text: str, name: str) -> str:
    return WORD.sub(name, CORE_WORD.sub(brand_value("BRAND_CORE_EXE"), text))


def rebrand_cpp(text: str, name: str) -> str:
    out = []
    for line in text.splitlines(keepends=True):
        stripped = line.lstrip()
        if stripped.startswith(("//", "#include", "*", "/*")):
            out.append(line)
            continue
        out.append(CPP_LITERAL.sub(
            lambda m: m.group(0) if m.group(0) in SKIP_LITERALS else rebrand_words(m.group(0), name), line))
    return "".join(out)


def rebrand_tagged(text: str, pattern: re.Pattern, name: str) -> str:
    return pattern.sub(lambda m: m.group(1) + rebrand_words(m.group(2), name) + m.group(3), text)


def process(path: pathlib.Path, name: str) -> bool:
    raw = path.read_bytes()
    text = raw.decode("utf-8")
    if path.suffix in (".cpp", ".h", ".hpp"):
        new = rebrand_cpp(text, name)
    elif path.suffix == ".ui":
        new = rebrand_tagged(text, UI_STRING, name)
    elif path.suffix == ".ts":
        new = rebrand_tagged(text, TS_TEXT, name)
    else:
        return False
    if new == text:
        return False
    if "--check" not in sys.argv:
        path.write_bytes(new.encode("utf-8"))
    return True


def main() -> None:
    name = brand_name()
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if args:
        files = [ROOT / a for a in args]
    else:
        files = [p for d in ("src", "include") for p in (ROOT / d).rglob("*") if p.suffix in (".cpp", ".h", ".hpp", ".ui")]
        files += sorted((ROOT / "res" / "translations").glob("*.ts"))
    changed = [f for f in files if f.is_file() and process(f, name)]
    for f in changed:
        print(f.relative_to(ROOT))
    if "--check" in sys.argv and changed:
        sys.exit(1)


if __name__ == "__main__":
    main()
