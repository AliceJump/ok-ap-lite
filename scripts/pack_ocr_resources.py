"""Bounded XPRESS_HUFF codec shared by the external Windows component packer."""

import ctypes
import ctypes.wintypes as wt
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
