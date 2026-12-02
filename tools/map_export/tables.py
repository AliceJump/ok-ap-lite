"""Join plain area, filter, world-object and spawn tables into runtime map records."""

import json
import math
from dataclasses import dataclass

from .geometry import Projection, projected, texture_path, tile_path, vector

CATEGORIES = {
    2: "transfer_node",
    44: "sub_transfer_node",
    19: "commission",
    201: "abyss_tower",
    11: "boss",
    96: "mythical_boss",
    10: "dungeon",
    15: "boss_dungeon",
    41: "kibo_duel_center",
}
CATEGORY_ORDER = (
    "transfer_node",
    "sub_transfer_node",
    "cross_map_transfer",
    "home_roadsign",
    "commission",
    "abyss_tower",
    "boss",
    "mythical_boss",
    "dungeon",
    "boss_dungeon",
)
LANGS = {
    "chs": "zh_CN",
    "cn": "zh_CN",
    "zh_cn": "zh_CN",
    "cht": "zh_TW",
    "zh_tw": "zh_TW",
    "jp": "ja_JP",
    "ja": "ja_JP",
    "ja_jp": "ja_JP",
    "en": "en_US",
    "en_us": "en_US",
    "kr": "ko_KR",
    "ko_kr": "ko_KR",
    "es": "es_ES",
    "es_es": "es_ES",
}


def language(name):
    key = str(name).replace("-", "_").lower()
    if key not in LANGS:
        raise ValueError(f"Unknown map language {name}")
    return LANGS[key]


