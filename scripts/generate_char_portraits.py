"""Compile upstream 56x56 built-in character portraits into a read-only C++ table."""

import argparse
import json
from pathlib import Path

from PIL import Image


def generate(directory: Path) -> str:
    index_path = directory / "index.json"
    mapping = json.loads(index_path.read_text(encoding="utf-8"))
    if not isinstance(mapping, dict) or not mapping:
        raise ValueError("Missing or empty assets/char_portraits/index.json")

    arrays = []
    rows = []
    for idx, (filename, char_name) in enumerate(mapping.items()):
        path = directory / filename
        with Image.open(path) as img:
            if img.size != (56, 56):
                raise ValueError(f"Expected 56x56 portrait for {filename}, got {img.size}")
            raw = img.convert("RGB").tobytes()
        chunks = [",".join(map(str, raw[i : i + 32])) for i in range(0, len(raw), 32)]
        arrays.append(f"static const unsigned char builtin_portrait_{idx}[] = {{\n" + ",\n".join(chunks) + "\n};")
        rows.append(f'    {{"{char_name}", builtin_portrait_{idx}}},')

    return "\n".join(
        [
            "// Generated from assets/char_portraits/index.json and PNGs.",
            *arrays,
            "struct BuiltinPortraitEntry { const char* name; const unsigned char* rgb; };",
            "static constexpr BuiltinPortraitEntry kBuiltinPortraits[] = {",
            *rows,
            "};",
            "",
        ]
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    content = generate(Path(__file__).resolve().parents[1] / "assets" / "char_portraits")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    if not args.output.exists() or args.output.read_text("ascii") != content:
        args.output.write_text(content, encoding="ascii")
