"""Assemble or verify the ready-to-run, offline Windows distribution."""
import argparse
import ctypes
from ctypes import wintypes
from dataclasses import dataclass
import hashlib
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import struct
import subprocess
import tempfile
import zipfile

from pack_components import PACKAGES


ROOT = Path(__file__).resolve().parents[1]
STARTER = "ok-ap-tray.exe"
NOTICES = "THIRD_PARTY_NOTICES.zip"
MARKER = "components/.ok-ap-portable"
IDS = tuple(name for name, _ in PACKAGES)
EMPTY_HASH = hashlib.sha256(b"").hexdigest()


@dataclass(frozen=True)
class Member:
    size: int
    sha256: str


def fingerprint(stream, size):
    return Member(size, hashlib.file_digest(stream, "sha256").hexdigest())


def regular(path):
    info = path.lstat()
    if not stat.S_ISREG(info.st_mode) or getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        raise ValueError(f"Expected a regular file: {path}")
    return info.st_size


def file_member(path):
    size = regular(path)
    with path.open("rb") as stream:
        return fingerprint(stream, size)


def catalog_resource(exe):
    """Read RCDATA 1150 without executing any code from the EXE."""
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)

    def function(name, result, *arguments):
        fn = getattr(kernel, name)
        fn.argtypes, fn.restype = arguments, result
        return fn

    h = wintypes.HANDLE
    load = function("LoadLibraryExW", h, wintypes.LPCWSTR, h, wintypes.DWORD)
    find = function("FindResourceW", h, h, ctypes.c_void_p, ctypes.c_void_p)
    size = function("SizeofResource", wintypes.DWORD, h, h)
    resource = function("LoadResource", h, h, h)
    lock = function("LockResource", ctypes.c_void_p, h)
    free = function("FreeLibrary", wintypes.BOOL, h)
    module = load(str(exe), None, 0x02)  # LOAD_LIBRARY_AS_DATAFILE
    if not module:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        entry = find(module, 1150, 10)  # RT_RCDATA
        length = size(module, entry) if entry else 0
        address = lock(resource(module, entry)) if length else None
        if not address or length > 4 * 1024 * 1024:
            raise ValueError(f"The starter has no valid component catalog: {exe}")
        return ctypes.string_at(address, length)
    finally:
        free(module)


def read_catalog(data):
    stream = io.BytesIO(data)

    def take(n):
        result = stream.read(n)
        if len(result) != n:
            raise ValueError("Truncated component catalog")
        return result

    def numbers(fmt):
        field = struct.Struct("<" + fmt)
        return field.unpack(take(field.size))

    def string():
        return take(numbers("H")[0]).decode("utf-8")

    if take(8) != b"OKACAT1\0":
        raise ValueError("Unknown component catalog format")
    tag = string()
    if tag and not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,90}", tag):
        raise ValueError("Invalid component release tag")
    if numbers("B")[0] != len(IDS):
        raise ValueError("The full edition requires the complete component catalog")

    packages = {}
    files = {MARKER: Member(0, EMPTY_HASH)}
    for _ in IDS:
        index = numbers("B")[0]
        if index >= len(IDS) or IDS[index] in packages:
            raise ValueError("Invalid or duplicate component ID")
        name = IDS[index]
        string()  # localized display label
        asset = string()
        sha = take(32).hex()
        download, installed, count = numbers("QQH")
        if asset != f"ok-ap-{name}-{sha[:16]}.okpkg" or not count or count > 512:
            raise ValueError(f"Invalid component record: {name}")
        packages[name] = dict(id=name, file=asset, sha256=sha, download_bytes=download, installed_bytes=installed)
        group = f"components/{name}"
        files[f"{group}/.use-{sha}"] = Member(0, EMPTY_HASH)
        files[f"{group}/{sha}/.installed"] = Member(64, hashlib.sha256(sha.encode("ascii")).hexdigest())
        seen = set()
        total = 0
        for _ in range(count):
            relative = string()
            parts = relative.split("/")
            if any(not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9_. -]*", part) or part.endswith((".", " "))
                   for part in parts) or relative.casefold() in seen:
                raise ValueError(f"Invalid or duplicate component path: {relative!r}")
            seen.add(relative.casefold())
            size = numbers("Q")[0]
            files[f"{group}/{sha}/{relative}"] = Member(size, take(32).hex())
            total += size
        if total != installed:
            raise ValueError(f"Incorrect installed size: {name}")
    if stream.read(1):
        raise ValueError("Unexpected trailing catalog data")
    return tag, packages, files


def verified_inputs(build, license_path, tag):
    exe = build / STARTER
    actual_tag, packages, members = read_catalog(catalog_resource(exe))
    manifest = json.loads((build / "components/components.json").read_text(encoding="utf-8"))
    if actual_tag != tag or manifest["release"] != tag:
        raise ValueError("The component manifest, starter and requested release tag must match")
    listed = manifest["packages"]
    if len(listed) != len(packages) or {p["id"]: p for p in listed} != packages:
        raise ValueError("components.json disagrees with the starter's embedded catalog")
    for package in packages.values():
        archive = build / "components" / package["file"]
        if file_member(archive) != Member(package["download_bytes"], package["sha256"]):
            raise ValueError(f"Package differs from the starter catalog: {archive.name}")
    for name, path in ((STARTER, exe), ("LICENSE", license_path), (NOTICES, build / NOTICES)):
        members[name] = file_member(path)
    return members