def load_json(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def integer(value):
    if isinstance(value, bool) or not isinstance(value, (str, int, float)):
        raise TypeError(f"Expected an integer, got {value!r}")
    result = int(value)
    if isinstance(value, float) and result != value:
        raise ValueError(f"Expected an integer, got {value!r}")
    return result


def unique_by_id(rows):
    result = {}
    for row in rows:
        key = integer(row["id"])
        if key in result:
            raise ValueError(f"Duplicate table row ID {key}")
        result[key] = row
    return result


class Tables:
    def __init__(self, source):
        self.folder = source if source.is_dir() else source.parent
        bundle = source if source.is_file() else source / "tables.json"
        self.data = load_json(bundle) if bundle.is_file() else {}
        if not isinstance(self.data, dict):
            raise TypeError("tables.json must contain named tables")
        self.plain_language = self.data.get("language")
        self.data = self.data.get("tables", self.data)
        if not isinstance(self.data, dict):
            raise TypeError("Invalid tables object")
        if (self.folder / "tables").is_dir():
            self.folder = self.folder / "tables"
        self.cache = {}

    def rows(self, name, optional=False):
        if name not in self.cache:
            if name in self.data:
                data = self.data[name]
            else:
                path = self.folder / (name + ".json")
                if optional and not path.is_file():
                    return []
                data = load_json(path)
            rows = data.get("rows") if isinstance(data, dict) else data
            if not isinstance(rows, list) or not all(isinstance(r, dict) for r in rows):
                raise ValueError(f"Invalid JSON rows in {name}")
            self.cache[name] = rows
        return self.cache[name]


class Names:
    def __init__(self, bank, selected, plain_language, *, replace_plain=False):
        self.book = dict(bank)
        self.selected = language(selected)
        self.plain_language = language(plain_language)
        self.replace_plain = replace_plain

    def label(self, field, key=None):
        entries = dict(self.book.get(key, {})) if key else {}
        if isinstance(field, dict):
            for locale, text in field.items():
                locale = language(locale)
                text = text.get("string") if isinstance(text, dict) else text
                if isinstance(text, str) and text.strip():
                    entries[locale] = {"string": text.strip()}
        elif isinstance(field, str) and field.strip():
            stored = entries.get(self.plain_language, {})
            if self.replace_plain or not stored or (isinstance(stored, dict) and not stored.get("string")):
                entries[self.plain_language] = {"string": field.strip()}
        elif field is not None and field != "":
            raise ValueError(f"Expected a localized name for {key or 'table row'}")
        if key and entries:
            self.book[key] = entries
        for code in dict.fromkeys((self.selected, self.plain_language, "zh_CN", "ja_JP", *entries)):
            text = entries.get(code, {})
            text = text.get("string") if isinstance(text, dict) else text
            if isinstance(text, str) and text.strip():
                return text.strip()
        return ""


def tokens(value):
    if isinstance(value, (list, tuple)):
        return [str(v).strip() for v in value]
    return [s.strip() for s in str(value or "").split("|") if s.strip()]


def position(row, field):
    raw = row.get(field)
    if raw in (None, "", []):
        return None
    return list(vector(raw, 3, field))


def roadsigns(scene, objects, spawns, names):
    signs = []
    for obj in objects.values():
        if "73" not in tokens(obj.get("interactOptions")):
            continue
        targets = {
            int(s[3:])
            for s in tokens(obj.get("interactOverrideParams"))
            if s.startswith("73#") and s[3:].isascii() and s[3:].isdigit()
        }
        if targets:
            signs.append((obj, targets))
    destinations = set().union(*(targets for _, targets in signs))
    result = []
    for obj, targets in signs:
        world = position(obj, "position")
        if world is None:
            continue
        candidates = []
        for target in sorted((destinations - targets) or destinations):
            spawn = spawns.get(target)
            if not spawn or integer(spawn.get("cityId", -1)) != scene:
                continue
            coords = position(spawn, "borthPoint")
            if coords:
                candidates.append((math.hypot(coords[0] - world[0], coords[2] - world[2]), target, coords))
        if not candidates:
            continue
        _, target, coords = min(candidates)
        name = names.label(spawns[target].get("name"), f"waypoint_{target}") or f"home_roadsign_{target}"
        result.append(
            {
                "id": target,
                "name": name,
                "category": "home_roadsign",
                "mark_type": 100,
                "mark_type_name": "家园路牌传送",
                "worldmap_id": integer(obj["id"]),
                "pos_id": target,
                "world_pos": world,
                "spawn_world_pos": coords,
                "icon": "UI/Icon/MapNode/tex_icon_mapnode_homejump.png",
            }
        )
    return result


def waypoints(tables, names, scene, home, include_hidden):
    objects = unique_by_id(tables.rows(f"worldmap_{scene}", optional=True))
    marks = tables.rows("world_filter_mark")
    filters = unique_by_id(tables.rows("world_filter", optional=True))
    spawns = unique_by_id(tables.rows("world_borthpos", optional=True))
    result = []
    for mark in marks:
        if integer(mark["worldId"]) != scene or (integer(mark.get("showIf", 0)) != 0 and not include_hidden):
            continue
        kind = integer(mark["markType"])
        if kind not in CATEGORIES:
            continue
        target = integer(mark.get("bossPosId" if kind in (11, 96) else "posId", 0))
        worldmap = integer(mark.get("worldmapId", 0))
        coords = position(objects.get(worldmap, {}), "position")
        if target <= 0 or coords is None:
            continue
        key = integer(mark["id"])
        name = names.label(mark.get("name"), f"waypoint_{key}")
        if not name:
            raise ValueError(f"Waypoint {key} in scene {scene} has no readable name")
        point = {
            "id": key,
            "name": name,
            "category": CATEGORIES[kind],
            "mark_type": kind,
            "mark_type_name": names.label(filters.get(kind, {}).get("name")),
            "worldmap_id": worldmap,
            "pos_id": target,
            "world_pos": coords,
            "icon": str(mark.get("icon") or ""),
        }
        spawn = spawns.get(target)
        if spawn:
            target_scene = integer(spawn.get("cityId", scene))
            if target_scene != scene:
                point.update(category="cross_map_transfer", target_scene_id=target_scene)
            if (birth := position(spawn, "borthPoint")) is not None:
                point["spawn_world_pos"] = birth
        result.append(point)
    if home:
        result.extend(roadsigns(scene, objects, spawns, names))
    unique_by_id(result)
    return sorted(
        result,
        key=lambda p: (
            CATEGORY_ORDER.index(p["category"]) if p["category"] in CATEGORY_ORDER else 99,
            p["id"],
        ),
    )


@dataclass
class Area:
    key: int
    scene: int
    name: str
    art: str
    home: bool
    map_name: str
    grid: list | None
    size: tuple
    offset: tuple
    rotation: float
    points: list

    def metadata(self, original, ref_size):
        width, height = original
        projection = Projection(width, height, self.size, self.offset, self.rotation)
        return {
            "area_id": self.key,
            "scene_id": self.scene,
            "name": self.name,
            "art_scene": self.art,
            "width": width,
            "height": height,
            "reference_size": list(ref_size),
            "is_home": self.home,
            "tiled": self.grid is not None,
            "tile_grid": self.grid,
            "map_offset": list(self.offset),
            "map_rotation": self.rotation,
            "scene_size": list(self.size),
            "coordinate_origin": "top_left",
            "teleports": [projected(p, projection) for p in self.points],
        }


def select_areas(tables, names, textures, ids, include_all, include_hidden):
    cities = unique_by_id(tables.rows("world_city"))
    candidates = {}
    for key, row in unique_by_id(tables.rows("world_area")).items():
        if key < 1:
            raise ValueError(f"Expected a positive area ID, got {key}")
        if ids and key not in ids:
            continue
        scene = integer(row["sceneId"])
        city = cities.get(scene, {})
        city_type = integer(city.get("type", 0))
        name = names.label(row.get("name"), f"area_{key}")
        if (
            not ids
            and not include_all
            and (integer(row.get("mainArea", 0)) or not name or city_type not in (1, 3))
        ):
            continue
        map_name = str(row.get("areaMap") or "").strip().replace("\\", "/")
        if map_name.startswith("/UI/Texture/MiniMap/"):
            map_name = map_name[1:]
        if not map_name or map_name.endswith("tex_miniMap_General.png"):
            continue
        grid = [integer(n) for n in tokens(row.get("cellInfo"))] or None
        if grid and (len(grid) != 3 or min(grid) < 1):
            raise ValueError(f"Invalid cellInfo for area {key}")
        first = tile_path(textures, key, 0, 0) if grid else texture_path(textures, map_name)
        if not first.is_file():
            if ids:
                raise FileNotFoundError(first)
            continue
        home = city_type == 3
        points = waypoints(tables, names, scene, home, include_hidden)
        if not ids and not include_all and not grid and not points:
            continue
        area = Area(
            key,
            scene,
            name or str(key),
            str(city.get("artScene") or ""),
            home,
            map_name,
            grid,
            vector(row["sceneSize"], 2, "sceneSize"),
            vector(row["mapOffset"], 2, "mapOffset"),
            float(row.get("mapRotation", 0)),
            points,
        )
        # The same single texture may occur in mirrored scenes. Explicit IDs always keep the requested area.
        group = (key,) if ids or grid else (map_name,)
        previous = candidates.get(group)
        if previous is None or (len(points), -scene) > (len(previous.points), -previous.scene):
            candidates[group] = area
    return sorted(candidates.values(), key=lambda a: a.key)
