# FrameCheck 2.1 for Windows x64

Find repeated frames in a finished recording, even when the timestamps look normal. Review the flagged moments in your player before drawing conclusions. FrameCheck works independently of OBS and runs locally.

日本語の使い方は [README-ja.md](README-ja.md) をご覧ください。

## Quick start

1. Extract the ZIP to its own folder. This is an unsigned test build for Windows x64 with .NET Framework 4.8. Source is included.
2. Start **FrameCheck.exe**. This ZIP includes **ffmpeg.exe**. Keep both files together. No separate FFmpeg installation is needed.
3. Drop a finished MP4 or MKV onto the window, or click **Open video**. Wait for the frame counts to appear. Scanning uses CPU time, so finish recording first.
4. Review blue rows first. Double-click a row to start VLC about three seconds earlier, or use the timestamp in any player. VLC is optional and double-click playback expects a standard Program Files installation.

The interface starts in Japanese on Japanese Windows and in English otherwise. Use the upper-right menu to switch languages. The tool makes no uploads and does not modify the recording.

## Try the two included clips

Both synthetic clips are four seconds long at 60 fps. Leave the default options selected.

| File | What to expect |
| --- | --- |
| demo/smooth.mkv | 240 frames, no flagged rows |
| demo/two-holds.mkv | Two rows. Frames 60–62 repeat frame 59 at 00:01.000. Frame 150 at 00:02.500 is almost identical to frame 149. |

The first event adds 50 ms. The second adds about 17 ms. The example CSV is in the demo folder. All samples are synthetic. No game capture or personal recording is included.

## Reading results

- **Exact** means the decoded frames have matching pixel hashes. The default is the entire frame. Select **Exact in center only** before scanning to reduce interference from overlays.
- **Near** means that the center changes very little while nearby frames show motion. A small change caused by compression can turn a repeated image into a near match.
- **Blue** flags a brief hold surrounded by motion. **Yellow** flags a similar pattern of motion elsewhere. Check the frame number under **Similar at**. Repeated patterns may be part of the game, or an issue that recurs.
- **In-motion matches only** is on by default. Clear it to include exact repeats in still scenes, menus and loading screens. Long holds may be hidden by this filter.
- **Time** is elapsed time from the first video timestamp. **First** and **Last** count from zero and identify the extra frames. **Extra ms** estimates the added time. The last frame uses the preceding interval.
- **Before**, **Peak diff** and **After** show center brightness changes before, during and after the hold. Lower numbers mean less change.

**Copy summary** copies the counts and up to five candidate intervals in the selected language, without file names or paths. It never posts anything. **Export CSV** saves every listed match, including filtered rows. The default CSV file name includes the recording name, so rename it if sharing.

## What a result can tell you

A match says something about the recorded pictures. It cannot tell whether the game, capture, compositor or encoder caused the hold. Games that animate at 30 fps in a 60 fps recording, pauses, intentional hit stops and fades may all produce matches. Dropped frames without a hold, very subtle motion, frame reordering and preview-only issues can be missed.

For a useful comparison, capture the same smooth pan twice at the same resolution and frame rate. Change just one setting. Compare the same scene in both files. Report the visible symptom, timestamp, OBS version, game and capture method, output fps, GPU and encoder. No recording upload is needed.

## Implementation and source

FFmpeg decodes the first video stream with frame-rate passthrough. FrameCheck compares adjacent Murmur3 hashes and measures mean absolute brightness changes on a 352 × 186 grayscale image. The region is proportional to 1408 × 744 at (256, 240) in a 1920 × 1080 frame.

A near match lasts 1–12 extra frames. Each difference is at most 0.35 on a 0–255 scale. Motion immediately before and after must reach 2.0 and at least eight times the largest difference in the run. Each side needs another strong change within two frames, or five for exact-match highlighting. These thresholds are heuristics. A bounded search compares motion around events of the same length with 12 frames of context on either side.

To build from the extracted folder using Windows Command Prompt with .NET Framework 4.8 installed, run

```bat
"%WINDIR%\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /target:winexe /platform:x64 /optimize+ /codepage:65001 /out:FrameCheck-local.exe src\FrameCheck.cs
```

If FFmpeg stops, confirm that the file plays and that you have a recent build with framehash, murmur3 and the demux option for enc_time_base. Keep the source file unchanged during a scan.

## Bundled program

FFmpeg is a separate program licensed under GNU LGPL v2.1 or later. See [source references](FFmpeg-info/SOURCES.txt) and [license](FFmpeg-info/COPYING.LGPLv2.1). Find FFmpeg lets you select another compatible build for this session.

The included decoder supports common formats including H.264, HEVC, FFV1 and VP9. For AV1 or other unsupported formats, select a compatible full FFmpeg build.
