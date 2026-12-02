"""Declare the four independently installable OCR and regex component roots."""

import hashlib
import json
import os
import shutil
import uuid
from pathlib import Path
from pack_ocr_resources import write_if_changed

COMMON_NOTICE = "licenses/ppocrv6-LICENSE.txt"
RECIPE = {
    "ocr-core": (
        "onnxruntime.dll", "onnxruntime_providers_shared.dll", "msvcp140.dll", "msvcp140_1.dll",
        "vcruntime140.dll", "vcruntime140_1.dll", "det.onnx", COMMON_NOTICE, "licenses/ppocrv6-models.json",
        "licenses/onnxruntime-LICENSE.txt", "licenses/onnxruntime-ThirdPartyNotices.txt",
        "licenses/Microsoft-CRT.txt", "licenses/Microsoft-VC-runtime-license.docx",
    ),
    "ocr-main": ("rec.onnx", "ppocrv6_dict.txt", COMMON_NOTICE, "licenses/ppocrv6-models.json"),
    "ocr-ko": ("rec-ko.onnx", "ko-dict.txt", COMMON_NOTICE, "licenses/Korean-OCR.txt"),
    "ocr-regex": ("libpcre2-16-0.dll", "licenses/pcre2-COPYING.txt", "licenses/pcre2-LICENCE.md"),
}
IDS = {"ocr-core": "ocrCore", "ocr-main": "ocrMain", "ocr-ko": "ocrKo", "ocr-regex": "ocrRegex"}


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def export_components(staging):
    staging = Path(staging).resolve()
    root = staging.parent
    metadata = json.loads((staging / "manifest.json").read_text(encoding="utf-8"))
    declarations = root / "ocr-components.json"
    previous = {}
    if declarations.is_file():
        old = json.loads(declarations.read_text(encoding="utf-8"))
        previous = {c["id"]: {f["path"]: f["sha256"] for f in c["files"]} for c in old["components"]}
    headers, exported = [], []
    for key, recipe in RECIPE.items():
        folder = root / "component-input" / key
        folder.mkdir(parents=True, exist_ok=True)
        expected = set(recipe)
        # Never let a retired DLL or licence from an earlier build enter the
        # new package when the build directory is reused.
        resolved = folder.resolve()
        for old in folder.rglob("*"):
            if old.is_file():
                relative = old.relative_to(folder).as_posix()
                if relative not in expected:
                    known = previous.get(key, {}).get(relative)
                    if resolved not in old.resolve().parents or not known or digest(old) != known:
                        raise SystemExit(f"Unexpected file in generated component input: {old}")
                    old.unlink()
        assets = []
        for member in recipe:
            src, dest = staging / member, folder / member
            checksum = metadata["files"][member]
            if digest(src) != checksum:
                raise SystemExit(f"Staged component changed: {src}")
            dest.parent.mkdir(parents=True, exist_ok=True)
            if not (dest.is_file() and digest(dest) == checksum):
                tmp = staging / (".export-" + uuid.uuid4().hex + ".tmp")
                try:
                    try:
                        os.link(src, tmp)
                    except OSError:
                        shutil.copyfile(src, tmp)
                    tmp.replace(dest)
                finally:
                    tmp.unlink(missing_ok=True)
            assets.append({"source": str(dest), "path": member, "sha256": checksum})
            if not member.startswith("licenses/"):
                headers.append(f'    {{PackId::{IDS[key]}, L"{member}", {src.stat().st_size}ull, "{checksum}"}},')
        exported.append({"id": key, "files": assets})
    include = root / "include" / "ocr_files.inc"
    include.parent.mkdir(parents=True, exist_ok=True)
    contents = "constexpr RuntimeFile runtimeFiles[] = {\n" + "\n".join(headers) + "\n};\n"
    write_if_changed(include, contents.encode("ascii"))
    content = (json.dumps({"components": exported}, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
    write_if_changed(declarations, content)
