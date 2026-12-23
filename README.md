# Lain to Vita

Unofficial native PS Vita homebrew port of *Serial Experiments Lain* (PlayStation, 1998). Version **0.45** is a development preview.

## Download

[Release v0.45](https://github.com/VirtuaInsanity/lain-to-vita/releases/tag/v0.45) contains the installable VPK and the complete corresponding C source, local import tools, build instructions, tests and notices in `Lain-Vita-0.45-Source.zip`.

The VPK is an application only. It does not include the original game, recordings, disc images or translated subtitles. Use your own lawfully acquired game data; the detailed English README inside the source archive explains local import and installation. Copy the prepared data to `ux0:data/lvportlab/` and install the VPK using an already homebrew-capable Vita. Existing data and saves need not be recopied when updating.

## Features

- Native Site A/B navigation, unlock progression and persistent saves.
- GPU-accelerated rendering, local audio/video and special scenes.
- Front touch navigation, Jump to Floor button, L+R manual free-look.
- English/Russian subtitle support with separately authorized local subtitle data.

75 host tests passed, one optional test skipped; Vita ARM compilation and relocation checks passed. The exact 0.45 binary still needs physical-console verification.

## Credits and licensing

Original port contributions are MIT-licensed. Acknowledgements to [ad044 and the lainTSX contributors](https://github.com/ad044/lainTSX), [laingame.net](https://laingame.net/), [Y0oshi's PS1 research](https://github.com/Y0oshi/lain-psx-decompiled), and the VitaSDK, libvita2d and open-shacccg developers. See [license scope](LICENSE-SCOPE.md) and [third-party notices](THIRD_PARTY_NOTICES.md). Third-party code and original game materials retain their respective rights; no blanket MIT grant is made for them. This is an unofficial fan project.
