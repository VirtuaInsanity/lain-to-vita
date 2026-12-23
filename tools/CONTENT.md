# Offline subtitle and node pack

This tool does not download or extract media. Use it with local material you have
permission to use. The bundled examples are newly written for this prototype;
they contain no game audio, video, art, script, or fan translations.

Python 3.10+, standard library only:

    python3 tools/import_content.py tools/demo/manifest.json /tmp/content.tsv
    python3 -B -m unittest discover -s tests -p test_import_content.py -v

The output must not exist. The utility publishes via a same-filesystem hard link;
choose a normal local Linux filesystem for conversion, then copy the TSV to the
runtime content location documented by the application.

## Manifest

See the example in `demo/manifest.json`. A file contains between 1 and 64 nodes.
Unique case-sensitive IDs contain 1–20 ASCII letters, digits, underscores, or
hyphens (except a lone hyphen). Place each node on a unique floor (1–22) / slot
(0–7). Duration is 1–3,600,000 ms. Use "-" for an unlocked node, or an existing
node's ID; prerequisites cannot be circular. Kind is 1–12 ASCII letters, title
≤48 UTF-8 bytes. Subtitles may include keys en/ru with paths relative to that
manifest, or use an empty object.

Subtitle files are plain UTF-8 WebVTT with a plain WEBVTT header (BOM tolerated),
at most 512 total cues, and nonoverlapping ascending time per node and language.
Basic timestamp forms MM:SS.mmm and HH:MM:SS.mmm are accepted; timings must
fit within the node's declared duration. One optional cue ID is accepted and
ignored. Cue layout settings, markup/entities, and styles/regions are unsupported.
Multiline cues are joined with single spaces; the resulting cue may occupy up to
768 UTF-8 bytes. Some valid WebVTT is intentionally rejected by this subset.

Output has a LVCONTENT1 header, followed by UTF-8 TSV rows and trailing LF:

- N, id, floor, slot, duration_ms, prerequisite or "-", kind, title.
- C, id, en or ru, start_ms, exclusive end_ms, subtitle.

The exporter sorts nodes by position and cues by node/language/timestamp.
