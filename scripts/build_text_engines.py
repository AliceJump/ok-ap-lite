"""Build native okap-ocr.dll and minimal non-JIT UTF-16 libpcre2-16-0.dll for Windows x64."""

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

PCRE2_ARCHIVE = "pcre2-10.49.tar.bz2"
PCRE2_URL = "https://github.com/PCRE2Project/pcre2/releases/download/pcre2-10.49/pcre2-10.49.tar.bz2"
PCRE2_SHA256 = "53c156e1ba416a20da8e65395daa132da0d80e76910424caca3fcdae7831d384"
PCRE2_DEF = """\
LIBRARY libpcre2-16-0.dll
EXPORTS
    pcre2_compile_16
    pcre2_code_free_16
    pcre2_get_error_message_16
    pcre2_match_data_create_16
    pcre2_match_data_free_16
    pcre2_match_16
"""


def _digest(path: Path) -> str:
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def _obtain(cache: Path, name: str, url: str, expected_sha256: str, offline: bool) -> Path:
    cache.mkdir(parents=True, exist_ok=True)
    target = cache / name
    if target.is_file() and _digest(target) == expected_sha256:
        return target
    if offline:
        raise SystemExit(f"Offline dependency missing or hash mismatch: {target}")
    with tempfile.NamedTemporaryFile(dir=cache, delete=False) as tmp:
        stage = Path(tmp.name)
    try:
        with urllib.request.urlopen(url, timeout=90) as src, stage.open("wb") as dst:
            shutil.copyfileobj(src, dst)
        if _digest(stage) != expected_sha256:
            raise SystemExit(f"Dependency hash mismatch: {name}")
        stage.replace(target)
    finally:
        stage.unlink(missing_ok=True)
    return target


def _find_tool(name: str, python_exe: Path | None = None) -> str:
    if python_exe:
        candidates = (
            python_exe.with_name(name),
            python_exe.parent.parent / "Lib/site-packages/cmake/data/bin" / name,
        )
        for candidate in candidates:
            if candidate.is_file():
                return str(candidate)
    found = shutil.which(name)
    if found:
        return found
    raise SystemExit(f"Required build tool not found on PATH: {name}")


def _write_if_changed(path: Path, data: bytes) -> bool:
    if path.is_file() and path.read_bytes() == data:
        return False
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(path.suffix + ".tmp")
    tmp.write_bytes(data)
    tmp.replace(path)
    return True


def build_ocr_engine(work: Path, output_dir: Path, zig: str | None) -> Path:
    engine_dir = ROOT / "src/collection/engine"
    obj_dir = work / ("ocr-zig" if zig else "ocr-msvc")
    obj_dir.mkdir(parents=True, exist_ok=True)
    base_cpp = engine_dir / "okap_ocr.cpp"
    avx2_cpp = engine_dir / "okap_ocr_avx2.cpp"
    out_dll = output_dir / "okap-ocr.dll"
    out_dll.parent.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="okap-ocr-", dir=out_dll.parent) as tmp:
        staged = Path(tmp) / "okap-ocr.dll"
        if zig:
            base_obj = obj_dir / "okap_ocr.obj"
            avx2_obj = obj_dir / "okap_ocr_avx2.obj"
            common = [
                zig, "c++", "-target", "x86_64-windows-gnu", "-std=c++17", "-Oz", "-flto=thin",
                "-ffunction-sections", "-fdata-sections", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX",
                "-DWIN32_LEAN_AND_MEAN", "-I" + str(engine_dir), "-c",
            ]
            subprocess.run([*common, str(base_cpp), "-o", str(base_obj)], check=True, cwd=obj_dir)
            subprocess.run([*common, "-mavx2", "-mfma", str(avx2_cpp), "-o", str(avx2_obj)], check=True, cwd=obj_dir)
            subprocess.run(
                [
                    zig, "c++", "-target", "x86_64-windows-gnu", "-Oz", "-flto=thin", "-s", "-static", "-shared",
                    "-Wl,--gc-sections", str(base_obj), str(avx2_obj), "-o", str(staged),
                ],
                check=True,
                cwd=obj_dir,
            )
        else:
            base_obj = obj_dir / "okap_ocr.obj"
            avx2_obj = obj_dir / "okap_ocr_avx2.obj"
            common = [
                "cl.exe", "/nologo", "/std:c++17", "/O2", "/GL", "/Gy", "/Gw", "/MT", "/EHsc", "/utf-8",
                "/DUNICODE", "/D_UNICODE", "/DNOMINMAX", "/DWIN32_LEAN_AND_MEAN", "/I" + str(engine_dir), "/c",
            ]
            subprocess.run([*common, str(base_cpp), "/Fo" + str(base_obj)], check=True, cwd=obj_dir)
            subprocess.run([*common, "/arch:AVX2", str(avx2_cpp), "/Fo" + str(avx2_obj)], check=True, cwd=obj_dir)
            subprocess.run(
                [
                    "link.exe", "/nologo", "/LTCG", "/INCREMENTAL:NO", "/OPT:REF,ICF", "/Brepro", "/DLL",
                    "/IMPLIB:" + str(Path(tmp) / "okap_ocr.lib"), str(base_obj), str(avx2_obj),
                    "/OUT:" + str(staged),
                ],
                check=True,
                cwd=obj_dir,
            )
        if not out_dll.is_file() or _digest(out_dll) != _digest(staged):
            os.replace(staged, out_dll)
    print(f"ocr-engine: {out_dll} ({out_dll.stat().st_size:,} bytes)", flush=True)
    return out_dll


