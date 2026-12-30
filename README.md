# CrowMirage

[Français](README.fr.md) · [Contributing](CONTRIBUTING.md)

*Naruto Shippuden: Ultimate Ninja 5* recompiled for Apple Silicon, with Metal graphics and Core Audio.

| Character select (before) | Same frame at 2× |
|:--:|:--:|
| ![Previous portrait rendering](docs/images/menu-before.png) | ![Progressive portrait rendering](docs/images/menu-after.png) |

## Build and play

You'll need your own PAL ISO (`SLES_556.05`). The game isn't included.

Install Xcode, Python 3, CMake 3.21 or later and Ninja. With Homebrew, `brew install cmake ninja` covers both build tools.

Replace `$HOME/Games/UN5.iso` with the path to your disc image.

```sh
git clone https://github.com/NwarrDesir/CrowMirage.git
cd CrowMirage
make ISO="$HOME/Games/UN5.iso"
open build/native/Melvine.app
```

The first build downloads the dependencies. If you put `game.iso` in the project root, just run `make`.

Use the arrow keys to navigate menus. **Return** is Start, **Space** is ✕ and **V** is △. **F9** toggles the original 4:3 view offline.

## Multiplayer

Both disc images must have the same SHA-256 hash.

On the same network, choose **Jouer en ligne → Créer en local** and copy the invite with **⌘C**. On the other Mac, choose **Rejoindre en local** and paste it with **⌘V**.

For internet matches, [set up a duel server](Server/README.en.md).

## Credits

[PS2Recomp] provides the recompiler and runtime. The PAL tools, patches and audio bridge come from [HiddenLeaf]. The menus, camera and HUD also build on their work.

The SPU2 code comes from PCSX2 via [ARMSX2]. [sse2neon] maps SSE intrinsics to ARM NEON.

[PS2Recomp]: https://github.com/ran-j/PS2Recomp/tree/e5636981a1c9de368f6b71e819c3dc188dfedbf4
[HiddenLeaf]: https://github.com/dfdx047/HiddenLeaf/tree/1d64323dfdeeda9680bfb9cd861edbd4ff2f1475
[ARMSX2]: https://github.com/ARMSX2/ARMSX2/tree/90126bdfea7a3ffb1fd288b2f7f0ae0b033af2d6
[sse2neon]: https://github.com/DLTcollab/sse2neon/tree/92f6de174717aef09033ad21568d5bb9e5470404
