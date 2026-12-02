"""Pack pinned Jenga reference pixels. The tray includes only the small HUD crops."""
import argparse
from pathlib import Path

from PIL import Image

ASSETS = Path(__file__).resolve().parents[1] / "assets" / "jenga"
HUD = {"controls", "controls_right", "counter_divider"}


def grayscale(image, rounded):
    if image.mode == "L":
        return image.tobytes()
    rgb = image.convert("RGB").tobytes()
    if rounded:
        # COLOR_BGR2GRAY for the masked prompt, originally loaded in BGRA.
        return bytes((9798 * r + 19235 * g + 3735 * b + 16384) >> 15
                     for r, g, b in zip(rgb[::3], rgb[1::3], rgb[2::3]))
    # PNG decoder's fixed-point IMREAD_GRAYSCALE weights.
    return bytes((9797 * r + 19234 * g + 3737 * b) >> 15
                 for r, g, b in zip(rgb[::3], rgb[1::3], rgb[2::3]))


def pixel_array(name, data):
    rows = (", ".join(map(str, data[i:i + 32])) for i in range(0, len(data), 32))
    return "constexpr unsigned char " + name + "[] = {\n    " + ",\n    ".join(rows) + "\n};"


def pack(paths, output):
    declarations, rows = [], []
    for path in paths:
        with Image.open(path) as image:
            token = ("result_" if path.parent.name == "results" else "") + path.stem
            masked = path.stem == "controls_right" and "A" in image.getbands()
            declarations.append(pixel_array(token + "_gray", grayscale(image, masked)))
            if masked:
                declarations.append(pixel_array(token + "_mask", image.getchannel("A").tobytes()))
            mask = token + "_mask" if masked else "nullptr"
            rows.append(f'    {{"{token}", {image.width}, {image.height}, {token}_gray, {mask}}}')
    declarations.append("constexpr Asset packedAssets[] = {\n" + ",\n".join(rows) + "\n};")
    data = ("// Generated from assets/jenga.\n" + "\n".join(declarations) + "\n").encode("ascii")
    if not output.exists() or output.read_bytes() != data:
        output.write_bytes(data)


def pack_notices(folder):
    licenses = ASSETS.parents[1] / "src/jenga/vision/licenses"
    contents = ["OpenCV 4.12.0. https://github.com/opencv/opencv/tree/49486f61fb25722cbcf586b7f4320921d46fb38e"]
    for path in sorted(licenses.glob("*.txt")):
        contents.extend([path.stem, path.read_text(encoding="utf8")])
    data = ('constexpr char notices[] = R"OKAPNOTICE(' + "\n\n".join(contents) + ')OKAPNOTICE";\n').encode("utf8")
    output = folder / "vision_notices.inc"
    if not output.exists() or output.read_bytes() != data:
        output.write_bytes(data)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--include", type=Path, required=True)
    folder = parser.parse_args().include
    folder.mkdir(parents=True, exist_ok=True)
    paths = sorted(ASSETS.rglob("*.png"))
    pack([p for p in paths if p.stem in HUD], folder / "jenga_hud.inc")
    pack([p for p in paths if p.stem not in HUD and p.stem != "score"], folder / "jenga_pieces.inc")
    pack_notices(folder)
