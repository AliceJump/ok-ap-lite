"""Round-trip the native export with Python's ZIP and upstream-compatible restore formats."""
import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

from PIL import Image


def load_restore():
    path = Path(__file__).resolve().parents[2] / "scripts" / "restore_log_screenshots.py"
    spec = importlib.util.spec_from_file_location("ok_ap_restore", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def check(binary, root):
    subprocess.run([str(binary), str(root)], check=True)
    archive = root / "test.zip"
    with zipfile.ZipFile(archive) as z:
        assert z.testzip() is None
        assert set(z.namelist()) == {"logs/运行.log", "logs/boundaries.bin", "logs/empty.log", "screenshots/first_original.png", "screenshots/first_boxes.json",
                                      "screenshots_dedup_info.json"}
        item = z.getinfo("logs/运行.log")
        assert item.compress_type == zipfile.ZIP_DEFLATED and item.compress_size < item.file_size // 3
        assert z.read(item) == (root / "data" / "logs" / "运行.log").read_bytes()
        assert z.read("logs/boundaries.bin") == (root / "data" / "logs" / "boundaries.bin").read_bytes()
        assert z.read("logs/empty.log") == b""
        manifest = json.loads(z.read("screenshots_dedup_info.json"))
        row, = manifest["duplicates"]
        assert row["duplicate"] == "screenshots/second_original.png"
        assert row["hash"] == hashlib.md5(z.read(row["kept"]), usedforsecurity=False).hexdigest()
    restore = load_restore()
    dest = root / "restored"
    assert restore.restore(archive, dest) == (1, 1)
    assert (dest / "screenshots/first_original.png").read_bytes() == (dest / row["duplicate"]).read_bytes()
    with Image.open(dest / "screenshots/first_boxed.png") as boxed:
        assert boxed.getpixel((3, 4))[:3] == (255, 0, 0)
    assert not (dest / "configs" / "private.json").exists()
    # An explicitly selected destination retains its unrelated existing data.
    log = dest / "logs" / "运行.log"
    log.write_bytes(b"edited")
    try:
        restore.restore(archive, dest)
    except FileExistsError:
        assert log.read_bytes() == b"edited"
    else:
        raise AssertionError("Modified output overwritten")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="ok-ap-log-export-") as work:
        check(Path(sys.argv[1]).resolve(), Path(work))
