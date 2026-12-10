"""Export upstream shiny.onnx (7-layer dilated CNN) to compact fp16 native weights (assets/map/shiny_cnn.bin)."""

import argparse
import struct
from pathlib import Path


def _read_varint(buf: bytes, i: int) -> tuple[int, int]:
    val = shift = 0
    while True:
        b = buf[i]
        i += 1
        val |= (b & 0x7F) << shift
        if not (b & 0x80):
            return val, i
        shift += 7


def _fields(buf: bytes):
    i, n = 0, len(buf)
    while i < n:
        tag, i = _read_varint(buf, i)
        fn, wt = tag >> 3, tag & 7
        if wt == 0:
            v, i = _read_varint(buf, i)
        elif wt == 1:
            v, i = buf[i : i + 8], i + 8
        elif wt == 2:
            length, i = _read_varint(buf, i)
            v, i = buf[i : i + length], i + length
        elif wt == 5:
            v, i = buf[i : i + 4], i + 4
        else:
            raise ValueError(f"Unsupported wire type {wt}")
        yield fn, wt, v


def _parse_tensor(buf: bytes) -> tuple[str, list[int], bytes]:
    dims, name, raw, floats = [], "", b"", []
    for fn, wt, v in _fields(buf):
        if fn == 1 and wt == 0:
            dims.append(v)
        elif fn == 1 and wt == 2:
            j = 0
            while j < len(v):
                x, j = _read_varint(v, j)
                dims.append(x)
        elif fn == 2 and v != 1:
            raise ValueError(f"Expected float32 ONNX tensor, got data_type={v}")
        elif fn == 4:
            if wt == 5:
                floats.append(struct.unpack("<f", v)[0])
            elif wt == 2:
                floats.extend(struct.unpack(f"<{len(v) // 4}f", v))
        elif fn == 8:
            name = v.decode("utf-8")
        elif fn == 9:
            raw = v
    if not raw and floats:
        raw = struct.pack(f"<{len(floats)}f", *floats)
    return name, dims, raw


def _parse_attr_ints(buf: bytes) -> tuple[str, list[int]]:
    name, vals = "", []
    for fn, wt, v in _fields(buf):
        if fn == 1:
            name = v.decode("utf-8")
        elif fn == 3 and wt == 0:
            vals.append(v)
        elif fn == 8 and wt == 0:
            vals.append(v)
        elif fn == 8 and wt == 2:
            j = 0
            while j < len(v):
                x, j = _read_varint(v, j)
                vals.append(x)
    return name, vals


def export_onnx(onnx_path: Path, output_path: Path) -> None:
    data = onnx_path.read_bytes()
    nodes, inits = [], {}
    for fn, _, v in _fields(data):
        if fn != 7:
            continue
        for gfn, _, gv in _fields(v):
            if gfn == 1:
                op, ins, attrs = "", [], {}
                for nfn, _, nv in _fields(gv):
                    if nfn == 1:
                        ins.append(nv.decode("utf-8"))
                    elif nfn == 4:
                        op = nv.decode("utf-8")
                    elif nfn == 5:
                        aname, avals = _parse_attr_ints(nv)
                        attrs[aname] = avals
                nodes.append((op, ins, attrs))
            elif gfn == 5:
                tname, dims, raw = _parse_tensor(gv)
                inits[tname] = (dims, raw)

    layers = []
    i = 0
    while i < len(nodes):
        op, ins, attrs = nodes[i]
        if op != "Conv":
            raise ValueError(f"Unexpected ONNX op {op!r} at node {i}")
        relu = 0
        if i + 1 < len(nodes) and nodes[i + 1][0] == "Relu":
            relu = 1
            i += 2
        else:
            i += 1
        w_dims, w_raw = inits[ins[1]]
        b_dims, b_raw = inits[ins[2]]
        out_c, in_c, kh, kw = w_dims
        if kh != kw or b_dims != [out_c]:
            raise ValueError(f"Unsupported conv shape {w_dims} / {b_dims}")
        stride = attrs.get("strides", [1, 1])[0]
        pad = attrs.get("pads", [0, 0, 0, 0])[0]
        dilation = attrs.get("dilations", [1, 1])[0]
        if attrs.get("group", [1])[0] != 1:
            raise ValueError("Grouped convolution is not supported")
        layers.append((in_c, out_c, kh, stride, pad, dilation, relu, w_raw, b_raw))

    out = bytearray(b"OKSHNY1\0")
    out.extend(struct.pack("<I", len(layers)))
    for idx, (in_c, out_c, k, stride, pad, dilation, relu, w_raw, b_raw) in enumerate(layers):
        weights = struct.unpack(f"<{len(w_raw) // 4}f", w_raw)
        # Store weights as IEEE 754 float16 (2 bytes each) and biases as float32 (4 bytes each).
        w_fp16 = struct.pack(f"<{len(weights)}e", *weights)
        out.extend(struct.pack("<HHHHBBB3x", in_c, out_c, k, stride, pad, dilation, relu))
        out.extend(b_raw)
        out.extend(w_fp16)
        print(
            f"Layer {idx}: {in_c}->{out_c} k={k} s={stride} p={pad} d={dilation} relu={relu} "
            f"({len(w_fp16)}B w_fp16 + {len(b_raw)}B bias)"
        )

    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_bytes(out)
    print(f"Wrote {output_path} ({len(out):,} bytes, {len(layers)} layers)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("onnx", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    export_onnx(args.onnx, args.output)
