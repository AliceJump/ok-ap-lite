"""Generate the native map component's source catalog from exported JSON and normal images."""

import argparse
import sys
from pathlib import Path

if __package__:
    from .map_export.workflow import ROOT, export
else:
    from map_export.workflow import ROOT, export


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--source",
        type=Path,
        default=ROOT / "assets" / "map",
        help="Published area directories, exported table directory, or tables.json",
    )
    parser.add_argument(
        "--textures", type=Path, help="Ordinary map images for table input (default: source/textures)"
    )
    parser.add_argument("--output", type=Path, default=ROOT / "build" / "generated-maps")
    parser.add_argument("--languages", type=Path, help="Directory with map_names.json and/or map_ui.json")
    parser.add_argument("--lang", help="Output names, e.g. chs or jp; defaults to the source language")
    parser.add_argument(
        "--area-ids", type=int, nargs="+", default=(), help="Process selected areas including mirror areas"
    )
    parser.add_argument(
        "--include-all-areas",
        action="store_true",
        help="Also include interior and secondary areas from tables",
    )
    parser.add_argument(
        "--include-hidden", action="store_true", help="Include conditional teleport markers from tables"
    )
    parser.add_argument("--verify-overlay", type=Path, help="Write annotated verify_<area_id>.png images")
    args = parser.parse_args()
    if not sys.stdout.isatty() and hasattr(sys.stdout, "reconfigure"):
        # Redirected output must preserve map names even on non-CJK Windows.
        sys.stdout.reconfigure(encoding="utf-8")
    try:
        for area, name, points in export(**vars(args)):
            print(f"{area}  {name}  {points} waypoint(s)")
    except (OSError, ValueError, KeyError, TypeError) as exc:
        parser.exit(1, f"Map export failed: {exc}\n")


if __name__ == "__main__":
    main()
