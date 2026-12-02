"""Projection and grayscale references used by the native map recognizer."""

import math
from dataclasses import dataclass
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

MAX_REFERENCE_SIDE = 1536


def vector(value, length, label):
    parts = value.split("|") if isinstance(value, str) else value
    if not isinstance(parts, (list, tuple)) or len(parts) < length:
        raise ValueError(f"{label} requires {length} coordinates")
    result = tuple(float(v) for v in parts[:length])
    if not all(map(math.isfinite, result)):
        raise ValueError(f"Non-finite coordinate in {label}")
    return result


@dataclass(frozen=True)
class Projection:
    width: int
    height: int
    scene_size: tuple
    offset: tuple
    rotation: float

    def __post_init__(self):
        if min(self.width, self.height, *self.scene_size) <= 0 or not math.isfinite(self.rotation):
            raise ValueError("Map and scene dimensions must be positive and rotation must be finite")

    def world_to_pixel(self, x, z):
        angle = math.radians(self.rotation)
        c, s = math.cos(angle), math.sin(angle)
        dx, dz = x - self.offset[0], z - self.offset[1]
        scale = self.width / self.scene_size[0]
        return self.width / 2 + scale * (c * dx + s * dz), self.height / 2 - scale * (c * dz - s * dx)

    def pixel_to_world(self, x, y):
        units = self.scene_size[0] / self.width
        dx, dz = (x - self.width / 2) * units, (self.height / 2 - y) * units
        angle = math.radians(self.rotation)
        c, s = math.cos(angle), math.sin(angle)
        return self.offset[0] + c * dx - s * dz, self.offset[1] + s * dx + c * dz


def reference_size(width, height):
    if min(width, height) <= 0:
        raise ValueError("Empty map texture")
    scale = min(1, MAX_REFERENCE_SIDE / max(width, height))
    return max(1, round(width * scale)), max(1, round(height * scale))


def grey(image, size):
    if "A" in image.getbands() or "transparency" in image.info:
        rgba = image.convert("RGBA")
        result = Image.new("L", image.size, 55)
        result.paste(rgba.convert("L"), mask=rgba.getchannel("A"))
    else:
        result = image.convert("L")
    return result.resize(size, Image.Resampling.LANCZOS) if result.size != size else result


def texture_path(root, relative):
    # Texture fields always describe assets under the caller's plain image directory.
    relative = Path(str(relative).replace("\\", "/"))
    if relative.is_absolute() or relative.drive or ".." in relative.parts:
        raise ValueError(f"Invalid relative texture path {relative}")
    result = (root / relative).resolve()
    if not result.is_relative_to(root.resolve()):
        raise ValueError(f"Texture outside input directory: {relative}")
    return result


def tile_path(textures, area, row, col):
    name = f"tex_miniMap_{area}_{row}_{col}.png"
    for prefix in (Path("UI/Texture/MiniMap"), Path()):
        candidate = texture_path(textures, prefix / str(area) / name)
        if candidate.is_file():
            return candidate
    return texture_path(textures, Path(str(area)) / name)


def make_reference(texture_root, area, map_name, grid):
    if not grid:
        with Image.open(texture_path(texture_root, map_name)) as texture:
            return grey(texture, reference_size(*texture.size)), texture.size
    rows, columns, tile_size = grid
    if min(rows, columns, tile_size) < 1:
        raise ValueError(f"Invalid tile grid for area {area}")
    original = columns * tile_size, rows * tile_size
    w, h = reference_size(*original)
    out = Image.new("L", (w, h))
    for row in range(rows):
        top, bottom = round(row * h / rows), round((row + 1) * h / rows)
        for col in range(columns):
            left, right = round(col * w / columns), round((col + 1) * w / columns)
            path = tile_path(texture_root, area, row, col)
            with Image.open(path) as tile:
                if tile.size != (tile_size, tile_size):
                    raise ValueError(f"Unexpected dimensions in {path}: {tile.size}")
                if right > left and bottom > top:
                    out.paste(grey(tile, (right - left, bottom - top)), (left, top))
    return out, original


def projected(point, projection, *, published=False):
    """A published world coordinate has four decimals; retain matching original pixel precision."""
    result = dict(point)
    for world, pixel in (("world_pos", "pixel"), ("spawn_world_pos", "spawn_pixel")):
        if world not in point:
            if world == "world_pos":
                raise ValueError(f"Missing world position for waypoint {point.get('id')}")
            continue
        x, y, z = vector(point[world], 3, world)
        if not published:
            result[world] = [round(x, 4), round(y, 4), round(z, 4)]
        if pixel == "spawn_pixel" and point.get("category") == "cross_map_transfer":
            result.pop(pixel, None)
            result.pop(pixel + "_int", None)
            continue
        xy = projection.world_to_pixel(x, z)
        displayed = [round(v, 2) for v in xy]
        rounded = [round(v) for v in xy]
        if published and pixel in point:
            original = vector(point[pixel], 2, pixel)
            tolerance = 0.0051 + math.sqrt(2) * 0.00005 * projection.width / projection.scene_size[0]
            if all(abs(a - b) <= tolerance for a, b in zip(original, xy)):
                displayed = list(point[pixel])
                old = point.get(pixel + "_int")
                if (
                    isinstance(old, list)
                    and len(old) == 2
                    and all(isinstance(v, int) and abs(v - f) <= 0.5 + tolerance for v, f in zip(old, xy))
                ):
                    rounded = list(old)
        result[pixel], result[pixel + "_int"] = displayed, rounded
    return result


def overlay(reference, meta, path):
    colours = {
        "transfer_node": "#ff3232",
        "sub_transfer_node": "#00e1ff",
        "cross_map_transfer": "#ff6eb4",
        "home_roadsign": "#ff3c3c",
        "commission": "#ffdc00",
        "abyss_tower": "#f050ff",
        "boss": "#ff8c00",
        "mythical_boss": "#b950ff",
    }
    image = reference.convert("RGB")
    draw = ImageDraw.Draw(image)
    for font in ("msyh.ttc", "NotoSansCJK-Regular.ttc", "DejaVuSans.ttf"):
        try:
            face = ImageFont.truetype(font, 17)
            break
        except OSError:
            pass
    else:
        face = ImageFont.load_default()
    sx, sy = image.width / meta["width"], image.height / meta["height"]
    for point in meta["teleports"]:
        x, y = round(point["pixel"][0] * sx), round(point["pixel"][1] * sy)
        colour = colours.get(point["category"], "#5ae678")
        draw.line((x - 5, y, x + 5, y), fill=colour, width=2)
        draw.line((x, y - 5, x, y + 5), fill=colour, width=2)
        draw.text(
            (x + 7, y - 10),
            f"{point['id']} {point['name']}",
            font=face,
            fill=colour,
            stroke_width=1,
            stroke_fill="black",
        )
    image.save(path, format="PNG")
