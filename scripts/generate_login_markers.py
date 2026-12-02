"""Generate the three native login/privacy crops used before any optional vision package."""
import argparse
import re
from pathlib import Path

from PIL import Image

ASSETS = Path(__file__).resolve().parents[1] / "assets/daily"


def inverse_white(rgb, width, height):
    mask = []
    for r, g, b in zip(rgb[::3], rgb[1::3], rgb[2::3]):
        v = max(r, g, b)
        saturation = ((v - min(r, g, b)) * (((255 << 12) + v // 2) // v) + 2048) >> 12 if v else 0
        mask.append(v >= 200 and saturation <= 50)
    # OpenCV's MORPH_CLOSE, rectangular 2x2 kernel with default (1,1) anchor.
    def kernel(values, operation):
        return [operation(values[yy * width + xx] for yy in range(max(0,y-1),y+1)
                          for xx in range(max(0,x-1),x+1)) for y in range(height) for x in range(width)]
    return bytes(0 if pixel else 1 for pixel in kernel(kernel(mask, any), all))


def emit_array(name, data):
    rows = [",".join(map(str, data[i:i+32])) for i in range(0, len(data), 32)]
    return "constexpr unsigned char " + name + "[] = {\n    " + ",\n    ".join(rows) + "\n};"


def generate(output):
    lines = ["// Generated from the three original login crops in assets/daily."]
    for name in ("account_switch", "login_in", "login_out"):
        [path] = list(ASSETS.glob(name + "_1920x1080_*.png"))
        x,y = map(int,re.fullmatch(name+r"_1920x1080_(\d+)_(\d+)",path.stem).groups())
        with Image.open(path) as image:
            w,h=image.size
            rgb=image.convert("RGB").tobytes()
        lines.append(emit_array(name+"_pixels",rgb))
        mask = "nullptr"
        if name=="login_out":
            mask=name+"_inverseWhite"
            lines.append(emit_array(mask,inverse_white(rgb,w,h)))
        lines.append(f"constexpr Marker {name}{{{{{x},{y},{w},{h}}},{name}_pixels,{mask}}};")
    data=("\n".join(lines)+"\n").encode("ascii")
    output.parent.mkdir(parents=True,exist_ok=True)
    if not output.exists() or output.read_bytes()!=data:
        output.write_bytes(data)


if __name__ == "__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output",type=Path,required=True)
    generate(parser.parse_args().output)
