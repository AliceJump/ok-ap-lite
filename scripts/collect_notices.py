"""Produce the offline notices archive attached to the same release as the EXE."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import zipfile


ROOT = Path(__file__).resolve().parents[1]
OCR_DOCS = {
    "licenses/onnxruntime-LICENSE.txt": "licenses/onnxruntime/LICENSE",
    "licenses/onnxruntime-ThirdPartyNotices.txt": "licenses/onnxruntime/ThirdPartyNotices.txt",
    "licenses/ppocrv6-LICENSE.txt": "licenses/paddleocr/LICENSE",
    "licenses/ppocrv6-models.json": "licenses/paddleocr/ppocrv6-models.json",
    "licenses/Korean-OCR.txt": "licenses/paddleocr/Korean-OCR.txt",
    "licenses/pcre2-COPYING.txt": "licenses/pcre2/COPYING",
    "licenses/pcre2-LICENCE.md": "licenses/pcre2/LICENCE.md",
    "licenses/Microsoft-CRT.txt": "licenses/microsoft/Microsoft-CRT.txt",
    "licenses/Microsoft-VC-runtime-license.docx": "licenses/microsoft/Microsoft-VC-runtime-license.docx",
}
SOURCE_DOCS = {
    "THIRD_PARTY_NOTICES.md": "THIRD_PARTY_NOTICES.md",
    "LICENSE": "LICENSE",
    "src/jenga/vision/licenses/OpenCV.txt": "licenses/opencv/OpenCV.txt",
    "src/jenga/vision/licenses/SoftFloat.txt": "licenses/opencv/SoftFloat.txt",
    "src/jenga/vision/licenses/zlib.txt": "licenses/opencv/zlib.txt",
    "third_party/notices/OpenCV-license-change.txt": "licenses/opencv/OpenCV-license-change.txt",
    "third_party/notices/OpenCV-module-source-notices.txt": "licenses/opencv/OpenCV-module-source-notices.txt",
    "src/map/vision/licenses/OpenCV-map-module-notices.txt": "licenses/opencv/OpenCV-map-module-notices.txt",
    "third_party/notices/OpenCC.txt": "licenses/opencc/LICENSE.txt",
    "third_party/notices/ok-script-3.0.14.txt": "licenses/ok-script/LICENSE.txt",
}
OPENCV = "49486f61fb25722cbcf586b7f4320921d46fb38e"
UPSTREAM = "10da24a4fef70eb3fb0861b6f414064fdec557db"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def source_checkout():
    try:
        revision = subprocess.check_output(
            ["git", "-C", str(ROOT), "rev-parse", "--verify", "HEAD"],
            stderr=subprocess.DEVNULL, text=True, timeout=8,
        ).strip()
        dirty = subprocess.check_output(["git", "-C", str(ROOT), "status", "--porcelain", "--ignore-submodules=all"],
                                        stderr=subprocess.DEVNULL, timeout=8)
        return revision, bool(dirty)
    except (OSError, subprocess.SubprocessError):
        return os.environ.get("GITHUB_SHA"), None


def collect(ocr_dir, output):
    with (ocr_dir / "manifest.json").open(encoding="utf-8") as stream:
        manifest = json.load(stream)
    copies = {dst: (ROOT / src).read_bytes() for src, dst in SOURCE_DOCS.items()}
    for file in sorted((ROOT / "third_party/notices/toolchains").glob("*.txt")):
        copies["licenses/optional-zig-toolchain/" + file.name] = file.read_bytes()
    for src, dst in OCR_DOCS.items():
        data = (ocr_dir / src).read_bytes()
        if digest(data) != manifest["files"][src]:
            raise SystemExit(f"License differs from the verified package output: {src}")
        copies[dst] = data
    # Keep relative links in the source notice useful when reading it offline.
    source_paths = {**SOURCE_DOCS,
        "src/collection/vendor/onnxruntime-LICENSE.txt": OCR_DOCS["licenses/onnxruntime-LICENSE.txt"],
        "src/collection/vendor/pcre2-LICENCE.md": OCR_DOCS["licenses/pcre2-LICENCE.md"],
        "src/collection/vendor/Microsoft-VC-runtime-license.docx": OCR_DOCS["licenses/Microsoft-VC-runtime-license.docx"],
        "third_party/notices/onnxruntime-ThirdPartyNotices.txt": OCR_DOCS["licenses/onnxruntime-ThirdPartyNotices.txt"],
        "third_party/notices/PaddleOCR-Apache-2.0.txt": OCR_DOCS["licenses/ppocrv6-LICENSE.txt"],
        "third_party/notices/pcre2-COPYING.txt": OCR_DOCS["licenses/pcre2-COPYING.txt"],
        "third_party/notices/toolchains": "licenses/optional-zig-toolchain",
    }
    revision, dirty = source_checkout()
    ref = revision or "main"
    notice = copies["THIRD_PARTY_NOTICES.md"].decode("utf-8")
    for src, dst in source_paths.items():
        notice = notice.replace(f"]({src})", f"]({dst})")
    for src in ("scripts/prepare_ocr.py", "src/collection/vendor/ppocrv5-korean-dict.txt"):
        notice = notice.replace(f"]({src})", f"](https://github.com/AliceJump/ok-ap-lite/blob/{ref}/{src})")
    copies["THIRD_PARTY_NOTICES.md"] = notice.encode("utf-8")
    sources = {
        "project": {"repository": "https://github.com/AliceJump/ok-ap-lite", "checkout": revision, "local_changes": dirty,
                    "source_archive": f"https://github.com/AliceJump/ok-ap-lite/archive/{revision}.zip" if revision and dirty is False else None},
        "task_source": f"https://github.com/longer-sausage/ok-ap/tree/{UPSTREAM}",
        "opencv": {"source": f"https://codeload.github.com/opencv/opencv/tar.gz/{OPENCV}",
                   "sha256": "8f00b42869ab2836be36090f6631ae4c38ba59171e22a69a8e0f92f8ef1771d4",
                   "modules": ["core", "imgproc", "photo"], "bundled_zlib": "1.3.1", "softfloat": "3c"},
        "recognition_packages": manifest["sources"],
        "recognition_payload_hashes": manifest["files"],
        "upstream_framework_reference": {
            "project": "https://pypi.org/project/ok-script/3.0.14/",
            "wheel": "ok_script-3.0.14-py3-none-any.whl",
            "sha256": "4fb6460d83f2cb439657dd23e199fe41866c1f25f8b2ff63b67f725607f6f88b",
        },
        "optional_toolchain": "https://github.com/ziglang/zig/tree/0.14.1",
        "notice_sha256": {n: digest(b) for n, b in sorted(copies.items())},
    }
    declared = ocr_dir.parent / "ocr-components.json"
    if declared.is_file():
        published = json.loads(declared.read_text(encoding="utf-8"))
        sources["optional_text_components"] = {
            item["id"]: {member["path"]: member["sha256"] for member in item["files"]}
            for item in published["components"]
        }
    copies["SOURCES.json"] = (json.dumps(sources, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=output.parent, delete=False) as tmp:
        staged = Path(tmp.name)
    try:
        with zipfile.ZipFile(staged, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
            for name, data in sorted(copies.items()):
                entry = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
                entry.create_system = 0
                entry.external_attr = 0x20
                archive.writestr(entry, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
        if not output.is_file() or output.read_bytes() != staged.read_bytes():
            staged.replace(output)
    finally:
        staged.unlink(missing_ok=True)
    return output


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ocr-dir", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    print(collect(args.ocr_dir.resolve(), args.output.resolve()))