def verify_archive(path, expected):
    with zipfile.ZipFile(path) as archive:
        entries = archive.infolist()
        if len(entries) != len(expected) or set(archive.namelist()) != set(expected):
            raise ValueError("The full ZIP has missing, duplicate or unexpected paths")
        for entry in entries:
            member = expected[entry.filename]
            mode = entry.external_attr >> 16
            if (entry.is_dir() or entry.flag_bits & 1 or stat.S_ISLNK(mode) or entry.file_size != member.size):
                raise ValueError(f"Invalid ZIP entry: {entry.filename}")
            with archive.open(entry) as payload:
                if fingerprint(payload, entry.file_size) != member:
                    raise ValueError(f"ZIP contents differ from the starter catalog: {entry.filename}")


def cli(exe, args, cwd, profile, store=None):
    env = os.environ.copy()
    env.pop("OKAP_COMPONENT_HOME", None)
    env["LOCALAPPDATA"] = str(profile)
    if store is not None:
        env["OKAP_COMPONENT_HOME"] = str(store)
    cwd.mkdir(parents=True, exist_ok=True)
    profile.mkdir(parents=True, exist_ok=True)
    completed = subprocess.run([str(exe), "--headless", *args], cwd=cwd, env=env, capture_output=True,
                               text=True, encoding="utf-8", timeout=180, creationflags=subprocess.CREATE_NO_WINDOW)
    if completed.returncode:
        raise RuntimeError(f"Native component CLI exited {completed.returncode}: {completed.stdout}{completed.stderr}")
    return completed.stdout


def write_archive(root, path, members):
    actual = {f.relative_to(root).as_posix() for f in root.rglob("*") if f.is_file()}
    if actual != set(members):
        raise ValueError("The native installation produced missing or unexpected store files")
    # Installation times and filesystem enumeration order must not change a release asset's bytes.
    with zipfile.ZipFile(path, "w") as archive:
        for name in sorted(members):
            source = root.joinpath(*PurePosixPath(name).parts)
            info = zipfile.ZipInfo(name, date_time=(1980, 1, 1, 0, 0, 0))
            info.file_size = regular(source)
            info.create_system = 3
            info.external_attr = (stat.S_IFREG | (0o755 if name == STARTER else 0o644)) << 16
            info.compress_type = zipfile.ZIP_STORED if name == NOTICES else zipfile.ZIP_DEFLATED
            with source.open("rb") as data, archive.open(info, "w") as result:
                shutil.copyfileobj(data, result, length=1024 * 1024)


def full_name(tag):
    return f"ok-ap-lite-{tag or 'dev'}-full-windows-x64.zip"


def build_distribution(build, license_path, tag, members):
    output = build / "distributions"
    output.mkdir(exist_ok=True)
    target = output / full_name(tag)
    with tempfile.TemporaryDirectory(prefix=".full-", dir=output) as temporary:
        workspace = Path(temporary)
        root = workspace / "staging"
        store = root / "components"
        store.mkdir(parents=True)
        for source, name in ((build / STARTER, STARTER), (license_path, "LICENSE"), (build / NOTICES, NOTICES)):
            shutil.copyfile(source, root / name)
        # An explicit local package directory disables the CLI's network fallback.
        cli(root / STARTER, ["--install-component", "all", "--package-dir", str(build / "components")],
            workspace / "working", workspace / "install-profile", store)
        (root / MARKER).touch(exist_ok=False)
        staged_zip = workspace / "complete.zip"
        write_archive(root, staged_zip, members)
        verify_archive(staged_zip, members)
        extracted = workspace / "unpacked"
        with zipfile.ZipFile(staged_zip) as archive:
            archive.extractall(extracted)  # Paths and contents have just been checked above.
        profile = workspace / "fresh-profile"
        listing = cli(extracted / STARTER, ["--list-components"], workspace / "other-cwd", profile)
        states = [line.split("\t") for line in listing.splitlines()]
        if (len(states) != len(IDS) or any(len(row) != 4 or row[-1] != "已安装" for row in states) or
                {row[0] for row in states} != set(IDS) or (profile / "ok-ap-lite/components").exists()):
            raise ValueError(f"Extracted full edition did not discover eight installed portable components:\n{listing}")
        staged_zip.replace(target)
    return target


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--license", type=Path, default=ROOT / "LICENSE")
    parser.add_argument("--tag", default="")
    parser.add_argument("--verify-only", type=Path, metavar="FULL_ZIP",
                        help="Verify release artifacts without installing or executing the downloaded starter")
    args = parser.parse_args()
    build, license_path = args.build_dir.resolve(), args.license.resolve()
    members = verified_inputs(build, license_path, args.tag)
    if args.verify_only:
        if args.verify_only.name != full_name(args.tag):
            parser.error("Full ZIP name does not match the release tag")
        verify_archive(args.verify_only, members)
        target = args.verify_only
    else:
        target = build_distribution(build, license_path, args.tag, members)
    print(f"Verified {target.name}: {target.stat().st_size:,} download bytes; "
          f"{sum(m.size for m in members.values()):,} expanded bytes; {len(IDS)} components.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError, zipfile.BadZipFile, subprocess.SubprocessError) as error:
        raise SystemExit(f"Distribution verification failed: {error}") from None
