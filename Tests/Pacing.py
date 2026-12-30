"""Replay a PAL fight with a temporary memory card. Keep the game window visible."""
import os
import sys
from pathlib import Path
import re
import struct
import subprocess
import tempfile

game = Path("build/native/Melvine.app/Contents/MacOS/Melvine").resolve()
route = (
    "650:CROSS,1560:START,2080:START,2330:START,2520:UP,2650:CROSS,"
    "3179:DOWN WAIT WAIT CROSS,3587:CROSS WAIT WAIT CROSS,"
    "3827:CROSS,4059:CROSS,4233:CROSS,4391:CROSS,4545:CROSS,4715:CROSS,"
    "4893:CROSS,5083:CROSS,5226:CROSS,5306:CROSS,5386:CROSS,5468:CROSS,5548:CROSS,5630:CROSS"
)


def check(folder, log):
    def times(name):
        return struct.unpack("<1501q", (folder / name).read_bytes())

    fields = times("fields.ns")
    samples = [(i, t) for i, t in enumerate(times("presented.ns")) if t > 0]
    shown = [t for _, t in samples]
    audio = re.search(r"SPU2 frames=(\d+) partial buffers=(\d+)", log)
    display = re.search(r"direct=(\d+) uploaded=(\d+)", log)
    if not all(fields) or len(shown) < 2 or not display or not audio or not int(audio[1]):
        print(f"{sum(t > 0 for t in fields)}/{len(fields)} horodatages PAL, "
              f"{len(shown)} présentations Metal", file=sys.stderr)
        for line in log.splitlines():
            if line.startswith(("[Core Audio]", "[Display] measured", "[Metal] scene")):
                print(line, file=sys.stderr)
        if not display:
            raise SystemExit("Compteur d’envois Metal absent.")
        if not audio or not int(audio[1]):
            raise SystemExit("Aucun relevé audio exploitable.")
        raise SystemExit("Horodatages incomplets. Garder la fenêtre du jeu visible.")
    if "scene 1024x896" not in log:
        raise SystemExit("Combat en 2× non détecté.")
    elapsed = (fields[-1] - fields[0]) / 1e9
    gaps = sorted((b - a) / 1e6 for a, b in zip(shown, shown[1:]))
    sent = int(display[1]) + int(display[2])
    print(f"1 500 trames PAL en {elapsed:.3f} s")
    print(f"Metal : {len(shown)}/{sent} images présentées, "
          f"p99 {gaps[int(len(gaps) * .99)]:.1f} ms, maximum {max(gaps):.1f} ms")
    print(f"Core Audio : {audio[2]} tampons incomplets sur toute l’exécution")
    hidden = re.search(r"hidden=(\d+)", log)
    if hidden and int(hidden[1]):
        raise SystemExit(f"Fenêtre masquée sur {hidden[1]} envois. Mesure d’affichage invalide.")
    queue = re.search(r"queue overruns=(\d+)", log)
    sound = re.search(r"callbacks=(\d+) jumps=(\d+)", log)
    if not queue or not sound or not int(sound[1]):
        raise SystemExit("Relevé de la file Metal ou des horodatages audio absent.")
    print(f"{queue[1]} débordements de file, {sound[2]} discontinuités sur {sound[1]} appels audio")
    if int(queue[1]) or int(sound[2]):
        raise SystemExit("Perte de trame ou rupture de la chronologie audio.")
    if len(shown) != sent:
        raise SystemExit("Présentations manquantes. Garder la fenêtre visible pendant le test.")
    # The 30 s interval includes both endpoints. Each pair shares one progressive surface.
    paired = re.search(r"paired=(\d+)", log)
    if not paired or sent + int(paired[1]) != len(fields):
        raise SystemExit("Trames PAL manquantes avant la présentation.")
    if int(display[2]) or [i for i, _ in samples] != list(range(0, len(fields), 2)):
        raise SystemExit("Le combat doit présenter une image Metal toutes les deux trames PAL.")
    # A 50 ms gap is normal across two PAL fields at 60 Hz, never across one.
    for (i, start), (j, end) in zip(samples, samples[1:]):
        if j - i > 2 or abs((end - start) / 1e6 - 20 * (j - i)) > 17:
            raise SystemExit(f"Écart de {(end - start) / 1e6:.1f} ms entre les trames {i} et {j}.")
    if abs(elapsed - 30) > .05 or min(gaps) <= 0 or max(gaps) > 51 or int(audio[2]):
        raise SystemExit("Cadence ou son irrégulier.")


if __name__ == "__main__":
    if not game.is_file():
        raise SystemExit("Compiler le jeu avant le test.")
    env = {k: v for k, v in os.environ.items() if not k.startswith(("HL_", "MELVINE_"))}
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        env.update(MELVINE_WORK_DIR=tmp, HL_MC_ROOT=str(folder / "mc"),
                   MELVINE_TIMING_STOP="1", MELVINE_TIMING_FROM="5650",
                   HL_FAST_UNTIL="5300", HL_PADROUTE=route)
        if "--windowed" in sys.argv:
            env["MELVINE_WINDOWED"] = "1"
        result = subprocess.run([game], env=env, cwd=folder, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=180)
        log = result.stdout.decode(errors="replace")
        if result.returncode or not (folder / "presented.ns").exists() or not (folder / "fields.ns").exists():
            raise SystemExit(log[-800:])
        check(folder, log)
