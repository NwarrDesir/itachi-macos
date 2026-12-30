# Itachi

Portage de *Naruto Shippuden: Ultimate Ninja 5* sur Mac Apple Silicon. Le jeu tourne en ARM64 avec Metal et Core Audio.

## Compilation

Le jeu n’est pas fourni. Chaque joueur doit disposer de sa propre ISO de la version PAL (`SLES_556.05`).

- Xcode et Python 3
- CMake 3.21 minimum et Ninja (`brew install cmake ninja`)

Adapter le chemin de l’ISO et lancer la compilation à la racine du dépôt.

```sh
make ISO="$HOME/Jeux/UN5.iso"
open build/native/Melvine.app
```

Sans argument, `make` cherche `game.iso` à la racine du dépôt. Le premier appel à `make` télécharge les dépendances.

## Jeu en réseau

Pour jouer ensemble, les deux ISO doivent avoir la même empreinte SHA-256.

En local, ouvrir **Jouer en ligne → Créer en local** et copier l’invitation avec **⌘C**. Sur l’autre Mac, choisir **Rejoindre en local** et coller l’invitation avec **⌘V**.

Pour jouer sur Internet, [configurer un serveur de duels](Server/README.md).

## Tests sans ISO

```sh
make test
make test-metal
```

## Crédits

[PS2Recomp] fournit le recompilateur et le moteur d’exécution. Les outils PAL, les correctifs et le pont audio viennent de [HiddenLeaf]. Les menus, la caméra et le HUD reprennent aussi une partie de ce travail.

Le code du SPU2 provient de PCSX2 via [ARMSX2]. [sse2neon] permet d’utiliser les fonctions SSE sur ARM.

[PS2Recomp]: https://github.com/ran-j/PS2Recomp/tree/e5636981a1c9de368f6b71e819c3dc188dfedbf4
[HiddenLeaf]: https://github.com/dfdx047/HiddenLeaf/tree/1d64323dfdeeda9680bfb9cd861edbd4ff2f1475
[ARMSX2]: https://github.com/ARMSX2/ARMSX2/tree/90126bdfea7a3ffb1fd288b2f7f0ae0b033af2d6
[sse2neon]: https://github.com/DLTcollab/sse2neon/tree/92f6de174717aef09033ad21568d5bb9e5470404
