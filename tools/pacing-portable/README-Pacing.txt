Pacing R5.14 for Windows x64 | Unofficial OBS Studio test build
2026-12-18

Extract this ZIP into a fresh, writable folder. Keep the portable_mode.txt marker in place.
Run bin/64bit/obs64.exe. No installer is needed. Do not overwrite an existing installation.
Profiles and scenes are separate from your normal installation.

In Game Capture properties, turn on "Buffer game frames". This can add video delay.
Leave "Use game presentation timestamps (R5)" off for the first test.
Restart the captured game after switching builds. Modified hooks may not work with some
games or anti-cheat systems. Do not disable protection to use this build.

Changes from stock OBS Studio
- Optional Direct3D 11/12 and Vulkan frame buffering and game presentation timestamps
- Adjusted Direct3D 11 preview timing and local diagnostic tracing
- Quick Sync H.264 CBR warm-up, optional ExtBRC and buffer size controls
- Help menu updates from this fork's experimental build channel

This is a diagnostic build. It does not guarantee stutter-free capture.
The win-capture module can write R510-*.csv under the portable configuration folder.
These files include frame timings and sample hashes. Check disk usage and remove old
traces after closing OBS. The R510 filename is retained in R5.14.
The Help menu includes "Check for Pacing Updates on Startup". Update checks use
GitHub and patch downloads use nightly.link with GitHub SHA-256 verification.
Some error messages in the standalone update helper are in Japanese.
Close OBS before removing the portable folder. Save recordings and settings first.

Optional tool for checking completed recordings
https://github.com/fakkuyuu/OBS-Studio-Stutter-Fix/releases/tag/framecheck-v2.1

Source and notices
OBS Studio by the OBS Project and contributors. This unofficial build is not endorsed
by the OBS Project. Changes by the Pacing fork. See source/COPYING and included notices.
The source directory includes both source trees with submodules, build workflows,
the package script and instructions in CMakePresets.json and the build workflows.
The stock binaries come from https://github.com/obsproject/obs-studio/releases/tag/33.0.3
Upstream revision f2aa9ce69caa7239ef26660b5889de4f53d9880e
The 14 patch files come from https://github.com/fakkuyuu/OBS-Studio-Stutter-Fix/actions/runs/50087950508
Pacing revision 026dac4d225bd2c9770579c1ec6c88b51882b006
See .github/workflows/capture-pacing.yaml in the Pacing source for build steps.
Third-party dependency versions are specified in CMakePresets.json.
https://github.com/obsproject/obs-deps
