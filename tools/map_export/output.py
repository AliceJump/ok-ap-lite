"""Publish generated files without deleting other maps or user files."""

import hashlib
import json
import os
import shutil
import tempfile
from contextlib import contextmanager
from pathlib import Path


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def destination(root, relative):
    relative = Path(relative)
    if relative.is_absolute() or relative.drive or ".." in relative.parts or relative == Path("."):
        raise ValueError(f"Invalid output path {relative}")
    parts = relative.parts
    area_file = (
        len(parts) == 2
        and parts[0].isascii()
        and parts[0].isdigit()
        and parts[1] in ("map.json", "reference.jpg")
    )
    language_file = relative.as_posix() in ("lang/map_ui.json", "lang/map_names.json")
    preview = len(parts) == 1 and relative.suffix == ".png" and relative.stem.startswith("verify_")
    preview = preview and relative.stem[7:].isascii() and relative.stem[7:].isdigit()
    if not (area_file or language_file or preview):
        raise ValueError(f"Unrecognized map output {relative}")
    path = root / relative
    if path.is_symlink() or not path.resolve().is_relative_to(root.resolve()):
        raise ValueError(f"Output path leaves its destination: {relative}")
    return path


@contextmanager
def exclusive(root):
    """The system releases the one-byte writer lock even if the exporter exits."""
    root = root.resolve()
    key = hashlib.sha256(os.path.normcase(str(root)).encode("utf-8")).hexdigest()
    lockfile = Path(tempfile.gettempdir()) / ("ok-ap-map-" + key + ".lock")
    with lockfile.open("a+b") as handle:
        if handle.tell() == 0:
            handle.write(b"0")
            handle.flush()
        handle.seek(0)
        if os.name == "nt":
            import msvcrt

            msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK, 1)
            try:
                yield
            finally:
                handle.seek(0)
                msvcrt.locking(handle.fileno(), msvcrt.LK_UNLCK, 1)
        else:
            import fcntl

            fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
            try:
                yield
            finally:
                fcntl.flock(handle, fcntl.LOCK_UN)


def recover(root):
    journal = root / ".okap-map-publication"
    if not journal.exists():
        return
    if journal.is_symlink() or not journal.is_dir() or journal.resolve() != root.resolve() / journal.name:
        raise ValueError(f"Invalid map publication journal {journal}")
    for entry in journal.iterdir():
        known = entry.name in ("index.tmp", "files.json", "done")
        known |= entry.suffix in (".old", ".restore") and entry.stem.isascii() and entry.stem.isdecimal()
        if not known or entry.is_symlink() or not entry.is_file():
            raise ValueError(f"Unexpected file in map publication journal: {entry}")
    index = journal / "files.json"
    if index.is_file() and not (journal / "done").is_file():
        plan = json.loads(index.read_text("utf-8"))
        if not isinstance(plan, list):
            raise ValueError(f"Invalid map publication index {index}")
        for i, entry in reversed(list(enumerate(plan))):
            target = destination(root, entry["file"])
            # An external editor may have changed a published file after a crash.
            # Roll back only the file we actually published.
            if not target.exists() or digest(target) != entry["new"]:
                continue
            if entry["old"] is None:
                target.unlink()
                continue
            backup = journal / f"{i}.old"
            if not backup.is_file() or digest(backup) != entry["old"]:
                raise ValueError(f"Cannot restore {target}; the backup is unavailable")
            temp = journal / f"{i}.restore"
            shutil.copy2(backup, temp)
            os.replace(temp, target)
    # Without the index no public file has been replaced.
    shutil.rmtree(journal)


def publish(root, files):
    """Caller holds the root's writer lock. All staged files reside on this volume."""
    root.mkdir(parents=True, exist_ok=True)
    recover(root)
    files = {Path(key).as_posix(): value for key, value in files.items()}
    plan = []
    for relative, source in files.items():
        target = destination(root, relative)
        target.parent.mkdir(parents=True, exist_ok=True)
        new = digest(source)
        old = digest(target) if target.exists() else None
        if new != old:
            plan.append({"file": Path(relative).as_posix(), "old": old, "new": new})
    if not plan:
        return
    journal = root / ".okap-map-publication"
    journal.mkdir()
    try:
        for i, entry in enumerate(plan):
            if entry["old"] is not None:
                shutil.copy2(root / entry["file"], journal / f"{i}.old")
                if digest(journal / f"{i}.old") != entry["old"]:
                    raise ValueError(f"Map output changed while preparing publication: {entry['file']}")
        temp = journal / "index.tmp"
        temp.write_text(json.dumps(plan), encoding="utf-8")
        os.replace(temp, journal / "files.json")
        for entry in plan:
            target = root / entry["file"]
            current = digest(target) if target.exists() else None
            if current != entry["old"]:
                raise ValueError(f"Map output changed before publication: {target}")
            os.replace(files[entry["file"]], target)
        (journal / "done").touch()
    except BaseException:
        recover(root)
        raise
    shutil.rmtree(journal)
