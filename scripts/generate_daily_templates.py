"""Compile the upstream annotated crops used by the daily-task vision module."""
import argparse
import re
from pathlib import Path

from PIL import Image


def generate(directory):
    declarations, rows = [], []
    for path in sorted(directory.glob("*.png")):
        match = re.fullmatch(r"([a-z0-9_]+)_1920x1080_(\d+)_(\d+)", path.stem)
        if not match:
            raise ValueError(f"Invalid annotated filename {path.name}")
        name, x, y = match.groups()
        with Image.open(path) as image:
            w, h = image.size
            raw = image.convert("RGB").tobytes("raw", "BGR")
        if int(x) + w > 1920 or int(y) + h > 1080:
            raise ValueError(f"Crop outside reference frame: {path.name}")
        chunks = [",".join(map(str, raw[i:i + 32])) for i in range(0, len(raw), 32)]
        declarations.append(f"static const unsigned char data_{name}[] = {{\n" + ",\n".join(chunks) + "\n};")
        rows.append(f'    {{"{name}", {{{x}, {y}, {w}, {h}}}, data_{name}}},')
    if not rows:
        raise ValueError("No annotated daily templates")
    return "\n".join(declarations + ["static const Pattern patterns[] = {", *rows, "};", ""])


if __name__ == "__main__":
    cli = argparse.ArgumentParser()
    cli.add_argument("--output", required=True, type=Path)
    output = cli.parse_args().output
    result = generate(Path(__file__).resolve().parents[1] / "assets/daily")
    output.parent.mkdir(parents=True, exist_ok=True)
    if not output.exists() or output.read_text("ascii") != result:
        output.write_text(result, encoding="ascii")
