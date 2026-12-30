#!/bin/sh
# Both clients run on loopback with temporary memory cards.
set -eu
app="$PWD/build/native/Melvine.app/Contents/MacOS/Melvine"
mkdir -p build/validation
out=$(mktemp -d "$PWD/build/validation/match.XXXXXX")
key=$(openssl rand -hex 16)
export MELVINE_TEST_DUEL=1 MELVINE_WINDOWED=1
a= b= timer=
cleanup() {
    for pid in "$a" "$b" "$timer"; do
        if [ -n "$pid" ]; then kill "$pid" 2>/dev/null || true; fi
    done
}
trap cleanup EXIT
trap 'exit 1' INT TERM
if [ "${MELVINE_TEST_MENU:-0}" = 1 ]; then
    # Check the cursor position after returning from the lobby to Boutique.
    mkdir -p "$out/mc0"
    MELVINE_WORK_DIR="$out" HL_MC_ROOT="$out/mc0" MELVINE_TEST_OUTPUT="$out" \
    MELVINE_TIMING_FROM=4620 MELVINE_TIMING_STOP=1 HL_FAST_UNTIL=3390 \
    MELVINE_FINAL_FRAMES=3690,4230,4268,4290,4320,4480,4780,5890,6050 \
    HL_PADROUTE="555:DOWN,650:CROSS,1560:START,2080:START,2330:START,2520:UP,2650:CROSS,3179:DOWN,3260:DOWN,3340:DOWN,3480:CROSS,3570:DOWN,3650:CROSS,3740:TRIANGLE,3800:TRIANGLE,3860:DOWN,3950:UP,4020:CROSS,4070:DOWN,4100:DOWN,4130:DOWN,4200:CROSS,4260:CROSS" \
    "$app" -DuelNickname Akira >"$out/p1.log" 2>&1 &
    a=$!
    for i in $(seq 1 100); do
        if [ -s "$out/invitation" ]; then break; fi
        kill -0 "$a" || exit 1
        sleep 1
    done
    key=$(cat "$out/invitation")
    rm -f "$out/invitation"
    test "${#key}" = 32
else
    MELVINE_MODE=host MELVINE_NAME=Akira MELVINE_INVITE="$key" "$app" >"$out/p1.log" 2>&1 &
    a=$!
fi
sleep 1
MELVINE_MODE=join MELVINE_NAME=Rin MELVINE_INVITE="127.0.0.1/$key" "$app" >"$out/p2.log" 2>&1 &
b=$!
(sleep 200; kill -TERM $$) &
timer=$!
wait "$a"; a=
wait "$b"; b=
for side in p1 p2; do
    grep -F 'champ=1801' "$out/$side.log" | grep -Eq 'tests=73 appels=[1-9][0-9]* humains=3 actifs=3'
    sed -n 's/^.*\[Duel\] champ=/champ=/p' "$out/$side.log" | sed -E 's/tests=[0-9]+ //' >"$out/$side.txt"
done
if [ "${MELVINE_TEST_MENU:-0}" = 1 ]; then
    # The fight and the menu must share one AppKit window.
    test "$(grep -c '\[AppKit\]' "$out/p1.log")" = 1
    grep -Eq 'final-589[01].ppm input (1024x896|1536x1344)' "$out/p1.log"
    grep -Eq 'final-605[01].ppm input 512x512' "$out/p1.log"
fi
cmp "$out/p1.txt" "$out/p2.txt"
printf 'Duel validé dans %s\n' "$out"
