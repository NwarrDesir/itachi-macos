# SPDX-License-Identifier: GPL-3.0-or-later
import re
import shutil
import subprocess
import sys
from hashlib import sha256
from pathlib import Path
from tempfile import TemporaryDirectory

from deps import DEPS, ROOT

LEAF = DEPS / "HiddenLeaf"
TOOLS = ROOT / "build/tools"
ANALYZER = TOOLS / "ps2xAnalyzer/ps2_analyzer"
RECOMP = TOOLS / "ps2xRecomp/ps2_recomp"
UN5 = LEAF / "tools/un5.py"
OVERLAYS = LEAF / "recomp/overlays.py"


def extract(iso, dest):
    sys.path.insert(0, str(UN5.parent))
    from un5 import BASE_ELF, BASE_ELF_SHA256, BASE_OVERLAYS, Iso

    disc = Iso(iso)
    for name, expected in {BASE_ELF: BASE_ELF_SHA256, **BASE_OVERLAYS}.items():
        if name not in disc.files:
            raise SystemExit(f"{name} absent. Il faut le disque PAL ({BASE_ELF}).")
        data = disc.read(name)
        if sha256(data).hexdigest() != expected:
            raise SystemExit(f"{name} ne correspond pas à la version PAL ({BASE_ELF}).")
        (dest / Path(name).name).write_bytes(data)
    return dest / BASE_ELF


def run(folder, *args):
    log = ROOT / "build/recompile.log"
    with log.open("ab") as out:
        status = subprocess.run(args, cwd=folder, stdout=out, stderr=subprocess.STDOUT)
        if status.returncode:
            raise SystemExit(f"Échec de {Path(args[0]).name}. Voir {log}")


def setting(config, key, value):
    text, count = re.subn(rf"^{key}\s*=.*$", f'{key} = "{value}"', config.read_text(), flags=re.M)
    if count != 1:
        raise SystemExit(f"Clé TOML inattendue : {key}")
    config.write_text(text)


def translate(elf, callers, main=False):
    print(f"Compilation de {elf.name}", flush=True)
    folder = elf.parent
    config = folder / "config.toml"
    output = folder / "output"
    run(folder, ANALYZER, elf.name, config.name)
    setting(config, "output", "./output/")
    if main:
        run(folder, sys.executable, UN5, "stubfix", config.name)

    # The second pass uses map.csv to resolve calls between modules.
    run(folder, RECOMP, config.name)
    run(folder, sys.executable, UN5, "fnmap", elf.name, "output", "map.csv", "--also", *callers)
    setting(config, "ghidra_output", "map.csv")
    shutil.rmtree(output)
    run(folder, RECOMP, config.name)
    return output


def generate(iso, game):
    stamp = game / "ready"
    digest = sha256(Path(__file__).read_bytes())
    for path in (ANALYZER, RECOMP, UN5, OVERLAYS):
        digest.update(path.read_bytes())
    with TemporaryDirectory(dir=game.parent) as tmp:
        folder = Path(tmp)
        boot = extract(iso, folder)
        if stamp.exists() and stamp.read_bytes() == digest.digest():
            return

        log = ROOT / "build/recompile.log"
        log.write_text("")
        main = folder / "main.elf"
        run(folder, sys.executable, UN5, "prepelf", boot, main)
        bins = sorted(folder.glob("*.BIN"))
        modules = {}
        for src in bins:
            name = src.stem.lower()
            elf = folder / name / f"{name}.elf"
            elf.parent.mkdir()
            run(folder, sys.executable, UN5, "ovlelf", src, elf)
            modules[name] = elf

        def callers(elf):
            return [main, *(other for other in modules.values() if other != elf)]

        for src, elf in zip(bins, modules.values()):
            run(folder, sys.executable, UN5, "ovlelf", src, elf, "--from", *callers(elf))

        result = folder / "game"
        overlays = result / "Overlays"
        overlays.mkdir(parents=True)
        boot.rename(result / boot.name)
        translate(main, modules.values(), main=True).rename(result / "Main")
        for src, elf in zip(bins, modules.values()):
            output = translate(elf, callers(elf))
            run(folder, sys.executable, OVERLAYS, elf.stem, src, output, overlays)
        run(folder, sys.executable, OVERLAYS, "--list", overlays, *modules)
        if "[error]" in log.read_text(errors="replace"):
            raise SystemExit(f"Erreur de recompilation. Voir {log}")
        (result / "ready").write_bytes(digest.digest())
        if game.exists():
            game.rename(folder / "old")
        result.rename(game)
