# 0.2.0-preview.19-dev — source-only experiment, 2026-11-24

## 0.2.0-preview.20 — 2026-12-10

- F5 adaptive shadow lift, content-based presentation timing and NVIDIA VFG on a separate thread.

- OpenAI start/restart with saved model/key; recoverable temporary failures, configurable caption deadlines and output tokens.
- Latest-caption queue recovery, retained history after ordinary timeouts, and safe memory-update failure handling.
- Opt-in custom-server prompt editor with plain/tagged output, defaults/example and persisted settings.
- Preserve speaker blocks and nearby neutral-grey replies in OCR/translation.
- Updated English/Czech online and bundled guides; [details and upgrade](docs/release-preview20.md).


- Add a custom OpenAI-compatible / Ollama provider with model discovery, endpoint-specific Windows credentials and bounded configuration. OCR stays on the FrameLab PC.
- Add opt-in source-history and same-model selection of original dialogue. Selection runs in the background, discards old-generation results and falls back to recent history on failure. CUNI cannot enable the memory builder; no secondary summarizer is used.
- Start background selection immediately after accepting a caption and expose only one evidence-ID namespace to the model. Keep failed native runs and recent-history fallback visible in the report.
- Show the actual context used for the latest translation in settings. Add explicit diagnostic traces, settings migration and packaging support.
- Publish Czech/English evidence: 1,408 reviewed text-only outputs, 50 + 50 alternating latency requests, and 19 native-app runs through OCR/filter/translation/render with VFG and NR. Keep failed queueing and wrong-context examples visible. No paid quality judge.
- Validate with 44 Python tests and 18 native tests. This is not a new binary release; public preview.18 archives remain unchanged. The planned 25 Czech + 50 multilingual live-context demonstrations are still pending.

# 0.2.0-preview.17 — 2026-11-23

RIFE / DirectML, repaired portable Optical Flow, NR hardware gating, TranslateGemma, 40 language choices and 12 OCR packs. [Changes, measurements and limits](docs/release-preview17.md).

# 0.2.0-preview.8 — complete portable bundle and website

- Add the English/Czech website at https://opicebot.cz/framelab/ with downloadable examples, videos, GIFs, settings, source and support links.
- Offer a complete Windows ZIP containing the verified official NVIDIA VFG 1.3 runtime and original licenses, plus isolated Python/Pillow/FFmpeg tools for clip export. Compatible GPU/capture drivers remain required.
- Prefer the bundled `tools/python/python.exe` for clip export; retain system Python fallback for existing minimal installations. No frame-generation algorithm or scheduler change in this version.
- Add an NVIDIA launcher, separate FrameLab runtime add-on, publisher hashes and repeatable packaging steps. Ada/Blackwell support is documented; only RTX 5070 Ti was hardware-tested.

# 0.2.0-preview.7 — recorded-input 3× / 4× tuning

- Service completed GPU work independently of the display wait and avoid redrawing unchanged content; keep controls responsive at 60 Hz and preserve bounded queues.
- Add Balanced 3x (Medium) and Fast 4x (Low) shortcuts, preserving automatic cut protection and the default Medium 2× mode.
- Correct NVIDIA SDK binding to once per input pair; track uploads even when descriptor addresses are unchanged. Identical-pixel A/B benchmarks show no artifact fix from this correction.
- Add headless pixel/latency sweeps, original-recording replay, reproducible quality crops and slow-motion exports. Document 28 offline runs and repeated real application timing; keep model artifacts and physical-display limitations explicit.
- Add the completed 1080p 3× recording, both generated phases, visible failures, traceable 6×-slow README GIF, and full comparison assets.
- Add a separate 1440p / VSync-on 3× combat analysis, slowed clips, native kick/reticle/HUD crops, original settings and complete frame-ID evidence.
- Allow explicit capture-device selection on launch with `--capture-device "Exact friendly name"`.
- Make diagnostic native-pixel crops resolution-aware for 1080p as well as 1440p.
- Save output scheduling mode and pacing version 3 in new analysis-session metadata.

# 0.2.0-preview.6

- Publish English/Czech setup guides, ready-to-run packages and measured 2×/4× examples on GitHub.
- Add the completed 4× gameplay take, three-phase artifact crops, slow-motion comparisons, Windows confirmations and explicit limitations.
- Document the test system and normal live GPU measurements without recording/export: approximately 43.5% GPU / 79.88 confirmed IDs/s at 2× and 50.0% / 111.03 IDs/s at 4× on the RTX 5070 Ti.
- Generalize comparison labels and blend references for recorded 2×/3×/4× phases. Application executable is unchanged from the locally validated preview.5.

## Application features

- Record 2×/3×/4× frames through bounded background lossless RAM compression; preserve every BGRA byte, validate memory/disk before creating a take, and keep start failures visible.
- Resolve sampled DXGI display confirmations to actual raw/generated image IDs. Show a conservative confirmed rate, last confirmed ID and current monitor mode; never treat gaps in DXGI present IDs as displayed frames.
- Include measured gameplay videos/crops, English and Czech quick-start guides, an Optical Flow launcher and a Czech-only CZK/PayPal support link.
- Continue rendering during interactive move/resize; disable swapchain stretching to keep text and source aspect ratio intact.

- Separate resolution and FPS controls, driver frame-interval ranges, post-negotiation FPS reporting and aspect-ratio labels.

- Generic DirectShow source / resolution / frame-rate selection, including driver-advertised 4K.
- NVIDIA VFG plus experimental D3D11 optical-flow backend.
- Bounded presentation queue with independent pacing clock and late-frame rebasing.
- English UI and persistent Czech language selection.
- Backend and pacing version in recording metadata; source/package/release-example preparation.
- Existing gameplay evidence remains explicitly labeled pre-fix.
