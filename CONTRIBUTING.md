# Contributing

With Xcode and Python 3 installed, run these from the project root. Neither test needs a disc image.

```sh
make test
make test-metal
```

## Where to start

- [Raster.metal](Sources/Metal/Raster.metal) draws the scene. [Display.metal](Sources/Metal/Display.metal) filters the final image.
- [AppleHost.mm](Sources/Runtime/AppleHost.mm) handles input and presentation. [AudioStream.h](Sources/Runtime/AudioStream.h) buffers audio.
- [Sources/Online](Sources/Online) contains the Mac client. [Server/duel.py](Server/duel.py) handles matchmaking and relays packets.

The build generates files under `build/`. Keep changes to upstream code in [patches](patches). After changing a patch, run `make clean` and [rebuild](README.md#build-and-play).

To check frame pacing, run `python3 Tests/Pacing.py --windowed` after building the app. It replays a fight with a temporary memory card. Keep the game window visible throughout the run.

For a bug report, include the Mac model, macOS version and steps to reproduce it. For rendering changes, capture the same scene before and after the patch.
