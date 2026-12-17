"""Build the uncompressed starter or the optional native host from the same entry point."""

import argparse
import os
import re
import shutil
import struct
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "src"
VISION_SOURCES = {"daily/vision_plugin.cpp", "daily/uid_plugin.cpp"}
STARTER_EXCLUDES = {"gameplay.cpp", "management/provider.cpp",
                    "collection/ocr.cpp", "collection/ocr_model.cpp", "collection/ocr_boxes.cpp",
                    "jenga/jenga.cpp", "jenga/hud.cpp", "uid_overlay.cpp", "uid_patch.cpp"}


def _compile_rc_fallback(rc_path: Path, out_res: Path, base_dir: Path) -> None:
    def record(type_id: int, name_id: int, payload: bytes) -> bytes:
        hdr = struct.pack(
            "<IIHHHHIBBHII",
            len(payload), 32,
            0xFFFF, type_id,
            0xFFFF, name_id,
            0, 0x30, 0x10, 0x0409, 0, 0,
        )
        pad = b"\x00" * ((4 - (len(payload) % 4)) % 4)
        return hdr + payload + pad

    chunks = [struct.pack("<IIHHHHIIII", 0, 32, 0xFFFF, 0, 0xFFFF, 0, 0, 0, 0, 0)]
    next_icon_id = 1
    type_map = {"RCDATA": 10, "MANIFEST": 24}
    for raw_line in rc_path.read_text(encoding="utf-8").splitlines():
        line = raw_line.strip()
        if not line or line.startswith(("//", "#")):
            continue
        m = re.match(r'^(\d+)\s+([A-Za-z0-9_]+)\s+"([^"]+)"$', line)
        if not m:
            raise ValueError(f"Unsupported .rc directive without rc.exe: {line}")
        res_id = int(m.group(1))
        kind = m.group(2).upper()
        asset = (base_dir / m.group(3)).read_bytes()
        if kind == "ICON":
            reserved, ico_type, count = struct.unpack_from("<HHH", asset, 0)
            if reserved != 0 or ico_type != 1 or count < 1:
                raise ValueError("Invalid ICO header")
            grp = [struct.pack("<HHH", 0, 1, count)]
            for idx in range(count):
                w, h, cc, rsv, planes, bpp, sz, off = struct.unpack_from("<BBBBHHII", asset, 6 + idx * 16)
                icon_id = next_icon_id
                next_icon_id += 1
                chunks.append(record(3, icon_id, asset[off : off + sz]))
                grp.append(struct.pack("<BBBBHHIH", w, h, cc, rsv, planes or 1, bpp or 32, sz, icon_id))
            chunks.append(record(14, res_id, b"".join(grp)))
        else:
            type_id = int(kind) if kind.isdigit() else type_map[kind]
            chunks.append(record(type_id, res_id, asset))
    out_res.write_bytes(b"".join(chunks))


def sources(starter, build_dir):
    manifest = build_dir / "include/runtime_sources.txt"
    files = [ROOT / line for line in manifest.read_text("ascii").splitlines() if line]
    for file in files:
        relative = file.relative_to(SOURCE).as_posix()
        if relative in VISION_SOURCES or relative.startswith("jenga/vision/"):
            continue
        if starter:
            if relative in STARTER_EXCLUDES or relative.startswith(("combat/", "schedule/", "import/", "notifications/", "orders/", "map/", "route/", "patrol/", "workshop/", "rhythm", "treasure")):
                continue
            if relative.startswith("daily/") and relative != "daily/json.cpp":
                continue
        elif relative == "base/runtime.cpp":
            continue
        yield file


def build(variant, build_dir, output, zig, work_dir):
    starter = variant == "starter"
    definition = "OKAP_STARTER" if starter else "OKAP_RUNTIME_LIBRARY"
    include = build_dir / "include"
    work_dir.mkdir(parents=True, exist_ok=True)
    output.parent.mkdir(parents=True, exist_ok=True)
    if zig:
        lto = "-flto" if starter else "-flto=thin"
        compile_flags = [zig, "c++", "-target", "x86_64-windows-gnu", "-std=c++17", "-Oz", lto,
                         "-ffunction-sections", "-fdata-sections", "-DUNICODE", "-D_UNICODE", "-D" + definition,
                         "-I" + str(SOURCE), "-I" + str(include)]
    else:
        compile_flags = ["cl.exe", "/nologo", "/std:c++17", "/O1", "/GL", "/Gy", "/Gw", "/MT", "/EHsc",
                         "/utf-8", "/DUNICODE", "/D_UNICODE", "/D" + definition, "/I" + str(SOURCE), "/I" + str(include)]

    def compile_one(file):
        obj = work_dir / (file.relative_to(SOURCE).as_posix().replace("/", "_") + ".obj")
        cmd = [*compile_flags, "-c", str(file), "-o", str(obj)] if zig else [
            *compile_flags, "/c", str(file), "/Fo" + str(obj)]
        subprocess.run(cmd, check=True, cwd=work_dir)
        return str(obj)

    with ThreadPoolExecutor(max_workers=min(4, os.cpu_count() or 1)) as pool:
        objects = list(pool.map(compile_one, sources(starter, build_dir)))
    with tempfile.TemporaryDirectory(prefix="link-", dir=output.parent) as tmp:
        target = Path(tmp) / output.name
        rc = build_dir / "tray.rc"
        if zig:
            # Zig 0.14.1 full-LTO links can skip C++ catch/cleanup handlers when a suspended order resumes.
            lto = "-flto" if starter else "-flto=thin"
            link = [zig, "c++", "-target", "x86_64-windows-gnu", "-Oz", lto, "-s", "-static",
                    "-Wl,--gc-sections", "-luser32", "-lgdi32", "-limm32"]
            if starter:
                link.extend(["-municode", "-Wl,--subsystem,windows"])
                objects.append(str(rc))
            else:
                link.append("-shared")
            subprocess.run([*link, *objects, "-o", str(target)], cwd=build_dir, check=True)
        else:
            link = ["link.exe", "/nologo", "/LTCG", "/INCREMENTAL:NO", "/OPT:REF,ICF", "/Brepro",
                    "/OUT:" + str(target), "user32.lib", "gdi32.lib", "imm32.lib"]
            if starter:
                resource = Path(tmp) / "tray.res"
                if shutil.which("rc.exe"):
                    subprocess.run(["rc.exe", "/nologo", "/fo", str(resource), str(rc)], cwd=build_dir, check=True)
                else:
                    _compile_rc_fallback(rc, resource, build_dir)
                objects.append(str(resource))
                link.append("/SUBSYSTEM:WINDOWS")
            else:
                link.extend(["/DLL", "/IMPLIB:" + str(Path(tmp) / "native.lib")])
            subprocess.run([*link, *objects], cwd=build_dir, check=True)
        # All linked files stay private until the finished PE replaces the previous output.
        os.replace(target, output)
    print(f"{variant}: {output} ({output.stat().st_size:,} bytes)", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--variant", choices=("runtime", "starter"), required=True)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--work-dir", type=Path)
    parser.add_argument("--zig")
    args = parser.parse_args()
    folder = args.build_dir.resolve()
    compiler = shutil.which(args.zig) if args.zig else None
    if args.zig and not compiler:
        parser.error(f"Zig was not found at {args.zig}")
    build(args.variant, folder, args.output.resolve(), compiler,
          (args.work_dir or (folder / ("obj-" + args.variant))).resolve())