def build_pcre2(work: Path, cache: Path, output_dir: Path, zig: str | None, offline: bool) -> Path:
    archive = _obtain(cache, PCRE2_ARCHIVE, PCRE2_URL, PCRE2_SHA256, offline)
    src_root = work / "pcre2-10.49"
    if not (src_root / "CMakeLists.txt").is_file():
        unpack = work / "pcre2-unpack"
        if unpack.exists():
            shutil.rmtree(unpack)
        unpack.mkdir(parents=True, exist_ok=True)
        with tarfile.open(archive, "r:bz2") as tf:
            tf.extractall(unpack, filter="data")
        extracted = unpack / "pcre2-10.49"
        if src_root.exists():
            shutil.rmtree(src_root)
        extracted.replace(src_root)
        shutil.rmtree(unpack, ignore_errors=True)

    cmake = _find_tool("cmake.exe", Path(sys.executable))
    ninja = _find_tool("ninja.exe", Path(sys.executable)).replace("\\", "/")
    compiler = "zig" if zig else "msvc"
    build = work / f"pcre2-{compiler}"
    c_flags = "-Oz -flto -ffunction-sections -fdata-sections -DNDEBUG -DPCRE2_STATIC" if zig else "/O1 /Gy /Gw /MT /DNDEBUG /DPCRE2_STATIC"
    opts = [
        "-S", str(src_root),
        "-B", str(build),
        "-G", "Ninja",
        f"-DCMAKE_MAKE_PROGRAM={ninja}",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DBUILD_SHARED_LIBS=OFF",
        "-DBUILD_STATIC_LIBS=ON",
        "-DPCRE2_BUILD_PCRE2_8=OFF",
        "-DPCRE2_BUILD_PCRE2_16=ON",
        "-DPCRE2_BUILD_PCRE2_32=OFF",
        "-DPCRE2_SUPPORT_UNICODE=ON",
        "-DPCRE2_SUPPORT_JIT=OFF",
        "-DPCRE2_BUILD_TESTS=OFF",
        "-DPCRE2_BUILD_PCRE2GREP=OFF",
        "-DCMAKE_POLICY_DEFAULT_CMP0091=NEW",
        "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded",
        f"-DCMAKE_C_FLAGS_RELEASE={c_flags}",
    ]
    if zig:
        wrappers = work / "zig-tools"
        wrappers.mkdir(parents=True, exist_ok=True)
        for tool, args in (("c", "cc -target x86_64-windows-gnu"), ("ar", "ar"), ("ranlib", "ranlib")):
            w = wrappers / f"{tool}.cmd"
            body = f'@"{zig}" {args} %*\n'
            _write_if_changed(w, body.encode("ascii"))
        opts.extend([
            f"-DCMAKE_C_COMPILER={(wrappers / 'c.cmd').as_posix()}",
            f"-DCMAKE_AR={(wrappers / 'ar.cmd').as_posix()}",
            f"-DCMAKE_RANLIB={(wrappers / 'ranlib.cmd').as_posix()}",
        ])
    else:
        opts.append("-DCMAKE_C_COMPILER=cl")

    subprocess.run([cmake, *opts], check=True)
    subprocess.run([cmake, "--build", str(build), "--config", "Release", "--target", "pcre2-16-static", "--parallel", "4"], check=True)

    def_file = build / "pcre2-16.def"
    _write_if_changed(def_file, PCRE2_DEF.encode("ascii"))
    out_dll = output_dir / "libpcre2-16-0.dll"
    out_dll.parent.mkdir(parents=True, exist_ok=True)
    lib_candidates = [
        build / "libpcre2-16.a",
        build / "pcre2-16.lib",
        build / "libpcre2-16-static.a",
        build / "pcre2-16-static.lib",
    ]
    static_lib = next((p for p in lib_candidates if p.is_file()), None)
    if not static_lib:
        raise SystemExit(f"Built static PCRE2-16 archive not found in {build}")

    with tempfile.TemporaryDirectory(prefix="pcre2-dll-", dir=out_dll.parent) as tmp:
        staged = Path(tmp) / "libpcre2-16-0.dll"
        if zig:
            subprocess.run(
                [
                    zig, "cc", "-target", "x86_64-windows-gnu", "-Oz", "-flto", "-s", "-static", "-shared",
                    "-Wl,--gc-sections", str(def_file), str(static_lib), "-o", str(staged),
                ],
                check=True,
                cwd=build,
            )
        else:
            subprocess.run(
                [
                    "link.exe", "/nologo", "/INCREMENTAL:NO", "/OPT:REF,ICF", "/Brepro", "/DLL",
                    str(static_lib), "/DEF:" + str(def_file),
                    "/IMPLIB:" + str(Path(tmp) / "pcre2-16.lib"), "/OUT:" + str(staged),
                ],
                check=True,
                cwd=build,
            )
        if not out_dll.is_file() or _digest(out_dll) != _digest(staged):
            os.replace(staged, out_dll)
    print(f"pcre2-16: {out_dll} ({out_dll.stat().st_size:,} bytes)", flush=True)
    return out_dll


def main() -> None:
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--build-dir", type=Path, required=True)
    cli.add_argument("--cache", type=Path, required=True)
    cli.add_argument("--zig")
    cli.add_argument("--offline", action="store_true")
    args = cli.parse_args()
    build_dir = args.build_dir.resolve()
    cache = args.cache.resolve()
    zig = shutil.which(args.zig) if args.zig else None
    if args.zig and not zig:
        cli.error(f"Zig was not found at {args.zig}")
    work = build_dir / "text-engines-work"
    out = build_dir / "text-engines"
    build_ocr_engine(work, out, zig)
    build_pcre2(work, cache, out, zig, args.offline)


if __name__ == "__main__":
    main()
