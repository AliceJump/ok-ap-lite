"""Stage the offline native OCR and regular-expression dependencies for Windows x64."""

import argparse
import hashlib
import json
import shutil
import subprocess
import tempfile
import urllib.request
import zipfile
from pathlib import Path
from export_ocr_components import export_components
from collect_notices import collect

PACKAGES = {
    "paddle-ko-rec.onnx": (
        "https://huggingface.co/PaddlePaddle/korean_PP-OCRv5_mobile_rec_onnx/resolve/5c6f574b8e2230adf4287b33e736d71b9fabd28e/inference.onnx",
        "92f0b7785e64fc9090106a241cf4c1eb97472824558272751b88a2a4476d3a08",
        {"": "rec-ko.onnx"},
    ),
    "onnxruntime-1.20.1.nupkg": (
        "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/1.20.1/microsoft.ml.onnxruntime.1.20.1.nupkg",
        "9c32108e9a1c78b090a95c2a219f244dd5f067d4caf68fb0f967103f3f20839c",
        {
            "runtimes/win-x64/native/onnxruntime.dll": "onnxruntime.dll",
            "runtimes/win-x64/native/onnxruntime_providers_shared.dll": "onnxruntime_providers_shared.dll",
            "LICENSE": "licenses/onnxruntime-LICENSE.txt",
            "ThirdPartyNotices.txt": "licenses/onnxruntime-ThirdPartyNotices.txt",
        },
    ),
    "onnxocr-ppocrv6-0.0.1.whl": (
        "https://files.pythonhosted.org/packages/9a/a5/a1afd12a25901a7a6f47c88e21b8e490790ad08705f56988eff86f2afeee/onnxocr_ppocrv6-0.0.1-py3-none-any.whl",
        "0574fe622a0be6a1017bb04c3941ed5efd6740fd2388a6b8041a5acee882678d",
        {
            "onnxocr/models/ppocrv6/small/det/det.onnx": "det.onnx",
            "onnxocr/models/ppocrv6/small/rec/rec.onnx": "rec.onnx",
            "onnxocr/models/ppocrv6/small/ppocrv6_dict.txt": "ppocrv6_dict.txt",
            "onnxocr/models/ppocrv6/small/manifest.json": "licenses/ppocrv6-models.json",
            "onnxocr_ppocrv6-0.0.1.dist-info/licenses/LICENSE": "licenses/ppocrv6-LICENSE.txt",
        },
    ),
    "Microsoft.VC143.CRT.x64.14.44.35211.vsix": (
        "https://download.visualstudio.microsoft.com/download/pr/45d3b8dd-bced-4b37-9974-142f748d710c/4aaf54db0bfc9435f7c3660e1a00237a4b556042bfeea64bde44c2e0194e6ee5/Microsoft.VC.14.44.17.14.CRT.Redist.X64.base.vsix",
        "4aaf54db0bfc9435f7c3660e1a00237a4b556042bfeea64bde44c2e0194e6ee5",
        {"Contents/VC/Redist/MSVC/14.44.35112/x64/Microsoft.VC143.CRT/" + name: name
         for name in ("msvcp140.dll", "msvcp140_1.dll", "vcruntime140.dll", "vcruntime140_1.dll")},
    ),
    "pcre2-10.49-2.pkg.tar.zst": (
        "https://repo.msys2.org/mingw/ucrt64/mingw-w64-ucrt-x86_64-pcre2-10.49-2-any.pkg.tar.zst",
        "44ca7a873b71f1e6ce2b7b671d60bc067249009bd6c732733caa822153ebc4f9",
        {
            "ucrt64/bin/libpcre2-16-0.dll": "libpcre2-16-0.dll",
            "ucrt64/share/licenses/pcre2/COPYING": "licenses/pcre2-COPYING.txt",
            "ucrt64/share/licenses/pcre2/LICENCE.md": "licenses/pcre2-LICENCE.md",
        },
    ),
}


def digest(path):
    with path.open("rb") as src:
        return hashlib.file_digest(src, "sha256").hexdigest()


def obtain(cache, name, url, checksum, offline):
    path = cache / name
    if path.is_file() and digest(path) == checksum:
        return path
    if offline:
        raise SystemExit(f"Offline dependency missing or hash mismatch: {path}")
    with tempfile.NamedTemporaryFile(dir=cache, delete=False) as tmp:
        stage = Path(tmp.name)
    try:
        with urllib.request.urlopen(url, timeout=90) as src, stage.open("wb") as out:
            shutil.copyfileobj(src, out)
        if digest(stage) != checksum:
            raise SystemExit(f"Dependency hash mismatch: {name}")
        stage.replace(path)
    finally:
        stage.unlink(missing_ok=True)
    return path


