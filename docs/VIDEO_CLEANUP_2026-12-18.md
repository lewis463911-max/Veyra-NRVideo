# 画面净化 / Video clean-up (2026-12-18)

Low-latency picture improvements for capture cards and game streams, added to
the existing **视频降噪 / video denoise** node. Every control works on the
current frame only, so none of them holds a frame back; the cost is GPU time.
All controls default to off, so existing presets and sessions look the same.

| Control | Where it runs | What it fixes | Estimated cost (1080p / 4K) |
|---|---|---|---|
| 锐利色彩边缘 Sharp colour edges | Ingest shaders (`YuvToLinearRgb`, `P210ToLinearRgb`, `Yuy2ToLinear`, `PackedCaptureToLinear` UYVY/YVYU) | Colour bleeding of 4:2:0 / 4:2:2 chroma across luma edges (red text, HUD lines). Joint bilateral upsampling: each chroma sample's usual weight is scaled by how close its block's luma is to this pixel's luma. | ~0.05 / 0.15 ms, no extra pass |
| 自动黑位校正 Auto black level | CPU, `pipeline/RangeGuard.h` on the existing 64×36 luma sample | Source reported as limited but really full range (crushed blacks), or the reverse (grey blacks). One-way verdict per graph; SDR only. | ~0 |
| 去块 Deblock | `VideoCleanup.hlsl` | 8×8 block steps in flat areas of low-bitrate streams (H.264 alpha/beta-style test). | shared pass, see below |
| 去色带 Deband | `VideoCleanup.hlsl` | Banding in skies, fog and dark gradients. Two rings of four samples with a fixed per-pixel pattern (no shimmer); averaged only when every sample is within a few code values. | shared pass |
| 自适应锐化 Adaptive sharpen | `VideoCleanup.hlsl` | Soft detail at the native size, without needing an SR pass. AMD CAS formula on sRGB / PQ luma, applied as a luminance ratio. | shared pass |

The clean-up pass (deblock + deband + sharpen) is one dispatch, estimated at
about 0.1–0.2 ms at 1080p and 0.3–0.6 ms at 4K depending on which parts are
on. With denoise strengths at zero the bilateral pass is skipped, so clean-up
alone costs one pass. These are estimates; the per-stage GPU timer
(`GpuStage::VideoDenoise`) shows the real figure on the user's GPU.

## Storage

- Preset library v38 and chain session v33 store `sharpChroma deblock deband sharpen autoRange` after the denoise strengths, in their own `.vclean` sidecar so older builds keep reading their files.
- `VideoDenoiseSettings::usesCleanup()` decides when the newer format is needed.

## Verification done

- All changed shaders compiled with DXC 1.10 (`-T cs_6_0 -O3`), including the `VEYRA_P210` and `VEYRA_Y210` variants.
- `veyra_preset_library_tests` (808 checks), `veyra_effect_chain_tests` (689 checks) and the new `veyra_range_guard_tests` (13 checks) pass in a Linux build with a small Win32 shim. The Windows build is checked by the fork's GitHub Actions.
- A NumPy model of `VideoCleanup.hlsl` was used to tune the defaults: deband halves the largest 1-code step and leaves ±6-code texture essentially untouched (mean change 0.014 code); deblock cuts block-boundary steps from 1.6 to 0.7 codes with interior steps unchanged; sharpen at 0.25 / 0.5 / 1.0 raises fine-texture contrast by 1.11× / 1.28× / 2.1× with a hard-edge overshoot of about 3 / 6 / 20 codes.
- Not verified: real GPU timing, and the picture on real capture hardware. No frame-pacing module (DisplayLockedPacing, PresentSink, EngineController prepareAhead, VfgBackend) and no frame-generation path was changed.

## Elgato 4K Pro card (2026-12-18)

When the selected capture device is an Elgato 4K Pro (`include/veyra/source/Elgato4KPro.h`,
name match that excludes the 4K60 Pro / MK.2 / 4K X / 4K S), the 一键适配 panel shows a
"Elgato 4K Pro 画质设置" card. Its button turns on the clean-up node with values for an
uncompressed HDMI source: denoise and deblock off, sharp colour edges on, deband 0.15 in
8-bit (0 for P010/P210/Y210), sharpen 0.25, auto black level on. It also sets the
capture buffer to Minimum (1 buffer, next connect). The card lists the vendor limits
(10-bit HDR only at 2160p60; 1440p144 / 1080p240 are SDR), console RGB range / DSC
advice, pass-through and the PCIe lane note. Checks: `veyra_elgato_4kpro` (21 checks,
built and run with g++ on Linux); the bridge and QML rely on the Windows CI build.

## Vignette removal (2026-12-21, reworked 2026-12-22)

GTA lays a darkening over the top and bottom of the picture in some situations. The
clean-up node's "Remove vignette" slider (0 = off, default) finds it while you play and
divides it back out in linear light before NR and frame generation.

- Learning (`include/veyra/pipeline/VignetteEstimator.h`): the darkening is a
  multiplicative gain, i.e. an offset in log brightness. The estimator uses the 64x36 luma
  sample EnhanceGraph already takes for scene/cadence analysis (no GPU readback, no extra
  wait). Every 30 frames it fits c1 y^2 + c2 y^4 + c3 y^6 with all c <= 0 to the log
  brightness differences between vertical neighbours.
- First real session (2026-12-22): the first version also fitted the left/right sides and
  corners. The dark car and road in the middle of every frame looked like brighter sides,
  and the sides were brightened by up to 3.3x. The model now depends on height only, can
  only get darker towards the edge, and is scaled down to the weaker of the separately
  fitted top and bottom, so a dark road alone gives little correction.
- Ignored: points that never change (HUD, minimap, letterbox), near-black and clipped
  codes, pairs near the middle row, and hard edges (rejected around the current prediction
  so they do not bias the fit). Evidence fades with about 4 s of daylight play.
- Correction (`shaders/VideoCleanup.hlsl`): gain = exp(-removal * clamp(logGain, -1.2, 0));
  it only brightens (at most 3.3x) and also applies to every neighbour tap of
  deblock/deband/sharpen. A still picture learns nothing and keeps the last shape.
- Log: `[devignette] applied top/bottom edge=..% threeQuarters=..% fitted top=..%
  bottom=..% agreement=..` when first ready and every 120 frames.
- Limits: in simulated play the correction needs 10 to 20 s to let go after the darkening
  disappears; a strongly dark road (0.8 in log brightness) still gave up to 15% too much
  brightening at the edge; HUD over the bands is brightened with them.
- Storage: library v39 / session v34 in the `.vclean` sidecar, only when the slider is
  above 0, so older builds still read files that do not use it.
- Checks: `veyra_vignette_estimator` (synthetic play: HDR/SDR bands, minimap, dark car,
  dark road, no bands, bands disappearing, still picture) and new cases in
  `veyra_preset_library` (built and run on Linux).
