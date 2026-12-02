"""Validate exported map data, prepare the optional native component, or draw waypoint previews."""
import argparse
import json
import math
import os
import shutil
import tempfile
from pathlib import Path

from PIL import Image, ImageDraw

from build_map_references import build as build_reference_banks


ROOT = Path(__file__).resolve().parents[1]
CHOICES = ROOT / "src/map_waypoints.inc"


def read_maps(source, area_ids):
    areas = []
    for path in sorted(source.glob("[0-9]*/map.json")):
        data = json.loads(path.read_text("utf-8-sig"))
        area = data["area_id"]
        if area_ids and area not in area_ids:
            continue
        if str(area) != path.parent.name or not data["name"]:
            raise ValueError(f"Map directory and area record disagree: {path}")
        if any(v <= 0 for v in (data["width"], data["height"], *data["scene_size"])):
            raise ValueError(f"Invalid map dimensions in {path}")
        with Image.open(path.with_name("reference.jpg")) as image:
            if list(image.size) != data["reference_size"] or image.mode != "L":
                raise ValueError(f"Grayscale reference and map dimensions disagree: {path}")
            image.verify()
        keys = set()
        for point in data["teleports"]:
            key = point["id"]
            x, y = point["pixel"]
            if key in keys or not point["name"] or not (math.isfinite(x) and math.isfinite(y)):
                raise ValueError(f"Invalid waypoint {key} in {path}")
            keys.add(key)
        areas.append((path.parent, data))
    if not areas or (area_ids and {a["area_id"] for _, a in areas} != set(area_ids)):
        raise ValueError("The requested maps were not found")
    return areas


def choice_source(areas):
    rows = []
    for _, area in areas:
        for point in area["teleports"]:
            fields = (f"{area['area_id']}/{point['id']}", point["name"], area["name"])
            literals = ", ".join("L" + json.dumps(f, ensure_ascii=False) for f in fields)
            rows.append("    {" + literals + "},")
    return "\n".join(rows) + "\n"


def previews(areas, output):
    output.mkdir(parents=True, exist_ok=True)
    for directory, area in areas:
        with Image.open(directory / "reference.jpg") as image:
            view = image.convert("RGB")
        draw = ImageDraw.Draw(view)
        for point in area["teleports"]:
            x, y = point["pixel"]
            x = round(x * view.width / area["width"])
            y = round(y * view.height / area["height"])
            draw.ellipse((x - 4, y - 4, x + 4, y + 4), fill="#65e3c7", outline="black", width=1)
            draw.text((x + 6, y - 8), str(point["id"]), fill="white", stroke_fill="black", stroke_width=1)
        view.save(output / f"{area['area_id']}.png")


def stage(areas, languages, build):
    inputs = build / "component-input"
    inputs.mkdir(parents=True, exist_ok=True)
    dest = inputs / "maps"
    with tempfile.TemporaryDirectory(prefix=".map-build-", dir=inputs) as scratch:
        scratch = Path(scratch)
        new = scratch / "new"
        new.mkdir()
        for directory, _ in areas:
            region = new / directory.name
            region.mkdir()
            shutil.copy2(directory / "map.json", region / "map.json")
        build_reference_banks(build / "okap-map.dll", areas[0][0].parent, new)
        (new / "lang").mkdir()
        for name in ("map_ui.json", "map_names.json"):
            shutil.copy2(languages / name, new / "lang" / name)
        shutil.copy2(build / "okap-map.dll", new / "okap-map.dll")
        shutil.copy2(ROOT / "LICENSE", new / "LICENSE.txt")
        shutil.copytree(ROOT / "src/jenga/vision/licenses", new / "licenses")
        shutil.copy2(ROOT / "src/map/vision/licenses/OpenCV-map-module-notices.txt", new / "licenses")
        for notice in (ROOT / "third_party/notices").glob("OpenCV-*.txt"):
            shutil.copy2(notice, new / "licenses" / notice.name)
        previous = scratch / "previous"
        if dest.exists():
            os.replace(dest, previous)
        try:
            os.replace(new, dest)
        except OSError:
            if previous.exists():
                os.replace(previous, dest)
            raise


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--source", type=Path, default=ROOT / "assets/map", help="Exported area directories")
    cli.add_argument("--languages", type=Path, help="Directory containing map_ui.json and map_names.json")
    cli.add_argument("--area-ids", nargs="+", type=int, help="Restrict developer previews to these areas")
    cli.add_argument("--verify-overlay", type=Path, help="Write numbered waypoint previews")
    cli.add_argument("--write-choices", action="store_true", help="Regenerate the native menu labels and stable IDs")
    cli.add_argument("--build", type=Path, help="Stage the maps component with the native DLL from this build")
    args = cli.parse_args()
    if args.area_ids and (args.write_choices or args.build):
        cli.error("--area-ids is for previews; menu labels and the runtime pack use the full catalog")
    areas = read_maps(args.source, args.area_ids)
    if args.write_choices:
        CHOICES.write_text(choice_source(areas), encoding="utf-8")
    if args.build:
        if CHOICES.read_text("utf-8") != choice_source(areas):
            cli.error("Map menu differs from its source. Regenerate it with --write-choices.")
        langs = args.languages or args.source / "lang"
        if not langs.is_dir() and not args.languages:
            langs = args.source.parent / "lang"
        stage(areas, langs, args.build)
    if args.verify_overlay:
        previews(areas, args.verify_overlay)


if __name__ == "__main__":
    main()