def stage_pack(output, cache, offline):
    cache.mkdir(parents=True, exist_ok=True)
    output.mkdir(parents=True, exist_ok=True)
    paths = {name: obtain(cache, name, url, checksum, offline)
             for name, (url, checksum, _) in PACKAGES.items()}
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        stage = Path(tmp)
        files = {}
        for name, (url, checksum, entries) in PACKAGES.items():
            for member, dest in entries.items():
                target = stage / dest
                target.parent.mkdir(parents=True, exist_ok=True)
                with target.open("wb") as out:
                    if not member:
                        with paths[name].open("rb") as src:
                            shutil.copyfileobj(src, out)
                    elif name.endswith(".tar.zst"):
                        subprocess.run(["tar.exe", "-xOf", str(paths[name]), member], check=True, stdout=out)
                    else:
                        with zipfile.ZipFile(paths[name]) as archive, archive.open(member) as src:
                            shutil.copyfileobj(src, out)
                files[dest] = digest(target)
        model = json.loads((stage / "licenses/ppocrv6-models.json").read_text(encoding="utf-8"))
        if (files["det.onnx"] != model["assets"]["det"]["sha256"] or
            files["rec.onnx"] != model["assets"]["rec"]["sha256"] or
            files["ppocrv6_dict.txt"] != model["dictionary_sha256"]):
            raise SystemExit("Bundled PaddleOCR model files differ from their published manifest.")
        # The default 18,708-character v6 dictionary contains no Hangul.
        # Keep the publisher's Korean v5 recognition head separate so that
        # selecting any of the other five game languages doesn't load it.
        vendor = Path(__file__).resolve().parents[1] / "src/collection/vendor"
        ko_dict = vendor / "ppocrv5-korean-dict.txt"
        ko_hash = "a88071c68c01707489baa79ebe0405b7beb5cca229f4fc94cc3ef992328802d7"
        if digest(ko_dict) != ko_hash:
            raise SystemExit("Korean model dictionary differs from the upstream inference configuration.")
        shutil.copyfile(ko_dict, stage / "ko-dict.txt")
        files["ko-dict.txt"] = ko_hash
        ko_notice = (
            "korean_PP-OCRv5_mobile_rec_onnx. Copyright PaddlePaddle contributors. Apache License 2.0.\n"
            "Full license: ppocrv6-LICENSE.txt\n"
            "Source: https://huggingface.co/PaddlePaddle/korean_PP-OCRv5_mobile_rec_onnx/tree/5c6f574b8e2230adf4287b33e736d71b9fabd28e\n"
            "ko-dict.txt contains the unmodified PostProcess.character_dict strings from inference.yml, "
            "one UTF-8 string per line. Original inference.yml SHA-256: "
            "f757fa1c40e99edcf27e9cce879b93eb2a51fa46f5ef39095689b8c37dd75998.\n"
        )
        (stage / "licenses/Korean-OCR.txt").write_text(ko_notice, encoding="utf-8")
        files["licenses/Korean-OCR.txt"] = digest(stage / "licenses/Korean-OCR.txt")
        credits = (
            "Microsoft VC143 CRT x64 14.44.35211. Copyright Microsoft Corporation.\n"
            "App-local components from the Microsoft Visual Studio 2022 x64 CRT Redist package.\n"
            "Original runtime license: Microsoft-VC-runtime-license.docx\n"
            "Official terms: https://visualstudio.microsoft.com/license-terms/vs2022-cruntime/\n"
            "Source: https://visualstudio.microsoft.com/wp-content/uploads/2021/09/Visual-C-Runtime-2015-2022-License-1.docx\n"
            "Distributable code list: https://learn.microsoft.com/visualstudio/releases/2022/redistribution\n"
        )
        terms = Path(__file__).resolve().parents[1] / "src/collection/vendor/Microsoft-VC-runtime-license.docx"
        terms_hash = "f1e3d56ceb2ad68aae0711b910375009e651ac5530fa0760f0dea6e81e54fae1"
        if digest(terms) != terms_hash:
            raise SystemExit("Microsoft VC runtime license differs from the original redistribution document.")
        shutil.copyfile(terms, stage / "licenses/Microsoft-VC-runtime-license.docx")
        files["licenses/Microsoft-VC-runtime-license.docx"] = terms_hash
        (stage / "licenses/Microsoft-CRT.txt").write_text(credits, encoding="utf-8")
        files["licenses/Microsoft-CRT.txt"] = digest(stage / "licenses/Microsoft-CRT.txt")
        manifest = {"sources": {n: {"url": v[0], "sha256": v[1]} for n, v in PACKAGES.items()}, "files": files}
        (stage / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        for dest in [*files, "manifest.json"]:
            target = output / dest
            target.parent.mkdir(parents=True, exist_ok=True)
            if not (target.is_file() and digest(target) == digest(stage / dest)):
                (stage / dest).replace(target)
    export_components(output)
    collect(output, output.parent / "THIRD_PARTY_NOTICES.zip")
    print(f"Verified and staged native OCR in {output}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True, help="Destination beside the EXE, normally build/ocr")
    parser.add_argument("--cache", type=Path, required=True, help="Directory for verified redistributable archives")
    parser.add_argument("--offline", action="store_true", help="Require all pinned payloads in --cache")
    args = parser.parse_args()
    stage_pack(args.output.resolve(), args.cache.resolve(), args.offline)
