# Third-party notices

This notice describes provenance and applicable third-party licenses. It does not
grant rights to third-party material or authorize redistribution of the original
game or translations. The project MIT license applies only to original contributions whose copyright
holders can authorize it. See LICENSE-SCOPE.md.

## Reference implementations

- **lainTSX** (ad044 and contributors): https://github.com/ad044/lainTSX,
  reference revision `7eb05f546f8a7a797a56edc4e0ca5162ced1c4d4`. Native scene
  layouts, behavior, configuration tables and asset recipes have been consulted
  and adapted to C/Python. No project-wide source license appears in that
  revision. The availability of source on GitHub is not an open-source license.
  The maintainer reports verbal authorization from the lainTSX authors to
  distribute this adapted port source and compiled binary publicly. This is
  not an independently verified upstream license or an authorization to
  sublicense upstream contributions under MIT. Those contributions are
  identified separately and remain subject to their rights holders’ terms.
- **lain-psx-decompiled** (Y0oshi and contributors), reference revision
  `3c98455be70f13aa253b5e205744437282e5ba4e`:
  https://github.com/Y0oshi/lain-psx-decompiled . The reference repository
  includes an MIT license; see full text below. This license only applies to
  material the licensors are entitled to license. It cannot grant rights to
  the underlying commercial game. Original timing/format references and
  reimplementation details are described in the engineering notes.

## Bundled third-party material

| Material | License / notice | Location |
| --- | --- | --- |
| libvita2d (xerpi / Sergi Granell) | MIT, preserve original copyright and license | `vendor/libvita2d/LICENSE`; native C, headers, shaders and corresponding upstream GXP object files |
| open-shacccg contributors | MIT, preserve original copyright and license | `vendor/LICENSE.open-shacccg`; generated shader provenance in `docs/GPU-SHADER-PROVENANCE.md` |
| dr_flac (David Reid) | Public domain/Unlicense or MIT No Attribution; retain upstream header/license text | `src/vendor/dr_flac.h`; SHA-256 `bd569c910a7c465e481fd50af84e2871e81e2154e30ac510d98f953cc0d5a546`, upstream revision `dfbebc36e7a17a0f9511798c1bd77d96f0e74413` |
| DejaVu Sans Mono / Bitstream Vera | Bitstream Vera license; DejaVu modifications public domain; preserve notice | `FONT-LICENSE.txt`; generated bitmap glyphs and independent QA/LiveArea graphics |
| PS Vita SDK, FFmpeg, jPSXdec, ImageMagick, Pillow, LZ4 | External build/import dependencies, not distributed as executables in the archive | Install from their respective sources and comply with their licenses |

The binary package should preserve all applicable copyright and licensing
notices, including the reference MIT notice if derived material is distributed.
The project license must not override the listed third-party terms.

## Original game and translation materials (not included)

The original Serial Experiments Lain PlayStation game, its media, artwork, audio,
character designs, script, original executable, and related marks remain the
property of their respective rights holders. This is an unofficial fan project
unless the relevant rights holders establish otherwise. Users must provide
lawfully acquired local originals and follow applicable restrictions. The port
does not grant permission to distribute the original game materials. It contains
some source-derived constants, layout and timing metadata; these must not be mistaken for newly created assets or placed under the port
license. No license to original game data is asserted.

Subtitle sources are separate: https://github.com/laingame-net/lainvtt,
reference revision `ac8ce93cf163d1abce65ba1719d8f60c352a918c`, translations and
timings credited by https://3d.laingame.net/. No public transcript redistribution
license was found in the project audit. The generated language pack and actual
subtitle/transcript files are not part of the distribution.

The demo WAV/LVC files, demo captions and QA artwork are test content.
The generator scripts reproduce these files. The three catalog LiveArea
images were supplied by the maintainer and converted to indexed PNG. They
are separate from the code license; no additional rights are asserted.

## Reference MIT license (lain-psx-decompiled)

MIT License

Copyright (c) 2026 Y0oshi

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
