import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from map_export.geometry import Projection, grey, make_reference, reference_size
from map_export.output import digest, exclusive, publish, recover
from map_export.tables import load_json
from map_export.workflow import export, write_json


def labels(chinese, japanese):
    return {"zh_CN": chinese, "ja_JP": japanese}


def area(area_id, scene, name, texture, **changes):
    result = {
        "id": area_id,
        "sceneId": scene,
        "name": labels(name, f"JA-{name}"),
        "mainArea": 0,
        "areaMap": texture,
        "sceneSize": "8|8",
        "mapOffset": [0, 0],
        "mapRotation": 0,
        "mapSize": [900, 900],
        "cellInfo": "",
    }
    return {**result, **changes}


def mark(key, scene, kind, world, pos=0, boss=0, hidden=0):
    return {
        "id": key,
        "worldId": scene,
        "markType": kind,
        "worldmapId": world,
        "posId": pos,
        "bossPosId": boss,
        "showIf": hidden,
        "name": labels(f"点{key}", f"地点{key}"),
        "icon": "pin.png",
    }


def plain_input(root):
    textures = root / "textures"
    tiles = textures / "UI/Texture/MiniMap/11"
    tiles.mkdir(parents=True)
    colours = [(10, 10, 10, 255), (245, 245, 245, 255), (255, 0, 0, 0), (180, 180, 180, 255)]
    for i, colour in enumerate(colours):
        Image.new("RGBA", (4, 4), colour).save(tiles / f"tex_miniMap_11_{i // 2}_{i % 2}.png")
    for image in ("town.png", "home.png", "inside.png"):
        Image.new("RGB", (12, 8), (105, 160, 65)).save(textures / image)
    cities = [
        {"id": s, "type": t, "artScene": f"scene{s}"} for s, t in ((1, 1), (2, 1), (3, 1), (4, 3), (5, 2))
    ]
    areas = [
        area(11, 1, "谷", "field.png", cellInfo="2|2|4", mapRotation=90),
        area(22, 2, "城", "town.png"),
        area(33, 3, "镜像城", "town.png"),
        area(44, 4, "家", "home.png", mapRotation=180),
        area(55, 5, "室内", "inside.png", mainArea=1),
        area(66, 3, "默认占位图", "tex_miniMap_General.png"),
    ]
    spawns = [
        {"id": 100, "cityId": 1, "borthPoint": [1, 0, 1]},
        {"id": 120, "cityId": 2, "borthPoint": [4, 1, 2]},
        {"id": 130, "cityId": 1, "borthPoint": [2, 0, 1]},
        {"id": 401, "cityId": 4, "name": labels("甲", "標識甲"), "borthPoint": [-1, 1, 0]},
        {"id": 402, "cityId": 4, "name": labels("乙", "標識乙"), "borthPoint": [1, 1, 0]},
    ]
    tables = {
        "world_city": cities,
        "world_area": areas,
        "world_filter": [
            {"id": 2, "name": labels("节点", "ノード")},
            {"id": 96, "name": labels("首领", "強敵")},
        ],
        "world_filter_mark": [
            mark(10, 1, 2, 1, 100),
            mark(11, 1, 10, 2, 120),
            mark(12, 1, 96, 3, boss=130),
            mark(13, 1, 2, 4, 100, hidden=5),
            mark(14, 1, 99, 5, 100),
            mark(15, 1, 11, 2, 100, boss=0),
            mark(16, 1, 2, 999, 100),
            mark(20, 2, 2, 20, 120),
            mark(21, 2, 2, 21, 120),
            mark(30, 3, 2, 30, 120),
        ],
        "world_borthpos": spawns,
        "worldmap_1": [{"id": n, "position": [n % 3, 0, n - 2]} for n in range(1, 6)],
        "worldmap_2": [{"id": 20, "position": [0, 0, 0]}, {"id": 21, "position": "1|0|1"}],
        "worldmap_3": [{"id": 30, "position": [0, 0, 0]}],
        "worldmap_4": [
            {"id": 40, "position": [-1, 0, 0], "interactOptions": "5|73", "interactOverrideParams": "73#402"},
            {"id": 41, "position": [1, 0, 0], "interactOptions": [73], "interactOverrideParams": ["73#401"]},
        ],
    }
    write_json(root / "tables.json", {"language": "chs", "tables": tables})
    return tables


