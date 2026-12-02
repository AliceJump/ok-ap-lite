"""Build explicitly installable native component archives and their pinned EXE catalog."""

import argparse
import hashlib
import json
import re
import struct
import tempfile
from pathlib import Path

from pack_ocr_resources import Compressor


PACKAGES = [
    ("runtime", "高级任务"),
    ("vision", "复杂图像识别"),
    ("ocr-core", "文字检测与推理引擎"),
    ("ocr-main", "中文、日文及拉丁文字识别"),
    ("ocr-ko", "韩文识别"),
    ("ocr-regex", "名称匹配规则"),
    ("ui-locales", "其他界面语言"),
    ("maps", "地图定位与传送"),
]
BLOCK = 256 * 1024


def string(value):
    data = value.encode("utf-8")
    return struct.pack("<H", len(data)) + data


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").digest()


def make_package(source, output, name, compressor):
    files = sorted((p for p in source.rglob("*") if p.is_file()), key=lambda f: f.relative_to(source).as_posix())
    if not files:
        raise ValueError(f"Component {name} has no files")
    entries = []
    with tempfile.NamedTemporaryFile(prefix=".pack-", suffix=".tmp", dir=output, delete=False) as packed:
        temp = Path(packed.name)
        try:
            packed.write(b"OKAPKG1\0" + struct.pack("<I", len(files)))
            for path in files:
                relative = path.relative_to(source).as_posix()
                if not all(re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9_. -]*", part) and not part.endswith((".", " "))
                           for part in relative.split("/")):
                    raise ValueError(f"Invalid component path {relative}")
                hashed = hashlib.sha256()
                size = 0
                with path.open("rb") as item:
                    while data := item.read(BLOCK):
                        size += len(data)
                        hashed.update(data)
                        packed.write(compressor.block(data))
                entries.append((relative, size, hashed.digest()))
            packed.close()
            sha = digest(temp)
            target = output / f"ok-ap-{name}-{sha.hex()[:16]}.okpkg"
            if target.is_file() and digest(target) == sha:
                temp.unlink()
            else:
                temp.replace(target)
        finally:
            if not packed.closed:
                packed.close()
            temp.unlink(missing_ok=True)
    return target, sha, entries


def build(inputs, output, catalog, tag):
    if tag and not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,90}", tag):
        raise ValueError("The release tag must be a single URL-safe path segment")
    output.mkdir(parents=True, exist_ok=True)
    old_index = output / "components.json"
    old_assets = set()
    if old_index.is_file():
        old = json.loads(old_index.read_text("utf-8"))
        old_assets = {p["file"] for p in old.get("packages", [])}
    catalog.parent.mkdir(parents=True, exist_ok=True)
    codec = Compressor()
    records, summary = [], []
    try:
        for index, (name, label) in enumerate(PACKAGES):
            folder = inputs / name
            if name in ("runtime", "ui-locales") and not folder.exists():
                continue
            archive, sha, files = make_package(folder, output, name, codec)
            packed, installed = archive.stat().st_size, sum(size for _, size, _ in files)
            record = bytes([index]) + string(label) + string(archive.name) + sha
            record += struct.pack("<QQH", packed, installed, len(files))
            for relative, size, file_sha in files:
                record += string(relative) + struct.pack("<Q", size) + file_sha
            records.append(record)
            summary.append(dict(id=name, file=archive.name, sha256=sha.hex(), download_bytes=packed, installed_bytes=installed))
    finally:
        codec.close(codec.handle)
    data = b"OKACAT1\0" + string(tag) + bytes([len(records)]) + b"".join(records)
    if not catalog.exists() or catalog.read_bytes() != data:
        catalog.write_bytes(data)
    old_index.write_text(json.dumps(dict(release=tag, packages=summary), indent=2) + "\n", "utf-8")
    for asset in old_assets - {item["file"] for item in summary}:
        if re.fullmatch(r"ok-ap-[a-z-]+-[0-9a-f]{16}\.okpkg", asset):
            (output / asset).unlink(missing_ok=True)
    return summary


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--catalog", required=True, type=Path)
    parser.add_argument("--tag", default="")
    args = parser.parse_args()
    for item in build(args.input, args.output, args.catalog, args.tag):
        print(f"{item['id']}: {item['file']} ({item['download_bytes']} bytes)")
