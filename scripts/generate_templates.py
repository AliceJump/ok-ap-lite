"""Compile the cropped template images to small, read-only tables for the native detector."""

import argparse
import json
from pathlib import Path

from PIL import Image, ImageFilter

TEMPLATES = Path(__file__).resolve().parents[1] / "assets" / "templates"
NAMES = (
    "skip_dialog",
    "tutorial_arrow_right",
    "dialog_remember_uncheck",
    "dialog_remember_check",
    "confirm_button_2",
    "confirm_button_3",
    "star_link_icon",
    "interact_collect",
    "interact_collect_key",
)
TREASURE_NAMES = ("treasure_icon", "treasure_key_icon")
COLLECTION_NAMES = ("interact_collect_key", "interact_collect", "interact_mining", "interact_logging")


def contrast_pairs(patch):
    """Pick six separated local edges so a flat patch fails after four pixel reads."""
    width, height = patch.size
    pixels = patch.load()
    candidates = []
    for y in range(height):
        for x in range(width):
            for dx, dy in ((4, 0), (0, 4), (3, 3), (-3, 3)):
                nx, ny = x + dx, y + dy
                if 0 <= nx < width and ny < height:
                    diff = pixels[x, y] - pixels[nx, ny]
                    edge = (x, y, nx, ny) if diff > 0 else (nx, ny, x, y)
                    candidates.append((abs(diff), edge))
    picked = []
    radius = max(3, min(width, height) // 5)
    for diff, (x, y, nx, ny) in sorted(candidates, reverse=True):
        if all((x - ex) ** 2 + (y - ey) ** 2 >= radius**2 for ex, ey, *_ in picked):
            picked.append((x, y, nx, ny, max(12, diff // 4)))
            if len(picked) == 6:
                return picked
    raise ValueError("Insufficient independent edges in template crop")


def array(name, data):
    values = list(data)
    rows = [", ".join(map(str, values[i : i + 24])) for i in range(0, len(values), 24)]
    return f"constexpr unsigned char {name}[] = {{\n    " + ",\n    ".join(rows) + "\n};"


def treasure_pattern(name, box, image):
    """Rank small tiles by contrast for early rejection in full-color NCC."""
    width, height = image.size
    pixels = image.load()
    count = width * height
    means = tuple(sum(value * frequency for value, frequency in enumerate(channel.histogram())) / count
                  for channel in image.split())
    tiles = []
    total_energy = 0.0
    for y in range(0, height, 4):
        for x in range(0, width, 4):
            w, h = min(4, width - x), min(4, height - y)
            energy = sum(
                sum((component - mean) ** 2 for component, mean in zip(pixels[i, j], means))
                for j in range(y, y + h) for i in range(x, x + w)
            )
            total_energy += energy
            tiles.append((energy / (w * h), x, y, w, h))
    ranked = ["{" + ", ".join(map(str, tile[1:])) + "}" for tile in sorted(tiles, reverse=True)]
    rows = [", ".join(ranked[i : i + 6]) for i in range(0, len(ranked), 6)]
    tile_table = f"constexpr Tile {name}_tiles[] = {{\n    " + ",\n    ".join(rows) + "\n};"
    geometry = "{" + ", ".join(map(str, box)) + "}"
    average = "{" + ", ".join(map(repr, means)) + "}"
    pattern = (f"constexpr ColorPattern {name}{{{geometry}, {average}, {total_energy!r}, "
               f"{name}_rgb, {name}_tiles, {len(ranked)}}};")
    return "\n".join([array(f"{name}_rgb", image.tobytes()), tile_table, pattern])


def generate():
    manifest = json.loads((TEMPLATES / "manifest.json").read_text(encoding="utf-8"))
    if manifest["reference_size"] != [1920, 1080]:
        raise ValueError("Template coordinates must use the 1920x1080 reference frame")
    boxes = manifest["templates"]
    patches = {}
    for name in dict.fromkeys((*NAMES, *TREASURE_NAMES, *COLLECTION_NAMES)):
        x, y, w, h = boxes[name]
        with Image.open(TEMPLATES / f"{name}.png") as crop:
            if crop.size != (w, h) or not (0 <= x < x + w <= 1920 and 0 <= y < y + h <= 1080):
                raise ValueError(f"Unexpected template geometry for {name}")
            patches[name] = ((x, y, w, h), crop.convert("RGB"))

    data, rows = [], []
    fixtures, fixture_rows = [], []
    for name in NAMES:
        box, rgb = patches[name]
        gray = rgb.convert("L")
        w, h = gray.size
        step = (max(w, h) + 17) // 18
        soft = gray.filter(ImageFilter.GaussianBlur(0.8))
        views = [("sharp", gray), ("soft", soft)]
        references = []
        for suffix, image in views:
            samples = [image.getpixel((x, y)) for y in range(0, h, step) for x in range(0, w, step)]
            table = f"{name}_{suffix}"
            data.append(array(table, samples))
            count = len(samples)
            total = sum(samples)
            energy = count * sum(v * v for v in samples) - total * total
            references.append(f"{{{table}, {total}, {energy}.0}}")
        edges = ", ".join("{" + ", ".join(map(str, edge)) + "}" for edge in contrast_pairs(gray))
        geometry = "{" + ", ".join(map(str, box)) + "}"
        data.append(f"constexpr Reference {name}_references[] = {{{', '.join(references)}}};")
        interior = {"dialog_remember_uncheck": "Empty", "dialog_remember_check": "Marked"}.get(name, "Any")
        rows.append(
            f'    {{"{name}", {geometry}, {{{edges}}}, {step}, {count}, Interior::{interior}, {name}_references}}'
        )
        fixtures.append(array(f"{name}_rgb", rgb.tobytes()))
        fixture_rows.append(f'    {{"{name}", {geometry}, {name}_rgb}}')

    # The test uses the original RGB pixels, including an unrelated game UI element.
    # The entire fixture branch is excluded when compiling the application.
    negative = patches["treasure_icon"][1].resize((64, 64), Image.Resampling.BILINEAR)
    fixtures.append(array("negativeRgb", negative.tobytes()))
    data.append("constexpr Pattern patterns[] = {\n" + ",\n".join(rows) + "\n};")
    fixtures.append("constexpr Fixture fixtures[] = {\n" + ",\n".join(fixture_rows) + "\n};")
    treasure = "\n".join(treasure_pattern(name, *patches[name]) for name in TREASURE_NAMES)
    labels = json.loads((TEMPLATES.parent / "lang" / "resource_gathering.json").read_text(encoding="utf-8"))
    label_rows = ["L" + json.dumps(labels["blocked_label"][lang]["pattern"], ensure_ascii=True)
                  for lang in ("zh_CN", "zh_TW", "en_US", "ja_JP", "ko_KR", "es_ES")]
    collection = []
    for name in COLLECTION_NAMES:
        _, image = patches[name]
        if name != "interact_collect":
            image = image.convert("L")
        count = image.width * image.height
        means = [sum(i * n for i, n in enumerate(channel.histogram())) / count for channel in image.split()]
        energy = sum(sum((i - mean) ** 2 * n for i, n in enumerate(channel.histogram()))
                     for mean, channel in zip(means, image.split()))
        collection.append(array(f"{name}_pixels", image.tobytes()))
        levels = ", ".join(map(repr, means))
        collection.append(f"constexpr Patch {name}{{{image.width}, {image.height}, {len(means)}, "
                          f"{{{levels}}}, {energy!r}, {name}_pixels}};")
    return (
        "// Generated from assets/templates/manifest.json and its PNG crops.\n#ifdef LITE_TREASURE_PATTERNS\n"
        + treasure
        + "\n#elif defined(LITE_COLLECTION_PATTERNS)\n"
        + "\n".join(collection)
        + "\n#elif defined(LITE_COLLECTION_RULES)\nconstexpr const wchar_t* blockedLabels[] = {"
        + ",\n".join(label_rows) + "};"
        + "\n#elif defined(LITE_TEMPLATE_TEST)\n"
        + "\n".join(fixtures)
        + "\n#else\n"
        + "\n".join(data)
        + "\n#endif\n"
    )


if __name__ == "__main__":
    from generate_login_markers import generate as generate_login_markers
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    output = parser.parse_args().output
    generated = generate()
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(generated, encoding="ascii")
    generate_login_markers(output.parent / "login_markers.inc")
    fixes = sorted(p for p in (TEMPLATES.parent / "ocr_fix").iterdir() if p.suffix.lower() in (".json", ".json5"))
    sources = ["constexpr const char* bundledFixes[] = {"]
    for path in fixes:
        raw = path.read_bytes()
        sources.append('    "' + "".join(f"\\x{byte:02x}" for byte in raw) + '",')
    sources.append("};")
    (output.parent / "ocr_fix.inc").write_text("\n".join(sources) + "\n", encoding="ascii")