class ExportTests(unittest.TestCase):
    def test_public_catalog_roundtrip_and_real_packager(self):
        source = ROOT / "assets/map"
        with tempfile.TemporaryDirectory() as tmp:
            out, previews = Path(tmp) / "maps", Path(tmp) / "checks"
            rows = export(source=source, output=out, verify_overlay=previews)
            self.assertEqual(
                [(i, n) for i, _, n in rows], [(100000, 20), (101000, 18), (200000, 2), (701001, 4)]
            )
            for key, _, n in rows:
                name = str(key)
                self.assertEqual(load_json(source / name / "map.json"), load_json(out / name / "map.json"))
                self.assertEqual(
                    digest(source / name / "reference.jpg"), digest(out / name / "reference.jpg")
                )
                with Image.open(previews / f"verify_{key}.png") as im:
                    self.assertEqual(im.mode, "RGB")
                    self.assertEqual(im.size, (1536, 1536))
            self.assertEqual(
                load_json(out / "lang/map_names.json"), load_json(source / "lang/map_names.json")
            )
            subprocess.run(
                [sys.executable, str(ROOT / "scripts/prepare_map_assets.py"), "--source", str(out)],
                check=True,
                capture_output=True,
            )
            jp = Path(tmp) / "jp"
            converted = subprocess.run(
                [
                    sys.executable,
                    str(ROOT / "tools/extract_maps.py"),
                    "--source",
                    str(source / "701001" / "map.json"),
                    "--lang",
                    "jp",
                    "--output",
                    str(jp),
                ],
                env={**os.environ, "PYTHONIOENCODING": "cp1252", "PYTHONUTF8": "0"},
                check=True,
                capture_output=True,
            )
            self.assertIn(load_json(jp / "701001/map.json")["name"], converted.stdout.decode("utf-8"))
            area = load_json(jp / "701001/map.json")
            names = load_json(source / "lang/map_names.json")
            self.assertEqual(area["name"], names["area_701001"]["ja_JP"]["string"])
            for before, after in zip(load_json(source / "701001/map.json")["teleports"], area["teleports"]):
                self.assertEqual(after["name"], names[f"waypoint_{before['id']}"]["ja_JP"]["string"])
                self.assertEqual(
                    {k: v for k, v in before.items() if k != "name"},
                    {k: v for k, v in after.items() if k != "name"},
                )

    def test_plain_tables_and_images(self):
        with tempfile.TemporaryDirectory() as tmp:
            raw, out = Path(tmp) / "raw", Path(tmp) / "out"
            raw.mkdir()
            tables = plain_input(raw)
            summary = export(source=raw, output=out, lang="jp", verify_overlay=out / "checks")
            self.assertEqual([(a, n) for a, _, n in summary], [(11, 3), (22, 2), (44, 2)])
            field = load_json(out / "11/map.json")
            self.assertEqual((field["width"], field["height"], field["reference_size"]), (8, 8, [8, 8]))
            self.assertEqual(field["tile_grid"], [2, 2, 4])
            self.assertEqual(field["name"], "JA-谷")
            node, cross, boss = field["teleports"]
            self.assertEqual(
                (node["id"], node["mark_type_name"], node["pixel"], node["spawn_pixel"]),
                (10, "ノード", [3.0, 5.0], [5.0, 5.0]),
            )
            self.assertEqual(
                (cross["category"], cross["target_scene_id"], cross["spawn_world_pos"]),
                ("cross_map_transfer", 2, [4.0, 1.0, 2.0]),
            )
            self.assertNotIn("spawn_pixel", cross)
            self.assertEqual((boss["pos_id"], boss["category"]), (130, "mythical_boss"))
            signs = load_json(out / "44/map.json")["teleports"]
            self.assertEqual(
                [(s["id"], s["name"], s["worldmap_id"]) for s in signs],
                [(401, "標識甲", 40), (402, "標識乙", 41)],
            )
            self.assertTrue(all(s["category"] == "home_roadsign" and "spawn_pixel" in s for s in signs))
            self.assertEqual(load_json(out / "lang/map_names.json")["waypoint_401"]["zh_CN"]["string"], "甲")
            with Image.open(out / "11/reference.jpg") as r:
                self.assertEqual((r.mode, r.size), ("L", (8, 8)))
            self.assertTrue((out / "checks/verify_11.png").is_file())
            more = export(source=raw / "tables.json", output=out, area_ids=(11, 33, 55), include_hidden=True)
            self.assertEqual([(a, n) for a, _, n in more], [(11, 4), (33, 1), (55, 0)])
            self.assertTrue((out / "44/map.json").exists())
            self.assertEqual(load_json(out / "11/map.json")["name"], "谷")
            self.assertIn("waypoint_401", load_json(out / "lang/map_names.json"))
            # A table dump may also provide each decoded table as an ordinary JSON file.
            (raw / "tables.json").unlink()
            (raw / "tables").mkdir()
            for name, rows in tables.items():
                write_json(raw / "tables" / (name + ".json"), {"rows": rows})
            all_areas = export(source=raw, output=Path(tmp) / "all", include_all_areas=True)
            self.assertEqual([a for a, _, n in all_areas], [11, 22, 44, 55])

    def test_reproject_every_public_waypoint_from_plain_world_tables(self):
        # These are public positions and ordinary JPEGs. Here the JPEG itself is
        # the native texture, so every pixel must rescale from 8192/2048 to 1536.
        source = ROOT / "assets/map"
        labels_bank = load_json(source / "lang/map_names.json")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            textures = root / "textures"
            textures.mkdir()
            tables = {"world_city": [], "world_area": [], "world_filter_mark": []}
            spawns, filters, originals = {}, {}, {}
            for path in sorted(source.glob("[0-9]*/map.json")):
                m = load_json(path)
                key = m["area_id"]
                scene = m["scene_id"]
                originals[key] = m
                filename = f"public_{key}.jpg"
                shutil.copyfile(path.with_name("reference.jpg"), textures / filename)
                tables["world_city"].append(
                    {"id": scene, "type": 3 if m["is_home"] else 1, "artScene": m["art_scene"]}
                )
                tables["world_area"].append(
                    area(
                        key,
                        scene,
                        m["name"],
                        filename,
                        sceneSize=m["scene_size"],
                        mapOffset=m["map_offset"],
                        mapRotation=m["map_rotation"],
                    )
                )
                tables["world_area"][-1]["name"] = labels_bank[f"area_{key}"]
                objects = {}
                signs = [p["id"] for p in m["teleports"] if p["category"] == "home_roadsign"]
                for point in m["teleports"]:
                    pid = point["id"]
                    station = point["pos_id"]
                    wid = point["worldmap_id"]
                    kind = point["mark_type"]
                    obj = objects.setdefault(wid, {"id": wid, "position": point["world_pos"]})
                    if "spawn_world_pos" in point:
                        spawns[station] = {
                            "id": station,
                            "cityId": point.get("target_scene_id", scene),
                            "borthPoint": point["spawn_world_pos"],
                        }
                    if pid in signs:
                        # The plain fixture expresses the known roadsign links on this public area.
                        obj.update(
                            interactOptions=[73],
                            interactOverrideParams=[f"73#{s}" for s in signs if s != pid],
                        )
                        spawns[station]["name"] = labels_bank[f"waypoint_{pid}"]
                    else:
                        filters[kind] = {"id": kind, "name": point["mark_type_name"]}
                        entry = mark(pid, scene, kind, wid, pos=station, boss=station)
                        entry.update(name=labels_bank[f"waypoint_{pid}"], icon=point["icon"])
                        tables["world_filter_mark"].append(entry)
                tables[f"worldmap_{scene}"] = list(objects.values())
            tables["world_borthpos"] = list(spawns.values())
            tables["world_filter"] = list(filters.values())
            write_json(root / "tables.json", tables)
            out = root / "generated"
            result = export(source=root, output=out, lang="jp")
            self.assertEqual(sum(n for _, _, n in result), 44)
            for key, original in originals.items():
                regenerated = load_json(out / str(key) / "map.json")
                self.assertEqual(
                    (regenerated["width"], regenerated["height"]), tuple(original["reference_size"])
                )
                self.assertEqual(regenerated["name"], labels_bank[f"area_{key}"]["ja_JP"]["string"])
                self.assertEqual(
                    [p["id"] for p in regenerated["teleports"]], [p["id"] for p in original["teleports"]]
                )
                sx, sy = regenerated["width"] / original["width"], regenerated["height"] / original["height"]
                for before, after in zip(original["teleports"], regenerated["teleports"]):
                    for field in (
                        "category",
                        "mark_type",
                        "worldmap_id",
                        "pos_id",
                        "world_pos",
                        "target_scene_id",
                        "spawn_world_pos",
                    ):
                        self.assertEqual(after.get(field), before.get(field))
                    self.assertEqual(
                        after["name"], labels_bank[f"waypoint_{before['id']}"]["ja_JP"]["string"]
                    )
                    for field in ("pixel", "spawn_pixel"):
                        self.assertEqual(field in after, field in before)
                        if field in before:
                            self.assertAlmostEqual(after[field][0], before[field][0] * sx, delta=0.02)
                            self.assertAlmostEqual(after[field][1], before[field][1] * sy, delta=0.02)

    def test_geometry_and_tiles(self):
        for angle in (0, 90, 180, -78.847, 21.75):
            proj = Projection(1000, 750, (200.0, 120.0), (100.0, -50.0), angle)
            self.assertEqual(proj.world_to_pixel(100, -50), (500.0, 375.0))
            for x, z in ((101.0, -50.0), (99.2, 17.3), (260.0, -240.0)):
                rx, rz = proj.pixel_to_world(*proj.world_to_pixel(x, z))
                self.assertAlmostEqual(rx, x, places=10)
                self.assertAlmostEqual(rz, z, places=10)
        self.assertEqual(reference_size(2400, 1000), (1536, 640))
        with tempfile.TemporaryDirectory() as tmp:
            raw = Path(tmp) / "raw"
            raw.mkdir()
            plain_input(raw)
            ref, original = make_reference(raw / "textures", 11, "unused", (2, 2, 4))
            with ref:
                self.assertEqual(original, (8, 8))
                self.assertEqual(
                    [ref.getpixel(pt) for pt in ((2, 2), (6, 2), (2, 6), (6, 6))], [10, 245, 55, 180]
                )
            with Image.new("RGBA", (1, 1), (255, 0, 0, 128)) as source, grey(source, (1, 1)) as alpha:
                self.assertEqual(alpha.getpixel((0, 0)), 66)

    def test_failed_regeneration_and_transaction_recovery(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            raw = root / "raw"
            out = root / "dest"
            raw.mkdir()
            plain_input(raw)
            export(source=raw, output=out)
            old = digest(out / "11/map.json")
            (out / "11/notes.txt").write_text("keep", encoding="utf-8")
            (raw / "textures/UI/Texture/MiniMap/11/tex_miniMap_11_1_1.png").unlink()
            with self.assertRaises(FileNotFoundError):
                export(source=raw, output=out, include_hidden=True)
            self.assertEqual(digest(out / "11/map.json"), old)
            one, two = root / "one", root / "two"
            one.write_bytes(b"new-one")
            two.write_bytes(b"new-two")
            from map_export import output

            move = output.os.replace

            def fail(source, target):
                if source == two:
                    raise PermissionError("fixture holds second output")
                return move(source, target)

            with (
                exclusive(out),
                patch("map_export.output.os.replace", side_effect=fail),
                self.assertRaises(PermissionError),
            ):
                publish(out, {"11/map.json": one, "22/map.json": two})
            self.assertEqual(digest(out / "11/map.json"), old)
            self.assertFalse((out / ".okap-map-publication").exists())
            journal = out / ".okap-map-publication"
            journal.mkdir()
            backup = journal / "0.old"
            live = out / "11/map.json"
            backup.write_bytes(live.read_bytes())
            live.write_bytes(b"half-published")
            write_json(journal / "files.json", [{"file": "11/map.json", "old": old, "new": digest(live)}])
            with exclusive(out):
                recover(out)
            self.assertEqual(digest(live), old)
            self.assertEqual((out / "11/notes.txt").read_text("utf-8"), "keep")
            with exclusive(out):
                cli = subprocess.run(
                    [
                        sys.executable,
                        str(ROOT / "tools/extract_maps.py"),
                        "--source",
                        str(ROOT / "assets/map"),
                        "--output",
                        str(out),
                    ],
                    check=False,
                    capture_output=True,
                )
            self.assertNotEqual(cli.returncode, 0)

    def test_area_path_and_bad_tiles(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            tables = plain_input(root)
            tiles = root / "textures/UI/Texture/MiniMap/11"
            with Image.new("RGB", (3, 4)) as wrong:
                wrong.save(tiles / "tex_miniMap_11_1_1.png")
            with self.assertRaisesRegex(ValueError, "dimensions"):
                export(source=root, output=root / "generated", area_ids=(11,))
            with self.assertRaisesRegex(ValueError, "Unknown area"):
                export(source=root, output=root / "generated", area_ids=(999,))
            tables["world_area"][1]["areaMap"] = "../outside.png"
            write_json(root / "tables.json", tables)
            with self.assertRaisesRegex(ValueError, "relative texture"):
                export(source=root, output=root / "generated", area_ids=(22,))
            self.assertFalse((root / "generated/11/map.json").exists())


if __name__ == "__main__":
    unittest.main()
