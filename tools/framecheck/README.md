# FrameCheck 2.1

[Download the Windows x64 test build](https://github.com/fakkuyuu/OBS-Studio-Stutter-Fix/releases/tag/framecheck-v2.1) · [English guide](app/README.md) · [日本語](app/README-ja.md)

Check a recording for repeated frames during motion. The portable ZIP includes FFmpeg, source code, and synthetic test clips. Scanning is local.

The bundled decoder is configured for common recording formats including H.264, HEVC, FFV1 and VP9. For AV1 or other unsupported formats, select a compatible full build with **Find FFmpeg**.

See [the workflow](../../.github/workflows/framecheck.yml) for build and test steps. The release job runs only on this repository's tools/framecheck branch and creates a separate prerelease.
