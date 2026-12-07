"""Compile project gettext catalogs and native UI strings into optional UTF-8 lookup tables."""
import argparse
import ast
import csv
import re
import shutil
import struct
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1] / "assets" / "i18n"
LOCALES = {"en": "en_US", "ja": "ja_JP", "ko": "ko_KR", "es": "es_ES", "zh-TW": "zh_TW"}
PLACEHOLDERS = re.compile(r"\{\d+\}|%[-+0-9.]*[dfs]|%%")


def read_po(path):
    result = {}
    fields = {}
    key = ""
    for line in [*path.read_text(encoding="utf-8-sig").splitlines(), ""]:
        if not line.strip():
            if fields.get("msgid") and fields.get("msgstr"):
                result[fields["msgid"]] = fields["msgstr"]
            fields, key = {}, ""
        elif line.startswith(("msgid ", "msgstr ")):
            key, value = line.split(" ", 1)
            fields[key] = ast.literal_eval(value)
        elif line.startswith('"') and key:
            fields[key] += ast.literal_eval(line)
    return result


def field(value):
    data = value.encode("utf-8")
    return struct.pack("<H", len(data)) + data


def build(output):
    output.mkdir(parents=True, exist_ok=True)
    licenses = output / "licenses"
    licenses.mkdir(exist_ok=True)
    shutil.copyfile(ROOT.parents[1] / "LICENSE", licenses / "ok-ap-lite.txt")
    (licenses / "SOURCES.txt").write_text(
        "The source gettext catalogs are from longer-sausage/ok-ap and its contributors.\n"
        "https://github.com/longer-sausage/ok-ap/tree/350cfa71e1650f2bb0df4f4179e0c1f63a8b8915/i18n\n"
        "The native interface strings and catalog builder are part of AliceJump/ok-ap-lite.\n"
        "https://github.com/AliceJump/ok-ap-lite\n"
        "Both projects distribute these materials under the GNU Affero General Public License v3.\n",
        encoding="utf-8",
    )
    tables = {lang: read_po(ROOT / "upstream" / (ident + ".po")) for lang, ident in LOCALES.items()}
    supplied = set()
    for path in sorted(ROOT.glob("native*.tsv")):
        with path.open(encoding="utf-8-sig", newline="") as f:
            rows = csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE)
            if rows.fieldnames != ["source", *LOCALES]:
                raise ValueError(f"{path}: expected source, en, ja, ko, es, zh-TW columns")
            for row in rows:
                key = row["source"]
                if not key or key in supplied:
                    raise ValueError(f"{path}:{rows.line_num}: empty or repeated source {key!r}")
                supplied.add(key)
                for lang, table in tables.items():
                    val = row[lang]
                    if val:
                        # Keep a supplied upstream translation when the native phrase is identical.
                        table.setdefault(key, val)
                    if not table.get(key):
                        raise ValueError(f"{path}:{rows.line_num}: missing {lang} translation for {key!r}")
                    if sorted(PLACEHOLDERS.findall(key)) != sorted(PLACEHOLDERS.findall(table[key])):
                        raise ValueError(f"{path}:{rows.line_num}: mismatched {lang} placeholders for {key!r}")
    for lang, table in tables.items():
        contents = b"OKLNG1\0\0" + struct.pack("<I", len(table))
        contents += b"".join(field(src) + field(dst) for src, dst in sorted(table.items()))
        target = output / (lang + ".bin")
        if not target.is_file() or target.read_bytes() != contents:
            target.write_bytes(contents)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    build(parser.parse_args().output)
