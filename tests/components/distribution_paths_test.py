"""Check component-store selection through the shipped Windows entry point."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def run(executable, archives):
    packs = json.loads((archives / "components.json").read_text(encoding="utf-8"))
    locales = next(pack for pack in packs["packages"] if pack["id"] == "ui-locales")
    receipt = Path("ui-locales") / locales["sha256"] / ".installed"
    with tempfile.TemporaryDirectory(prefix="okap-distribution-") as temp:
        root = Path(temp)
        folder = root / "离线 版"
        adjacent = folder / "components"
        adjacent.mkdir(parents=True)
        program = folder / executable.name
        shutil.copyfile(executable, program)
        profile = root / "user"
        profile.mkdir()
        per_user = profile / "ok-ap-lite" / "components"
        env = os.environ.copy()
        env.pop("OKAP_COMPONENT_HOME", None)
        env["LOCALAPPDATA"] = str(profile)

        def command(*args):
            return subprocess.run(
                [str(program), "--headless", *args], cwd=root, env=env, check=True,
                capture_output=True, encoding="utf-8-sig", timeout=30,
            ).stdout

        def installed():
            rows = [line.split("\t") for line in command("--list-components").splitlines()]
            return {row[0] for row in rows if len(row) == 4 and row[3] == "已安装"}

        def install_locales(destination):
            command("--install-component", "ui-locales", "--package-dir", str(archives))
            assert (destination / receipt).read_text(encoding="ascii") == locales["sha256"]
            assert installed() == {"ui-locales"}

        assert not installed()
        install_locales(per_user)
        flag = adjacent / ".ok-ap-portable"
        flag.mkdir()
        assert installed() == {"ui-locales"}, "a directory was accepted as a bundle marker"
        flag.rmdir()
        flag.touch()
        assert not installed(), "full bundle used the user store"
        install_locales(adjacent)
        override = root / "other-store"
        env["OKAP_COMPONENT_HOME"] = str(override)
        assert not installed(), "explicit store did not take precedence"
        install_locales(override)
        assert (per_user / receipt).is_file() and (adjacent / receipt).is_file()


if __name__ == "__main__":
    run(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
    print("Minimal, extracted full bundle, marker type and explicit component store passed.")
