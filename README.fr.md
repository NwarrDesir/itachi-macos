# CrowMirage

[English](README.md) · [Contribuer](CONTRIBUTING.md)

*Naruto Shippuden: Ultimate Ninja 5* recompilé pour les Mac Apple Silicon, avec Metal pour le rendu et Core Audio pour le son.

| Sélection des personnages (avant) | Même image en 2× |
|:--:|:--:|
| ![Ancien rendu du portrait](docs/images/menu-before.png) | ![Portrait en rendu progressif](docs/images/menu-after.png) |

## Compiler et jouer

Il faut une ISO de la version PAL (`SLES_556.05`). Le jeu n’est pas fourni.

Installer Xcode et Python 3. Il faut aussi CMake 3.21 ou plus et Ninja (`brew install cmake ninja`).

Remplacer `$HOME/Jeux/UN5.iso` par le chemin de l’ISO.

```sh
git clone https://github.com/NwarrDesir/CrowMirage.git
cd CrowMirage
make ISO="$HOME/Jeux/UN5.iso"
open build/native/Melvine.app
```

La première compilation télécharge les dépendances. Si l’ISO s’appelle `game.iso` à la racine du dépôt, `make` suffit.

Au clavier, les flèches permettent de naviguer dans les menus. **Entrée** correspond à Start, **Espace** à ✕ et **V** à △. Hors ligne, **F9** bascule en 4:3 d’origine.

## Duels

Les deux ISO doivent avoir la même empreinte SHA-256.

Sur le même réseau, choisir **Jouer en ligne → Créer en local** et copier l’invitation avec **⌘C**. Sur l’autre Mac, choisir **Rejoindre en local** et la coller avec **⌘V**.

Pour jouer sur Internet, [configurer un serveur de duels](Server/README.md).

## Crédits

[PS2Recomp] fournit le recompilateur et le moteur d’exécution. Les outils PAL, les correctifs et le pont audio viennent de [HiddenLeaf]. Les menus, la caméra et le HUD reprennent aussi une partie de ce travail.

Le code du SPU2 provient de PCSX2 via [ARMSX2]. [sse2neon] permet d’utiliser les fonctions SSE sur ARM.

[PS2Recomp]: https://github.com/ran-j/PS2Recomp/tree/e5636981a1c9de368f6b71e819c3dc188dfedbf4
[HiddenLeaf]: https://github.com/dfdx047/HiddenLeaf/tree/1d64323dfdeeda9680bfb9cd861edbd4ff2f1475
[ARMSX2]: https://github.com/ARMSX2/ARMSX2/tree/90126bdfea7a3ffb1fd288b2f7f0ae0b033af2d6
[sse2neon]: https://github.com/DLTcollab/sse2neon/tree/92f6de174717aef09033ad21568d5bb9e5470404
