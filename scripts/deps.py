from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
from pathlib import Path
from subprocess import check_call
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
DEPS = ROOT / "build/deps"
PATCHES = ROOT / "patches"
SOURCES = {
    "HiddenLeaf": ("dfdx047/HiddenLeaf", "1d64323dfdeeda9680bfb9cd861edbd4ff2f1475"),
    "PS2Recomp": ("ran-j/PS2Recomp", "e5636981a1c9de368f6b71e819c3dc188dfedbf4"),
}
TOOLS = {
    "elfio": ("serge1/ELFIO", "8ae6cec5d60495822ecd57d736f66149da9b1830"),
    "fmt": ("fmtlib/fmt", "407c905e45ad75fc29bf0f9bb7c5c2fd3475976f"),
    "libdwarf": ("davea42/libdwarf-code", "2e088b983562860f497b4fd789a3e61524eb857c"),
    "nlohmann_json": ("nlohmann/json", "9cca280a4d0ccf0c08f47a99aa71d1b0e52f8d03"),
    "rabbitizer": ("Decompollaborate/rabbitizer", "d5804fa488474830a47fbf9f3693048ec1e45589"),
    "sse2neon": ("DLTcollab/sse2neon", "92f6de174717aef09033ad21568d5bb9e5470404"),
    "toml11": ("ToruNiina/toml11", "be08ba2be2a964edcdb3d3e3ea8d100abc26f286"),
}


def fetch(item):
    name, (repo, commit) = item
    dest = DEPS / name
    patch = {"HiddenLeaf": "audio.patch", "PS2Recomp": "runtime.patch"}.get(name)
    version = sha256(commit.encode())
    if patch:
        version.update((PATCHES / patch).read_bytes())
    if name == "PS2Recomp":
        version.update(SOURCES["HiddenLeaf"][1].encode())
    if dest.exists():
        stamp = dest / ".itachi"
        if not stamp.is_file() or stamp.read_bytes() != version.digest():
            raise SystemExit(f"Version locale de {name} incompatible. Exécuter « make clean » avant de recompiler.")
        return

    print(f"{name} @ {commit[:10]}", flush=True)
    with TemporaryDirectory(dir=DEPS) as tmp:
        src = Path(tmp) / name
        check_call(["git", "init", "-q", src])
        check_call(["git", "fetch", "-q", "--depth=1", "--no-tags",
                    f"https://github.com/{repo}.git", commit], cwd=src)
        check_call(["git", "checkout", "-q", "--detach", commit], cwd=src)
        if name == "PS2Recomp":
            # The last two HiddenLeaf patches touch the same functions as the macOS port.
            folder = DEPS / "HiddenLeaf/recomp/patches"
            for number in range(1, 111):
                file, = folder.glob(f"{number:04d}-*.patch")
                check_call(["git", "apply", "--whitespace=nowarn", file], cwd=src)
        if patch:
            check_call(["git", "apply", PATCHES / patch], cwd=src)
        (src / ".itachi").write_bytes(version.digest())
        src.rename(dest)


def prepare():
    DEPS.mkdir(parents=True, exist_ok=True)
    with ThreadPoolExecutor(max_workers=4) as pool:
        tools = [pool.submit(fetch, item) for item in TOOLS.items()]
        for item in SOURCES.items():
            fetch(item)
        for job in tools:
            job.result()
