"""Find comments in first-party source files.

Run as a script for a strict check:

    python3 tests/source_hygiene.py --strict

The unittest wrapper compares against tests/source_hygiene_baseline.json so the
existing tree is grandfathered and new comments fail.
"""
import io
import json
import os
import re
import sys
import tokenize

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASELINE = os.path.join(ROOT, "tests", "source_hygiene_baseline.json")

SKIP_DIRS = {
    ".git",
    ".venv",
    "__pycache__",
    "ui/lvgl",
    "ui/third_party",
    "src/usbboot",
    "spl-src",
    "ui/tests/.tmp",
}
SKIP_FILES = {
    "ui/sqlite3.c",
    "ui/sqlite3.h",
    "ui/jsmn.h",
    "ui/md5.c",
    "ui/md5.h",
    "ui/lv_conf.h",
    "ui/i18n_tables.c",
    "ui/theme_presets.inc",
    "ui/theme_fonts.h",
    "ui/tools/stb_image.h",
}
GENERATED_PREFIXES = ("ui/font_", "ui/tools/font_")
SOURCE_EXT = {".c", ".h", ".py", ".sh", ".mk", ".js", ".css", ".html", ".ps1", ".bat", ".cmd", ".inc"}

ALLOWED = re.compile(
    r"SPDX-|Copyright|\(c\)\s*\d|^\s*!|noqa|NOLINT|fall\s?through|shellcheck|"
    r"pragma|clang-format|eslint|prettier|@ts-|type:\s*ignore|syntax=|escape=",
    re.IGNORECASE,
)


def skipped(rel):
    if rel in SKIP_FILES:
        return True
    return any(rel.startswith(p) for p in GENERATED_PREFIXES)


def walk():
    for dirpath, dirnames, filenames in os.walk(ROOT):
        rel_dir = os.path.relpath(dirpath, ROOT).replace(os.sep, "/")
        if rel_dir == ".":
            rel_dir = ""
        dirnames[:] = sorted(
            d for d in dirnames
            if not any((rel_dir + "/" + d).lstrip("/") == s or (rel_dir + "/" + d).lstrip("/").startswith(s + "/") for s in SKIP_DIRS)
        )
        for name in sorted(filenames):
            rel = (rel_dir + "/" + name).lstrip("/")
            if skipped(rel):
                continue
            ext = os.path.splitext(name)[1].lower()
            if ext not in SOURCE_EXT and name != "Makefile":
                continue
            yield rel


def normalise(text):
    return " ".join(text.split())


def c_comments(text, marker_hash=False):
    """Yield comment bodies for C-like text, ignoring strings and char literals."""
    i, n = 0, len(text)
    while i < n:
        ch = text[i]
        if ch in "\"'":
            quote = ch
            i += 1
            while i < n:
                if text[i] == "\\":
                    i += 2
                    continue
                if text[i] == quote:
                    i += 1
                    break
                i += 1
            continue
        if text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            yield text[i + 2:j]
            i = j
            continue
        if text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j
            yield text[i + 2:j]
            i = j + 2
            continue
        i += 1


HEREDOC = re.compile(r"<<-?\s*(['\"]?)([A-Za-z_][A-Za-z0-9_]*)\1")


def hash_comments(text, heredocs=False):
    delimiter = None
    for line in text.splitlines():
        stripped = line.strip()
        if delimiter is not None:
            if stripped == delimiter:
                delimiter = None
            continue
        if heredocs:
            match = HEREDOC.search(line)
            if match and "<<<" not in line:
                delimiter = match.group(2)
        if stripped.startswith("#!"):
            continue
        if stripped.startswith("#"):
            yield stripped[1:]


def html_comments(text):
    for match in re.finditer(r"<!--(.*?)-->", text, re.DOTALL):
        yield match.group(1)


def python_comments(text):
    try:
        for tok in tokenize.generate_tokens(io.StringIO(text).readline):
            if tok.type == tokenize.COMMENT:
                yield tok.string[1:]
    except (tokenize.TokenError, IndentationError, SyntaxError):
        return


def comments_for(rel, text):
    ext = os.path.splitext(rel)[1].lower()
    if ext == ".py":
        return list(python_comments(text))
    if ext == ".html":
        return list(html_comments(text))
    if ext in {".sh", ".ps1", ".bat", ".cmd"}:
        return list(hash_comments(text, heredocs=True))
    if ext == ".mk" or os.path.basename(rel) == "Makefile":
        return list(hash_comments(text))
    return list(c_comments(text))


def violations():
    found = {}
    for rel in walk():
        path = os.path.join(ROOT, rel)
        try:
            with open(path, encoding="utf-8", errors="replace") as handle:
                text = handle.read()
        except OSError:
            continue
        for body in comments_for(rel, text):
            body = normalise(body)
            if not body or ALLOWED.search(body):
                continue
            found.setdefault(rel, []).append(body)
    for rel in found:
        found[rel].sort()
    return found


def load_baseline():
    with open(BASELINE, encoding="utf-8") as handle:
        return json.load(handle)


def new_violations(found, baseline):
    extra = {}
    for rel, bodies in found.items():
        allowed = list(baseline.get(rel, []))
        for body in bodies:
            if body in allowed:
                allowed.remove(body)
            else:
                extra.setdefault(rel, []).append(body)
    return extra


def main(argv):
    found = violations()
    if "--strict" in argv:
        total = sum(len(v) for v in found.values())
        for rel in sorted(found):
            for body in found[rel]:
                print(f"{rel}: {body}")
        print(f"{total} comment(s) in first-party source")
        return 1 if total else 0
    extra = new_violations(found, load_baseline())
    total = sum(len(v) for v in extra.values())
    for rel in sorted(extra):
        for body in extra[rel]:
            print(f"{rel}: {body}")
    print(f"{total} new comment(s)")
    return 1 if total else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
