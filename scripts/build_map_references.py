"""Compile regional SIFT reference data with the exact native detector used by this build."""
import argparse
import ctypes
import json
import os
import struct
import tempfile
import zlib
from pathlib import Path

from PIL import Image


def encode_reference(area_id, width, height, count, xy, descriptors):
    if not 12 <= count <= 65536 or len(xy) != count * 8 or len(descriptors) != count * 128:
        raise ValueError("Invalid SIFT reference dimensions")
    fields = struct.pack("<IIII", area_id, width, height, count)
    # Bin positions have different distributions. Keep all bits from each bin,
    # grouping corresponding bytes from four cells before lossless DEFLATE.
    stream = zlib.compressobj(9)
    chunks = [stream.compress(xy)]
    for lane in range(32):
        chunks.append(stream.compress(descriptors[lane::32]))
    chunks.append(stream.flush())
    packed = b"".join(chunks)
    if len(packed) >= len(xy) + len(descriptors):
        return b"OKAPSFT1" + fields + xy + descriptors
    return b"OKAPSFT2" + fields + packed


def build(dll: Path, maps: Path, output: Path) -> list[Path]:
    library = ctypes.CDLL(str(dll.resolve(strict=True)), winmode=0x800)
    library.okap_map_abi.restype = ctypes.c_int
    if library.okap_map_abi() != 3:
        raise ValueError("Unexpected native map ABI")
    emit_type = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint)
    compile_reference = library.okap_map_compile_reference
    compile_reference.argtypes = [
        ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, emit_type, ctypes.c_void_p
    ]
    compile_reference.restype = ctypes.c_int
    products = []
    for manifest in sorted(maps.glob("*/map.json")):
        area = json.loads(manifest.read_text("utf-8"))
        area_id, atlas_w, atlas_h = area["area_id"], area["width"], area["height"]
        if manifest.parent.name != str(area_id) or min(area_id, atlas_w, atlas_h) <= 0:
            raise ValueError(f"Invalid atlas identity in {manifest}")
        with Image.open(manifest.with_name("reference.jpg")) as image:
            # JPEG luminance matches IMREAD_GRAYSCALE on the source atlas, without a second RGB conversion.
            image.draft("L", image.size)
            gray = image.convert("L")
            if list(gray.size) != area["reference_size"]:
                raise ValueError(f"Unexpected reference size for {area_id}")
            raster = gray.tobytes()
        parts = []

        @emit_type
        def emit(_, xy, descriptors, count):
            if parts or not 12 <= count <= 65536:
                return 0
            parts.append(encode_reference(
                area_id, atlas_w, atlas_h, count,
                ctypes.string_at(xy, count * 2 * 4), ctypes.string_at(descriptors, count * 128),
            ))
            return 1

        if compile_reference(raster, gray.width, gray.height, atlas_w, atlas_h, emit, None) != 1 or not parts:
            raise RuntimeError(f"Could not compile exact atlas descriptors for {area_id}")
        target = output / str(area_id) / "reference.sift"
        target.parent.mkdir(parents=True, exist_ok=True)
        temp = None
        try:
            with tempfile.NamedTemporaryFile(dir=target.parent, prefix=".sift-", delete=False) as f:
                temp = Path(f.name)
                f.writelines(parts)
            os.replace(temp, target)
        finally:
            if temp:
                temp.unlink(missing_ok=True)
        products.append(target)
    if not products:
        raise ValueError("No map.json found")
    return products


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("dll", "maps", "output"):
        parser.add_argument("--" + arg, required=True, type=Path)
    args = parser.parse_args()
    build(args.dll, args.maps, args.output)
