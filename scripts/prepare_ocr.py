"""Stage the offline native OCR and regular-expression dependencies for Windows x64."""

import argparse
import hashlib
import json
import shutil
import tarfile
import tempfile
import urllib.request
import zipfile
from pathlib import Path
from collect_notices import collect
from compile_ocr_models import compile_model, compiler_signature
from export_ocr_components import export_components

PACKAGES = {
    "paddle-ko-rec.onnx": (
        "https://huggingface.co/PaddlePaddle/korean_PP-OCRv5_mobile_rec_onnx/resolve/5c6f574b8e2230adf4287b33e736d71b9fabd28e/inference.onnx",
        "92f0b7785e64fc9090106a241cf4c1eb97472824558272751b88a2a4476d3a08",
        {"": "rec-ko.onnx"},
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
    "pcre2-10.49.tar.bz2": (
        "https://github.com/PCRE2Project/pcre2/releases/download/pcre2-10.49/pcre2-10.49.tar.bz2",
        "53c156e1ba416a20da8e65395daa132da0d80e76910424caca3fcdae7831d384",
        {
            "pcre2-10.49/COPYING": "licenses/pcre2-COPYING.txt",
            "pcre2-10.49/LICENCE.md": "licenses/pcre2-LICENCE.md",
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


def stage_pack(output, cache, engines_dir, offline):
    cache.mkdir(parents=True, exist_ok=True)
    output.mkdir(parents=True, exist_ok=True)
    paths = {name: obtain(cache, name, url, checksum, offline)
             for name, (url, checksum, _) in PACKAGES.items()}
    existing_manifest = {}
    manifest_file = output / "manifest.json"
    if manifest_file.is_file():
        try:
            existing_manifest = json.loads(manifest_file.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            existing_manifest = {}
    sig = compiler_signature()

    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        stage = Path(tmp)
        raw_hashes = {}
        files = {}
        for name, (url, checksum, entries) in PACKAGES.items():
            if name.endswith(".tar.bz2"):
                with tarfile.open(paths[name], "r:bz2") as archive:
                    for member, dest in entries.items():
                        target = stage / dest
                        target.parent.mkdir(parents=True, exist_ok=True)
                        extracted = archive.extractfile(member)
                        if not extracted:
                            raise SystemExit(f"Missing {member} in {name}")
                        with extracted, target.open("wb") as out:
                            shutil.copyfileobj(extracted, out)
                        files[dest] = digest(target)
                continue
            for member, dest in entries.items():
                target = stage / dest
                target.parent.mkdir(parents=True, exist_ok=True)
                with target.open("wb") as out:
                    if not member:
                        with paths[name].open("rb") as src:
                            shutil.copyfileobj(src, out)
                    else:
                        with zipfile.ZipFile(paths[name]) as archive, archive.open(member) as src:
                            shutil.copyfileobj(src, out)
                h = digest(target)
                if dest.endswith(".onnx"):
                    raw_hashes[dest] = h
                else:
                    files[dest] = h

        model = json.loads((stage / "licenses/ppocrv6-models.json").read_text(encoding="utf-8"))
        if (raw_hashes["det.onnx"] != model["assets"]["det"]["sha256"] or
            raw_hashes["rec.onnx"] != model["assets"]["rec"]["sha256"] or
            files["ppocrv6_dict.txt"] != model["dictionary_sha256"]):
            raise SystemExit("Bundled PaddleOCR model files differ from their published manifest.")

        # Compile det.onnx / rec.onnx / rec-ko.onnx into compact native .oknn graphs,
        # reusing unchanged artifacts in output when compiler and source match.
        cached_oknn = existing_manifest.get("compiled_from", {}) if existing_manifest.get("compiler_sha256") == sig else {}
        for src_name, dst_name in (("det.onnx", "det.oknn"), ("rec.onnx", "rec.oknn"), ("rec-ko.onnx", "rec-ko.oknn")):
            staged_src = stage / src_name
            staged_dst = stage / dst_name
            cached_dst = output / dst_name
            meta = cached_oknn.get(dst_name)
            if meta and meta.get("source_sha256") == raw_hashes[src_name] and cached_dst.is_file() and digest(cached_dst) == meta.get("sha256"):
                shutil.copyfile(cached_dst, staged_dst)
            else:
                compile_model(staged_src, staged_dst)
            staged_src.unlink()
            files[dst_name] = digest(staged_dst)

        for binary in ("okap-ocr.dll", "libpcre2-16-0.dll"):
            src_bin = engines_dir / binary
            if not src_bin.is_file():
                raise SystemExit(f"Built native text engine missing: {src_bin}")
            dst_bin = stage / binary
            shutil.copyfile(src_bin, dst_bin)
            files[binary] = digest(dst_bin)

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

        manifest = {
            "sources": {n: {"url": v[0], "sha256": v[1]} for n, v in PACKAGES.items()},
            "compiler_sha256": sig,
            "compiled_from": {
                dst_name: {"source_sha256": raw_hashes[src_name], "sha256": files[dst_name]}
                for src_name, dst_name in (("det.onnx", "det.oknn"), ("rec.onnx", "rec.oknn"), ("rec-ko.onnx", "rec-ko.oknn"))
            },
            "files": files,
        }
        (stage / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        expected = {*files, "manifest.json"}
        for old in output.rglob("*"):
            if old.is_file() and old.relative_to(output).as_posix() not in expected:
                old.unlink()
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
    parser.add_argument("--engines", type=Path, help="Directory containing built okap-ocr.dll and libpcre2-16-0.dll")
    parser.add_argument("--offline", action="store_true", help="Require all pinned payloads in --cache")
    args = parser.parse_args()
    out = args.output.resolve()
    engines = args.engines.resolve() if args.engines else (out.parent / "text-engines")
    stage_pack(out, args.cache.resolve(), engines, args.offline)
