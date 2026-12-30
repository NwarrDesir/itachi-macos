# SPDX-License-Identifier: GPL-3.0-or-later
import os
import shutil
import subprocess
import sys
from pathlib import Path

from deps import DEPS, ROOT, TOOLS, prepare
from recompile import generate

BUILD = ROOT / "build"
BIN = BUILD / "tools"
GAME = BUILD / "game"


def compile_target(source, dest, *flags, targets):
    subprocess.run(["cmake", "-S", source, "-B", dest, "-G", "Ninja",
                    "-DCMAKE_BUILD_TYPE=Release", *flags], check=True)
    subprocess.run(["cmake", "--build", dest, "--target", *targets], check=True)


def build_tools():
    paths = [f"-DFETCHCONTENT_SOURCE_DIR_{name.upper()}={DEPS / name}" for name in TOOLS]
    compile_target(DEPS / "PS2Recomp", BIN, *paths,
                   "-DPS2X_BUILD_RUNTIME=OFF", "-DPS2X_BUILD_TEST=OFF", "-DPS2X_BUILD_STUDIO=OFF",
                   targets=["ps2_analyzer", "ps2_recomp"])


def main():
    iso = Path(os.environ.get("ISO") or "game.iso").expanduser().resolve()
    if not iso.is_file():
        raise SystemExit(f'ISO introuvable : {iso}\nUsage : make ISO="/chemin/vers/jeu.iso"')
    with iso.open("rb") as disc:
        disc.seek(16 * 2048)
        if disc.read(6) != b"\x01CD001":
            raise SystemExit("Image ISO 9660 illisible.")
    for tool in ("git", "cmake", "ninja", "xcrun"):
        if not shutil.which(tool):
            raise SystemExit(f"{tool} introuvable dans le PATH.")
    prepare()
    build_tools()
    generate(iso, GAME)
    compile_target(ROOT, BUILD / "cmake", f"-DDISC_IMAGE={iso}", targets=["Melvine"])
    print("open build/native/Melvine.app")


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as error:
        print(f"Échec de {error.cmd[0]}", file=sys.stderr)
        sys.exit(1)
