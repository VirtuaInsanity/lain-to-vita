# Lain to Vita

Native PS Vita port of *Serial Experiments Lain* (PlayStation, 1998).
The game runs locally in C, using GXM for rendering.


## Installation

1. Install the VPK on a homebrew-enabled Vita with VitaShell.
2. Prepare data from your own game discs. See [the import guide](IMPORT.md).
3. Copy the generated files to `ux0:data/lvportlab/`.
4. Launch Private Site Archive.

The minimum data layout is:

```text
ux0:data/lvportlab/
    site.bin
    nodes/
    special/
    sfx/
    subtitles.lvs  (optional)
    save/          (created by the game)
```

The application title ID is `LVPRT0030`. Updates to the VPK don't require
re-importing the data. Keep the existing save directory.

## Controls

| Input | Action |
| --- | --- |
| D-pad | Navigate nodes and floors |
| Circle | Select / open |
| Front touch | Select; double-tap to open |
| L or R | Shoulder navigation on release |
| L+R and right stick | Look around (left stick and D-pad also work) |
| Release L or R | Return camera to center |
| Jump to Floor (bottom right) or Start+L | Choose a floor |
| Select+Square | Toggle performance display |

Some screens have their own controls. English and Russian subtitles are
available when the corresponding local subtitle data is installed.

## Build

Requirements: VitaSDK, a host C compiler, Python 3.10+, and FFmpeg.
The application can be built without game assets.

```sh
make test
VITASDK=/path/to/vitasdk make vita
python3 tests/verify_package.py
```

Output: `build/LVPrivateSite.vpk`. The separate `build/LVPortLab.vpk`
(`LVLAB0030`) contains test content and is not the game.

## Project layout

- `src/`: game runtime, renderer, audio, input and save handling.
- `tools/`: local asset import and conversion utilities.
- `tests/`: host tests and Vita package checks.
- `vendor/`: third-party libraries.
- `docs/`: import instructions and development notes.


## Status

Navigation, local media playback, unlock progression, saves and native
special scenes are implemented. The host suite and Vita package checks pass.
This version still needs testing on physical hardware; matching PS1 graphics
and audio exactly is not guaranteed.

For bug reports, include the build number, screen, steps to reproduce and
the performance display if relevant. See [0.45 release notes](RELEASE_NOTES.md).

## Credits

- Original game: its respective creators and rights holders.
- [lainTSX](https://github.com/ad044/lainTSX) by ad044 and contributors:
  web implementation and reference.
- [lain-psx-decompiled](https://github.com/Y0oshi/lain-psx-decompiled) by
  Y0oshi and contributors: original behavior research.
- [3d.laingame.net](https://3d.laingame.net/) and
  [lainvtt](https://github.com/laingame-net/lainvtt): translation teams.
  French localization: DarcoldDestolle, Gigoteur, Pierre Missègue,
  atomheartother.
  Spanish localization: eternofímero, ElZy1ncc, Yamete, W0nder0ofE, Argentino,
  joaquin_masimelli, rAleksandrrr_43, halosesparta, PiWter, Cyberpunker00,
  AndriaSarif, alfonso.castillo227, bbbaaalllsss, zodismegalame, loki123p,
  diechie, agiosilysion, ljarcosroman.
  Subtitle works remain credited to their authors; they are not part of the port's license.
- libvita2d, open-shacccg, dr_flac and DejaVu fonts.

The port's original contributions are under the [MIT license](LICENSE).
Adapted upstream material and libraries retain their own terms; see
[license scope](LICENSE-SCOPE.md) and [notices](THIRD_PARTY_NOTICES.md).
