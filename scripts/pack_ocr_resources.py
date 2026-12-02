"""Build Win32 RCDATA and the corresponding trusted file table for the single EXE."""

import ctypes
import ctypes.wintypes as wt
import hashlib
import json
import struct
import tempfile
from pathlib import Path


class Compressor:
    def __init__(self):
        lib = ctypes.WinDLL("cabinet.dll", use_last_error=True)
        size = ctypes.c_size_t
        self.create = lib.CreateCompressor
        self.create.argtypes = [wt.DWORD, ctypes.c_void_p, ctypes.POINTER(wt.HANDLE)]
        self.compress = lib.Compress
        self.compress.argtypes = [wt.HANDLE, ctypes.c_void_p, size, ctypes.c_void_p, size, ctypes.POINTER(size)]
        self.close = lib.CloseCompressor
        self.close.argtypes = [wt.HANDLE]
        self.handle = wt.HANDLE()
        if not self.create(4, None, ctypes.byref(self.handle)):  # COMPRESS_ALGORITHM_XPRESS_HUFF
            raise ctypes.WinError(ctypes.get_last_error())

    def block(self, raw):
        size = ctypes.c_size_t()
        dest = ctypes.create_string_buffer(len(raw))
        if self.compress(self.handle, raw, len(raw), dest, len(raw), ctypes.byref(size)):
            if size.value < len(raw):
                return struct.pack("<II", len(raw), size.value) + dest.raw[:size.value]
        elif ctypes.get_last_error() != 122:  # ERROR_INSUFFICIENT_BUFFER
            raise ctypes.WinError(ctypes.get_last_error())
        return struct.pack("<II", len(raw), len(raw) | 0x80000000) + raw


def write_if_changed(path, contents):
    if path.is_file() and path.read_bytes() == contents:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as out:
        tmp = Path(out.name)
        try:
            out.write(contents)
        except BaseException:
            out.close()
            tmp.unlink(missing_ok=True)
            raise
    try:
        tmp.replace(path)
    finally:
        tmp.unlink(missing_ok=True)


def pack(output):
    root = output.parent
    blobs = root / "ocr-packed"
    blobs.mkdir(exist_ok=True)
    manifest = json.loads((output / "manifest.json").read_text(encoding="utf-8"))
    files = dict(manifest["files"])
    files["manifest.json"] = hashlib.sha256((output / "manifest.json").read_bytes()).hexdigest()
    key = hashlib.sha256(json.dumps(files, sort_keys=True).encode()).hexdigest()[:24]
    table = [f'constexpr wchar_t packId[] = L"{key}";', "constexpr PackFile packFiles[] = {"]
    rc = []
    compressor = Compressor()
    try:
        for i, (name, expected) in enumerate(sorted(files.items()), start=1250):
            src = output / name
            data_size = src.stat().st_size
            blob = blobs / (expected + ".bin")
            if not blob.is_file():
                packed = bytearray(b"OAP1")
                with src.open("rb") as f:
                    while raw := f.read(256 * 1024):
                        packed.extend(compressor.block(raw))
                write_if_changed(blob, packed)
            # rc.exe and Zig windres accept forward slashes. Paths are relative
            # to the build working directory, including for a source tree with spaces.
            rc.append(f'{i} RCDATA "ocr-packed/{blob.name}"')
            # 0 is shared by both OCR languages, 1 is regex-only, 2 is
            # Korean recognition and 3 is the base multilingual recognition.
            if "pcre2" in name:
                group = 1
            elif name in ("rec-ko.onnx", "ko-dict.txt", "licenses/Korean-OCR.txt"):
                group = 2
            elif name in ("rec.onnx", "ppocrv6_dict.txt"):
                group = 3
            else:
                group = 0
            table.append(f'    {{{i}, L"{name}", "{expected}", {data_size}u, {group}}},')
        table.append("};")
    finally:
        compressor.close(compressor.handle)
    write_if_changed(root / "ocr-packed.rc", ("\n".join(rc) + "\n").encode("ascii"))
    write_if_changed(root / "include" / "ocr_resources.inc", ("\n".join(table) + "\n").encode("ascii"))
