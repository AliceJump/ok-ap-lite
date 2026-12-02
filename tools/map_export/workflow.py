"""Build native map source directories from public catalogs or plain exported tables."""

import json
import shutil
import tempfile
from contextlib import ExitStack
from pathlib import Path

from PIL import Image

from .geometry import Projection, make_reference, overlay, projected, vector
from .output import exclusive, publish, recover
from .tables import Names, Tables, integer, load_json, select_areas, unique_by_id

ROOT = Path(__file__).resolve().parents[2]


def write_json(path, data):
    path.write_text(
        json.dumps(data, ensure_ascii=False, indent=2, allow_nan=False) + "\n", encoding="utf-8", newline="\n"
    )


def check_areas(actual, requested):
    if missing := set(requested) - set(actual):
        raise ValueError(f"Unknown area IDs: {sorted(missing)}")
    if not actual:
        raise ValueError("No maps match the supplied sources and area filters")


def existing(source, names, selected):
    seen = set()
    for file in sorted(source.glob("[0-9]*/map.json")):
        if selected and (not file.parent.name.isdecimal() or int(file.parent.name) not in selected):
            continue
        meta = load_json(file)
        area = integer(meta["area_id"])
        if area < 1 or str(area) != file.parent.name or meta.get("coordinate_origin") != "top_left":
            raise ValueError(f"Invalid area identity or coordinate origin in {file}")
        projection = Projection(
            integer(meta["width"]),
            integer(meta["height"]),
            vector(meta["scene_size"], 2, "scene_size"),
            vector(meta["map_offset"], 2, "map_offset"),
            float(meta["map_rotation"]),
        )
        label = names.label(meta.get("name"), f"area_{area}")
        if not label:
            raise ValueError(f"Missing area name in {file}")
        meta["name"] = label
        unique_by_id(meta["teleports"])
        for i, original in enumerate(meta["teleports"]):
            point = projected(original, projection, published=True)
            label = names.label(point.get("name"), f"waypoint_{integer(point['id'])}")
            if not label:
                raise ValueError(f"Missing waypoint name {point['id']} in {file}")
            point["name"] = label
            meta["teleports"][i] = point
        ref = file.with_name("reference.jpg")
        with Image.open(ref) as image:
            if image.mode != "L" or list(image.size) != meta["reference_size"] or image.format != "JPEG":
                raise ValueError(f"Grayscale JPEG and source metadata disagree: {ref}")
            image.verify()
        seen.add(area)
        yield meta, ref
    check_areas(seen, selected)


def export(
    *,
    source,
    output,
    textures=None,
    lang=None,
    languages=None,
    area_ids=(),
    include_all_areas=False,
    include_hidden=False,
    verify_overlay=None,
):
    source, output = Path(source).resolve(), Path(output).resolve()
    if not source.exists():
        raise FileNotFoundError(source)
    selected = {integer(i) for i in area_ids}
    single = source.parent if source.is_file() and source.name == "map.json" else source
    if single.is_dir() and single.name.isdecimal() and (single / "map.json").is_file():
        area = int(single.name)
        if selected and selected != {area}:
            raise ValueError(f"Area selection does not match {single}")
        source, selected = single.parent, {area}
    table_mode = source.is_file() or any(
        (source / name).is_file() for name in ("tables.json", "world_area.json", "tables/world_area.json")
    )
    if not table_mode and (include_all_areas or include_hidden or textures):
        raise ValueError("Area-discovery flags and raw textures require exported world tables")
    source_dir = source.parent if source.is_file() else source
    banks = [Path(languages)] if languages else [source_dir / "lang", source_dir.parent / "lang"]
    names_file = next((d / "map_names.json" for d in banks if (d / "map_names.json").is_file()), None)
    if languages and not Path(languages).is_dir():
        raise FileNotFoundError(languages)
    ui_file = next(
        (d / "map_ui.json" for d in banks if (d / "map_ui.json").is_file()),
        ROOT / "assets" / "map" / "lang" / "map_ui.json",
    )
    table = Tables(source) if table_mode else None
    selected_language = lang or (table.plain_language if table else None) or "zh_CN"
    plain_language = (table.plain_language or selected_language) if table else "zh_CN"

    preview = Path(verify_overlay).resolve() if verify_overlay else None
    roots = {output, preview} if preview else {output}
    with ExitStack() as cleanup:
        for target in sorted(roots, key=lambda p: str(p).casefold()):
            cleanup.enter_context(exclusive(target))
            recover(target)
        work = {}
        files = {}
        for target in roots:
            target.parent.mkdir(parents=True, exist_ok=True)
            work[target] = Path(
                cleanup.enter_context(tempfile.TemporaryDirectory(prefix=".okap-maps-", dir=target.parent))
            )
            files[target] = {}

        def stage(root, relative):
            path = work[root] / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            files[root][relative] = path
            return path

        prior_names_file = output / "lang" / "map_names.json"
        # A partial update may share its destination with maps generated earlier.
        book = load_json(prior_names_file) if prior_names_file.is_file() else {}
        original_names = load_json(names_file) if names_file else {}
        names = Names(
            {**book, **original_names}, selected_language, plain_language, replace_plain=bool(table)
        )
        summary = []
        if table:
            textures = Path(textures).resolve() if textures else source_dir / "textures"
            if not textures.is_dir():
                raise FileNotFoundError(textures)
            records = select_areas(table, names, textures, selected, include_all_areas, include_hidden)
            check_areas([r.key for r in records], selected)

            def generated():
                for area in records:
                    image, original = make_reference(textures, area.key, area.map_name, area.grid)
                    ref = stage(output, f"{area.key}/reference.jpg")
                    with image:
                        meta = area.metadata(original, image.size)
                        image.save(ref, "JPEG", quality=82, optimize=True)
                    yield meta, ref

            pairs = generated()
        else:
            pairs = existing(source, names, selected)

        for meta, ref in pairs:
            area = meta["area_id"]
            if not table:
                shutil.copy2(ref, stage(output, f"{area}/reference.jpg"))
            write_json(stage(output, f"{area}/map.json"), meta)
            if preview:
                with Image.open(ref) as display:
                    overlay(display, meta, stage(preview, f"verify_{area}.png"))
            summary.append((area, meta["name"], len(meta["teleports"])))

        name_dest = stage(output, "lang/map_names.json")
        if names_file and original_names == names.book:
            shutil.copy2(names_file, name_dest)
        else:
            write_json(name_dest, names.book)
        shutil.copy2(ui_file, stage(output, "lang/map_ui.json"))
        publish(output, files[output])
        if preview and preview != output:
            publish(preview, files[preview])
    return summary
