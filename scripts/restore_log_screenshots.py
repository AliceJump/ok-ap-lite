"""Restore duplicate screenshots and optionally redraw the upstream _boxes.json overlays."""
import argparse
import filecmp
import hashlib
import json
import os
from pathlib import Path, PurePosixPath, PureWindowsPath
import shutil
import stat
import tempfile
import zipfile

MANIFEST = "screenshots_dedup_info.json"


def destination(root, name):
    if not isinstance(name, str):
        raise ValueError("Invalid entry name")
    parts = name.replace("\\", "/").split("/")
    if parts[-1:] == [""]:
        parts.pop()
    if not parts or PureWindowsPath(name).drive or PurePosixPath(name).is_absolute():
        raise ValueError(f"Invalid archive path: {name!r}")
    devices = {"con", "prn", "aux", "nul", *(f"com{i}" for i in range(1, 10)), *(f"lpt{i}" for i in range(1, 10))}
    for component in parts:
        if (component in ("", ".", "..") or ":" in component or component.endswith((" ", "."))
                or any(ord(char) < 32 for char in component)
                or component.split(".", 1)[0].lower() in devices):
            raise ValueError(f"Invalid archive path: {name!r}")
    path = root.joinpath(*parts)
    if not path.resolve().is_relative_to(root):
        raise ValueError(f"Entry outside output directory: {name!r}")
    return path


def write_stream(path, source):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as pending:
        temporary = Path(pending.name)
        try:
            shutil.copyfileobj(source, pending, 1024 * 1024)
            pending.flush()
        except BaseException:
            pending.close()
            temporary.unlink(missing_ok=True)
            raise
    try:
        if path.exists():
            if not path.is_file() or not filecmp.cmp(path, temporary, shallow=False):
                raise FileExistsError(f"Different existing file: {path}")
        else:
            # Hard links fail if another process wins the race to publish the file.
            try:
                os.link(temporary, path)
            except FileExistsError:
                if not path.is_file() or not filecmp.cmp(path, temporary, shallow=False):
                    raise
            except OSError:
                # FAT and some network volumes do not support hard links.
                with temporary.open("rb") as copied, path.open("xb") as target:
                    try:
                        shutil.copyfileobj(copied, target, 1024 * 1024)
                    except BaseException:
                        target.close()
                        path.unlink(missing_ok=True)
                        raise
    finally:
        temporary.unlink(missing_ok=True)


def md5(path):
    digest = hashlib.md5(usedforsecurity=False)
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def redraw(root, sidecar, included):
    from PIL import Image, ImageDraw, ImageFont

    data = json.loads(sidecar.read_text(encoding="utf-8"))
    stem = sidecar.name.removesuffix("_boxes.json")
    parent = sidecar.parent.relative_to(root)
    candidates = [(parent / f"{stem}{suffix}").as_posix() for suffix in ("_original.png", ".png")]
    source_name = next((name for name in candidates if name.casefold() in included), None)
    if source_name is None:
        return False
    original = destination(root, source_name)
    fonts = Path(os.environ.get("WINDIR", "")) / "Fonts"
    font = None
    for name in ("msyh.ttc", "msyh.ttf", "simsun.ttc", "arial.ttf"):
        if (fonts / name).is_file():
            font = ImageFont.truetype(str(fonts / name), 30)
            break
    if font is None:
        font = ImageFont.load_default(size=30)
    with Image.open(original) as source:
        image = source.convert("RGB")
    draw = ImageDraw.Draw(image)
    for box in data.get("boxes", []):
        x, y = box["x"], box["y"]
        width, height = box["width"], box["height"]
        if width <= 0 or height <= 0:
            continue
        color = tuple(box["color"][:3])
        draw.rectangle((x, y, x + width, y + height), outline=color, width=2)
        draw.multiline_text((x, y + height + 8), str(box["text"]), fill=color, font=font,
                            stroke_width=1, stroke_fill="black")
    with tempfile.TemporaryFile() as temp:
        image.save(temp, "PNG")
        temp.seek(0)
        write_stream(destination(root, (parent / f"{stem}_boxed.png").as_posix()), temp)
    return True


def restore(archive, output, rebuild=True):
    root = output.resolve()
    root.mkdir(parents=True, exist_ok=True)
    included = set()
    sidecars = []
    with zipfile.ZipFile(archive) as zipped:
        for info in zipped.infolist():
            path = destination(root, info.filename)
            if stat.S_ISLNK(info.external_attr >> 16):
                raise ValueError("Archive contains a symbolic link")
            if info.is_dir():
                path.mkdir(parents=True, exist_ok=True)
                continue
            name = path.relative_to(root).as_posix()
            if name.casefold() in included:
                raise ValueError("Duplicate archive entry")
            included.add(name.casefold())
            with zipped.open(info) as stream:
                write_stream(path, stream)
            if path.name.endswith("_boxes.json"):
                sidecars.append(path)
    count = 0
    manifest = root / MANIFEST
    if MANIFEST in included:
        data = json.loads(manifest.read_text(encoding="utf-8"))
        if data.get("format") != 1:
            raise ValueError("Unknown duplicate manifest format")
        for item in data.get("duplicates", []):
            kept = destination(root, item["kept"])
            duplicate = destination(root, item["duplicate"])
            if kept.relative_to(root).as_posix().casefold() not in included:
                raise ValueError("The retained image is missing from the archive")
            if md5(kept) != item["hash"]:
                raise ValueError("Retained image checksum mismatch")
            with kept.open("rb") as stream:
                write_stream(duplicate, stream)
            included.add(duplicate.relative_to(root).as_posix().casefold())
            count += 1
    rebuilt = sum(redraw(root, path, included) for path in sidecars) if rebuild else 0
    return count, rebuilt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("zip_path", type=Path)
    parser.add_argument("output_dir", type=Path, nargs="?")
    parser.add_argument("--no-rebuild-boxed", action="store_true")
    args = parser.parse_args()
    output = args.output_dir or args.zip_path.with_name(args.zip_path.stem + "_restored")
    try:
        duplicates, boxed = restore(args.zip_path, output, not args.no_rebuild_boxed)
    except (OSError, ValueError, KeyError, TypeError, ImportError, zipfile.BadZipFile) as error:
        parser.exit(1, f"Restore failed: {error}\n")
    print(f"{output}  ({duplicates} duplicate images restored, {boxed} boxed images rebuilt)")


if __name__ == "__main__":
    main()
