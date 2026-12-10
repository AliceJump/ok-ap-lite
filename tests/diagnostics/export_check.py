"""Verify the native diagnostic ZIP export and deduplicated screenshots manifest."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile


def check(binary, root):
    subprocess.run([str(binary), str(root)], check=True)
    archive = root / "test.zip"
    with zipfile.ZipFile(archive) as z:
        assert z.testzip() is None
        assert set(z.namelist()) == {
            "logs/运行.log",
            "logs/boundaries.bin",
            "logs/empty.log",
            "screenshots/first_original.png",
            "screenshots/first_boxes.json",
            "screenshots_dedup_info.json",
        }
        item = z.getinfo("logs/运行.log")
        assert item.compress_type == zipfile.ZIP_DEFLATED and item.compress_size < item.file_size // 3
        assert z.read(item) == (root / "data" / "logs" / "运行.log").read_bytes()
        assert z.read("logs/boundaries.bin") == (root / "data" / "logs" / "boundaries.bin").read_bytes()
        assert z.read("logs/empty.log") == b""
        manifest = json.loads(z.read("screenshots_dedup_info.json"))
        row, = manifest["duplicates"]
        assert row["duplicate"] == "screenshots/second_original.png"
        assert row["kept"] == "screenshots/first_original.png"
        assert row["hash"] == hashlib.md5(z.read(row["kept"]), usedforsecurity=False).hexdigest()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="ok-ap-log-export-") as work:
        check(Path(sys.argv[1]).resolve(), Path(work))
