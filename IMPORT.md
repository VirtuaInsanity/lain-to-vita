# Preparing game data

No disc downloads or copyrighted packs are offered. The import utilities read
local files, verify expected source layouts and write a separate working
archive. The original Japanese Mode2/2352 discs SLPS-01603/01604 are the
validated source format. Different revisions are not guaranteed.

## Import from discs

Install Python 3.10+, Pillow, NumPy, FFmpeg/ffprobe, Java and host liblz4.
For original STR video, use a local, authorized Lain-compatible jPSXdec
version; the ordinary FFmpeg MDEC decoder does not decode all of these movies.
Special-art preparation also needs ImageMagick 7 and Node.js. Obtain the
appropriate local lainTSX reference checkout separately from its repository;
the port uses metadata for the pinned revision
`7eb05f546f8a7a797a56edc4e0ca5162ced1c4d4`. The reference is **not vendored**.

Set paths to your **local** files. The output is deliberately outside the
repository. The examples use a POSIX shell; substitute your own absolute
paths on Windows.

```sh
REF=/path/to/local/authorized/lainTSX
D1=/path/to/your/disc1.bin
D2=/path/to/your/disc2.bin
OUT=/path/to/private/lain-vita-data
JAR=/path/to/local/authorized/jpsxdec.jar

# Read-only catalog check.
python3 tools/import_psx_corpus.py "$REF"

# Read-only source check for a small initial group.
python3 tools/import_psx_corpus.py "$REF" \
  --disc1 "$D1" --disc2 "$D2" --node 0414a --node 1200b

# Convert a bounded batch into the local archive.
python3 tools/import_psx_corpus.py "$REF" \
  --disc1 "$D1" --disc2 "$D2" --output "$OUT" \
  --jar "$JAR" --next 4 --max-output-mib 1024 \
  --scratch-limit-mib 4096 --reserve-mib 512 --apply
```

Repeat the last command until the report shows `selected_nodes: 0`. It
skips correctly completed entries and will not overwrite unmanaged data.
Allow sufficient disk space for original lossless video and temporary
conversion. Do not reuse an incomplete unmanaged output directory.

Audit the generated ordinary media before transferring it:

```sh
python3 tools/import_psx_corpus.py "$REF" \
  --disc1 "$D1" --disc2 "$D2" --output "$OUT" \
  --audit-existing --verify-existing
```

The catalog plus ordinary-media importer does **not** create every special
scene, animation, title, music or ending resource. See
[local special-resource preparation](LOCAL-SPECIAL-IMPORT.md). The
direct path is a set of engineering utilities, not a one-click full-game
installer. It requires locally acquired inputs and technical setup.

## Import from an existing local archive

If you already have a local authorized lainTSX checkout and its prepared
`public/` media (from your lawfully acquired game inputs), this is a legacy
compatibility path. A git clone alone is not sufficient; there must be
actual prepared media.

```sh
python3 tools/prepare_archive.py "$REF" /path/to/your/prepared/public \
  /path/to/private/new-archive --all-present --dry-run
python3 tools/prepare_archive.py "$REF" /path/to/your/prepared/public \
  /path/to/private/new-archive --all-present
```

Review `import-report.json`; expected entries should report `converted`.
Do not mix these legacy output files into a direct-disc import with different
manifest rules. The advanced special-resource steps are still separate.

## Subtitles

Subtitle translations are separate from the port license and not bundled.
If you have a permitted local subtitle checkout in the expected structure,
you can create the local pack using:

```sh
python3 tools/build_subtitles.py \
  --source /path/to/your/permitted/subtitle-checkout \
  --output /path/to/private/lain-vita-data/subtitles.lvs \
  --manifest /path/to/private/subtitle-manifest.json
```

The tool validates the pinned source revision and cue structure. Not all
original media items have official translation tracks; missing tracks are
not fabricated. Never commit or redistribute the generated pack or
translation source without the appropriate rights.
