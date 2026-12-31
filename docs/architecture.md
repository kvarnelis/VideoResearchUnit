# Architecture

## Names

The plugin is Video Research Unit (VRU). Version 2.9.0 has 41 modules, including Camera (VRU–41). Its signed picture processors include Coordinate Processor (VRU–30), Color Components (VRU–31), Video Arithmetic (VRU–32), Matrix Mixer (VRU–33), Chroma Keyer (VRU–34), Video Filter (VRU–35), Band Separator (VRU–36), Video Logic (VRU–37), Waveform Sampler (VRU–38), Texture Generator (VRU–39) and Video Router (VRU–40). Version 2.8.3 accelerates rendering across the thread pool, frame stores, Bus Mixer, Ramps, Scope Trace, Focus, Rotator, Feedback and CRT beam layer, and adds fullscreen Display recording controls, layout-aware shortcuts and stutter-free fullscreen recording. Its pictures match 2.8.2 to within rounding. Version 2.8.2 resizes pictures in parallel, keeps Rotator's fold coordinates between frames, gives Wave Shaper a table for float output and draws Keyer in parallel, with no change to any picture. Version 2.8.0 introduces three-dimensional scan geometry and six sweep modes on the Scan Processor. Version 2.7.0 adds synchronized drive, picture steering and beam controls to the Deflection Yoke. Version 2.6.0 changes the bus payload and renderer ownership, parallelizes Focus and Video Oscillator, and adds per-node profiling. Version 2.5.0 adds CV jacks and attenuverters to Vector Osc, CV jacks for every Rotator control, the render speed-ups of "Render speed" in AGENTS.md, Shapes on the graphics card, and fixes to Frame Delay and to the Display's full screen at sleep. Version 2.4.0 adds Scan Sync (VRU–28), Raster (VRU–29), Video Probe's SCAN and the video clock. Version 2.3.0 added these. Video Probe (VRU–26) turns a picture into CV, the first module to do that. The Scan Processor has a LIFT IN bus input. The Octoscillator has five presets. Frame Delay (VRU–27) holds a picture for a number of frames, and a picture can loop back through it. A picture that feeds several modules is drawn once per pass instead of once per module. Display, Syphon Out and Video Probe take their pictures from one shared render service, with two Display menu settings: "Keep video running when hidden" (on by default) and "Render video on its own thread" (off by default). Feedback has a "Fade trails fully to black" setting. The Display menu setting "Full precision between modules" (off by default) passes pictures between modules as floating point and rounds to 8 bits once, where a picture leaves the graph. Three modules take a picture as a modulation input: FM IN on the Video Oscillator, and MOD IN on Ramps, Keyer and Color Lab. The public bus API has version 2, with a float read, a tick, and the native size of a source. The offline tool vru-render-patch draws what a Display in a patch would show, without Rack. It was called RasterLab before
the private 2.8.0 build. Each module has a catalogue number. Rack's module browser shows
`VRU–01 Deflection Yoke`. The table is in `AGENTS.md`. The plugin slug is `VideoResearchUnit`. Version 2.1.0 renamed two module slugs, Wobbulator to DeflectionYoke and RuttEtra to ScanProcessor; `scripts/migrate-slug.py` migrates patches saved with 2.0.0.

This document names modules by their Rack names. The code names are `DeflectionYoke` for VRU–01 Deflection
Yoke and `ScanProcessor` for VRU–02 Scan Processor.

## Three-position switches

Since 2.8.1 every knob with three settings uses Rack's native `CKSSThree`. In
`src/three_way_switch.hpp`, `addThreeWaySwitch` pairs the lever with three clickable labels.
The lever and the labels read the same parameter. The words run from 2 at the top to 0 at
the bottom. Clicking a different word pushes one `history::ParamChange`. Clicking the current
word leaves the history alone. The module browser draws all three words without a selection.

The parameter ids and stored values are unchanged. Deflection Yoke references (28–31),
Scan Processor visibility (25) and Keyer mode (3) use the new switches. Deflection Yoke
and Feedback edge, Video Mixer mode and Octoscillator range use the same labels on their
existing switches. Video Mixer's four illuminated COLOR buttons keep their button behaviour.
`tests/beam_panel_test.cpp` checks the packaged panels. With `--window` it also clicks each
lever in a hidden Rack SDK window.

## Rack boundary

Rack patch cables carry voltages. VRU keeps video frames outside Rack's
native cable payload and treats Rack as:

- the module UI host,
- the CV/audio modulation source,
- the patch persistence layer,
- the transport/clock context.

## Threading model

The audio engine calls `Module::process()` at sample rate. It must not run video
decoding, Syphon IO, GPU command submission, allocation-heavy work, or locks that
can block for a visible amount of time.

The intended production model is:

1. `process()` samples CV into atomics or a lock-free state buffer.
2. A render thread consumes the latest state at 30/60 fps.
3. The render thread owns video textures and framebuffers.
4. The Rack UI preview samples a downscaled texture or shared preview frame.

Syphon In and Syphon Out use small Rack `OpenGlWidget` children so the audio
thread stays limited to bus-token state. Syphon In captures from the UI step
when **Keep video running when hidden** is enabled and from the draw path
otherwise. Syphon Out uploads its picture from the draw path.

## Syphon plan

The macOS implementation should use Syphon for inter-app texture sharing.

- `Syphon In`: receives external server frames into an external-frame store and
  publishes a bus token.
- `Syphon Out`: resolves a bus, renders it at 4:3 (1024 x 768 or 1440 x 1080),
  uploads it to an OpenGL texture, and publishes it through the Syphon bridge.
  The server is named `VRU – <module id or label>`.
- Bridge: `src/syphon_bridge_mac.mm` talks to a vendored, prefixed copy of
  Syphon-Framework (`Frameworks/RLSyphon.framework`). The plugin links it through
  `@rpath` with an `@loader_path/Frameworks` rpath. See `docs/syphon.md`.
- Camera receives its frames through the same bridge. `VRU Camera.app` owns device
  discovery, permission and capture. See [Camera](#camera-vru41).

## Video bus plan

For multi-module video patching, a video module output publishes a small graph
node into a plugin-global registry and emits a normal Rack voltage token.

A downstream video module input reads the token and resolves the corresponding
node in the registry. `Video Oscillator`, `Ramps` and `Shapes` publish generator nodes. `Deflection Yoke`, `Scan Processor`, `Line Field`, `Color Lab`, `Colorizer`,
`Keyer`, `Wave Shaper`, `Freeze Frame`, `Feedback`, `Rotator` and `Focus` publish processor nodes that point to
their source bus and store processor state. `Bus Mixer` publishes a processor
node that points to bus A plus secondary bus tokens for bus B and an optional
matte bus. `Video Mixer` publishes a processor node whose params hold seven buses (the four pictures,
pattern, key and matte) and has no source bus of its own. `Freeze Frame` uses a render-side frame
store keyed by a module-owned slot; `process()` only publishes the latest capture counter and controls.

This is intentionally a private protocol. It allows Rack-looking patches, but
generic Rack modules should not be expected to process those token voltages.

## 1V CV bridge

`1V CV Out` emits eight mono Rack CV signals for routing through Rack's Audio module to
DC-coupled hardware outputs. Each lane uses input channel zero, or 0 V on an open jack,
and applies sign inversion and level before adding its ±1 V offset. The shared range
limits both the target and the slew state. The one-pole slew uses double-precision state
and an exponential coefficient based on the sample time.

SAFE Mute takes precedence over CAL. Both bypass lane processing and write their voltage
directly to every lane's slew state. CAL supplies fixed Rack voltage references for
checking downstream gain and offset by measurement at the hardware jack. The physical
voltage depends on the interface and its settings. The bridge carries audio-rate CV.
Full video-rate RGB requires the MHz bandwidth of a video signal path.

## Display panel

- The screen is a 4:3 landscape picture, like a classic Sony Trinitron. It has small rounded corners and a thin dark bezel (1 mm). The picture is 141.7 x 106.3 mm at full height (it was 144 x 108 mm before the panel text grew; see "Panel text and layout").
- Layout: a thin title strip above (one line; see "Panel text and layout"), the screen centred in the band between the title and the bottom strip, and a bottom strip that holds, at one pitch `p` centred on the panel, `[SHOT] A B C SEL THRU [L R] [REC]` (L and R are the audio jacks, see "Audio for REC"). The letters and their 2 mm lights sit below the jacks on one centreline at 125.8 mm, 0.4 mm under the THRU label centre (125.4 mm) so they clear the jacks; SEL, L and R use that same line. The bottom strip jacks sit at 119.8 mm so the THRU plate (jack + 7.6 mm) stays inside the panel. The width decides what fits on the strip:
  - 24 and 30 HP: all nine on the strip row. `p = (bezel half-width - 12.82) / 4` (12.82 = the 4.45 mm label offset plus the 8.37 mm SHOT label), which puts the SHOT and REC labels' outer edges on the bezel: 11.53 mm at 24 HP, 14.76 mm at 30 HP. A is the first jack after SHOT and SEL is on the panel's centre line.
  - 16 and 20 HP: `A B C SEL THRU L R` on the strip row, `p = (bezel half-width - 4.6) / 3`, which puts the THRU plate's outer edge (the R jack's, on the right) near the bezel: 11.35 mm at 16 HP, 14.73 mm at 20 HP. SHOT and REC move to the row above (y 108.6). (At 20 HP they used to share the strip row; nine items there would be 9.2 mm apart, closer than a jack is wide.)
  - 12 HP: only `A B C SEL THRU` fit the strip (`p = (bezel half-width - 4.6) / 2 = 11.94 mm`). SHOT and REC are on the row above and L and R on a third row above that (y 99.0, x 7 mm either side of the centre, the letter on the outer side of each jack), where the small picture leaves room.
- Panel width is chosen from the context menu and saved as `panelHp` in patch JSON: 12, 16, 20, 24 or 30 HP. The default is 30 HP, the narrowest whole HP at which the full-height 4:3 screen fits with at least 3 mm side margins (152.4 mm). On narrower panels the screen is width-limited and centred vertically, so there is equal space above and below. Saved widths that are no longer offered (for example 32 or 48) load at the nearest choice.
- The render size is 4:3. Rows = on-screen height in device pixels (zoom times the larger of pixelRatio and windowRatio), clamped between 480 and the Display's selected picture size (540, 720 or 1080 lines); width = rows x 4/3, capped at 2048. At 2x on the default panel that is 837 x 628 (screen 106.3 mm tall at 75 px/in).
- Ports: A, B and C take video bus tokens. L and R take audio for REC only. The screen reads channel 1, and THRU forwards all channels of the selected input, including in bypass. An open input sends 0 V on THRU, including when open A previews bus 1. The Display module test exercises selection and polyphonic THRU.
- Existing param, port and light IDs are unchanged. A is input 0, the former `VIDEO_BUS_INPUT`, now `BUS_A_INPUT`. `BUS_B_INPUT` and `BUS_C_INPUT`, `SEL_PARAM`, and the consecutive green/red pairs `SEL_A_LIGHT` / `SEL_A_LIGHT_RED`, `SEL_B_LIGHT` / `SEL_B_LIGHT_RED`, `SEL_C_LIGHT` / `SEL_C_LIGHT_RED` are appended before their respective `*_LEN`. `SIGNAL_LIGHT` keeps its retired ID, with no widget or updates. `AUDIO_L_INPUT` and `AUDIO_R_INPUT` were appended after `BUS_C_INPUT` (ids 3 and 4), so cables in saved patches keep their ids. Their tooltips read "Audio left" and "Audio right, record only".
- SEL cycles A, B, C, A on the audio thread, so THRU follows in the same step. The selected input light is green when its bus is active and red when there is no video; unselected lights are off. Unpatched A still reads bus 1; unpatched B or C reads no bus and shows NO VIDEO. Since 2.1.0 a read that the writer kept interrupting (the Video Player republishes its picture every audio sample) does not count as an empty bus: the Display holds its last picture for that frame, and only a real clear shows NO VIDEO at once. Patch JSON saves `selectedInput` as 0, 1 or 2; missing or invalid values load as A. The Input submenu beside Panel width also selects A, B or C. The pure rules live in `src/display_select.hpp`.
- The widget box is sized in Rack grid units: `Vec(hp * RACK_GRID_WIDTH, RACK_GRID_HEIGHT)`. Never size a ModuleWidget from millimetres. Rack's `RackWidget::addModule` throws unless the height is exactly 380 px, and the uncaught throw aborts Rack. `mm2px(128.5 mm)` is 379.43 px, and that crashed Rack on every Display added from the module browser (2026-11-07). Loading a patch skips the check, so saved patches hid the bug.

### Display capture: SHOT and REC

- SHOT saves the frame the Display shows as a PNG. REC starts a recording on the first press and ends it on the second (H.264 in a `.mov`, with an AAC audio track if the L or R jack is patched, see "Audio for REC").
- **No dialog on any button press, ever.** Names are automatic: `vru-YYYY-MM-DD_HH-MM-SS.png` / `.mov` (local time), with `-2`, `-3`, ... added when the name exists. Files are created exclusively, so nothing is overwritten.
- Folder: `~/Pictures/Video Research Unit` by default (`~/Pictures/RasterLab` before 2.8.0; files saved there stay where they are), created on the first save. It is deliberately not Desktop, Documents or Downloads, where macOS asks for permission. It is also used when the chosen folder no longer exists. The right-click menu is the only place a folder picker opens ("Choose folder...", `osdialog_file(OSDIALOG_OPEN_DIR, ...)` from the menu action on the UI thread); it also has "Show folder" and "Use default folder". The chosen folder is saved per module (`captureFolder` in `dataToJson`) and as the default for new Displays (`settingsToJson` / `settingsFromJson` in `src/plugin.cpp`), so it lasts across patches and restarts.
- Failures show no dialog: a `WARN` line in the Rack log, and the SHOT light flashes red (REC: its light flickers red and the badge reads "REC FAILED" for 4 s) instead of the normal blink.
- Indicator: the REC light breathes while recording, and a small "REC" badge sits at the top left of the screen. Since 2.1.0 the REC light's tooltip reads "Recording 0:42" (h:mm:ss from an hour) while a recording runs, "Not recording" when idle and "Recording failed: <why>" after a failed one; the SHOT light's reads "Screenshot ready", "Saving screenshot", "Screenshot saved" or "Screenshot failed: <why>". The white blink and saved status begin once a worker reports a successful PNG write. The badge is drawn with NanoVG after the picture has been read back, so it is never in a screenshot or a movie.
- Button positions (mm from the panel's left edge). Each light is centred on its button. The SHOT label is right-aligned 4.45 mm left of the SHOT button and the REC label is left-aligned 4.45 mm right of the REC button, both in `LABEL_MM` text. Below 24 HP there is no room beside the jacks, so the pair sits in its own row above the strip (y 108.6); from 24 HP it sits on the strip row (y 119.8), one each side of the A / B / C / SEL / THRU / L / R group, four pitches from the panel centre with each label's outer edge on the bezel. Jack and button x, with the audio jacks:

  | HP | SHOT x | REC x | SHOT/REC y | A x | SEL x | THRU x | L x | R x | L/R y |
  |---|---|---|---|---|---|---|---|---|---|
  | 12 | 23.48 | 37.48 | 108.6 | 6.60 | 42.42 | 54.36 | 23.48 | 37.48 | 99.0 |
  | 16 | 33.64 | 47.64 | 108.6 | 6.60 | 40.64 | 51.99 | 63.33 | 74.68 | 119.8 |
  | 20 | 43.80 | 57.80 | 108.6 | 6.60 | 50.80 | 65.53 | 80.27 | 95.00 | 119.8 |
  | 24 | 14.82 | 107.10 | 119.8 | 26.36 | 60.96 | 72.49 | 84.03 | 95.56 | 119.8 |
  | 30 | 17.17 | 135.23 | 119.8 | 31.93 | 76.20 | 90.96 | 105.71 | 120.47 | 119.8 |

  These come from the layout code in `applyPanelHp` and have not been checked by eye in Rack (2026-11-12, no Rack session was used for this change). B and C are at A + p and A + 2p. The panel height is still exactly `RACK_GRID_HEIGHT`; the HP choices are unchanged.

### Audio for REC

- Two jacks, L (`AUDIO_L_INPUT`) and R (`AUDIO_R_INPUT`), feed REC and nothing else. They do not change the picture, THRU or Syphon.
- A recording gets a stereo audio track if a cable is in L or R **at the moment the first frame is taken**. Both patched: L and R. Only L: L on both channels. Only R: R on both. Neither: no audio track, the movie is the same as before (`routeAudio()` in `src/audio_ring.hpp`). A take with audio applies the same routing to the currently patched jacks at each sample, including cables added during the take. Opening both inputs sends silence to both channels. A video-only take stays video-only.
- Level: Rack's +-5 V is +-1.0 full scale (`voltsToSample`, volts x 0.2). Beyond that the sample is clipped hard at +-1.0 (no soft clip). A NaN becomes silence. A polyphonic cable is summed.
- Format: AAC, 192 kbit/s stereo, in the QuickTime `.mov`, the format the container and every player handle cleanly. The sample rate is the engine rate when the recording starts (8 to 96 kHz as it is). AAC stops at 96 kHz, so a faster engine is written at 48 kHz (44.1 kHz for 44.1 kHz multiples) and AVFoundation converts the rate. If this Mac refused AAC, the track would be 16-bit PCM instead (`audioSettingsFor` in `src/display_recorder_mac.mm`); it has not been needed.
- Real time: `process()` never locks, allocates or does I/O. Each call stores which jacks are patched and the engine rate in atomics and, only while a recording with sound runs, pushes one stereo frame into `display_recorder::AudioRing` (`src/audio_ring.hpp`), a single-producer single-consumer ring of 2^17 frames (2.7 s at 48 kHz, 1 MB), allocated on the UI thread for each take. On stop the UI disconnects the producer before asking the worker to finish. Each worker drains its own ring, including when the next take has already started. A full ring counts dropped frames.
- Sync: the first picture and first recorded sample start at time zero. Samples queued while the encoder opens count toward the audio clock. Picture number n is written when that count reaches n / 30 s and carries that time as its stamp, so sound and picture are always on the same timeline and cannot drift apart over a long recording. Audio is written contiguously (each chunk starts where the last ended). The movie is never shorter than its audio. The remaining error is the audio thread's lead over the screen, up to one audio buffer.
  - Overflow (the worker stalled for more than 2.7 s): the lost frames are replaced by silence of the same length, placed after what was queued, and counted in `SessionStats::audioDropped`.
  - Engine paused: no samples arrive, so the elapsed timer and the movie pause at the same point. The Display still reads the current input and records its audio in bypass.
  - Engine sample rate changed during the recording (Rack's audio settings): the producer stops accepting samples for the take at the first sample with a different rate, even if the original rate returns before the worker checks. The worker drains the original-rate audio and closes the file, the Display logs a warning, and REC lights off. Pressing REC again starts a new movie at the new rate.
  - A recording without audio keeps the old wall-clock timeline.
- Syphon carries pictures only. To get sound with a Syphon picture, send Rack's audio out through the audio interface or a loopback device and capture that in the receiving app.
- The recorder handoff test covers pending encoder startup and overlapping takes under ThreadSanitizer.
- Tests (`tests/display_capture_smoke.mm`): the voltage scaling and clipping, routing, the ring (order, wraparound, overflow count); then real movies: a 440 Hz sine on L and a 1000 Hz sine at half the level on R for 2 s at 48 kHz, read back with AVAssetReader as one two-channel AAC track whose duration is within one picture of the audio and whose channels differ as fed; the same at 44.1 kHz and at 192 kHz; a pause in the middle; a sample rate change in the middle; and a recording with nothing patched, which has no audio track.

- Threading: `process()` counts panel SHOT and REC presses and the UI thread takes pictures from the render service. With hidden or threaded rendering enabled, this happens in the widget's `step()`, including off screen. With both settings off, it happens in `draw()`. An invalid selected bus fails immediately. PNG writes run on the `display_capture::ShotWriter` worker, with up to three jobs queued. A recording is a `display_recorder::Session` with its own worker and a mailbox that keeps the newest picture. Threaded rendering also feeds an active recorder directly from the render thread. An invalid request drops the owner's old render registration so the old bus stops feeding that recorder.
- PNG: `stb_image_write.h` (v0.92) from the Rack SDK's `dep/include`, included only in `src/display_png.cpp`, inside an anonymous namespace, with its extern declarations switched off. Only `stbi_write_png_to_mem()` is used, under a mutex; the file is written by our own code.
- Video: `src/display_recorder_mac.mm` uses AVFoundation (`AVAssetWriter` plus a pixel buffer adaptor): H.264 (High profile, BT.709) in a QuickTime `.mov`. Other platforms build `src/display_recorder_stub.cpp`, where REC reports "unavailable". Frames go on a 30 fps timeline. With sound, time zero is the first captured sample and picture. Video-only takes start when the encoder opens. Each tick writes the newest frame or repeats the previous one when the picture is static. If the encoder falls behind, the missed ticks are skipped and the earlier frame stays on screen longer; nothing blocks. The size is fixed by the first frame (rounded down to even). A later frame of another size is scaled to it (cropped when exactly one pixel larger).
- The file is closed on the second REC press, when the module is deleted, when the patch closes and when Rack quits (`~Display()` waits up to 15 s). Recording state is never saved in a patch, so loading one never starts a recording. A Rack crash during a recording leaves an unplayable file. The recorded movie is not affected by the Syphon and screen paths.
- `tests/display_capture_smoke.mm` (`make test`, macOS) writes a real PNG and a real `.mov` and reads both back with ImageIO and AVAssetReader.

## Panel text and layout

Decision (2026-11-08): panel text was too small to read, so every size in `src/panel_style.hpp` went up
about 1.8x, to match VCV Fundamental's Scope (capitals about 2.0 mm tall). The face is still Rack's
Nunito-Bold. Sizes are NanoVG sizes in mm, and capital height is 0.561 x size.

- Module title 4.9 (cap 2.75), series line VIDEO RESEARCH UNIT 2.8 (1.57), catalogue number VRU–NN 3.4 (1.91),
  control and jack labels 3.8 (2.13), toggle position words 3.2 (1.80), output plate text 3.4 (1.91),
  Syphon readout headline 4.7. Before, title, brand and labels were 2.7, 1.7 and 2.1. The brand line
  that the series line replaced was 3.1 (1.74); see "Panel header" below.
- `nvgFontSize` is the font's line height, 1.255 x the em, so a text is (advance sum in em) x size / 1.255
  wide. Everything is measured for Nunito-Bold, so panel text, the Syphon readouts and the placeholder
  text on Video Oscillator and Display call `useLabelFont` first (they used NanoVG's default face before).
  `fitToWidth` cuts a readout line with "..." where it would run past its screen.
- A label is centred above its control. `labelOffset(r)` is the control radius + 1.4 mm clear + half the
  capital height, with r = `R_KNOB` 4.8, `R_SMALL` 3.84, `R_TRIM` 3.03, `R_SWITCH` 3.5, `R_JACK` 4.0 or
  `R_BUTTON` 3.05. A row of mixed controls gives every label the largest radius, so the row shares one
  baseline. A text containing `\n` stacks lines 3.4 mm apart, the last one nearest the control.
- Rows use `rowX(W, n, k, pitch)` with a pitch wider than 10.16 mm where labels need it: neighbours fit
  when (w1 + w2) / 2 + 1.2 mm <= pitch. Full words are used where they fit, abbreviations only in dense rows.
- `addToggleLabels` puts a word at each lever position (a CKSS at 1 is lever up, so the first word names
  1): beside the lever (side +1 or -1).
- Plates. An output sits on a filled black plate with a reversed label (`addPlatedOutput`). A module's
  main signal inputs may sit in an outlined plate instead, label inside (`addPlatedInput`; Scope Trace
  X IN and Y IN): the same 9.2 x 11.8 mm footprint and label position, no fill, a 0.35 mm dark outline
  (`PLATE_OUTLINE_MM`) and dark label text at the same size. The outline is stroked on a path inset by
  half its width, so its outer edge is where an output plate's edge is. Filled plates stay outputs only.
- Every label box was computed from the Nunito-Bold advance widths. None overlaps another text or a knob,
  jack, switch, light, plate, screen or panel edge (clearances: text to text 1.2 mm, to a control 0.7 mm,
  to the edge 0.9 mm). No panel got wider, no height changed, and the param, input, output and light IDs
  and config calls are as before, except that `ScanProcessor` later gained a second bus output, appended after the first,
  and four CV inputs (INTENSITY, H POS, V POS, Z), appended after BLANK.
- Display: the screen is 141.7 x 106.3 mm (was 144 x 108) and the bottom strip is at y 119.8 mm (was
  121.5), so the larger strip labels and the THRU plate fit. 30 HP is still the default width.
- Deflection Yoke (2026-11-09): the panel went from 12 HP (60.96 mm) to 20 HP (101.6 mm) and is still 128.5 mm
  tall. `res/DeflectionYoke.svg` (`width="101.6mm" height="128.5mm"`, viewBox 101.6 x 128.5) and
  `DeflectionYokeWidget` (`W = 101.6`) agree on both numbers, and the widget takes its size from the SVG as it
  did before, so the height Rack sees is unchanged. A patch saved with the old panel keeps the module's
  position, so the wider module can overlap its right-hand neighbours until it is moved.
  Layout: a hairline at x 50.8 mm splits the panel. The left block has one column per coil (H, V, S) and an
  ALL column, with rows for amount, rate, wave, and phase (the ALL column holds DEPTH, FINE, PHASE, and
  RESET). The right block has four titled bands (RASTER, SHAPE, TUBE, VIDEO) of four columns each. Every old
  control is still on the panel, each knob has its CV jack directly below it, and only the jacks that take
  something other than plain CV carry a label (V/OCT, IN, RESET, BUS IN); tooltips name the rest. Clearances
  from the Nunito-Bold advance widths: text to text 1.30 mm, text to a control 1.10 mm, text to the edge
  2.52 mm.
- Video Mixer (2026-11-11). 30 HP, 46 controls, three titled zones and an OUTPUT strip; the layout and the
  clearance check are described under "Video Mixer" in the video bus section. Its zone titles are
  `VideoMixerZoneTitle` widgets, not SVG text, and its labels use the shared helpers, so the label rules
  above hold. Its horizontal clearances were checked on the rendered panel, not from advance widths.
- Panel header (2026-11-11, the Video Research Unit rename). Every panel except Display opens with four
  lines, drawn in code by `addPanelHeader` in `src/panel_style.hpp` (centre y, then size in mm): the series
  line VIDEO RESEARCH UNIT at 3.8 (2.8, colour 90 90 88), a rule at 6.0 (0.15 mm stroke, colour 27 27 27,
  from `ruleInsetMm` in on each side, 4 mm by default), the catalogue number VRU–NN at 8.45 (3.4) and the
  module title at 12.3 (4.9; Dual LFO Chaos 4.5). The dash is an en dash (U+2013). In C++ `catalogueNumber()`
  builds it, because a hex escape swallows the digit that follows it. The hairline rule at y 15.4 stays in
  each `res/*.svg`. The series line is 25.6 mm wide, so it fits the narrowest panel (7 HP, 35.56 mm).
  Nothing else on those panels starts above about y 18.
- Display header (2026-11-11). Display keeps its whole picture (141.7 x 106.3 mm, top at y 8.0), so it has a
  one-line header and no rule: DISPLAY centred at y 4.6 (4.9 mm), VIDEO RESEARCH UNIT (2.8 mm, colour
  90 90 88) with its left edge on the bezel's left edge at y 5.18, and VRU–16 (3.4 mm) with its right edge
  on the bezel's right edge at y 5.02. The three share one baseline. The series line is hidden when its right
  end would come within 3 mm of the title's left end, which happens at 12 HP and not from 16 HP up. The
  number always shows. Measured Nunito-Bold widths: series line 25.63 mm (a named constant in
  `src/Display.cpp`; remeasure it if the series size changes), DISPLAY 16.7 mm, VRU–16 10.33 mm. Both side
  texts are placed from the screen's real edges, again whenever the width changes.

## Video bus model

This section describes the bus as it is after the stage 1 correctness pass. Code:
`src/video_bus.{hpp,cpp}`, `src/video_graph_renderer.{hpp,cpp}`,
`src/video_slot_allocator.hpp`, the slot stores, and the modules that publish.

### Per-instance bus ids

- Each module instance with a video output owns a primary bus id in `1..64`
  (`kVideoBusCount`). `VideoBusOwner` claims it in the constructor and releases
  it in the destructor (which also clears the bus).
- The lowest free id is taken first for a primary bus. Bus 1 is therefore normally the first
  video module created in a patch. A patched extra output can claim a tap from the high end of the same pool.
- The output cable carries the id as its voltage (id 3 = 3 V). Consumers convert
  voltage back with `videoBusIdFromVoltage()`. Anything that is not an integer
  id from 1 to 64 (0 V, NaN, above 64) means "no bus".
- The id is saved as `busId` in patch JSON. On load, `loadVideoBusId()` claims
  the saved id if it is free. If another live module already holds it, the
  module takes a fresh free id. Two modules loaded with the same saved id never
  share a bus. Cables carry live ids, so a load-time reassignment never breaks
  a cable.
- Old patches store the id as `outputBusVoltage` (or `busVoltage` for Video Oscillator).
  That value is read as a preference when `busId` is absent. Old graphs keep
  working because the cables carry the live ids.
- Above 10 V, a bus voltage is only meaningful inside Rack. Video cables must
  not go to audio or CV outputs.

### Unpatched inputs

- An unpatched processor input reads bus 1 (legacy default). This is kept on
  purpose. Whichever module holds bus 1 is the default source.
- Open Bus Mixer B and MAT BUS inputs are absent. Open inputs on the signal processors use the defaults described in "Signal layer".

### Snapshot publishing

- Each bus has one writer. The writer stores the type and source id (slot id for Scope Trace)
  in one atomic word, followed by the active controls. `payloadFor` describes the active field
  within a default `VideoBusNode`. The length comes from the tag and is bounded even during a
  concurrent write. A reader checks the sequence before interpreting any field. A changed or
  odd sequence retries. The service holds the last good picture after repeated contention.
- Publishing a node takes no locks and allocates no memory. Bus reservation retries from the audio callback use the existing nonblocking try-lock. Keep each control block trivially
  copyable and `VideoBusNode` standard-layout. Register new node types in `src/video_bus.cpp`.

### Renderer recursion

- `beginPass()` starts a pass for one picture size. `renderNode` walks the graph and writes
  directly into a frame owned by each bus. Parents borrow a const pointer that stays valid
  until the next pass. The frame is published as a tap only after the node completes.
  A second consumer reads the same picture. A generator owns its own picture so its next
  frame can read the previous pixel for feedback. A processor that needs to widen a byte
  picture uses private storage after all child renders finish.
- The walk remembers the depth of each completed subtree. Reusing it counts towards the
  same 16-level limit as a fresh walk. An active ancestor is a cycle. A Frame Delay is a
  leaf whose source is stored after the root. Neither a branch nor a second root advances
  a stateful node twice in the pass.
- `renderBusInPass()` copies the finished root into a service-owned frame so the client can
  keep it across subsequent renders. `renderBus()` starts its own pass and keeps its own
  last good picture. `busRenderCount()` and the offline tool's `--profile` option count actual
  visits. The profiler subtracts the duration of nested visits and runs on the caller thread.
- Video Oscillator updates each pixel in place. The three colour reads precede the stores
  and the colour correction pass follows the complete pattern. FM on ROWS integrates down
  each column in order. Fixed cards retain the complete corrected picture. Focus assigns
  private row buffers to each job and computes both vertical passes in independent strips
  128 columns wide. Both beam processors bound each consecutive group of 32 segments,
  including both end points, before distributing the deposits to bands of rows.
- Render service (`src/render_service.{hpp,cpp}`, `renderService()`): one
  renderer per picture size, made on the first request for that size. A tick is
  one UI frame. The first request for a bus at a size in a tick renders it in the
  size's pass; a repeat request returns the same buffer with no render; another
  bus joins the same pass, so generators, Feedback, Freeze Frame, Scope Trace and
  the beam trails advance once per tick. Pictures are copied out of the renderer's
  bus frames into shared, immutable buffers (see "Ownership of pictures" below). A cycle, or a read the writer kept interrupting, holds
  that bus's last good picture. A lone Display, Syphon Out or Video Probe gets the
  same frames, pass for pass, as the private renderer gave it
  (`testRenderServiceGate`). The tick source is one function pointer set in
  `init()` (`uiFrameTick` in `src/plugin.cpp`, Rack's `getFrameTime()`); with none
  set every request is a tick of its own. A size unused for 120 ticks is freed,
  and no more than 6 sizes are kept (the least recently used go first; sizes used
  in the current tick stay). A patch usually holds three: the Display height, the
  Syphon Out size and the Probe's 320 x 240. One mutex covers every call.
  The public API's `readFrame` calls `readCopy()`, which draws and copies the
  picture into the caller's buffer while it holds the mutex, so a foreign thread
  is safe and the valid-until-next-tick rule does not reach it. The tick rule for
  an API read: if a UI consumer already asked for that size in the current tick,
  the read gets that tick's shared picture and advances nothing; otherwise it is
  a tick of its own for that size, a new pass, so trails and generators advance
  once per call, as they did on the API's old private renderer. An API read
  never evicts a size a UI consumer used in this or the last tick, and a client
  that sweeps sizes recycles its own sizes inside the cap of 6. An API size
  counts as used for the idle rule. Ownership of pictures: a finished picture is a
  `shared_ptr<const Frame>`. In both modes `frame()` and `touch()` return it in
  `Result::hold` and `Taken::hold`, and `pixels` points into it. The service
  never writes into a buffer that anyone holds. Each render goes into a free
  buffer from the size's pool, then the slot's pointer is swapped to it. A buffer
  is on the pool's free list if and only if no one holds it. The service never
  reads a `use_count()` to decide that. Each picture is a `shared_ptr` with a
  deleter that puts the buffer back on the free list, under the pool's own mutex,
  when the last holder lets go. Taking a buffer and returning one use that same
  mutex, so a holder's last read of a buffer is ordered before the next render's
  first write into it, and ThreadSanitizer sees that order. The float `precise`
  plane belongs to its buffer and follows the same rule. The pool is shared state
  (`RenderService::FramePool`). Every picture keeps it alive through its deleter
  and through the allocator of its `shared_ptr` control block, so a picture may be
  released after its size is evicted, after `clear()` or after the service itself
  is destroyed, and the last one out frees the pool. At most four free buffers are
  kept; a buffer returned beyond that is deleted. The control blocks are pooled
  with the buffers, so a steady state allocates nothing. A picture stays valid and
  unchanged for as long as the consumer keeps
  its `Result` or `Taken`, across later ticks, across an API read at the same
  size, across the size being evicted and across `clear()`. A consumer reads
  `pixels` only while it holds that object (Display's `draw()` and
  `serviceStep()`, Syphon Out's `drawFramebuffer()`, Video Probe's `draw()` and
  `step()`, and `vru-render-patch` all do). Every renderer, its scratch and memo,
  the tick bookkeeping and the size table are touched only under `mutex`, so an
  API read on another thread is a whole pass or nothing to the UI thread.
  Tests: `tests/render_pool_stress_test.cpp` (the pool under load, and lifetimes),
  `tests/vru_bus_api_golden_test.cpp`
  (pinned hashes of what `readFrame` returns), `tests/vru_bus_api_service_test.cpp`
  (the tick rule, sizes, a two-thread stress, and the held-picture tests: a picture
  held across API ticks, across a touch() hidden render and across eviction of its
  size stays unchanged, and a UI thread that hashes every byte it holds twice sees
  no change while another thread hammers `readCopy()`, in both modes; `make tsan`
  runs it under ThreadSanitizer).
- Keeping pictures running when nothing is drawn (stage 3). Rack calls
  `draw()` only for a widget that is on screen, but `step()` for every widget
  every UI frame (`Widget.hpp`: `visible` "disables rendering but allows
  stepping"; `step()` "advances the module by one frame"; Display already
  relied on this for its buttons). A consumer registers from `step()` with
  `touch(owner, bus, w, h)`: Display (`DisplayFrameWidget::serviceStep`, called
  from the module widget's `step()`), Video Probe (its frame widget's `step()`)
  and Syphon Out (its render widget's `step()`, while publishing is on). A
  registration lasts one tick and is renewed by the next `step()`; a consumer
  that is deleted stops renewing and also calls `forget()` in its destructor.
  The first service call of a new tick closes the old one, in
  `advanceTick()` (`closeTick()`): every registered bus and size that no
  `frame()` call drew in that tick is rendered in the size's pass of that tick,
  after the drawn roots, so a drawn consumer gets the same frames as before
  and trails, generators and Feedback advance once per tick whether or not
  anything is drawn. `draw()` then only fetches the tick's picture. The hidden
  render of tick N runs as tick N + 1 begins, so it sees the audio side a few
  milliseconds later than a draw in tick N would. `touch()` also returns the
  newest picture of the registered bus that the consumer has not taken (a stamp
  per render says which), once: Video Probe analyses it and publishes its frame
  to the audio thread from there, and Display passes it to SHOT and REC, so
  both work with the module scrolled out of view. Syphon Out uploads and
  publishes in `drawFramebuffer()`. If Rack skips that draw, Syphon clients
  keep the last picture while the server remains active. Publish Off, bypass
  and confirmed signal loss withdraw the server from the UI step even without
  a draw. When no `frame()` call was made in the
  tick that closes, hidden renders run at most 30 times a second
  (`kHiddenMaxHz`, measured with the steady clock, or a test's time source;
  a small slack keeps a 60 Hz UI at every other tick). When any consumer was
  drawn, every registered bus renders every tick. The switch is the plugin-wide
  setting "Keep video running when hidden" in the Display's right-click menu,
  default on, stored in Rack's `settings.json` under the plugin's settings as
  `keepRunningHidden` (`settingsToJson` in `src/plugin.cpp`); off, `touch()`
  does nothing, Display and Probe feed from `draw()`, and the service behaves as
  in stage 2. If Rack's window is minimised and Rack stops calling `step()`, the
  plugin cannot render either: the tick is Rack's frame time, which only moves
  when Rack runs its frame. The SDK headers do not say what Rack does then, and
  it has not been checked. Tests in `tests/bus_test.cpp`:
  `testHiddenConsumerCharacterization` (stage 2 behaviour, the jump),
  `testHiddenKeepsRunning` (hash-equal to a consumer drawn on every tick; setting
  off equals the characterization), `testHiddenDrawnConsumerUnchanged`,
  `testHiddenCap`, `testHiddenProbeAndDisplayFeed`.
- Render thread (stage 4). The plugin-wide setting "Render video on its own
  thread" in the Display's right-click menu, stored in the plugin's settings as
  `renderOnOwnThread`, default off, makes the service render on a thread it owns.
  With it off, everything above is unchanged. The thread wakes at `kRenderHz`
  (60 a second) on a steady clock; the next wake is `start + n / rate`, not the
  end of the last tick plus a sleep, and a thread that has fallen more than four
  periods behind restarts its schedule. Its QoS is user-initiated, never
  real-time. One tick is `runTick()`: the live registrations are collected, each
  distinct bus and size is rendered once, in one pass per size, by the same
  `renderEntry()` the UI-driven path uses, and each finished picture is
  published in a per-(bus, size) slot by sharing the size's buffer, with no copy. `runTickForTest()` runs that same body
  synchronously with the clock from `setTimeSource()`, which is how the tests
  and `vru-render-patch --thread-mode` drive thread mode without a thread.
  - Two mutexes. `mutex` covers the renderers and is held for a whole render.
    `pubMutex` covers the registrations and the published slots and is held only
    to look something up or swap a pointer. `frame()`, `touch()` and `readCopy()`
    in thread mode take `pubMutex` only, so they never wait for a render. Lock
    order is `mutex`, then `pubMutex`.
  - Frames. A published slot holds a `shared_ptr<const Frame>`. `Result::hold` and
    `Taken::hold` keep the picture a consumer was given alive, so it stays valid
    while the thread publishes newer ones. The published buffer is the size's own
    pool buffer, the same one the UI-driven mode hands out, so a steady state
    allocates nothing.
    `Result::fresh` is false when this consumer already has the newest picture
    (Display and Probe then skip the image upload). `Result::pending` is true
    until the thread has finished the first picture for a bus and size: Display
    keeps the last picture it had at that size, or the dark screen, and draws no
    NO VIDEO label; Syphon Out and Video Probe keep what they had.
  - Registrations. `touch()` and `frame(owner, ...)` register for
    `kRegistrationSeconds` (2 s) and are renewed by the next call; `frame()` and
    `readCopy()` without an owner register a bus and size anonymously. A
    registration that is not renewed expires, and a picture nobody is registered
    for is dropped. SHOT, REC and Video Probe are fed from `touch()` in `step()`,
    as in stage 3, from the newest finished picture. Video Probe's triple buffer
    therefore still has one writer, the UI thread's `step()`; the render thread
    never writes it, and `draw()` does not write it in thread mode.
  - The public API. In thread mode `readCopy()` copies the newest finished
    picture for that bus and size and never renders on the caller's thread. A
    size nobody has registered is registered by the read, and the read waits up
    to `kFirstPictureWaitMs` (100 ms) for the thread's first picture of it, so a
    lone API client still gets pictures; then the registration expires after
    2 s. In thread mode an API read no longer advances a trail once per call;
    the thread advances it once per tick. The tests that pin "once per call"
    run with the mode off.
  - Start and stop. The thread starts when a consumer registers, stops itself
    when no registration has been live for `kIdleStopSeconds` (3 s), and starts
    again for the next consumer. `setThreadMode(false)` stops and joins it
    before it returns, so the UI-driven path owns the renderers again; switching
    on needs no stop. `stopThread()` is idempotent and is called by the
    service's destructor, by an `atexit` hook and by a library destructor,
    because Rack has no teardown callback for plugins.
  - Lifetime. The renderer reads only plugin-global stores that live in static
    arrays and never move or free: the bus registry (a seqlock copy), the frame
    ring, the Freeze Frame store, the external frame store (Video Player and
    Syphon In frames) and the signal rings. The first four are guarded by a
    mutex per store; the signal rings are atomics. Deleting a module releases
    its slot ids; it does not free memory the renderer reads. A render in
    flight when a module is deleted therefore reads either the old data or the
    cleared slot, never freed memory. Two races remain, both harmless and both
    present before stage 4: a Feedback render can push one frame into a ring
    slot just after its module released it (the next module to claim the slot
    clears it with a new clear counter), and a signal ring read just after
    `reset()` can return a window of old samples.
  - Tests. `tests/bus_test.cpp`: `testThreadEquivalence` (ten gate graphs, other
    sizes, and two roots with beams, generators and Feedback: thread-mode
    frames are hash-equal to UI-mode frames, tick for tick),
    `testThreadSemantics`, `testThreadStartStop` (200 cycles, the idle stop, the
    60 a second pace). `tests/vru_bus_api_service_test.cpp` (`make tsan` runs it
    under ThreadSanitizer): the render thread at full rate under a UI thread, an
    API thread and an audio-side thread that creates and deletes module stores
    for six seconds, with a watchdog, and 200 start and stop cycles.
  - `vru-render-patch --thread-mode` registers each Display's bus, runs one
    synchronous thread tick, then reads the finished pictures. Its PNGs are
    byte-identical to the default mode's for every patch in `patches/`, because
    the tick that renders a picture is also the tick that reads it.
- Memory grows with the depth of the chain in use, not with the number of
  modules.

### Cycles and depth

- A bus that is already on the current walk, or a walk deeper than 16 levels,
  is a cycle. The renderer does not draw it.
- `renderBus()` then returns the last good frame for the same bus and size and
  sets `hasCycle()`. Display draws a `CYCLE` label. If there is no good frame,
  the result is empty.
- The modules also refuse to publish a processor whose input is its own output.
- A modulation bus (FM IN, MOD IN) is one more edge in the walk, so a loop of modulations is a cycle too: see
  "Picture as modulation".
- A Frame Delay is the one way through: see "Frame Delay" below. A loop that goes through
  one is not a cycle, and the delay does not count a level. A loop with no delay is the error
  above, exactly as before (`tests/frame_delay_test.cpp` pins both, with hashes).

### Freeze Frame

- Each Freeze Frame claims a store slot atomically and retries if the store is
  full. Its destructor releases the slot. A generation identifies both the
  allocation and the current capture state.
- A TRIG edge or elapsed strobe period requests a capture while the source is
  active. The first renderer to commit the request stores that render's input
  at its dimensions. Every reader shares the same stored picture. A reader
  at another size resamples it, including when a Video Probe render at
  320 × 240 provided the stored picture.
- CLEAR advances the generation on the audio thread and blocks requests while
  held. The renderer checks the generation when reading and before committing
  a capture, so old requests cannot restore a cleared picture or overwrite a
  reused slot. Within a generation, capture counters increase and an old
  render cannot replace a newer capture. Copying and releasing picture storage
  happen off the audio thread.
- Output crossfades live and frozen by `hold * blend`. An empty store passes the
  live input through. A missing source leaves the output bus empty. An explicit
  self patch reaches the renderer's cycle check, and a patched but inactive
  source preserves a routing hint for starting a delayed return.
- Capture state and strobe phase are transient. Initialize and loading reset
  them. Patch data saves the output bus preference.

### Frame ring

`src/frame_ring.{hpp,cpp}` provides shared render-side history for a module.
`frameRingAllocateSlot()` claims one of 64 slots (0 means none available);
`frameRingReleaseSlot()` drops its frames and releases it. `frameRingSetCapacity()`
clamps capacity to 1..600 and retains the newest frames that fit when shrinking.
`frameRingPush()` stores a new counter at age 0; `frameRingRead()` copies a frame
at age 0 (newest), 1 (previous), and so on. `frameRingCount()` reports the count.
`frameRingIsStored()` checks the newest counter. `frameRingClear()` handles each
clear counter once, emptying history until the next push.

The frame-counter guard rejects older writes. Feedback keeps its first writer
for each tick because readers can show that tick's stored picture immediately.
Each entry keeps its own width and height. Readers resample it as needed, and
each slot has its own mutex.

Frame Delay keeps the successful writer with the largest pixel area on a given
tick, with equal areas going to the first writer. Thread mode draws the largest
sizes first, so smaller previews can usually skip writing. UI-driven rendering
can write a smaller picture provisionally, then replace it in the same entry
when a larger picture finishes. A loop reads an earlier audio tick in either
mode. Readers retain shared ownership of any borrowed planes for the pass.

Each stored frame costs width x height x 4 bytes: about 6.2 MB at 1440 x 1080,
about 373 MB for 60 frames at that size, and about 2.8 MB at 960 x 720.
Push/read/clear run on renderer (UI) threads under the slot mutex. Allocation,
release and capacity changes run off the audio thread. Frame Delay retries a
missing slot from `process()` using a bounded try-lock scan without allocation.

### Rotator

VRU–20 Rotator is a single-input processor (node type `Rotator`, params in `RotatorParams`). The
renderer borrows the source bus picture, then inverse-maps it with `src/inverse_map.hpp`:
zoom 1/8..8 (2^(3v)), angle in turns, X/Y slide as frame fractions, and a pivot that moves the map
centre. The sampler gained a Mirror edge (triangle fold) beside Black, Clamp and Wrap; the module's EDGE
switch maps Black, Hold, Repeat, Mirror onto them. FOLDS (1 = off, 2..12) reflects each pixel into one
wedge about the fold centre before sampling. At defaults the renderer passes the source through,
so the picture is byte-identical. Quarter turns snap cos and sin to exact values, so 90 and 180 degrees
are exact pixel moves. There is no perspective tilt.

`src/rotator_math.hpp` holds the audio-thread maths: `RotatorState` accumulates SPIN (2v|v| turns/s) and
NOTCH steps (1/16, 1/12, 1/8, 1/6, 1/4 turn, constant-speed GLIDE toward a target, RESET zeroes both) per
sample, and `rotatorAngle` adds knob, CV (10 V = one turn), spin and notch, then wraps in double to
[-0.5, 0.5) so a 0 to 10 V saw has no seam.

CV for the rest (added in 2.5.0): PIVOT X, PIVOT Y, EDGE, FOLDS, STEP and GLIDE have jacks, input ids appended
after `RESET_INPUT`. `rotatorCv` is knob + volts x scale inside the knob's range (pivots 0.1 a volt, GLIDE 0.2 s a
volt) and `rotatorSteppedCv` rounds that to a position (EDGE 0.3, FOLDS 1.1, STEP 0.4 a volt, so 10 V sweeps each).
An open jack gives the knob's own value, so an old patch draws the same frames (checked against every patch in
`patches/`). The module keeps the four second-row values with CV in atomics for `RotatorReadout`. The panel is 17 HP, six columns by two rows with no empty place,
from `src/rotator_layout.hpp` (it was 14 HP; Rack does not push neighbours aside, so an older patch overlaps a
module placed straight after the Rotator until one is moved).

### Feedback

Feedback owns a frame ring with capacity 1. Each pass inverse-maps the previous
output through zoom (0.5..2, default 1), rotation (-0.5..0.5 turns), X/Y offsets
(-0.5..0.5 frame fractions), and Clamp, Wrap or Black edges (default Clamp).
The reusable header `src/inverse_map.hpp` computes the source position. Positive
rotation is counter-clockwise on screen. Feedback uses exact sine and cosine at quarter and half
turns so a pixel on the boundary remains inside a BLACK edge. Hue rotates RGB per pass (-0.5..0.5
turns, default 0); the renderer builds its hue matrix once per frame.

ADD clamps input + gain x feedback. BLEND crossfades input and feedback with
gain capped at 1. Gain ranges 0..1.2, default 0.9; ADD is the default mode.
KEY (0..1, default 0) scales the history after the hue shift by a smoothstep from
max(0, key - 0.1) to key. At or below 0.001 the key is off. With no
previous frame, either mode starts from the input. CLEAR, a rising trigger or
button press, increments a counter; each event clears once and lights red for
0.2 seconds. Initialize increments the same counter and reenables the fade option. Each CV jack
adds voltage x 0.1 to its knob value. ZOOM uses an exponent from -1 to 1 and displays its factor.

`process()` publishes controls and a 60 Hz counter based on elapsed sample time;
it allocates no frames and takes no ring locks. Only rendered ticks produce a
step; skipped ticks are not replayed. Two renderers at the same tick see the
same stored step, with the second resampling if its size differs. Frame copy
and feedback computation run in the renderer. The slot and counters are not
saved in patch JSON; a loaded patch starts with empty history. SIG follows the active input bus. A source
dropout clears the output bus while retaining the history. When the source returns the next rendered
tick can use the retained picture. An unpatched input reads bus 1, and an input that resolves to this
module's own bus is silent.

With byte history, a trail with gain g below 1 and no input meets round(g x n) = n at about
n = 0.5 / (1 - g) and stops falling there: grey 10 at 0.95, 25 at 0.98, 50 at 0.99. The module option
"Fade trails fully to black" (`FeedbackParams::fadeToBlack`, JSON key `fadeTrailsToBlack`) fixes this. With it
on, `renderFeedbackFrame` also keeps a float32 RGBA plane (0..255 units, `FrameRingFrame::rgbaF`, written by
`frameRingPushFloatSwap`) in the module's ring slot. It reads the previous frame from that plane, computes the same
expression as before without rounding the resampled or interpolated history, stores the clamped unrounded result,
and makes its 8-bit output by the same final rule (clamp to 0..1, x 255, + 0.5, truncate). A stored level under
1/1024 of a grey level is stored as 0, so a trail ends at exact zero and cannot become a denormal. At gains
0.95, 0.98 and 0.99 the 8-bit picture is black after 123, 310 and 622 ticks and the float history is zero after
245, 619 and 1243 ticks. A different-size renderer resamples the float plane (`resampleIntoF`) when it takes the
step; one that only reads the stored step resamples the 8-bit plane in an 8-bit pass. With "Full precision
between modules" on, Feedback always computes and stores a float-only picture. The local option adds
a float plane of width x height x 16 bytes (4.7 MiB at 640 x 480, 23.7 MiB at 1440 x 1080) alongside
the byte plane when full precision is off. Clearing the ring, deleting the module, or replacing its
history with a byte-only picture drops the module's references. Renderers may still hold a shared
picture, and a small common pool retains released storage for reuse. Ring handles include the slot's
generation so work from an old render snapshot cannot read or write a new module's pictures.
A frame stored without a float plane (the option was just switched on) is read as its 8-bit
picture. For the first four ticks after a bright frame the on and off pictures differ by at most one level.

The option is on for a new module and after Initialize. `Feedback::fromJson` turns it off before loading, and
`dataFromJson` turns it on only when the key is true, so patches saved before the option keep byte history when the global precision setting is off. A preset or patch whose data lacks the key also turns it off; a preset cannot be
told from a patch at that point. `vru-render-patch` reads a saved Feedback with no data object as off as well.

### Frame Delay (VRU–27)

One bus in, one bus out: the input as it was FRAMES ticks ago, so a patch can loop a picture back on itself.
`FrameDelay.cpp` owns the knob (1 to 30, snapped; 10 V of CV moves it across the range, scaled by the CV AMT
trimmer), publishes a `FrameDelayParams` node (`ringSlotId`, `frameCounter`, `clearCounter`, `frames`; node type
`FrameDelay`, source in `sourceBusId`) and nothing else. Ids: params FRAMES 0, CV AMT 1; inputs BUS IN 0, FRAMES
CV 1; output BUS 0; light SIG 0. 7 HP (the smallest the header fits, as the Syphon modules).

- **Leaf in the walk.** In `renderNodeBody` a FrameDelay node never calls `renderNode` on its source. It reads the
  ring (`renderFrameDelayLeaf`) and returns, so it adds no level (memo height 0), and a loop through it never meets a
  bus that is on the stack. `onStack` and `kMaxDepth` are untouched, so a loop with no delay is a cycle as ever.
- **The source still has to be drawn every tick.** The first time a pass reaches a delay it queues a job (bus,
  source, params; once per pass per delay, `delayQueued`). After a root has rendered, `drawDelaySources()` works
  through the queue: for each job it clears the ring if the clear count changed, skips the job if the ring already
  holds this tick's picture at the same or a larger area, otherwise takes the source from the pass's memo if the pass has drawn it (a root is kept
  as a tap for this; `renderBus` keeps its root only when a delay was met) or draws it at depth 0 and pushes the result. Signed sources use `renderSignal` at that root depth.
  Ordinary sources use `renderNode`. A drawn source may reach other delays, which join the queue, so the loop runs until it is
  empty. A bus is queued once, so it ends within `kVideoBusCount` jobs. The source subtree counts its own depth from
  0; the delay is not a level. Done once per root, it works the same for `renderBus`, `renderBusInPass` and the
  service's passes, whichever Display, Syphon Out, Video Probe or API read started them. A source that fails to
  draw (a zero-delay loop inside it, or too deep) stores nothing and does not change the root's own status; the
  delay then keeps showing older pictures, or black.
- **Changing FRAMES.** The ring keeps `frames + 1` pictures. Increasing FRAMES holds the last picture shown
  until a newer picture reaches the requested age. With skipped render ticks, an older picture can be available
  immediately, but displaying it would jump backward. Shortening FRAMES lets the picture advance as soon as the
  requested age allows and drops excess history.
- **The clock.** The delay is counted by the same counter Feedback uses: `process()` adds `args.sampleTime` and
  steps `frameCounter` every 1/60 s of audio time. Not the service tick (a UI frame): that one is 60 Hz only when
  Rack draws at 60 Hz, runs at 30 Hz for hidden pictures, does not exist for the API (every read is its own tick)
  and differs by size renderer. The audio-time count is the same number for every Display, size, API read and for
  `vru-render-patch`, so all of them see one delayed picture and one store per tick. Its cost is that the delay is
  in time, not in screen frames: when the screen draws slower than 60 a second, counts are skipped, and when it
  draws faster, two draws share a count.
- **One entry per tick.** The writer checks the reset count, tick and area again when committing.
  A larger same-tick write replaces the head without evicting another tick. The displaced frame stops
  counting against the float budget, except while it is the held picture.
- **Reading.** The delay reads the newest stored picture at least FRAMES ticks old, using the 2^30 counter wrap.
  It holds the last picture served when the age lookup would otherwise go backward. The output starts black
  (alpha 255) before the first eligible picture, so a feedback loop can start from nothing.
- **Size.** The largest pixel area written in a tick supplies that tick's history, including for signed
  signals. A reader at another size resamples bilinearly. In either render mode a small preview cannot
  displace a larger Display's history for the same tick. Two limits remain: in UI-driven mode each size
  starts its own pass and reads the audio counter live, so if the counter advances between a preview and
  the Display the smaller picture can stay as that tick's history, and a larger reader that draws only on
  some ticks makes the stored size alternate; and a loop that also contains a Feedback module still depends
  on draw order, because Feedback keeps its first writer (it shows its current tick).
- **No source.** When the input bus is inactive or is the module's own bus, the delay publishes no picture and
  keeps its history. An unpatched input reads bus 1. If the bus or frame store is exhausted, SIG stays off while
  the module periodically retries the missing resource.
- **Cold returns.** With a live B, Bus Mixer can start an explicitly patched return to A through a chain of
  processors that publish their main input as a routing hint. The chain must reach the mixer and include at least
  one Frame Delay. Inactive hints remain empty to renderers. The search visits at most one header per bus.
- **Bypass.** Bypass clears the delay's bus and forwards the input token. If this removes the last delay from a
  loop, a live loop is a cycle.
- **Reset.** `onReset` changes `clearCounter`. The renderer clears the ring and held picture once when it sees
  the new count. A stale render job cannot write to the new history. A new patch has empty rings.
- **Signed history.** A signed source uses one mono or three RGB float planes in the ring. Values below black
  and above white survive through the delay. The store flushes magnitudes below 1e-20 to zero. An ordinary
  reader clips a signed frame at the output. A cold signed delay gives mono zero, which broadcasts to RGB
  when mixed with colour. Each history entry records its own format, so changing the source leaves the earlier
  frames available for the requested delay. Signed planes are resampled bilinearly when the size changes.
- **Memory.** The delay keeps up to 31 pictures plus the last picture served if it has fallen out of the ring.
  Signed history costs four bytes per value and counts toward the 256 MiB retained float budget. At
  1440 x 1080, 31 mono frames cost about 184 MiB and fit. Three planes at that size exceed the limit and
  are stored as clipped 8-bit pictures. The FRAMES tooltip and context menu report the latest winning store
  that had to clip ("The history is too large, so levels below black and above white are cut off. Fewer FRAMES
  or a smaller picture avoids this."). Ordinary pictures keep their existing byte and full-precision storage rules.
- Tests: `tests/frame_delay_test.cpp` (`make test`): the pinned cycle and depth rules, a loop that evolves with each
  tick's delay output equal to the last tick's source (checked against the same loop built from an external frame, with no delay),
  FRAMES 1 to 30, skipped and wrapped counts, one store per tick with two consumers, two sizes and an API read,
  two delays in series, a source reached only through the delay, depth 15 and 17, and reset. Presets: Short Echo (3),
  Slow Trail (12), Half Second (30), Signed Trail (10).

### Bus Mixer

- A must resolve to a picture. An unpatched A defaults to bus 1. When the mixer
  itself owns bus 1, the open jack is empty. An explicit self-patch on A reaches
  the renderer's cycle check, as on B when A has a picture. An absent B passes A
  through. B and MATTE BUS default to bus 0 (absent).
- A live B can start a cold return from Bus Mixer to A through one or more Frame Delays, including a chain of
  processors that supply routing hints. A normal clear, publication or release replaces a dormant hint.
- Mix, Add, Multiply, Screen, Difference and Max interpolate from A to the selected
  blend. Without a matte, the interpolation factor is MIX. With a matte picture,
  MATTE interpolates the factor from MIX at zero to matte luma at one.
- Matte (6) interpolates from A to B using MATTE BUS luma directly, independently of
  MIX and MATTE. Without a matte picture it uses MIX. INV M reverses matte luma
  before it is used in any mode.
- Neutral blend channels and direct endpoints use the input channel values before
  normalization. This keeps Screen with black and other identities exact through
  repeated stages. The remaining byte blends still truncate.
- Speed: with byte pictures and no matte in use, an output byte depends only on
  its two input bytes, so a picture of 65536 pixels or more is looked up in a
  table of all 65536 pairs. The table is made by the pixel loop itself, run over
  two small pictures that hold every pair once, so it holds exactly the loop's
  bytes; it is kept while MODE and the mix are unchanged. Wave Shaper does the
  same in RGB mode with a table of 256 values. `tests/pointwise_table_test.cpp`
  checks every pair, mode and a set of mixes and settings against the loop.

### Wave Shaper

Wave Shaper applies drive about mid-grey, bias, a periodic triangle fold, a single mirror
about mid-grey, contrast with clipping, and quantization in that order. RGB shapes each
channel independently. Luma shapes weighted brightness and outputs grey at full mix.
MIX blends the result with the original RGB. The dry and neutral RGB paths copy channels
before normalization so byte truncation cannot accumulate errors through neutral stages.
Wave Shaper outputs opaque alpha in both modes.

For a connected but dormant input, Wave Shaper publishes an empty-node routing hint so
Bus Mixer can start a return through Frame Delay. A connected self-loop reaches the graph's
cycle detector, while an unpatched input with the module itself on bus 1 stays empty.
Bypass clears the owned bus and forwards the dry token, defaulting to bus 1 without a cable.
If the bus pool is full, the module outputs 0 V with SIG off and retries allocation
without waiting every 256 engine samples.

### Keyer

VRU–12 Keyer derives a matte from source luma (Rec. 709 RGB weights). SOFT sets the
width of a linear transition centred at THRESH. At the threshold the matte is 0.5
before GAIN and INV, even at minimum softness. GAIN scales the matte, which is then
clamped to 0–1 before INV reverses it.

- MATTE displays the matte as greyscale. COLOR multiplies the selected HUE by the
  matte. FILL multiplies the source RGB by the matte. MIX blends that RGB result
  with the original picture. The processed matte stays in bus alpha at every MIX
  setting for consumers such as Syphon Out and the public bus API. Display presents
  the resolved RGB as opaque in the panel and in fullscreen, matching SHOT and REC.
- THR, SOFT, GAIN and MIX CV each add 0.1 per volt to their knob's value before
  clamping. THRESH and MIX span 0–1, SOFT spans 0.001–1, and GAIN spans 0–2.
  The MOD IN picture shifts the clamped threshold separately at each pixel. At
  AMT +1, black shifts it down by 1 and white up by 1. Mid-grey leaves it where
  it is, negative amounts reverse the direction, and the result stays within 0–1.
  A disconnected or inactive MOD IN, zero AMT, or the Keyer's own output on MOD IN
  leaves THRESH where it is.
- BUS IN defaults to bus 1. Bypass clears the owned bus and forwards the input
  token, including the bus 1 default. A cabled self-loop is reported as a cycle.
  A connected dormant input can start a Bus Mixer return through Frame Delay.
  With every bus occupied, the output is 0 V and SIG is off while the module
  periodically retries allocation.

### Video Mixer

VRU–22 Video Mixer is a studio vision mixer in one module: four pictures, one live and one next, a
lever between them, a key layer over the result, and a fade to black last. Code: `src/VideoMixer.cpp`
(module and panel), `src/video_mixer_math.hpp` (the control logic, with no Rack types so the tests can
drive it), `VideoMixerParams` in `src/video_engine.hpp`, and `renderVideoMixerNode` and
`renderVideoMixerFrame` in `src/video_graph_renderer.cpp`. The node type is
`VideoBusNodeType::VideoMixer` (17), published by `videoBusPublishVideoMixer(busId, params)`; its
`sourceBusId` carries an optional single-source hint for delayed returns. The renderer reads picture
roles from the params. Slug `VideoMixer`, 30 params, 18 inputs,
5 outputs and 31 lights. With no available picture the bus stays empty, with a waiting hint if it has a single-source delayed-return path.

- Pictures read. The node reads up to seven buses (A to D, PATTERN, KEY, MATTE) and draws up to five at
  once during a transition (live, next, pattern, key and matte), or six in ALL. A role is
  rendered only when the frame uses it: live while the fader is below 1, next while it is above 0,
  pattern only part-way through a WIPE, and key and matte only while the key layer is on. With FLAT fill and
  a usable matte, KEY is unused. One bus in two roles
  (the next picture as its own pattern, one picture as both key and matte) is rendered once and shared. A
  cycle in any role makes the mixer's bus a cycle. An input that is unpatched, has nothing behind its
  token, or carries this mixer's own bus reads as black: it is absent, never bus 1. An empty MATTE means
  no matte, so the key reads its own picture.
- Control (`VideoMixerState`, run per sample on the audio thread; the renderer sees the result at its
  next frame, as a studio mixer cuts in the vertical interval). FADER plus its CV is a T-bar. Its position
  is how far the next picture has come up, counted from the end it last left, and `flipped` says which
  end is home. At the far end (within 0.005) the two pictures swap and home moves to that end, so a
  triangle LFO on FADER goes back and forth. CUT makes next live at once. AUTO runs the mix from where it
  stands to 1 at one full sweep per TIME, `0.02 * 1000^knob` seconds (0.02 s to 20 s; the default knob 0.57 is about a
  second). When a transition ends, next is the picture after the new one if ADVANCE is on and one is
  patched; otherwise it is the picture that was live, so two pictures trade places. A CUT or an AUTO
  take while the lever is away from home (more than 0.02) disarms it: the new picture stays whole until
  the lever is home again, so it never jumps to a part-way mix. NEXT steps next to the following patched
  input and skips the live one. The NEXT CV picks outright (0 to 10 V in four 2.5 V bands, A to D), and
  overrides stepping and the idle tidy. At rest, next is moved off an unpatched or live input whenever
  another is available, never in mid-take. A saved NEXT gets up to 50 ms at recall to let its source
  publish. CUT, AUTO and NEXT are Schmitt triggers (0.1 V, 2 V) or their
  buttons, each processed every sample. KEY ON is its button or a gate of 1 V or more. The LIVE outputs
  send a gate (10 V) while their input is live and available; the lights on available inputs are red for
  live and green for next. The patch saves `onAir` (the live input), `next`, `flipped` and `armed`. Recall
  clears any in-progress take and resets settings missing from the saved data.
- CV laws. FADER, SAT, THRESH and BLACK add 0.1 per volt to the knob and clamp to 0..1. SHIFT adds 0.1
  turn per volt to every HUE (10 V is once round, as on the Rotator's ANGLE); the renderer wraps the hue.
  SOFT, KEY SOFT, TIME and KEY HUE have no CV jack.
- Picture maths (`renderVideoMixerFrame`), per pixel and in this order: tint, transition, key, black. The
  alpha is 255. Luma is Rec. 709 (0.2126, 0.7152, 0.0722).
  - Tint. With COLOR on, an input is read as its luma times `1 + (hue - 1) * SAT`, where `hue` is
    `hsv(HUE + SHIFT, 1, 1)` per channel. Black stays black, white becomes the full hue, and at SAT 0 the
    input is plain grey. With COLOR off the picture passes in its own colors and SAT leaves it alone.
  - Gradient (COLOR param value 2; 0 and 1 are Off and Hue as before). The input is read as its luma, and a
    256-entry table gives each luma a color, built by `VideoGraphRenderer::gradientTable`, the same function the
    Colorizer uses for its own table. The four stops sit at luma 0, 1/3, 2/3 and 1 with levels equal to the luma:
    black, `HUE`, `HUE + step`, and white. The first three have saturation SAT and the white stop has none, so white
    stays white and at SAT 0 the picture is plain grey. `step` is SPAN (`VideoMixerParams::span`, in turns) and hue
    takes the shortest way round between stops. SPAN is one knob with CV for all four inputs: `kVideoMixerSpanTurns`
    (0.4 turn, 144 degrees) at full travel, CV 0.1 per volt. At SPAN 0 the table is one hue, black to white. SHIFT is
    already in `hue`. Only the live and next inputs build a table, once per frame.
  - Transition. With f the lever, `a` the live pixel and `n` the next one, f = 0 gives `a` and f = 1
    gives `n`, byte for byte in every mode. DISSOLVE is `a(1-f) + n f`. ADD is
    `min(1, a min(1, 2(1-f)) + n min(1, 2f))`, so both are at full strength at f = 0.5 and their colors
    add where they overlap. WIPE: `edge = (1 + SOFT/2) - (1 + SOFT) f`, `m = clamp((l - edge) / SOFT +
    0.5, 0, 1)` with `l` the PATTERN picture's luma, and the output is `a(1-m) + n m`. SOFT is clamped to
    0.001..1. With nothing in PATTERN, `l` is the next picture's own grey before it is tinted, or 0 when
    next is absent.
  - Key. The matte is MATTE's luma when MATTE is patched, else the KEY picture's. `m = clamp((luma -
    THRESH + KEY SOFT/2) / KEY SOFT, 0, 1)`, turned to `1 - m` by INV, with KEY SOFT clamped to
    0.001..1. The output is `v(1-m) + fill m`, where `fill` is the KEY picture, or with FILL on FLAT
    the flat color `hsv(KEY HUE, 0.9, 1)`. The layer does nothing when there is no matte source, or when
    a picture fill has no KEY picture. A flat fill with only MATTE patched works. The key sits after the
    transition and before BLACK, where a studio mixer has its downstream keyer, so cuts and wipes go on
    underneath it.
  - Black. `v(1 - BLACK)`, last of all.
  - ALL (mode 3, set by the ALL latch, param 29, which overrides MODE; `VideoMixerParams::mode`, with `level[4]` and `average`). Every input with a bus and a LEVEL above 0 is
    read, and its tint is the same one the other modes use. Its colour times its LEVEL is summed over the four inputs,
    divided by the number of patched inputs when `average` is set, and clamped to 0..1. The key and black follow as
    before. The picture ignores FADER and PATTERN. FADER, CUT, AUTO, NEXT CV, NEXT and ADVANCE still steer the selections used on exit from ALL. The renderer reads the four inputs into slots 0 to 3 and
    MATTE and KEY into 4 and 5 (`renderVideoMixerNode`, `renderVideoMixerFrame`). `allAverages` is the module's
    saved menu setting, absent from older patches (off). The MODE lever is unchanged. The ALL latch sits under
    the MODE lever at (63.5, 44.5) mm, its label above it, clear of the DISSOLVE word and the FADER label. LEVEL
    and ALL are appended after SPAN and the LEVEL knobs sit under each COLOR button; the panel rows below moved
    down 5 mm (SAT row 81, NEXT row 101, OUTPUT 108, outputs 120). The module is still 30 HP.
- Wipe edge cases. With no PATTERN a wipe sweeps the whole grey range of the next picture, so a dim next
  picture shows nothing until the edge reaches its levels. With next absent and no PATTERN, `l` is 0: the
  old picture holds until f passes 1/(1 + SOFT) (about 0.87 at the default SOFT 0.15) and then fades to
  black.
- Panel. 30 HP (152.4 x 128.5 mm). The entry guessed 24 HP before any panel was drawn; its count of 46
  controls (12 knobs, 12 buttons and switches, 22 jacks) holds exactly and needs the width. Eleven columns
  12.7 mm apart, with 3 mm more after the fourth and the eighth, make three zones, each with a title and a
  hairline: VIDEO IN, TRANSITION and KEY LAYER, with OUTPUT along the foot. VIDEO IN: for each of A to D a
  jack with its status light beside it, a HUE knob and a COLOR latch; below a rule, SAT, SAT CV and SHIFT;
  below another, NEXT, its trigger jack, NEXT CV and SHIFT. The COLOR control is a button with a three-color
  light: each click steps Off (dark), Hue (white), Gradient (amber). The SPAN knob and SPAN CV take the empty
  fourth column of the SAT row (SAT, SAT CV, SPAN, SPAN CV), which moved SHIFT to the empty fourth column of the
  NEXT row. Nothing grew; no label got smaller. TRANSITION: MODE (WIPE up, ADD in the middle,
  DISSOLVE down), PATTERN and SOFT along the top; the large FADER knob in the middle with CUT and AUTO,
  each with a trigger jack under it, to its right; FADER CV, ADVANCE and TIME along the foot. KEY LAYER:
  KEY, MATTE and KEY ON; THRESH, SOFT and GATE; THRESH CV, INV and KEY HUE; the FILL switch (KEY up, FLAT
  down); and under a rule BLACK and its CV. OUTPUT: four plated LIVE outputs, the SIG light (lit while
  any of A to D has a picture) and the plated BUS output. The zone titles are `VideoMixerZoneTitle`
  widgets that measure their word when they draw, so the hairline starts a fixed gap after it. No two
  labels touch; the closest pair, PATTERN and SOFT, is about 2 mm apart. That was read off the rendered
  panel (the module-browser picture), not computed from the font's advance widths as the older panels were.
- Gradient test: `testVideoMixerGradient` in `tests/bus_test.cpp` (Off and Hue unchanged in every mode, SPAN 0 black,
  hue and white, and greys 0 to 169 equal to a Colorizer node with the same stops).
- Future controls discussed in the original plan include a BORDER along the wipe's edge and a hue CV
  for each input.
- Lineage. The television studio's vision mixer: a program bus and a preset bus that exchange their
  sources, the transition lever or T-bar, dissolves and pattern wipes, a key bus with a fill and a source
  that cuts it, a downstream keyer after the mix, fade to black as the last stage, and lights that show
  which source is live. The color plan of the early multi-camera video synthesizers: one color role to
  each camera, here one hue knob to each of four pictures. The gradient wipe of editing software.

### Colorizer

Gradient mode maps Rec. 709 luma through hue and value stops at 0, 1/3, 2/3 and 1. It builds a
256-entry table per frame, interpolating hue along the shortest arc with a shared saturation for all
four stops. OFFSET shifts luma before lookup and wraps only values above 1, keeping exact 1 at the
top. BANDS quantizes to the centers of 2–8 equal intervals, with exact 1 in the last band. Hue and
offset CV add 0.1 per volt and wrap. Saturation CV adds 0.1 per volt and clamps. Band CV adds 0.7
switch steps per volt before rounding and clamping. The source alpha passes through.

Full-precision Smooth mode interpolates between adjacent entries. When those entries straddle the
OFFSET wrap, it evaluates that pixel directly on the appropriate side of the seam. The shared Video
Mixer table and the byte and banded Colorizer paths keep their own lookups.

Four-source mode is saved with the module parameters and uses the first four channels of BUS IN
as independent tokens. An open input reads bus 1 when owned by another module. A patched zero
token represents an absent source, so a later lane can work without lane 1. The regular renderer
resolves each source, shares repeated pictures and reports graph cycles. With one connected token,
the node advertises the same delayed-return startup hint as Gradient mode. Bypass clears the owned
output bus and repeats the first input token, or bus 1 if open.

The four-source control set follows the functional description of Dave Jones’s original four-channel
unit. [Jones Colorizer – History of the Design](https://www.videohistoryproject.org/jones-colorizer-history-design)
The digital response uses these rules.

- Convert each source pixel to Rec. 709 luma in 0–1. Discard luma below the source's Clip threshold.
- Set the tint with independent R, G and B controls in 0–1. Saturation interpolates between that
  triplet and its equal-luma grey.
- Scale the tint by `max(0, video level × source luma + pedestal)`, then clamp RGB. Video level
  runs from 0 to 2× and pedestal from −1 to +1.
- Select the whole RGB triplet with greatest resulting Rec. 709 luma. The lowest numbered source
  wins ties. Apply master contrast around 0.5, then add master brightness and clamp. Output alpha is
  opaque.
- The panel has each source's Video Level and Clip, plus master Contrast and Brightness. Its
  right-click sliders expose all channel controls. Each channel CV jack has lanes for level, R, G,
  B, saturation, pedestal and clip in that order, at 0.1 per volt. Contrast and brightness CV use
  the SAT and OFFSET jacks. The BANDS CV jack is idle in Four-source mode.
- Level CV uses the most recent complete field on the fixed 240-line video clock with linear
  interpolation across visible scan time. The knob sets the level until a field is available.
  Only level uses scan-time capture, with other CV sampled at render time from the last published
  parameters. A rack with no free signal-ring slot still renders with the level knob.

### Ramps

- Two grayscale layers use horizontal, vertical, radial or angular coordinates.
  Each has frequency (0.25..16 cycles), wrapping phase and a wave blend from
  ramp through triangle and sine to soft square.
- MIX selects A, the average of A and B, centred A minus B, or A times B.
- X IN and Y IN (input ids 7 and 8) take luma as signed picture coordinates. Each open axis follows the
  raster. Horizontal and vertical use the corresponding axis. Radial and angular use both, with square
  pixel distances from the picture centre. With either input in use, the CPU evaluates the waveform
  at those coordinates. MOD IN still shifts A's phase using the modulation picture at the output pixel.
- BUS (output 0) still uses the original picture loop with both coordinate inputs open. The horizontal and
  vertical axes use `column / width` and `row / height` there. The coordinate path and taps sample the
  centres, half a pixel later.
- A OUT and B OUT (outputs 1 and 2) give the two 0–1 mono waveforms. Each follows its AXIS, FREQ, PHASE
  and WAVE, their CVs, and X IN and Y IN. A OUT also follows MOD IN and AMT. SUM (3) and DIFF (4) give
  A + B (0–2) and A − B (−1–1), with the same underlying controls. All four taps use float planes and
  ignore MIX. The renderer evaluates the wanted taps together from the same settings as BUS.
- Parameters are sampled per frame. The live panel preview requests a 128 × 96 picture from the
  render service, so it resolves MOD IN through the same graph as the output bus. The 4:3 picture
  is centered in the existing panel opening. The preview holds its last good frame through
  interruptions and draws the default ramp in the browser or before the first live frame.
- Speed: the ANGLE coordinate of a pixel depends only on the picture size, so
  the graph renderer keeps it in a table per size (`RampsGeometry`,
  `src/video_engine.hpp`) instead of taking an arctangent per pixel per picture,
  and a layer works out only the two wave shapes it blends. The bytes and the
  float picture are unchanged.

### Bars and Rows

When several output rows share the same scanline, the oscillator draws it once and copies
the row. Picture FM can give each row a different phase. Switching from another pattern can
leave different feedback on each row. In either case the renderer draws every row separately
until a frame without FM or feedback makes the scanlines identical again.

- Video Oscillator PATTERN 6 (VideoPattern 6). Two oscillators, A and B, run against a television scan.
  Each pixel row is one whole scanline (`floor((y + 0.5) * 240 / height)`, 0..239) at the 15734.264 Hz
  line rate of 262.5-line fields (`crt_beam.hpp`); `u = (x + 0.5) / width`. Rendered on the CPU per pixel
  by `renderPair()`.
- RANGE BARS counts cycles per line (`n`); ROWS counts cycles per field (`n / 262.5` per line).
  FREQ reads `0.5 x 2^(knob + 0.4 per volt)` cycles, clamped to 0.25..512; A uses FREQUENCY, B FREQ_B.
- LOCK is a hold, 0 to 1 (a knob and a CV jack per oscillator, `lockA` and `lockB` in `VideoParams`; 10 V
  on the jack is the whole range). Fully up (1) starts every BARS line at phase 0 and runs ROWS on down the
  field (`cpl * (line + u)`). Fully down (0) starts from the phase latched at the top of the field; on BARS
  in an odd field the start is half a line later (interlace), and a free oscillator at a whole number of
  cycles per field holds still. The two ends take exactly the old code paths, so they draw what the old
  two-position switch drew (`testPairLockEnds` holds hashes taken before the change). Saved patches keep
  their ids: an old 0 is fully free, an old 1 fully locked.
- Between the ends `fillLineStarts()` in `renderPair()` models a hold circuit. It keeps the error from the
  locked phase, in cycles, between -0.5 and 0.5. On BARS each line adds the oscillator's drift (cycles per
  line, wrapped) and then keeps only `1 - LOCK^2` of the error, so the oscillator is pulled part of the way
  back at the start of every line. A drift the pull can balance settles to a steady error and the bars stand
  upright; one it cannot balance makes the error jump a cycle now and then, and the bars tear into slanted
  bands and slip. On ROWS the locked phase already runs down the field, so the only error is the field's
  starting phase, kept `1 - LOCK^2` once per field. The square is a first guess for the feel and wants
  tuning by eye in Rack.
- Scan-time inputs. The Video Oscillator claims a signal ring in the constructor and retries about once a second if
  all slots are occupied. It
  pushes one sample per audio sample (`VideoOscSignalChannel` in `video_engine.hpp`): channel 0 IN A (volts
  / 5), 1 IN B (volts / 5), 2 the BEND CV in cycles (0.4 per volt), 3 IN C (volts / 5; it was a spare that was always 0, so an old patch still reads 0 there). `process()` does no
  allocation and takes no lock. IN A and IN B move A's or B's phase by their value in cycles of that
  oscillator (5 V is one cycle); the BEND CV is added to the BEND knob. The renderer reads the field-length
  window with `signalRingReadField(slot, window, kPairLines, false)` and takes each pixel's value at
  its scan time `(line + u) / line rate`. With any IN A/B/C or BEND CV cable connected and a complete field available,
  the renderer selects A, B and C's latched phases and interlace parity from that same field. Otherwise it draws
  with the current latch and omits scan CV. It takes LOCK CV with the other published controls. The BEND knob
  travels in `bend` and the CV stays in the ring.
- `PairClock` runs in double precision once per audio sample in every pattern. It latches all three phases at
  each exact field boundary and retains the last two field latches for the renderer. This covers the samples
  after a boundary when the ring is still completing the previous field's interpolation window.
- WAVE ranges from sine through triangle at 1/3 and ramp at 2/3 to square at 1. Edges soften to the pixel's
  phase footprint, and the wave fades to its midpoint as the footprint rises from 0.3 to 0.5 cycles.
  ROWS uses a vertical footprint of cycles per field divided by the lesser of 240 scanlines and the output height.
- BEND adds `bend x b` cycles to A's phase (b is B's level); BEND CV is 0.4 cycles per volt.
  MIX (A, A+B, A-B, AxB) and SPREAD (hue moves by SPREAD x B's share) give the colour.
- Parameters and inputs were added at the end of the lists (inputs LOCK A CV, LOCK B CV, IN A, IN B, then FM IN
  and the FM AMT parameter), so older patches retain their control values. FM IN is described in "Picture as modulation".
  Tests are in `tests/bus_test.cpp` and `tests/video_osc_module_test.cpp`.

The plain Oscillator picture uses a double-precision running phase and reduces each term by its own period
for rendering. It reads and writes the saved `phase` key. FRAME pulses with this phase in every pattern.
In Oscillator, Bars and Rows, and Snow, FB recirculates the last picture after its brightness, contrast and
saturation adjustments. Each pass applies those controls to the mixture again. Bundled presets specify every
knob and keep the module's current output bus.

#### 2.4.0 additions to the Video Oscillator

All appended at the end of each list, so every saved patch loads unchanged. Params 18 to 22 are FREQ C, WAVE C,
RANGE C, LOCK C, LEVEL C (defaults 3, 0, 0, 1 and 0). Inputs 11 to 16 are V/OCT A, V/OCT B, FREQ C CV, LOCK C CV, IN C and
V/OCT C. Outputs 1 to 3 are SOUND A, SOUND B and SOUND C. The panel went from 20 to 29 HP (147.32 mm). The layout is data
in `src/video_osc_layout.hpp`, which `VideoOscWidget` expands and `scripts/check-video-osc-panel.py` reads: that script
measures every control at its true footprint (black knob 9.6 mm, small knob 7.68, jack 8.03, switch 4.74 x 6.99, output plate
11.8 high) and every label and switch word in Nunito Bold, fails when two boxes come within 0.5 mm or one leaves the panel,
and draws `docs/video-osc-panel-layout.png`. Left block: oscillator rows A, B, C at y = 72, 90, 108, each FREQ at x = 19, WAVE
33.5, RANGE switch 46 (BARS above and ROWS below the lever, so they never reach LOCK), LOCK 59; the column names are written
once, over row A; then BEND and MIX (row A), FB and AMT (row B) and LEVEL (row C) at x = 73.5 and 87. Right block, top to bottom: a table of input jacks in columns A, B, C (x = 117.5, 128.5, 139.5) and rows FREQ, V/OCT, LOCK, IN, named once at the left; under a rule, the other inputs (WAVE A, FB, HUE, BEND, FM IN); and at the bottom, y = 118.5, one block of dark-plate outputs: BUS, then SOUND A, B, C under their columns, with the FRAME light above BUS.

- Snow is PATTERN 7 (`VideoPattern::Snow`). `renderSnow()` gives each pixel a grey from an integer hash of its x, y and
  `VideoParams::snowTick`, which is `PairClock::fieldCount`, the number of field boundaries the scan clock has crossed
  (59.94 a second of audio time). The same tick always draws the same picture, at any size, on any machine. FB mixes the
  last picture in. SAT, BRI and CON apply as always.
- V/OCT adds its volts to the exponent in `pairCycles()` (`0.5 x 2^(knob + 0.4 per volt + volts)`), clamped as before, and
  multiplies the Oscillator pattern's frequency by `2^volts`. It is read only when a cable is in the jack; unpatched, the sum
  is exactly the old one. FREQ CV moves Bars and Rows and all three SOUND outputs by 0.4 octave per volt.
  In the plain Oscillator picture, FREQ A CV adds 0.4 frequency units per volt before V/OCT is applied.
- Oscillator C draws in `renderPair()` only when `levelC` is above 0, and then its line starts, push (IN C, ring channel 3)
  and wave are computed like B's. `level += levelC x (joined - level)`, where `joined` is C for MIX A, `(2 x level + C) / 3`
  for A + B (a mean of three), `level - C / 2` for A - B and `level x C` for A x B, clamped to 0..1. C's hue is
  `2 x SPREAD x levelC x C / (A + B + C)` round the wheel. This includes B in the hue weighting with MIX on A.
  With `levelC` 0 none of this runs and the picture, bytes or floats,
  is unchanged. `PairClock` keeps `phaseC` and `latchedC` the way it keeps A and B.
- Sound (`src/video_osc_audio.hpp`, no Rack types). `process()` takes each oscillator's free-running scan-clock phase, which
  already advances at the oscillator's own frequency (cycles per line x 15 734.26 lines a second; cycles per line is the cycle
  count on BARS and the count / 262.5 on ROWS), and writes `pairWaveValue()` of it at the audio sample, as -5 V to +5 V.
  The wave's two possible jumps, at the end of the cycle and at the middle where a ramp has steepened into a square, are
  found once per WAVE setting and corrected with a two-sample polynomial step (polyBLEP). Just below the ramp setting,
  a fall shorter than two samples gets the step correction averaged over the fall, with the correction tapering out
  as the fall reaches two samples or an eighth of the cycle. SOUND runs at the Bars and Rows rates in every PATTERN. Only connected outputs are computed;
  nothing allocates or locks. Above Nyquist the rule is silence, not folding: the level is 1 while the phase step per sample
  is under 0.4 of a cycle, falls by a smoothstep to 0 at 0.5, and is 0 beyond, so the pitch heard is always the pitch drawn.
  On BARS only cycles up to about 1.5 are audible at 48 kHz (a quarter cycle is 3.9 kHz); on ROWS 0.25 cycles is 15 Hz and
  400 is above 24 kHz. LOCK, BEND, IN A/B/C and FM IN do not touch the sound.
- Tests: `testOscSnow`, `testOscThird` in `tests/bus_test.cpp`; `tests/video_osc_module_test.cpp` runs the real module
  (`make test`) and counts zero crossings of the sound outputs, V/OCT doubling and silence above Nyquist.

### Shapes

- VRU–21 Shapes is a generator (node type `Shapes` = 16, params in `ShapesParams`) with X IN and Y IN at input ids 10 and 11.
  `process()` turns the knobs and CV into `ShapesParams` with `shapes_math::shapesParams()` (no Rack
  types, so the tests call the same function) and publishes them with `videoBusPublishShapes()`. The
  renderer calls `renderShapes()`. The OpenGL path draws into a private context and reads the result back
  into a CPU frame. Display's **Draw Shapes on the graphics card** setting applies to all Shapes instances
  and defaults to on in macOS builds. If OpenGL is unavailable for a draw, Shapes uses the CPU renderer.
  The CPU renderer uses the shared render pool for pixel spans and table samples. Bypass clears the owned
  bus and sets the output token to 0 V.
  Control ranges and CV scales are in the header comment of `src/shapes_math.hpp`.
- A patched X IN or Y IN supplies signed luma as position. An open axis uses its raster pixel centre.
  In centred Shapes units, `wx = 2 * (X - 0.5) * width / height` and `wy = 2 * (0.5 - Y)`.
  The coordinate path runs on the CPU and shades the distance field directly, including positions outside
  the frame. The table and graphics-card path remain available with both jacks open. Edge softness
  assumes one raster pixel, so strong coordinate scaling makes an edge harder or softer.
- The output is a distance picture: `v = clamp(0.5 - d / (2 L), 0, 1)` with `d` the signed distance to the
  edge (negative inside) and pixel value `lround(255 v)`. Mid grey is the edge, brighter is inside. `L`
  is SPREAD (`0.004 x 500^k` half picture heights, never under one pixel). MATTE sets `L` to half a pixel,
  which gives white on black with a one pixel edge. World units: y up, 1.0 is half the picture height.
- `src/shapes_field.hpp` is the kernel (header only, no Rack types). Polygons, stars and rounded shapes are
  exact distances, found by folding the plane into one wedge of the shape. POINT pulls each side's middle in to
  0.38 of the corner radius. A fractional SIDES value blends the distances of the two neighbouring polygons
  linearly, so the edge blends smoothly but is not an exact distance between whole numbers of sides.
  ASPECT other than 1 stretches the shape (ROUND is applied first, then the stretch), and a stretched shape is
  measured against its outline as a polyline, with round corners as chords within about 0.1 px of the curve.
- COPIES places the copies on a ring of radius RING that turns with TURN. REPEAT tiles the whole composition on
  a lattice (a window of at most 7 x 7 cells, plus an early exit deep inside a shape). MELT joins every copy
  and cell with a soft union `d = -k ln(sum exp(-d_i / k))`, `k = 0.28 x MELT` composition units (one
  composition unit is half a cell when REPEAT is on). It does not depend on the order shapes arrive in, so
  the ring stays even and the lattice has no seams. Shapes too far away to matter are skipped.
- SIZE and RING are in cell units when tiled. SPREAD stays in picture units, so the halos of a fine grid
  overlap and the picture rises towards white. Positive X and Y translate right and up in fractions of
  picture width and height. ASPECT preserves area as it stretches the shape in its local axes before TURN.
  SIZE 0 draws a point (a cone of distance). The distance inside a stretched shape has creases at the medial axis.
- A white plateau inside a Shapes picture goes through a Colorizer like any other grey: at OFFSET 0 pure
  white takes the palette's top stop, so the plateau keeps the top colour and the gradient runs unbroken
  from the outside colour to it.
- Cost at 960 x 540 on this machine: a rounded hexagon 0.7 ms; REPEAT 8 with COPIES 8, fractional SIDES,
  ASPECT 2, ROUND and MELT together 1 to 4 ms (about 100 ms without the table). A scene of at least 30000
  pixels that would take more than about 150 ns a pixel the long way is tabulated instead, afresh each frame
  (`buildFieldTable()` in `src/shapes_field.hpp`). With REPEAT on the field is measured over one lattice
  cell; with REPEAT off it is measured over a square around the frame, and the squares wholly outside the
  frame are left alone. Parts that are all black or all white are read back as such, busy parts from a flat
  blend of four corner values or, where that is not close enough, a curved surface through nine stored values
  (a quadratic each way). Either is trusted only after it matches the field at 25 points to within a quarter
  of a grey level; the flat blend is preferred because it is quicker to read back. Only the rest is worked out
  per pixel. The table differs
  from the long way by at most one grey level on every scene tried (`testTableAgainstOldKernel`,
  `testBusyScenesAgainstOldKernel` and `testFrameTableAgainstOldKernel` in `tests/shapes_test.cpp` compare
  several hundred scenes pixel by pixel; the 25-point check is sampled, not proved) and does not depend on the
  thread count. A thin SPREAD (0.12) with MELT at its maximum, and a busy scene with REPEAT off, take about 5
  to 10 ms (30 to 120 ms before the curved surfaces and the frame table). The distance to a stretched shape
  stops its search for the nearest edge sooner than it did (`angleBound2()` in `src/shapes_field.hpp`: a
  lower bound from the shape's largest radius), which gives the same bytes. Scenes that stay under the
  150 ns threshold are never tabulated: REPEAT 3 with COPIES 8 and SPREAD 0.12 on a five-sided shape takes
  about 10 ms at 960 x 540 and 35 ms at 1440 x 1080.

### Slot allocation

- Bus ids, freeze slots, frame ring slots, signal ring slots, Scope Trace slots and external frame ids all come from
  `VideoSlotAllocator<N>`. A slot is held until released and is never shared
  by two live owners. Claim and release happen on the UI or construction
  thread only. The one call the audio thread may make is `tryClaim()`, which
  never waits: it returns 0 at once if every slot is taken or another thread holds the lock.
  Scope Trace retries about once a second when its constructor finds every Scope Trace slot taken.
  It reuses a slot's existing capture storage when one is released.
- Limits: 64 of each type of id or slot.

### Public C interface

`include/vru_bus.h` and `src/vru_bus_api.cpp` expose the bus to other plugins as a versioned table of
C functions behind one exported symbol, `vruBusGetApi` (see `docs/VIDEO-BUS.md`, section 3). Outside
sources use the existing `ExternalFrame` node: `claimSource` takes a bus id and an external frame id,
`publishFrame` copies the pixels into the external frame store (mutex, allocation: not for the audio
thread) and publishes the node once, and the renderer samples it like Syphon In. `readFrame` renders
with one `VideoGraphRenderer` owned by the API, behind a mutex, so API readers have their own
trail and generator state. Nothing in the node table or the renderer changed for existing modules.
Tests: `tests/vru_bus_api_test.cpp` and `tests/vru_bus_dylib_test.cpp` (both run by `make test`).

### Tests

- `make test` builds `build/bus_test` from `tests/bus_test.cpp` plus the engine sources and
  runs it (it needs no Rack SDK), then runs the Syphon round-trip on Apple silicon. The bus
  tests cover the freeze latch, same-type chains, Bus Mixer A/B and Matte, empty B, cycles and
  depth, seqlock consistency, slot allocation past 8, bus id voltage mapping, the signal ring,
  the CRT beam layer, the Deflection Yoke scanline beam, the Scope Trace fallback, trigger and persistence,
  the Scope Trace CV maths, trigger level, sweep generator, RESET wipe, DWELL and BEAM, the signal
  ring retry, the Lorenz attractor, and Scan Processor. The Deflection Yoke checks are ripple counts, one continuous stroke
  per scanline with gaps between lines, edge modes, LINES, turnaround brightness, persistence, zoom
  collapse, coil response and zoom at each scan time. The Deflection Yoke rework (2026-11-09) added
  `testDeflectionYokeMath` (the RATE knob and its Hz mapping, the four waveforms, and every CV scaling in
  `src/deflection_yoke_math.hpp`), `testSignalRingFourthChannel` (the S channel, and that the window the renderer
  reads is aligned to the sample count), `testDeflectionYokeSCoil` (a square lands where the rotation of its
  resting place puts it, in the right direction), `testDeflectionYokeSize` (SIZE scales the normal scan about the
  centre and the coil deflection still adds), `testDeflectionYokeCollapse` (a line and a point keep their light, a
  line keeps its colours), `testDeflectionYokeClampRotation` (no dark corner under the Clamp edge however far the
  raster turns), `testDeflectionYokeLines`, `testDeflectionYokeFieldRate` (a signal at the field rate keeps its phase
  from field to field and creeps at any other rate) and `testDeflectionYokeExtremes` (NaN, infinity and
  out-of-range values draw what the nearest sane value draws, and the worst Wrap frame renders in bounded
  time). The Scan Processor checks are the flat-grey lines,
  the lift under a bright square, bunching, the H WIDTH mirror, ROTATE 90, BLANK, and DEFLECT Y ripples.
  The Scope Trace CV and sweep checks are: the CV functions (0 V adds nothing, the attenuverter scales
  and inverts, every clamp, the hue wrap including a hair below zero, the Z cases); the sweep (the
  no-trigger period of two windows, the ramp steps and last value, holdoff, restart, a zero or NaN
  window); the trigger level (level 0 picks the same start as the original finder on 18 signals, the
  window starts within a sample of the level, a level beyond the signal free-runs, a pixel proof that
  moving the level moves the trace); and the RESET wipe (the trail survives a quiet render, and a new
  `clearSerial` leaves exactly the bare graticule).
  The Scope Trace beam checks (phase 2) are: the Round spot (it adds all its energy, is centred to
  1/32 px, is as wide along x as along y, keeps half its energy half a pixel off the edge, and writes
  nothing outside the row band it is given); the DWELL law (DWELL 0 gives every pixel of path the same
  energy, DWELL d gives a pixel `(mean stroke / its stroke)^d` units to 3 percent, the whole path adds up to
  what the law predicts, the boost stops at 16 times, a stopped beam burns a dot, NaN and Inf samples
  are dropped, a Lissajous four times as fast burns the same energy per pixel of path, and each trace of
  Dual Trace has its own mean); BEAM as a width (the sigma mapping at 480, 1080 and 144 rows and the 8 px
  cap, the measured width of a drawn line, a round spot, energy that does not depend on BEAM, and the
  1080-row frame 2.25 times as wide with the same peak); the calibration of the default brightness (the
  old law and the new law each draw a line, and the mean over 16 sub-pixel positions of its brightest
  pixel is compared at BEAM 0, 0.4 and 1: at BEAM 0.4 a horizontal or vertical line is within 3 percent of
  the old one and a diagonal is 0.81 of it); what an old patch meets at the BEAM it was saved with (the
  new line carries `2.6 / (0.6 + 0.8 x BEAM)` times the old light to 1 percent, is about 0.5, 1.5 and 3 px
  wide against the old 0.35 px, and has its brightest pixel at about 3.9, 1.0 and 0.34 times the old one
  for a horizontal or vertical line); and a triangle that rests on its corners, fed through a real ring
  and rendered at several DWELL and BEAM values. The slot checks cover `signalRingTryAllocate` and
  `VideoSlotAllocator::tryClaim` (with every slot claimed they give 0, and they find a slot as soon as
  one is released) and `testSignalRingSlotReuse`: a released ring comes back like a new one (no old sample
  rate, no old trigger stamps, and frames cut at multiples of S from the new owner's first sample, so a
  test that claims a slot no longer depends on which test held it before). `ScopeTrace::paramsFromJson`
  (DWELL 0 for a patch that has no DWELL) is not covered: the test build has no Rack SDK, so it cannot
  construct the module.
- `testRampsMonotonic` checks both linear axes, radial growth, grayscale output and
  identical-layer subtraction; `testColorizerStops` checks primary stops, exact band
  count, offset and alpha passthrough; `testColorizerTop` checks that white keeps the top
  stop at OFFSET 0, with and without bands, that greys 0 to 254 keep their colours, and that a
  half-turn OFFSET still wraps. Proofs are `ramps_axes.png` and `colorizer_stops.png`.
- Frame ring tests cover ages, capacity, size changes, duplicate counters and clear latching.
  Feedback tests cover accumulation, same-tick reuse, CLEAR, zoom and two renderers at different
  sizes. Inverse-map tests check identity, zoom, rotation, Black and Wrap. `feedback.png` shows
  passes 1, 2, 5 and 12.
- Rotator tests (`testRotator*`) cover byte-identical defaults, exact 90, 180 and whole turns, a pivoted half
  turn, zoom, X/Y, each edge mode, fold symmetry, notch stepping with glide, spin, RESET and the seamless
  10 V saw. Proofs are `rotator_turns.png`, `rotator_edges.png` and `rotator_kaleidoscope.png`.
- `make test` also builds and runs `build/shapes_test` from `tests/shapes_test.cpp`, right after the bus
  test (no Rack SDK; it links the same engine sources). It covers bus publishing, the control map and CV
  scales, the grey picture and MATTE, identical pictures however many threads draw, whole and fractional
  SIDES, ROUND, POINT, SIZE, X, Y, ASPECT and TURN, REPEAT, COPIES and MELT, seams between cells, the culled
  kernel against a brute-force sum, distances against references that share none of its code, smoothness,
  extreme inputs, speed, the presets and registration, and the chain into the Keyer, Wave Shaper and
  Colorizer. Proofs are `shapes_sides.png`, `shapes_fractional_sides.png`, `shapes_round.png`,
  `shapes_point.png`, `shapes_cv.png`, `shapes_placement.png`, `shapes_spread.png`, `shapes_repeat.png`,
  `shapes_copies.png`, `shapes_melt.png`, `shapes_chain.png` and `shapes_presets.png`.
- Video Mixer tests (`testVideoMixer*`). State covers the lever and its flip at the far
  end, CUT, AUTO and the TIME law, NEXT stepping and the NEXT CV bands, ADVANCE and its fallback, pickup
  after a cut, the idle tidy and reset. Ends checks that every pair of inputs passes through untouched at
  fader 0 and 1 in all three modes, out-of-range faders, and absent inputs. Dissolve and add, wipe, colour
  and key each have a test of their own, down to the SOFT and no-PATTERN cases and a missing key or
  matte. The graph test publishes the node through the bus and renders it with real generators behind
  the inputs: which roles are read at which fader position, one bus in two roles, a cycle in any role and
  a second frame size. The reference test runs 600 random settings against an independent reading of the
  maths and requires every pixel within one level. Proofs are `video_mixer_transitions.png`,
  `video_mixer_wipe_patterns.png`, `video_mixer_wipe_oscillator.png`, `video_mixer_color.png` and
  `video_mixer_key.png`.
- Proof PNGs go to `build/bus_test_proofs`, or to the directory given to `make test TEST_PROOF_DIR=`.
  The beam proofs are the grid and a camera-like image at 200 Hz, 1 kHz and 5 kHz, quadrature,
  zoom collapse, and a persistence strip. The Deflection Yoke rework adds `wobble_s_*.png` (the S coil at
  fixed angles and at 60 Hz), `wobble_collapse_*.png`, `wobble_clamp_rot_pos.png` and `_neg.png`, and
  `wobble_extreme_wrap.png`. The Scan Processor proofs are `scan_processor_*.png`: the source, the
  relief from it, a bright shape, Video Oscillator SMPTE bars and an oscillator pattern, ROTATE 90, and a
  DEFLECT Y sine. The Scope Trace proofs include `scope_trigger_level_proof.png` (the same signal at
  two trigger levels), `scope_reset_clears_proof.png` (a trail kept, and a trail wiped by RESET),
  `scope_dwell_proof.png` (a triangle that rests on its corners, at DWELL 0, 0.5 and 1) and
  `scope_beam_width_proof.png` (the same trace at BEAM 0, 0.4 and 1).
- `make bench` builds `build/deflection_yoke_bench` from `tests/deflection_yoke_bench.cpp`. It times one
  Deflection Yoke frame at 448 x 640, 576 x 720 and 600 x 1080, for 200 Hz, 1 kHz and 5 kHz, with X-only
  and X+Y deflection. It uses the module defaults (black edge, PERSIST 0.35, GLOW 0.4) and it times only
  the neutral path (no S rotation, full SIZE), which is the path that ran before the rework. Pass
  `clamp` as the second argument to time the clamp edge. It then builds and runs
  `build/scan_processor_bench` from `tests/scan_processor_bench.cpp`, which times one Scan Processor frame at
  448 x 640 and 576 x 720 for 128, 256, 525 and 1050 lines, with X and Y deflection at 1 kHz. Last it
  builds and runs `build/scope_trace_bench` from `tests/scope_trace_bench.cpp`, which times
  `depositScopeTrace` (the beam stroke alone, before the glow and the tone map) over the longest TIME
  window (100 ms: 4800 samples at 48 kHz, drawn as 2400 points) at BEAM 0, 0.4 (the default) and 1, in
  Oscilloscope, XY and Dual Trace modes, at 640 x 480, 1440 x 1080 and 1920 x 1080, with DWELL at its
  default. 1440 x 1080 is the real worst case: the Display draws at most 1080 lines and Syphon Out
  offers 1440 x 1080. 1920 x 1080 is a stress case beyond it. The signal is a worst case too, a
  full-scale 1 kHz sine on X and a 1.51 kHz sine on Y. The bench prints the median of 15 runs, and a
  last column times a whole `renderBus()` of the same trace so the stroke can be read against the
  frame. It builds at -O2 with the flags in the Makefile; the plugin itself builds at -O3 with
  -funsafe-math-optimizations, so a plugin build can time differently.

  Medians in ms for BEAM 0 / 0.4 / 1 from one `make bench` run on 2026-11-10, with other jobs running
  on the machine (expect a spread of about 10 percent between runs):

  | Size | Mode | Stroke alone | Whole frame |
  |---|---|---|---|
  | 640 x 480 | Oscilloscope | 1.26 / 0.81 / 1.09 | 2.21 / 1.80 / 2.05 |
  | 640 x 480 | XY | 2.64 / 1.66 / 2.19 | 3.68 / 2.66 / 3.22 |
  | 640 x 480 | Dual Trace | 1.37 / 0.90 / 1.23 | 2.40 / 1.95 / 2.23 |
  | 1440 x 1080 | Oscilloscope | 2.07 / 2.81 / 4.43 | 6.93 / 7.80 / 9.30 |
  | 1440 x 1080 | XY | 4.83 / 6.92 / 9.93 | 10.35 / 11.79 / 15.67 |
  | 1440 x 1080 | Dual Trace | 2.27 / 3.06 / 4.86 | 7.34 / 8.04 / 9.85 |
  | 1920 x 1080 | Oscilloscope | 2.19 / 2.83 / 4.51 | 7.96 / 9.36 / 11.11 |
  | 1920 x 1080 | XY | 6.69 / 8.22 / 13.11 | 13.26 / 15.39 / 20.15 |
  | 1920 x 1080 | Dual Trace | 2.31 / 3.09 / 4.91 | 8.99 / 9.80 / 11.49 |

  At the default BEAM no case is over one 60 fps frame (16.7 ms); the slowest is XY at 1920 x 1080 with
  15.4 ms. Over the budget: XY at 1920 x 1080 and BEAM 1 (20.2 ms). XY at 1440 x 1080 and BEAM 1 is
  just under it (15.7 ms). At 480 rows BEAM 0 costs more than BEAM 0.4, because the small spot (sigma
  0.5 px) is stamped every pixel of path and the default spot (sigma 1.5 px) every 3 px, and a stamp
  has a fixed cost. At 1080 rows the cost rises with BEAM, as the splat grows to 19 x 19 pixels at the
  default (sigma 3.4 px) and 35 x 35 at BEAM 1. The stroke runs on one thread (`depositScopeTrace`
  passes the whole height to `depositPath`), unlike the Deflection Yoke and Scan Processor strokes, which split
  rows across threads.

  Cost against the Scope Trace as it was before the beam work (commit 4f7e0f7), each build at its own
  defaults (BEAM 0.4, and DWELL 0.5 in the new one), the same signal, both built at -O2, the median
  over 12 interleaved rounds of the median of 15 runs, with other jobs running on the machine. Old to
  new, in ms:

  | Size | Mode | Stroke | Whole frame |
  |---|---|---|---|
  | 1440 x 1080 | Oscilloscope | 0.89 to 2.74 (x3.1) | 4.46 to 7.58 (x1.7) |
  | 1440 x 1080 | XY | 1.87 to 6.05 (x3.2) | 6.77 to 10.98 (x1.6) |
  | 1440 x 1080 | Dual Trace | 0.97 to 3.00 (x3.1) | 4.50 to 7.52 (x1.7) |
  | 640 x 480 | Oscilloscope | 0.40 to 0.81 (x2.0) | 1.24 to 1.77 (x1.4) |
  | 640 x 480 | XY | 0.80 to 1.64 (x2.0) | 1.80 to 2.61 (x1.4) |
  | 640 x 480 | Dual Trace | 0.46 to 0.91 (x2.0) | 1.29 to 1.82 (x1.4) |

  Neither build is over the 16.7 ms budget at its defaults. A second comparison built both with the
  plugin's own flags (-O3 -funsafe-math-optimizations) and timed XY at 1440 x 1080 and BEAM 0.4 alone,
  over 12 paired rounds. There the gap is wider: the stroke went from 1.71 to 7.37 ms (x4.3) and the
  whole frame from 6.66 to 12.32 ms (x1.85), still under the budget.

  The extra cost is the wider spot: the old
  one was a thin two-tap line stamped every pixel of path, and the new default is a 19 x 19 splat
  every 6.75 px at 1080 rows. A patch saved before DWELL loads DWELL at 0 and costs the same as a
  new one. The splat loop was tried in two other forms that give the same output to the last bit
  (zero-padded weight rows with no scalar tail, and a flat form with every weight stored three
  times). Both timed slower than the plain loop, which the compiler already vectorises (the stroke 9
  to 17 percent and 22 to 38 percent slower), so the plain loop stays. The largest lever left is to
  split the stroke across row bands as the Deflection Yoke does. It should not change the output, because
  each pixel would still take its stamps in the same order, but it changes how the stroke is drawn. It
  has not been made or tried.

## Signal layer

Coordinate Processor, Color Components, Video Arithmetic, Matrix Mixer, Chroma Keyer, Band Separator, Video Filter, Video Logic, Waveform Sampler, Texture Generator, Video Router, the Ramps taps and signed Frame Delay history use planar float signals at the resolution of the render pass. A signal holds one plane for mono or three planes for RGB. A level of 0 means black and 1 means white. Negative values and values above white pass through the signal graph. The store changes NaN to zero and limits values to ±1024 to contain runaway arithmetic. Signal calculations use floats with either setting of “Full precision between modules”.

The renderer has two ways to read a bus.

- `renderNode` returns an ordinary picture. When it reads a signal output, it limits the signal to 0–1, scales to 0–255 and adds opaque alpha. It rounds halves up for a byte picture and preserves fractions for a full-precision picture. Mono fills all three RGB channels. The renderer caches the converted picture for that bus and pass.
- `renderSignal` reads signed planes directly from a signal output. Outside the graph, `renderSignalInPass` draws a signal root and then processes the Frame Delay source queue, as picture roots do. Luma uses Rec. 709 weights. An ordinary picture supplies 0–255 RGB samples that are divided by 255, and stays in its original format. Native reads of an ordinary picture have three planes, including when its RGB channels match. The renderer caches ordinary-to-signal and signal-to-luma conversions. A node resolves its operands before its pixel loop begins, and can use their views together until the end of the pass.

The primary output keeps its usual saved bus id. Each extra output uses a tap bus whose node names its owner and output index. A cable claims a tap id from 64 down through 2, trying again every 256 samples after a failed claim. Unplugging clears the tap. Its id stays reserved until the module is deleted. Only primary ids appear in patch data. The pool has 64 ids total.

The first successful read in a pass keeps the signal owner's controls and resolved operands, including absent inputs.
Ramps shares the owner snapshot between its ordinary BUS picture and the signal taps. Its legacy BUS loop
does not allocate a signal store when the taps are open. The node evaluates all patched outputs and the requested output together. A later request for another output uses those same controls and operand views. A router can retain up to six
operands; on its first evaluation in a pass it resolves the union of the inputs needed by OUT 1
(whether or not OUT 1 is cabled) and by OUT 2 if OUT 2 is wanted or requested, and resolves no
further operands later in the pass. A tap adds no level to the depth limit. A direct connection from any output of a module to its own input uses that input's default. Loops through other modules still count as cycles, including loops through an ordinary module's MOD IN. A released or reallocated owner and a cleared or rerouted tap invalidate their cached reads. The renderer releases each signal output plane and each luma or colour conversion after 120 passes without use.

### Video Logic

Quantise biases luma with THRESH and divides it into eight bands. Bits recombines thresholded
luma from A, B and C as high, middle and low bits. The other stateless modes return 0 or 7
from Boolean operations or signed luma comparison. Stateless modes evaluate at the full render
resolution. Only the inputs used by the selected operation are resolved. An open input is
always low in a threshold test, including at zero threshold.

Every result can be read as three mono bit planes and as a palette picture on BUS. CYCLE
moves the palette index only. Grey is mono. RGB, Spectrum and Custom use three channels.
HUE and SAT adjust those colour palettes. Patch data stores the custom entries as 24 consecutive
RGB bytes. Loading a preset without a `customPalette` key leaves the custom palette untouched;
patch load without that key and Rack Initialize restore the default entries. Rack Initialize and
the RESET input clear the scan state.

Count and Shift use a 320 × 240 cell grid. On output, each pixel takes the nearest cell. When both
A and B resolve absent, `VideoLogic::process()` accumulates the open-input state once per video
field—FRAME step count and phase, and for PIXEL and LINE with CARRY on, the start-of-scan register
and divider phase—applying DIVIDE (including DIVIDE CV) at the moment each field is accumulated and
publishing the result in the bus node. Renderers hold no history of their own for input-free
patterns, so every render size opened at any time shows cell-for-cell identical output regardless of
render cadence or DIVIDE changes. With A or B patched, each render size keeps its own 320 × 240 grid
keyed to the bus incarnation, sampling A and B at the grid's cell centres with bilinear
interpolation before thresholding, so wired cells can differ by size. A preview cannot supply
another renderer's grid. When the loop includes Frame Delay, all sizes share
its history, with the largest writer supplying each tick.

PIXEL scans left to right and top to bottom. LINE scans down 320 independent columns.
Without CARRY their paths start from the initial register each time. With CARRY they retain
the end of the previous completed scan. With a picture on A or B, these two clocks complete one scan
on the next read after missed fields. FRAME carries the whole grid and uses the elapsed field count
and divider phase to catch up, applying the newest input samples to all elapsed steps; lowering
DIVIDE completes at most the in-progress cycle on the next field rather than firing a backlog burst,
matching PIXEL and LINE. No past input pictures are synthesized. A repeat read in the same field
uses the current grid. Reset starts a new epoch immediately. A render size drops its wired state
after 120 idle passes, on destruction, or when the renderer detects a retired bus incarnation. An
expired grid starts cold, with FRAME counting elapsed fields from the latest reset or operation,
clock or carry change using current inputs. Bypass passes A, blanks bit taps, pauses the field
counter and input-free accumulators (so un-bypassing does not jump), and keeps the RESET Schmitt
trigger state in step without acting on edges while bypassed. A sample-rate change rebases the clock
without advancing the field counter or accumulators.

### Waveform Sampler

The audio callback records into four bounded snapshot buffers per active sampler and publishes
only full captures. Until the first complete capture, BUS and CONTOUR are zero. A replacement
capture or a sample-rate change leaves the earlier complete capture visible until the replacement
fills. Hold discards a partial capture. A renderer copies the snapshot once per pass before
resolving X IN and Y IN so BUS and CONTOUR agree, falling back to the newest complete capture of the
same owner if the exact capture id has already been overwritten in the four-buffer bank, and keeping
the copy for subsequent renders. A failed read leaves a previously cached capture intact and returns
Contended only when nothing has been cached for that owner.

BUS carries signed samples with gain and offset. CONTOUR uses the same waveform as Fill,
Line or Signed distance. Across and Down can share a one-dimensional profile when both
coordinate inputs are open. X and Y inputs supply signed coordinates or default to pixel
centres. The held waveform is runtime state. Loading a preset preserves the held capture; patch load
and Rack Initialize clear it. Patch data saves the primary bus id and Rack saves the controls.

### Coordinate Processor

X runs left to right and Y runs top to bottom. Both use the picture scale. The open inputs generate the pixel-centre positions `(column + 0.5) / width` and `(row + 0.5) / height`. A patched input supplies its luma. The two axes are centred at 0.5. Ramps' ordinary BUS picture uses `column / width` or `row / height` for its linear ramps, half a pixel before those centres. Ramps' coordinate path and signal taps use pixel centres, as does Shapes.

The picture is mirrored, scaled, rotated and then moved. MIRROR X copies the right half onto the left. MIRROR Y copies the bottom half onto the top. SCALE 2 doubles the picture along its axis. A negative scale flips it. Positive ROTATE turns counter-clockwise like Rotator's ANGLE, and 10 V at ROTATE CV adds a full turn. The knob plus CV wraps when CV is applied. Positive OFFSET X moves the picture right and positive OFFSET Y moves it down, matching Rotator.

The coordinates run the picture transform backwards. Subtract offsets `(ox, oy)`, centre the result at 0.5 and multiply its X component by `width / height`. Rotate that pair as `(cos(t) * x - sin(t) * y, sin(t) * x + cos(t) * y)` with `t` in radians. Divide X by the aspect ratio again. Divide each centred axis by its signed scale, with magnitude at least 0.001, and add 0.5. Finally, on each mirrored axis, use `0.5 + abs(v - 0.5)`. Coordinates outside the frame remain available as signed signals.

### Video Arithmetic

MODE selects Add, Subtract, Multiply, Difference, Minimum or Maximum. Absent A supplies zero. Absent B supplies one for Multiply and zero for the other modes. GAIN multiplies the result and can itself be multiplied by the GAIN IN picture. Absent GAIN IN supplies one. OFFSET adds a signed value. RECTIFY passes the value through in Off, keeps the positive half in Half and takes the absolute value in Full. GAMMA raises the magnitude to its exponent and keeps the resulting sign. A gamma of one leaves the value alone. Mono operands broadcast to all three channels when any operand is RGB.

The CV jacks sample the control value for each published frame snapshot. Five volts adds one knob unit on the continuous controls apart from ROTATE. MODE CV moves one setting per volt, and the MODE readout shows the resulting setting. Bypass passes the corresponding patched X and Y inputs through on Coordinate Processor and A on Video Arithmetic. Open bypass inputs send 0 V.

Display, Video Probe, Syphon Out and the public bus API read ordinary pictures from these outputs.
Frame Delay preserves signed levels unless the history exceeds its float budget. Freeze Frame and Feedback
remain picture effects and store clipped pictures with their existing byte or float rules. Signal processing
runs per rendered frame.

Demo 17 combines the coordinate fields from a ramp and a shape with Video Arithmetic. Demo 18 uses a
radial Ramps signal to steer Shapes and sends the difference of two coordinate-driven waves through a
signed delay loop. Full rectification after the delay makes values below black visible.

### Color Components

SOURCE selects one Native picture, three RGB levels, or luma with two colour differences. A colour
picture on a level input contributes Rec. 709 luma. Open level inputs supply zero and open difference
inputs supply neutral chroma. BUS is RGB in all three modes. The six component taps are mono.

Signed chroma uses `Cb = (B − Y) / 1.8556` and `Cr = (R − Y) / 1.5748`. Joining adds the
scaled differences back to Y for blue and red and solves for green from the luma weights. Neutral
grey is exact. The RGB safety rail is applied before describing a railed reconstruction at the taps.
For an aspect ratio A, Axes uses `k = 0.5 × min(1, A)` and publishes
`(0.5 + k × Cb / A, 0.5 + k × Cr)`. A positive quarter turn through Coordinate Processor changes the
decoded pair to `(−Cr, Cb)`. Use Signed for delays because their cold value is zero.

For RGB (0.4, 0.4, 0.4), Y is 0.4 and Signed chroma is (0, 0). Pure blue has Y 0.0722 and
Cb 0.5. Signed RGB (−0.5, 0.25, 1.5) has Y 0.1808 and differences about (0.711, −0.432).
Clipping that last example in a Display changes its apparent brightness. The signed join keeps the
original luma. Demo 19 delays the two colour differences and also rotates them on a separate path.

### Matrix Mixer

Each output row calculates `((a × A + b × B) + c × C) + offset` per channel. A mono input
broadcasts when any input is RGB. The matrix starts at identity. Gains and offsets run from −2 to 2,
and 5 V adds one unit. An open input is zero. Every patched input still participates in graph
resolution when its weight is zero. Three dark, middle and light pictures can be added with
row weights (1, 1, 1). Bypass routes A, B and C to their corresponding outputs.

### Chroma Keyer

Red, Green and Blue require a single dominant channel. Hue measures the shortest distance around
the hue circle. The key decision uses RGB limited to 0–1. MIN SAT rejects weak colour, and the
neutral test rejects greys even with MIN SAT at zero. TOLERANCE defines full selection and SOFT
extends it with a linear falloff. INVERT complements the selection. White on MATTE replaces FRONT
with BACK, and the composite uses the original signed RGB. With no FRONT, a present BACK passes
through with a white matte. When both are open, BUS and MATTE are black. Bypass sends FRONT to BUS.
Demo 21 compares colour selection with a luma key on an equal-brightness foreground.

### Band Separator

LOW and HIGH sort after CV. With zero softness, a value on a boundary belongs to the higher band.
With softness, the low and high transitions produce weights `1 − low`, `low − high` and `high`.
Picture mode multiplies each weight by every source channel, so adding the three outputs at the same
instant reconstructs the source up to float rounding. Mask mode returns mono weights. Open BUS IN
sends zero on every output. Bypass sends the input to MIDDLE only. Demo 20 delays the three bands
separately, where gaps and overlaps between the times become visible.

### Video Filter

FINE and BROAD give reaches of `0.12 × knob² × picture width` pixels and sort after CV. DIRECTION works
across, down or both ways. Each blur runs two fractional running-sum boxes with repeated borders in
each selected direction. Both blurs start from BUS IN. LOW is the broader blur, BAND is the finer blur
minus LOW, and HIGH is the original minus the finer blur. Equal reaches give exact zero on BAND.
EDGE is the slope of the finer blur, normalised to a black-to-white step and measured in the colour
channel with the strongest edge. It is mono. An open input gives mono black on all taps.

One Matrix Mixer row at gains 1, 1 and 1 adds LOW, BAND and HIGH back exactly for a byte picture;
for a float picture or signed signal source the sum matches within float error, which at a Display
can occasionally differ by one byte level; layers that reach the ±1024 safety limit no longer add
back. Ordinary colour modules cut off levels below black on BAND and HIGH. Bypass
passes BUS IN through LOW only. The renderer borrows up to three mono scratch planes after the operand
has finished, shares them between filters at that size, and frees them after 120 passes without use.
Across work starts each sum at the left edge. Down work starts at the top and runs both passes in
each 64-column strip. Demo 24 delays LOW while keeping BAND and HIGH live.

### Texture Generator

WIDTH and HEIGHT set grain size in picture heights, from one line of a 1080-line frame to four
picture heights. Each size samples the same seeded lattice at its own pixel centres. A small preview
can miss grains finer than a pixel. SOFT blends neighbouring cells in space and time always blends
neighbouring slices. The weights preserve variance as the blend changes. A and B are independent
mono signals. BUS is grey at COLOR zero. At full COLOR, red equals A, green equals B and blue is a
third noise. OFFSET zero gives a signed texture for moving coordinates.

The audio callback advances time and drift in unsigned 32.32 position counters at the 59.94 Hz
video field boundary. The renderer samples the published counters and keeps no motion state.
RATE zero holds time and RATE full advances four slices per field. Positive drift moves right and
down. Drift is measured in grains, so changing the grain size zooms around the centre. Initialization,
load and the RESET trigger start the counters over. A bypassed generator clears its outputs. On
return it advances by the fields that elapsed during bypass. Only the seed and other parameters
are saved with the primary bus id.

Two sizes in one live service tick can straddle a field boundary and show adjacent texture positions.
The service reads each size separately. Offline audio processing pauses for the render tick, so both
sizes use the same counters. UI and thread modes produce the same result with a fixed snapshot.
Demo 22 adds the signed A and B textures to raster coordinates.

### Video Router

Each output chooses a FROM source independently. FROM CV rounds and wraps at one source per volt.
In Switch with CONTROL open or empty, only FROM is drawn. When CONTROL has a picture, its luma
divides the range into as many bands as there are patched sources, starting at FROM and wrapping.
SOFT blends over a fraction of one band. A nonzero source token with no current picture keeps its
place as black. CONTROL 2 is independent of CONTROL 1.

In Stack, FROM is on top. A layer covers what is below according to its own Rec. 709 luma above KEY.
SOFT gives the width of that rise. The last patched source is solid and CONTROL is unused. Colour
channel counts are set per output by its sources. A source shared between outputs is resolved once
per pass. Bypass forwards the two FROM knob selections.

A source with memory stops advancing while neither output uses it. OUT 1's selected source (and
its CONTROL picture in Switch) is drawn even with no cable on OUT 1. A loop or over-deep chain on
a source used by either output blanks both outputs. Put a Frame Delay in a loop. Demo 23 uses one
texture as CONTROL for two arrangements and moves the second FROM with an LFO.

## Picture as modulation

A picture can modulate a control inside another module's frame. A module takes a second video bus, and the
brightness of that picture, at each pixel, offsets one of the module's controls at that pixel. One oscillator's
picture can then bend another's. The modules that take one are the Video Oscillator (FM IN), Ramps, Keyer and
Color Lab (MOD IN). Each has one bus input and one amount control (-1 to 1, 0 at the centre, default 0), both
added at the end of their enums, so old patches load unchanged.

### The helper

`VideoGraphRenderer::renderModulation(ownBusId, modBusId, amount, width, height, depth, slot, luma)` in
`src/video_graph_renderer.cpp`. It does three things.

- It draws the modulation bus through `renderNode()`, at the receiving module's size and one level below it. So the
  picture goes through the usual shared taps (it is drawn once per pass however many inputs read it), counts in the
  16 level limit and is caught by the cycle check. A generator is no longer always a leaf: a generator with a
  modulation bus has that bus below it in the walk.
- It reads the brightness of every pixel (Rec. 709 weights, the Keyer's) into one shared float buffer, 0 to 1.
  A byte picture gives `value / 255`. A float picture (with "Full precision between modules" on) is read
  unrounded.
- It leaves `luma` null, and the module's existing code runs untouched, when there is no modulation: no bus (0), the
  module's own bus, an amount of zero, a bus with no picture, or a picture of the wrong size. A loop is the only
  error (`Status::Cycle`). The modules publish a modulation bus only when its bus is active and not their own.

The buffer is shared by all nodes. It is filled after the nested draw has finished and used before the node
returns, so nothing writes it in between.

### The controls

| Module | Control the picture offsets | Offset at a pixel, `luma` in 0 to 1 |
| --- | --- | --- |
| Video Oscillator, Bars and Rows, A on BARS | oscillator A's rate along each line | rate x `1 + amount x 1.5 x (luma - 0.5)`, summed along the line |
| Video Oscillator, Bars and Rows, A on ROWS | the same, down each column | the same sum, one pixel row at a time, per column |
| Video Oscillator, Oscillator pattern | the carrier's phase | `amount x 4 x (luma - 0.5)` half cycles, up to one carrier cycle either way |
| Video Oscillator, test cards | nothing | ignored |
| Ramps | layer A's phase | `amount x 2 x (luma - 0.5)` cycles |
| Keyer | THRESH | `amount x 2 x (luma - 0.5)`, the threshold kept between 0 and 1 |
| Color Lab | HUE | `amount x (luma - 0.5)` turns |

Video Oscillator FM is true frequency modulation. In `renderPair()` the phase of A on a line is the running sum
of its own cycles per pixel times `1 + amount x k x (luma - 0.5)`, with `k = kPairFmDepth = 1.5`, added to the
phase it already had. At full amount and a full range picture the rate runs from 0.25 (black) to 1.75 (white)
times A's own. Bright parts bunch the bars together and dark parts spread them (a negative amount does the
reverse). On ROWS the sum runs down each column, one pixel row at a time, with the line's step
`cplA x 240 / height`. With a left to right ramp on FM IN and A on bars, the bars of a line follow the chirp
exactly: the number of bars in a third of the line is `cycles x (1/3 -/+ amount x 1.5 / 9)`, which makes the
right third three times the left at full amount.

### Limits

- No time finer than a frame. The picture is drawn once per frame, so it offsets a control from pixel to pixel
  within the frame, and from frame to frame, but never within a scan line's time.
- A loop of modulations needs a Frame Delay and arrives one tick late. Oscillator 1 into oscillator 2's FM IN and
  oscillator 2 into oscillator 1's FM IN is a cycle, as any loop is. Put a Frame Delay in one leg and it
  renders; the delayed leg shows the picture from FRAMES ticks ago.
- The modulating picture is drawn at the receiving module's size, not its own. Pictures whose look depends on
  size (the Scope Trace beam, for one) are drawn at that size.
- It is 8-bit unless "Full precision between modules" is on. In bytes the brightness has 256 levels and a picture
  made by an earlier node is cut to a byte there. With the setting on, a smooth float ramp gives a smooth bend.
  `tests/picture_mod_test.cpp` measures this: with a ramp going from 0 to 12.5 percent brightness, the bars are
  0.005 px from the exact bend with a float ramp and 3.6 px with a byte ramp; on a float picture the same ramp
  rounded to 1/255 steps sits 0.046 px from the exact bend and the unrounded ramp 0.002 px.
- The Video Oscillator's panel preview resolves FM IN through the same bus graph as the main picture.

### Tests

`tests/picture_mod_test.cpp`, in `make test`. The pictures of the four modules with nothing patched are pinned by
hash, in both precision modes, from the code as it was before the change. Then: amount zero with a cable, a cable to a
bus with no picture and the module's own bus draw exactly the old picture; a picture of exactly 0.5 is no
modulation (engine level, bytes and floats, all three patterns); the bar crossings on a line match the
running-sum formula to 0.035 px (amount +1 and -1), with the bar counts in the left and right thirds; rows bunch
towards the bright end; a second oscillator's picture bends the bars and the bend repeats with its period; loops
are cycles for all four modules and a Frame Delay in one leg renders and changes every tick; a modulation bus
that feeds other nodes is drawn once (`busRenderCount`, and through the render service); a modulation chain
counts in the depth limit; the measured offsets of Ramps, Keyer and Color Lab; full precision.

## Precision

Full precision between modules is a plugin-wide setting, off by default. It is the Display right-click item
"Full precision between modules", stored in Rack's settings as `fullPrecision` (`src/plugin.cpp`, next to
`keepRunningHidden`). `RenderService::setFullPrecision()` holds it; each renderer reads it once, at `beginPass()`,
so a pass is never half one and half the other, and it may be flipped at any time, render thread included.
`vru-render-patch --precision` turns it on.

Frame formats. A picture between nodes is a `VideoFrame` (`src/video_frame.hpp`), a `std::vector<unsigned char>`
(RGBA, 8 bits) with a float plane beside it. `VideoFrame::format` says which plane holds the picture: `U8`, the
bytes, as every frame was before; or `F32`, four floats a pixel in 0..255 units, so an integer level is exact and a
conversion is a cast. A frame is never both: in `F32` format the byte vector is empty. Frames are pooled (the
renderer's bus frames and processor buffers keep their capacity), so a float frame is not allocated per picture.
Each frame carries its own format, so pools need no key and a flip never makes a node read the wrong plane.

Store rules. Each node's maths is float. A converted node ends with `dst.put(i, value)` where the destination is
chosen once, outside the pixel loop (`withSource`, `withDest` in `video_frame.hpp`). Into a byte frame the value is
stored by the node's own old rule, unchanged: truncate (Color Lab, Keyer, Bus Mixer, Wave Shaper, Freeze Frame, the
oscillator generator), round half up (Video Mixer) or `lround` (Ramps, Shapes). Neutral Color Lab uses source RGB
levels directly, including for integer hue turns and full-MIX channel permutations. This avoids the HSV conversion
and intermediate byte cut. Partial MIX still truncates on byte output. Color Lab writes opaque alpha. Into a float frame each value is stored
clamped to 0..255 and not rounded. With the setting off, ordinary video frames use bytes. The pinned hashes in `tests/bus_test.cpp`, `tests/vru_bus_api_golden_test.cpp`,
`tests/frame_delay_test.cpp`, `tests/vru_bus_api_service_test.cpp` and `tests/feedback_fade_test.cpp`, and the
rendered PNGs of every patch in `patches/`, are the gate for that. Values are still clamped to 0..1 inside each node.

Where a picture is rounded. A float picture becomes 8-bit, by round half up, only where it leaves the graph: once
per root in `renderBusInPass()` (straight into the service's pooled byte buffer, so every consumer of that root
shares it), and in `renderBus()`. Everything the service hands out (Display, Syphon Out, Video Probe, SHOT, REC) and
`readCopy()` for the public API is therefore still a byte frame, and `include/` did not change. A node that has not
been converted is given bytes: the renderer rounds a float source (`ensureU8()`) before it calls the node.

The float plane of a service picture. The public float read (`readFrameF32`, `include/vru_bus.h`) can carry the
picture before it was rounded. `renderBusInPass()` takes a flag, `keepFloatPlane`: with the setting on and a float root
picture, it rounds to bytes as always and also copies the float plane to `VideoFrame::precise` in the service's
slot. The bytes are the same either way, so Display, Syphon Out, Video Probe, the 8-bit API read, PNG and REC
receive exactly the rounded picture. The service sets the flag only for a bus and size that a float read has asked for
in the last `RenderService::kFloatKeepTicks` (120) ticks, with the setting on; every other render makes no plane, adds
no memory and no work. The rule, in full, is in `src/render_service.hpp` ("The float plane"). A float read with no plane
on its picture is `byte / 255`. The first float read after a cold start is full precision only when it is the read that
renders the picture (UI-driven mode, nothing drew that bus and size earlier in the tick); a read that joins an earlier
picture, or any first read in thread mode, is byte-derived, and the next tick's is full precision. When the asks lapse,
the planes of a size's free pool buffers are freed at that size's next render. `tests/vru_bus_api_precision_test.cpp`
checks it in both service modes (Ramps into Color Lab 0.25 and Color Lab 2.0: the byte read has 128 distinct levels with the
setting on and 63 with it off, the float read about 2048); `floatPlaneStress` in `tests/vru_bus_api_service_test.cpp`
runs float reads at full precision under ThreadSanitizer in both modes.

Converted (float in, float out when the setting is on): Color Lab (no byte cut between its HSV step and its contrast
step), Colorizer (the gradient is read at the exact luma, the two nearest table entries blended; with BANDS it is still
a lookup of the nearest entry), Wave Shaper, Keyer, Bus Mixer, Video Mixer (Gradient colour reads the table the same
way), Freeze Frame, Frame Delay, Ramps, Shapes, the Video Oscillator and Bars and Rows patterns, and, since stage 4,
Rotator, Feedback, Deflection Yoke, Line Field, Focus and the output of the beam layer. The Video Oscillator's own
feedback reads its last float picture. The Video Oscillator test patterns, which are exact bytes, stay bytes.

Stage 4 details. Each of these keeps its geometry and filters exactly; only the element type of the samples and of the
output changes, and with the setting off the code path is the old one.
- Rotator samples its source with the bilinear weights it always used, not rounded, and writes floats (the wrap seam
  blend too).
- Feedback reads a float source, mixes in float and writes a float picture. History rule: with the plugin setting on,
  the history is a float-only entry in the frame ring (16 bytes a pixel, no byte plane) for that render, whatever the
  module option "Fade trails fully to black" says, and a trail always reaches black (levels under 1/1024 of a level are
  stored as 0, as the option already did). With the plugin setting off, the module option keeps its meaning: off, the
  8-bit history; on, the byte plane with a float plane beside it. A ring entry written by one setting and read by the
  other is converted at the read (floats rounded half up, or bytes widened), so flipping the setting is safe.
- Deflection Yoke and Line Field read a float picture (the Yoke sums the rows of each scanline band in float; the Line
  Field's line colours and blends are not cut to bytes, so an overlapped pixel has no accumulated truncation).
- Focus is already float inside (`focus_filter.hpp`); with the setting on it reads a float input and skips the final cut
  to a byte.
- The beam layer's output: `crt::toneMapF` evaluates the tone curve (the same table, interpolated) into a float picture
  with no rounding. Scope Trace, Deflection Yoke and Scan Processor use it, and the Scope Trace graticule blends into
  the float picture. `crt::EnergyField` was always float. Scan Processor's two inputs (the picture and LIFT IN) are
  read through the frame helpers (`withSource`): with the setting on a float picture reaches the node as it is and the
  lift is read unrounded, so a smooth float ramp on LIFT IN lifts the lines smoothly; with the setting off the node is
  given bytes (`ensureU8`) exactly as before. `tests/precision_test.cpp`, "(f3)": a Ramps picture dimmed to 0.25 on LIFT IN
  (64 levels as bytes, LUMA GAIN 1, 960 rows, 3.8 px per level) gives a line whose height along the columns strays from a
  straight line by 0.80 px rms with the setting off and 0.12 px with it on; the largest step between samples two columns
  apart is 2.30 px off and 1.00 px on (the slope alone is 0.75 px). The setting-on picture is pinned (built with
  `-ffp-contract=off`).
- Freeze Frame's store holds a float picture as float32 (`FreezeFrameData::rgbaF`, 16 bytes a pixel, 23.7 MiB at
  1440 x 1080); a byte picture is held as bytes. A slot holds one or the other.
- Frame Delay caps its retained float history at 256 MiB per module, including planar signed history at
  four bytes per value. At a steady size, a full ring of
  `frames + 1` must fit. When size or FRAMES changes, existing float pictures and the last picture served
  also count toward the cap after accounting for the entry being replaced. A picture that would exceed the
  cap is rounded to bytes. The FRAMES tooltip and context menu report when the latest winning store rounded
  a float picture for this reason. At 1440 x 1080, FRAMES 9 fits. At 640 x 480, FRAMES 30 fits (152 MiB).
- Not converted: external frames (Video Player, Syphon In are bytes by origin; nothing to gain), and Video Probe, whose input is the service's rounded 320 x 240 picture and whose tables are integer sums;
  its outputs are CV volts averaged over a region, so the one-level step does not show.

What to expect. One converted node fed a byte picture is within 1 level of the byte path (2 for Color Lab, which cut
the colour to a byte twice; 2 for Scope Trace, where graticule lines cross; 3 for Line Field, whose overlapping line
blends each cut a level in bytes; 0 for Rotator, Focus, Deflection Yoke and Scan Processor on a single node, because
they round once either way); a chain is within the sum of its nodes. Anything with a hard threshold (posterize,
quantize, bands, solarize) can differ by a whole step at the pixels that sit on the threshold. `tests/precision_test.cpp`
measures all of this, pins six ON-mode pictures (built with `-ffp-contract=off` so the pins do not depend on fused
multiply-adds), and tests the loops: a Video Mixer ADD, Frame Delay and Rotator loop left to decay stays within 1 level
of 0.8^n with the setting on and sticks at a grey with it off; Feedback reaches black at gains 0.95, 0.98 and 0.99;
Scope Trace through a gain of 0.25 and then 2.0 keeps twice the levels. Peak memory for a ten node chain is about four
times higher with the setting on (27 to 103 MiB at 640 x 480, 127 to 513 MiB at 1440 x 1080). A 30 frame Frame Delay
(`precision_bench memdelay`) peaks at 48 MiB off and 184 MiB on at 640 x 480 (float store, 152 MiB of it), and at 234 MiB
off and 311 MiB on at 1440 x 1080 (over the budget, so it stores bytes; unguarded it would hold 747 MB of floats). A 9
frame delay at 1440 x 1080 stores floats and peaks at 424 MiB. `make precision-bench` times the chain and
`build/precision_bench mem|memdelay` measures peak memory.

## CRT beam layer

Code: `src/crt_beam.{hpp,cpp}`. The beam layer is the shared CRT physics. Scope Trace, the
Deflection Yoke and Scan Processor use it.
A module publishes a node that carries its parameters, and the renderer does the beam work.

### Model

- **Energy field.** `crt::EnergyField` holds linear RGB energy as float, one value per channel
  per pixel. It is additive. Each beam node on a bus owns one field in each renderer, that is, one
  per picture size in the render service, so consumers of the same size share a trail.
- **Path deposit.** `crt::depositPath(field, spot, x0, y0, x1, y1, rgb, energy, rowLo, rowHi)`
  spreads a path's total energy evenly along its length, one sample per pixel of travel (a Round
  spot of sigma s samples every `max(1, 2 s)` pixels, which still overlaps into a smooth line). The
  caller chooses `energy`, so the caller chooses the brightness law. The Deflection Yoke and Scan Processor
  give every scanline the same energy: a fast stroke covers more pixels, so each pixel gets less,
  and a slow stroke, or one that folds back, gets more. Intensity per screen area is then
  proportional to 1 / speed. Scope Trace gives each segment energy in proportion to its length,
  scaled by the DWELL law (see Scope Trace below), so its trace is even by default and brightens where
  the beam lingers as DWELL goes up. A zero-length path splats once, so a stopped beam burns a
  dot. Strokes that overlap add. `rowLo` and `rowHi` limit writes to a band of rows, so threads
  split a field by rows with no shared writes.
- **Spot.** `crt::BeamSpot(sigmaPx, shape)` has two shapes. Both have normalised weights, so a
  deposit always adds its full energy.
  - `Shape::Row` (the default, used by the Deflection Yoke and Scan Processor) is a Gaussian across the
    stroke (in rows) and linear along it (two columns). It suits near-horizontal scanlines, and it
    leaves a vertical stroke the same width whatever sigma is.
  - `Shape::Round` (used by Scope Trace, which asks for it; the default shape is `Row`) is the same
    Gaussian along both axes, a separable kernel of radius `ceil(2.5 sigma)`, clamped to 1..20 pixels
    (up to 41 taps). A stroke is as wide going up or along a diagonal as going across.
  - A sigma of 0 gives a plain bilinear splat in either shape.
- **Persistence.** `EnergyField::decay(retain)` multiplies the field by `retain` once per render.
  The renderer then deposits the new strokes on top.
- **Glow.** `crt::Glow::compute(energy, amount)` averages the field into a 4x downsample, runs two
  box-blur passes of radius 2 on each axis (a triangular kernel, so a halo has no hard outer edge),
  and reads the result back bilinearly between cell centres, so the glow shows no 4-pixel grid.
  Scope Trace BLOOM, Deflection Yoke GLOW and Scan Processor all use it.
- **Tone map.** `crt::toneMap(energy, glow, k, rgba)` writes `1 - exp(-k (E + G))` as RGBA8 with
  alpha 255. It uses a lookup table, so it costs one lookup per channel.
- **Coil.** `crt::CoilFilter` is a one-pole lowpass (`y += a (x - y)`), with
  `a = 1 - exp(-2 pi fc / fs)`. It models yoke inductance: high tones deflect less. Each channel
  needs its own instance.

### Scan timing (NTSC-like)

- Line rate is fixed at `crt::kLineRateHz` = 15,734.264 Hz.
- A field is the visible lines (LINES) plus `crt::kBlankingLines` = 22.5 lines of vertical blanking
  (flyback). The beam is off during the flyback. With 240 lines a field is 262.5 lines, which is
  59.94 Hz. Other counts follow the line rate: 120 lines gives 110.4 Hz, and 600 lines gives 25.3 Hz.
  The field rate follows LINES. The line rate does not change.
- Timing does not depend on the render height. Scanline k starts at `(k + x / W) * line time`
  within the field, for source column x. The signal ring is read one field long, so its window
  is the field the scan runs on.
- The Deflection Yoke RATE knobs reach 20 kHz (they reached 8 kHz before 2026-11-09). A tone at half the
  line rate (7,867 Hz) sets up a stationary pattern on alternate lines, as on a real set, and a tone at
  the full line rate (15,734 Hz) puts one cycle on every scanline. The ring holds the module's samples,
  so a 48 kHz session has about 6.1 samples per cycle at half the line rate and about 3.05 at the line
  rate (2.8 at 44.1 kHz, double that at 96 kHz); at the line rate part of the picture is a sampling beat,
  about 20 lines long.
- `crt::fieldSeconds(lines)` and `crt::lineSeconds()` give these periods.

### Renderer pattern

A beam node follows the same steps each render:

1. Resize its field if the render size changed, and clear it.
2. Decay the field by the persistence factor.
3. Deposit the strokes. Split the work across threads by row bands.
4. `Glow::compute` on the field, then `toneMap` into the output frame.
5. Keep the composed frame, so a node reached twice in one pass shows the same frame.

Scope Trace and the Deflection Yoke both run this pattern. Their state is `VideoGraphRenderer::beam`,
indexed by bus id.

`Glow::compute` only averages the energy into cells and blurs them. The glow of a picture row is worked out by
`toneMap` as it goes (`Glow::row`), into a row buffer of the thread's own, so no picture-sized glow field is written
and read back. The cell sums are added in a fixed order whatever the compiler flags (`VRU_FP_KEEP_ORDER` in
`src/crt_beam.cpp`): the plugin is built with `-funsafe-math-optimizations`, which otherwise lets the compiler
reorder a run of float additions and move a pixel by one level.

## Scan-time signal model

This section describes the model after the stage 2 pass. Code:
`src/signal_ring.{hpp,cpp}`, `src/scope_timebase.hpp`, `src/expo_hz.hpp`,
`src/hz_param.hpp`, `src/lorenz.hpp`, and the Deflection Yoke and Scope Trace renderer
paths in `src/video_graph_renderer.cpp`.

### Why

A renderer that reads a control once per redraw (about 60 Hz) cannot respond to
audio-rate signals. A raster is drawn over time, so a real raster display puts each
scanline, and each point on it, where the deflection is at the moment that point
is scanned. Modules that need this publish a signal ring, and the renderer reads
the ring at each pixel's scan time.

### Signal ring

- One ring per module instance, claimed with `signalRingAllocate()` in the
  constructor and released with `signalRingRelease()` in the destructor. Storage
  is 4 channels by 32768 samples (power of two), with relaxed atomic floats.
  That is 64 slots x 4 x 32768 x 4 bytes = 32 MiB of static memory (it was 3 channels and 24 MiB
  before 2026-11-09). The Deflection Yoke uses all four (H, V, zoom, S coil: `kDeflectionYokeDeflectX`,
  `kDeflectionYokeDeflectY`, `kDeflectionYokeZoom`, `kDeflectionYokeSCoil`, the `DeflectionYokeSignalChannel` enum
  in `video_engine.hpp`). The ScanProcessor module (shown as Scan Processor) uses all four too
  (`kScanProcessorDeflectX`, `kScanProcessorDeflectY`, `kScanProcessorBlank`, `kScanProcessorZ`, the
  `ScanProcessorSignalChannel` enum); the other writers fill the first three and leave the fourth at 0.
- Single writer. `process()` calls `signalRingSetSampleRate()` and
  `signalRingPush()` or a stamped variant once per sample. No allocation, no lock.
- Since 2.7 the Yoke has a side bank of ten floats for each audio sample. Its four phase
  or cable values, four gains, Z and blanking are committed by the same write count as the
  ordinary four channels. The audio thread writes those ten values next to each other. Only extended
  reads unpack them into one span per channel. The first Yoke to own a slot reserves 1.25 MiB at
  construction, which the slot retains until unload so readers can safely finish a copy.
  `video_clock_test.cpp` checks all channels across the ring boundary and concurrent reads during a frame gap.
- `signalRingClear()` (writer side) hides earlier samples without stopping the ring. Scope Trace
  uses a separate full-rate capture (see "Scope Trace").
- Readers (UI thread):
  - `signalRingReadFrame(slot, out, periodSeconds)`: the newest complete frame of
    that period (the 60 Hz raster by default, or a field from
    `crt::fieldSeconds()`). The window is the frame that ends on the newest boundary
    of the sample clock, plus one sample of interpolation margin (S + 2 samples).
    Frames therefore stay phase-locked to the sample clock. The boundary is counted on
    the ring's absolute write counter, which is never reset (a released slot keeps
    counting, and `signalRingClear()` only moves the ring's origin). So a signal whose
    rate is a whole multiple of 1 / period keeps the same phase against the picture from
    field to field, and any other rate creeps through the picture at its beat.
  - `signalRingReadField(slot, out, lines)`: the newest complete field of the video clock (see "Video
    clock" below), at a fractional start. The Deflection Yoke and the Scan Processor use it; they push
    with `signalRingPushAt()`, which stamps each sample with Rack's frame number.
  - `signalRingReadLatest()` and `signalRingReadSeconds()`: the newest N samples
    or seconds, for traces.
- Overrun check: a reader returns false if the writer wrapped onto its window
  during the copy. It tries again on its next call.
- Values come back by linear interpolation (`SignalWindow::valueAtScanTime`,
  `sampleAt`). `valueAtScanTime` maps time by the window's own period.

### Video clock

Code: `src/video_clock.hpp` (header only, namespace `vclock`), `SignalRing::pushAt` and `SignalRing::readField` in
`src/signal_ring.{hpp,cpp}`, `src/scan_sync_math.hpp` and `src/ScanSync.cpp`. Tests: `tests/video_clock_test.cpp` and
`tests/scan_sync_module_test.cpp`, both in `make test`; `make tsan` runs the ring part under ThreadSanitizer.

What it owns. One place that says where an audio sample is in video time. Video time is a pure function of four
numbers: Rack's frame counter (`ProcessArgs::frame`, samples since the engine's first sample, the same number in every
module), the sample rate, line count and SLOW factor. `vclock::Clock` is a small value type built from the last three. It has no
state that anything writes, so the audio thread (no lock, no allocation) and the render side read it the same way and
cannot disagree. There is no global instance to race on.

The mapping.

- A field is `lines + 22.5` lines (262.5 at the default 240) at a line rate of exactly 15 750 000 / 1001 Hz, so the
  default field rate is exactly 60 000 / 1001 Hz = 59.94006 Hz. `crt::kLineRateHz` (15 734.264) is 0.11 parts per
  million lower; the Video Oscillator still uses it, the Yoke and the Scan Processor use the clock's value.
- A field is a fractional number of samples: 800.8 at 48 kHz (the old window was rounded to 801), 735.735 at 44.1 kHz,
  1601.6 at 96 kHz. It is never rounded.
- Field `n` starts at frame `n x samplesPerField()`, a fractional frame; frame 0 is the top of field 0. Nothing moves
  that origin, so every module that asks about a frame gets the same answer.
- `fromFrame(frame)` gives a `VideoTime`: the field number, the line (0 at the top; the visible lines come first, then
  the 22.5 flyback lines), the phase along the line and the phase down the field. `toFrame` goes back. At integer
  sample rates, ambiguous whole-sample comparisons use exact quarter-line timing units, including the pulse ends.
  This puts frame 4004 at the top of field 5 at 48 kHz and preserves nearby fractional boundaries. Fractional
  frame queries use floating-point rounding slack. The round trip is exact to better than 1e-6 sample over an
  hour at 44.1, 48 and 96 kHz.

How the scan modules use it. The Deflection Yoke and the Scan Processor call `signalRingPushAt(slot, samples, args.frame)`
once per sample. For ordinary complete captures at x1 the renderer calls `signalRingReadField(slot, window, lines)`.
The window is the newest field whose
last sample, and two samples of interpolation margin, have been written: `floor(spf) + 3` samples that start at the whole
sample before the field's top, with `startFraction` saying how far into that sample the top is. A pixel's scan time `t`
(seconds from the top, `(line + u) x line time`) reads the ring at `startFraction + t x sampleRate`, by linear
interpolation. So a line is its true 3.05 samples long at 48 kHz, a field its true 800.8, and a tone keeps its pitch
against the lines. A ring that is fed a frame number that does not follow the last one (a bypassed module, a new engine)
starts afresh and hides what came before, as `signalRingClear()` does. A ring fed by plain `signalRingPush()` counts its
own samples as frames, so the test rigs that write rings by hand see field `n` start at `n x spf` counted from their first
sample.

The field rule (what the render service and the clock agree on). A picture belongs to the field whose window it drew:
field `n` covers audio frames `n x spf` to `(n + 1) x spf`, its top left corner is frame `n x spf`, and line `k` at
column position `u` is at frame `n x spf + (k + u) x samplesPerLine`. The renderer chooses `n` from the ring's contents
when it draws (the newest complete field), not from the render tick, so it does not matter whether a Display draws at 60
or 120 Hz, in thread mode or not, or what the public API asks for: all of them get the same picture for the same ring
contents. Scan Sync's TOP pulse goes high on the first whole frame at or after `n x spf`, so it marks the top of field
`n`'s picture to within one sample (a third of a line at 48 kHz); `SignalWindow::field` and `startFraction` carry the
exact position. `testFieldAgreement` checks this at 44.1, 48 and 96 kHz and for a ring that began part way through a
field. Each Rack cable delays the signal by one sample. A reset module receives TOP one sample after Scan Sync produces it.
Its output reaches the scanner one sample later if the two are connected directly. A scanner connected directly to
DOWN sees the value calculated at the previous sample.

What a locked tone does. A tone at a whole multiple `N` of the field rate has the same phase at the top of every field,
so it draws the same rows every time. The tests render 610 fields at 44.1, 48 and 96 kHz for N = 1 and 6, in the Yoke
and in the Scan Processor, and the rows move by less than 0.06 px (the picture is 192 px wide and the swing 48 px). The
control, a 60.000 Hz tone, moves them by 96 px. Through Scan Sync, the real module driving the real Yoke, the rows
move by 0.001 px between field 60 and field 660 (a free-running 60 Hz saw: 67 px). The same 180 Hz tone draws the same
picture at the three sample rates to 0.015 px (Yoke) and 0.06 px (Scan Processor). A 1 kHz tone, which is not a multiple
of the field rate, agrees to 0.25 px, the linear interpolation error at 44.1 kHz.

What still depends on the sample rate. The tone is sampled: a high tone has few samples per cycle and linear
interpolation shortens it (the 1 kHz case above, and the line-rate scallops in "Deflection Yoke"). A line is about three
samples, so line-rate detail stays coarse. The Yoke's own oscillators run in Hz. A fresh module's home rate is the field rate, 59.94006 Hz, so its coil holds still; a patch saved with the old 60 Hz value keeps it and creeps once in about 17 s (lock it with Scan Sync or FINE). A window is at most 16 381 samples, so 600 lines at 192 kHz (7 600) fits, and a Scan
Processor at 2048 lines does not fit at 192 kHz (25 000). The Video Oscillator's IN A, IN B, IN C and BEND read the most recent complete field
(`signalRingReadField`) and use that field's oscillator latch and parity. Its field latch and Snow tick come from the clock
(`PairClock::advanceAt`); its SOUND outputs
free-run. Scope Trace reads the newest samples and has
no field.

RESET. Scan Sync has no reset input. The renderer draws the newest complete field whenever it is asked, and a reset
would move the origin of every later field: a picture that straddled it would have no field to draw, and a reader on
another thread could see the old origin for one picture and the new one for the next. A history of origins could be
kept, but it would turn the field into a per-reader value. The module is stateless instead, and any Rack module that
needs to start with a picture can be reset by TOP.

Public API. `include/vru_bus.h` is unchanged. A clock query could be appended to the v2 table, but it would need the
sample rate and line count from the caller, which the table has no way to carry; left as follow-up.

### Raster rule (Video Probe SCAN, Raster VRU–29)

Code: `src/raster_scan.hpp` (header only, namespace `raster_scan`: the rule and Raster's painter), `video_probe::sampleScan`
in `src/video_probe_math.hpp`, `src/Raster.cpp`, and the `Raster` node in `src/video_graph_renderer.cpp`. Tests:
`tests/raster_scan_test.cpp` (`make test`; `make tsan` runs its thread part).

What this is. The pair from `vru-handoff.md`: "Frame -> Signal Sampler" and "Signal -> Rasterizer". The sampler already existed
as Video Probe (a read point per audio sample at X and Y, bilinear or box-averaged). What it lacked was a read point that
follows the video clock when X and Y are open, which is what a raster is, so it was extended, not rebuilt: SCAN (param 7,
switch, default 0) and LINES (param 8, 16 to 600, default 240). Raster (VRU–29) is the other half, built new. Scope Trace
draws X, Y and Z as a glowing, fading beam on its own phosphor; Raster is the plain placement of samples as a flat picture
and does not duplicate it.

The sampling rule, the same for both. Audio frame `f` (Rack's frame counter) is, by the video clock, at line `L` and a fraction
`u` of the way along it (`vclock::Clock::fromFrame`). The sample stands for a cell: the row band of line `L` (rows
`L x H / lines` to `(L + 1) x H / lines`) and, across the line, from `u - du / 2` to `u + du / 2` where `du` is one sample as a
fraction of a line. The first sample of a line reaches back to 0 and the last on to 1, so the cells of a line tile it exactly,
with no gap and no overlap (`raster_scan::cellAt`; the neighbours are looked up with `fromFrame` of the frame before and the
frame after, so a field or line boundary is whatever the clock says). In the flyback (the last 22.5 lines of a field) there is
no cell. Video Probe's SCAN outputs the summed-area-table average of the 320 x 240 picture over the cell, per channel, in
double precision. At SIZE 0 each scanned axis uses its exact cell edges, including bands less than one source pixel tall.
Increasing SIZE can widen the cell, clipped to the picture. The preview outlines the same clipped region. SCAN works per axis.
With the X jack uncabled, X is the cell across the line. With Y uncabled, Y is the row band. Flyback sends black into the sampler
and hides the marker when Y follows the clock. With Y patched, the read continues through flyback at the knob plus jack position.
A manual axis keeps the same bilinear read at SIZE 0 whether SCAN is off or its axis is patched.

Raster paints the cell with the sample in HOLD and interpolates between sample centres in JOIN. A pixel belongs
to the cell that holds its centre. When X or Y is patched, that axis uses the cable's voltage, from −5 V to +5 V
across the full image. +5 V on Y is the top. HOLD uses a dot on each patched axis and the cell span on each open
axis. JOIN connects consecutive positions but skips across scan lines when either axis follows the clock, and
across pictures in all modes. Y on the clock blanks flyback. Patching Y keeps drawing through flyback. If X is
open, it continues to sweep there. The dot is 2 × 2 pixels at 320 × 240 and scales with the picture.

Each input colour is clipped to 0–10 V. The BRIGHT jack supplies any unpatched colour. Raster captures three
RGB values or, with any axis patched, X, Y and Rec. 709 grey (0.2126 R + 0.7152 G + 0.0722 B). The audio thread
stamps every sample with Rack's frame counter. The capture has a new ID after a cable connection changes, the
line count, speed, fill, cable compensation or sample rate changes, or capture resumes after bypass or an engine frame discontinuity.
The renderer starts with a black picture for each capture ID. At x1 it draws the newest complete field. If a
read temporarily fails within the same capture, it holds the last picture.

At SLOW x1 a line lasts 63.55 µs and gets about 2.80 samples at 44.1 kHz, 3.05 at 48 kHz, 6.10 at 96 kHz and
12.2 at 192 kHz. LINES sets the picture height. A complete field including flyback takes about 801 samples at
240 lines and 48 kHz, 435 at 120 lines and 252 at 60 lines. Set Probe, Raster and Scan Sync to matching LINES
and SLOW. A direct Rack cable delivers the voltage one engine sample later. Raster's **Compensate one Rack
cable** context menu setting stamps all incoming signals with the previous engine frame, so a direct cable
from Probe can recover the intended scan placement. It skips engine frame zero, where there is no previous
sample. The saved setting defaults to off, including in older patches and after Initialize. Other modules
and more cable hops can add delay beyond one sample. Video Probe reads a 320 × 240 picture from
the render service, so changes in its source picture also arrive at the next update. Raster's x1 mode adds the
wait for a complete field. Fine horizontal detail requires enough samples per line and enough source pixels.

Slow scan. Video Probe (SLOW param 9), Raster (SLOW param 2) and Scan Sync (SLOW param 1) each have a snapped SLOW knob, step 0
to 7 meaning K = 1, 2, 4 ... 128 (`vclock::slowFromStep`), default 0, which is the old clock exactly. The rule is one pure
function in `src/video_clock.hpp`: `vclock::Clock(rate, lines, K)` has a line K times as long and a field (a picture) K ordinary
fields long, so picture `n` starts at frame `n x K x samplesPerField()`, that is at ordinary field `n x K` of the plain clock,
and every module with the same LINES and K agrees where it is. Nothing else in the maths changes: `cellAt`, Scan Sync's outputs
and the Probe's cell all take the clock. At 48 kHz:

| SLOW | samples a line at 48 kHz | columns across the picture | time for one picture at 240 lines | pictures a second |
| --- | --- | --- | --- | --- |
| x1 | 3.05 | about 3 | 0.017 s | 59.9 |
| x2 | 6.1 | about 6 | 0.033 s | 30 |
| x4 | 12.2 | about 12 | 0.067 s | 15 |
| x8 | 24.4 | about 24 | 0.13 s | 7.5 |
| x16 | 48.8 | about 49 | 0.27 s | 3.7 |
| x32 | 97.6 | about 98 | 0.53 s | 1.9 |
| x64 | 195 | about 195 | 1.07 s | 0.94 |
| x128 | 390 | 320 (the picture Probe reads is 320 wide) | 2.1 s | 0.47 |

Samples a line scale with the sample rate (2.80 x K at 44.1 kHz, 6.10 x K at 96 kHz). A picture takes K x (LINES + 22.5)
lines of time, 22.5 of them the flyback, so fewer lines come round faster (120 lines at x1 is about 110 pictures a second,
434 samples a picture). Sharper means slower: every doubling of the columns doubles the time a picture takes.

At SLOW above x1 Raster paints each new slice into a held picture. With both axes on the clock, the
new picture gradually overwrites the previous one. Patching either axis clears the picture at the next
picture boundary so deflected samples cannot leave permanent trails. JOIN carries the previous sample
across render passes and breaks the join if samples were missed.

Raster allocates a 65,536-sample capture bank (1 MiB) on first use of each slot and retains it for safely
reusing that slot. At x1 the complete field plus a small interpolation margin must fit in 32,768 samples,
which covers 600 lines at 768 kHz (about 30,385 samples). At higher rates, check that
`floor((LINES + 22.5) × sampleRate / 15734.27) + 3 ≤ 32768`. At SLOW above x1, a render pass can paint up
to 32,768 new samples, regardless of the length of the picture. A longer gap between passes drops older
samples and restarts the held picture with the newest slice. At 768 kHz that limit is about 42.7 ms. Scan
Sync at SLOW above x1 still emits TOP once per slow picture. DOWN spans that picture and LINE and ACROSS
follow each slow line. A horizontal scan finer than 320 columns samples below Video Probe's source pixel
spacing.

Tests (x1 and slow). Fixed X and Y return the known pixel's R, G and B (0.03 V). 2 bars a line at 48 kHz and 6 bars a line at 192 kHz give 1
and 3 rising edges a line over 196 lines (to within 2). The round trip (test picture, Video Probe SCAN, Raster at the same LINES)
is compared with the picture averaged over each sample's cell, worked out from the 8-bit picture, in fields 1, 2, 3, 7, 30, 100,
300 and 600 at 44.1, 48 and 96 kHz and 240, 120 and 60 lines: no value is more than 2 levels off (the 8-bit picture and 0 to 10
V float are the only errors). A row's green value is the same in field 2 and field 600, so nothing drifts. Inverting the signal
(10 V minus it) between them gives 255 minus the reference. Placed dots, JOIN against HOLD, and X placed with Y on the raster are
checked. Slow: the slow clock is K fields and K lines long; TOP's period is K fields at x1, x4 and x32; the round trip at SLOW x16 and x64 (x32 at 96 kHz, since x64 there is finer than Probe's picture) at 44.1, 48 and 96 kHz, Raster asked for a picture after every field as the screen does, is within 2 levels of the cell averages in pictures 1 to 9, steady from picture to picture, and also at 120 lines and with an inverted signal; at x32 a row has about 98 distinct columns. The thread test (x1 and x4) has an audio thread writing the ring and reading the Probe's hand-off, a widget thread publishing
pictures and a render thread drawing, under ThreadSanitizer.

What the handoff's signal domain still lacks. Built now: the sampler (Video Probe, per axis, with or without the clock), the
rasterizer (Raster), a single video clock (Scan Sync, "Video clock") and the picture <-> signal loop through ordinary Rack
modules. Not built: a blanking signal (the flyback is implicit and carries no picture, with no BLANK jack on either module),
colour in placed mode (the ring has four channels), a signal-domain line delay, horizontal detail finer than a sample (the
line rate is fixed; there is no way to slow it), a sampler that reads the picture at the moment rather than one picture late,
and any of the 5 to 100 MHz style resolution the handoff warns against.

Panels. Raster is 10 HP and Video Probe's table is 20 HP; both are layout tables (`src/raster_layout.hpp`,
`src/video_probe_layout.hpp`) placed by `src/panel_items.hpp` and checked by `scripts/check-panel.py`, which fails on any
overlap or box outside the panel and draws `docs/raster-panel-layout.png` and `docs/video-probe-panel-layout.png` to scale.
Raster: LINES and FILL at the top, inputs BRIGHT, X, Y over R, G, B, and BUS on a dark plate alone at the bottom. Param ids:
LINES 0, FILL 1; inputs BRIGHT 0, X 1, Y 2, R 3, G 4, B 5; output BUS 0. Append-only.

### Scan Sync (VRU–28)

`src/ScanSync.cpp` (module and panel) and `src/scan_sync_math.hpp` (the outputs as a function of a `vclock::Clock` and a
frame, no Rack types). No video bus. `process()` rebuilds the clock when the sample rate, LINES or SLOW changes (a few doubles,
no allocation) and sets four voltages from `args.frame`. The new clock applies immediately at the same engine frame, so phase can jump. The panel is 10 HP (50.8 mm): the standard header, two stepped knobs
LINES (8 to 1050, default 240) and SLOW (x1 to x128), and four plated outputs at y 118, 11 mm apart, labelled TOP, DOWN, LINE
and ACROSS. Param 0 is LINES and param 1 is SLOW. Outputs 0 to 3 are TOP, DOWN, LINE and ACROSS. The LINES tooltip reports the rate at the selected SLOW.
SLOW accepts a typed factor such as `32` or `x32`. Saved values are steps 0 to 7. A legacy LINES-only preset
loads at x1. Scan Sync has no CV inputs. Match the destination’s effective settings, including its line presets and
CV. Use 240 lines and x1 for fixed-clock clients such as Video Oscillator’s scan-sampled inputs and Colorizer’s level CV.

- TOP is 10 V while `frame - n x spf < min(1 ms, half a field)`. DOWN is `10 V x min(1, fieldPhase / (lines / (lines +
  22.5)))`, so it reaches 10 V at the bottom of the last visible line and holds through the flyback. LINE is 10 V while
  the time since the line start is under `min(1 ms, half a line)`. ACROSS is `10 V x linePhase`. LINE and ACROSS count all
  `lines + 22.5` lines, flyback lines included. At x1 and 48 kHz the final half-line is about 1.5 samples.
  Its pulse joins the first line’s pulse at the next TOP, producing one sampled rising edge across the
  boundary. At x32 the final half-line is about 48.81 samples and the pulse is 48 samples, so the gap can fall
  between samples. At 48 kHz and 240 lines, LINE rises at 10 of the first 12 TOP boundaries after frame zero.
- `scan_sync_module_test` runs the module into the Deflection Yoke's H coil input and compares pictures out to field
  660. The top 40 rows are left out of the comparison: the coil filter (3 kHz, about five lines) smooths the ramp's restart by
  an amount that depends on where the restart falls between two samples.

### Latency: from a sample to the screen

How long after a sample is produced on the audio thread does it show on a Display? The figures count from the sample
being pushed into the ring by `process()` and do not include Rack's audio output buffer. They are derived from the code, not
measured on a screen. Times are for the defaults: 240 lines, 48 kHz, one Display drawn on the UI thread at 60 Hz.

For a normal x1 field that fits one read, Deflection Yoke, Scan Processor and the Video Oscillator's
IN A, IN B, IN C and BEND read the video clock with `signalRingReadField()` (see "Video clock").
For longer Yoke and Scan Processor captures see `BeamCapture` below. Three terms add up for x1.

1. The field window. The window is the field that ends on the newest field boundary, so a sample cannot appear until
   the boundary after it has been written. A field is (lines + 22.5) / 15734.264 s (`crt::fieldSeconds`,
   `src/crt_beam.hpp:39`, with `kLineRateHz` at line 27 and `kBlankingLines` at line 28): 16.68 ms at 240 lines (the
   Video Oscillator's fixed `kPairLines`, `src/video_engine.hpp:26`), 9.06 ms at 120 lines, 39.57 ms at 600 lines. The
   reader waits for the boundary plus 2 samples (`written - 2`, `src/signal_ring.cpp:95`), 0.04 ms at 48 kHz. A sample
   waits between 0.04 ms and one field, 8.3 ms on average, for its window to finish.
2. One render tick. The renderer reads the ring when it draws, at the Display's `draw()` (`src/Display.cpp:774`),
   once per UI frame: up to 16.7 ms at 60 Hz, 8.3 ms at 120 Hz, 8.3 ms on average at 60 Hz. With "Render video on its own
   thread" on, the service draws at 60 a second (`kRenderHz`, `src/render_service.hpp:102`, loop at
   `src/render_service.cpp:640`) and the Display then takes the newest finished picture on its next UI frame, so there are two
   ticks: up to 33.3 ms, 16.7 ms on average. A picture that nothing draws is rendered at most 30 times a second
   (`kHiddenMaxHz`, `src/render_service.hpp:94`), up to 33.3 ms.
3. The screen. The monitor scans the finished picture out and its pixels take time to change. This is outside the plugin;
   count about one refresh, 16.7 ms at 60 Hz, 8.3 ms on average.

Worst case from a sample arriving to its first appearance: 16.68 + 0.04 + 16.7 = about 33.4 ms before the screen, about 50
ms with it. Typical: 8.3 + 8.3 = about 16.7 ms before the screen, about 25 ms with it. In thread mode add one more tick: about
50 ms worst and 25 ms typical before the screen. Each figure grows with LINES by the field time above.

A single picture also holds a span of signal. When it is drawn, its bottom line shows signal between 0.04 ms and one field old,
and its top line signal between one and two fields old (up to 33.4 ms at 240 lines), because the window is one whole field and
ends at the last boundary. `testFieldWindowStep` in `tests/bus_test.cpp` pins the rule: a step written at a known
sample lands on the line `(sample - window start) / S * (lines + 22.5)` (three steps, worst error 0.7 of a row of 640), a step
written before the window is on every line, and a step written after the window's end is not in the picture yet.

Scope Trace captures audio continuously in its own buffer. When it free-runs, the newest end of the
trace is up to a render tick old (about 16.7 ms at 60 Hz), plus display latency. An X-triggered window
can end up to one TIME window earlier. An external TRIG window can hold longer, while its samples
remain in the capture buffer. Video Probe goes the other way: it is one picture late
(see "Video Probe").

### Deflection Yoke

The module is shown in Rack as "VRU–01 Deflection Yoke". Its slug, class, files and preset folder are `DeflectionYoke`.

Code: `src/DeflectionYoke.cpp` (module, panel, signal side), `src/deflection_yoke_math.hpp` (header-only math with no
Rack types: the RATE mapping, the waveforms, every CV scaling and the S coil strength), `DeflectionYokeParams`
and `DeflectionYokeSignalChannel` in `src/video_engine.hpp`, and `renderDeflectionYokeFrame` in
`src/video_graph_renderer.cpp` (beam side).

#### Rigid raster rotation

SPIN (param 60) uses the Rotator's bipolar quadratic rate and display, from −2 to +2 turns per
second. SPIN CV (input 39) adds to the knob before the curve, with 5 V full scale. ANGLE (input 40)
adds one turn per 10 V to the accumulated angle. Positive angles turn counterclockwise. Unpatched
or non-finite CV contributes zero.

The module integrates the turn per Rack sample, dividing elapsed time by SLOW. REF, FINE, PHASE
and HI RES apply to the coil or zoom oscillators. The module publishes one rigid angle with the
control snapshot, so every scanline and consumer sees the same turn for that snapshot. Because the
angle travels in the bus snapshot at control rate while the scan capture is read separately from the
signal ring, a rendered frame can pair an angle with coil samples up to about a field apart. RESET
zeros the phase on its rising edge (while keeping any ANGLE voltage offset). Initialize zeros it and
restores the knob default. Bypass pauses it without refreshing cached oscillator rates on resume, and
changes to the sample rate preserve accumulated turns. Patch data saves the phase alongside the other
oscillator phases. Older patches and presets without SPIN restore SPIN to zero and zero `spinPhase`
(including JSON without a `data` block).

With a nonzero angle the renderer rotates the landed beam corners in pixels about the same centre
as the S coil (`width/2, height/2`). This rotates the regular scan, coil deflection and retrace
together. The turn commutes with centred zoom. The spinning path uses a separate rotated beam spot
(`crt::RotatedBeamSpot`) and rotated `SPOT X` blur (`beam_response::finishRotated`) so scanline width
and brightness stay steady across angles while leaving stationary callers untouched; persistence and
glow stay screen-relative. Clamp enables synthetic border extension whenever the rotated corners exceed
what the bounded grid supplies, Wrap tiles the rotated strokes on the screen grid, and Black clips them
at the viewport. The stationary corner and deposit loops retain their float arithmetic. Before scan
capture starts, Clamp and Black use the Rotator sampler and Wrap tiles the turned source on the screen
grid to match the running beam path. All consumers use the same graph path.

#### Clock, coil response and beam controls in 2.7

Version 2.7 appended params 28–59 and inputs 29–38. The right-hand 17 HP and the row
below the coil inputs are set out in `src/deflection_yoke_layout.hpp`. The signal channels,
including the side bank, are ordered H, V, zoom, S. The panel orders the coils H, V, S, zoom.

- `src/yoke_drive.hpp` combines the analytic clock and the captured phase. A signed ratio step n
  gives n+1 cycles for nonnegative n or 1/(1−n) cycles for negative n. FIELD keeps the field
  number modulo the divisor. LINE restarts each field so the half-line of flyback cannot invert
  alternate pictures. V/OCT and FINE scale the reference rate, then DRIFT adds up to ±2 Hz in all three
  modes. Locked oscillators accumulate only their difference from the clock rate. RESET cancels the clock
  phase at that sample. Patch JSON stores these offsets separately from the free phases.
- Free oscillators at neutral settings follow the existing signal path. HI RES, a reference or a
  changed winding setting reconstructs the drive at 256 samples per sweep. The fourteen auxiliary
  values store four drives, four gains, Z, BLANK and each drive’s source, waveform and reference encoding.
  The renderer interpolates compatible phases across wraps and cross-couples H and V. Each winding has a polarity bias, soft saturation, backlash, a low-pass and an optional
  resonant state-variable filter. FILTER blends the filtered signal with the shaped drive. The final
  22.5 lines prime the filters before a field. A stationary drive starts at its low-pass and resonant
  equilibrium. With HYST enabled and a preceding complete field available at x1, the renderer replays
  it to prime the current field. This preserves the previous reversal across TOP without tying the result
  to render cadence. A rolling capture uses its retained flyback as the available history. At full SAT the
  gain near zero is about 5×, and a unit drive stays at unity before filtering.
- X MOD and Y MOD are ordinary dependencies of the node. Resolve both before using the renderer's
  shared displacement buffers. Read the brightness at scanline centres, interpolate at the boundaries
  between cells, subtract 0.5 and apply the signed amount. These offsets join H and V before rotation
  and zoom. A zero amount skips the entire branch. A cycle needs a Frame Delay, as elsewhere.
- Z and BLANK are read at each cell's scan time. RETURN deposits a white stroke to the next line's
  start with a maximum energy of 18% of the nominal white sweep. Wrap tiles the return as well. COMP interpolates between uncompensated
  light and the original occupancy correction. The ordinary position, colour and gain calculations
  retain their original float order. The optimized patch comparison also checks this order.
- `src/beam_capture.hpp` uses the complete fractional field at x1 if it fits the 16384-sample read.
  At higher sample rates with long rasters (for example 1050 lines at 384 kHz) or SLOW above x1, it
  gathers successive audio chunks into a rolling window. Each new sweep replaces the preceding picture from the top.
  Retained samples keep their original field number so a divided carrier changes only as the beam reaches it.
  The renderer keeps at most 262144 samples per channel plus interpolation margin, taking a regular
  stride for very long scans. A missed chunk restarts the capture. The video source itself stays live.
- `src/beam_response.hpp` applies horizontal Gaussian spread (sigma capped at 8 pixels) and per-channel offsets to incoming light.
  A TIMED exposure uses the elapsed audio stamps. For 60 Hz retention r and time multiplier m the
  per-channel base is b = r^(1/m). After d nominal frames the old light is multiplied by b^d and
  incoming energy by (1−b^d)/(1−b). Two half exposures of a fixed picture equal a whole one. With
  the default FRAME option, light still decays once per render. See `tests/deflection_drive_test.cpp`.

#### Earlier Yoke controls

Design basis (rework of 2026-11-09). The module is modelled on the behaviour of extra coils on a monitor's
deflection yoke, driven by
oscillators, that move the scanned picture: a horizontal coil, a vertical coil and a third, hand-wound "S
curve" coil. The oscillators give sine, triangle and square waves from 0.1 Hz to 20 kHz in FREE. Rates
near 30, 60 and 90 Hz give the most symmetrical pictures at the default line count. Enough level folds the picture over on itself, DC through a coil
shifts the raster, and the normal scan can be collapsed to a line or a point so that the coils draw alone:
60 Hz on both gives a circle, 120 Hz against 60 Hz in phase gives a bow tie or a figure 8, and 30 Hz on a
collapsed horizontal scan gives two sine shapes half a cycle apart. The module follows that behaviour. It is
not a copy of any unit.

Inference. The published descriptions do not say how the S coil acts on the picture. The module rotates the whole
deflection about the screen centre by an angle proportional to the S signal, so a straight line bends into
an S as the angle changes down the picture. That mechanism, and its strength (`kSCoilRadians`, 0.5 rad per
unit, chosen by eye from a sweep of 0.25 to 1.0), are this project's inference. No source states them.

Controls and ids. Params and inputs are the `ParamId` and `InputId` enums in `DeflectionYoke.cpp`. Ids are
saved in patches, so the nine params and 22 inputs the rework added come after the old ones (params 19 to
27, inputs 7 to 28) and nothing moved. The `X_` and `Y_` names are the H and V coils. Params: an amount per
coil (X_BEND, Y_BEND, S_BEND, bipolar), DEPTH, a RATE per coil (RATE is H, then Y_RATE and S_RATE), FINE,
PHASE, Y_PHASE, S_PHASE, a WAVE per coil (X_WAVE, Y_WAVE, S_WAVE: sine, triangle, square, DC), H_SIZE,
V_SIZE, ZOOM, Z_RATE, LINE_CURL, TWIST, FLIP_H, FLIP_V, EDGE, LINES, SPOT, COIL, PERSIST and GLOW. Inputs:
the video bus token; an audio-rate input for each coil and for zoom, which replaces that oscillator; RESET;
and a CV jack for every other control except the WAVE and EDGE switches and the ZOOM amount. Output: the
video bus token, with a SIG light. A fresh module works at once: DEPTH 0.5, H amount 0.75, all three rates
at 59.94 Hz, everything else neutral (S amount 0, both SIZE at 1, phases 0, waves sine, ZOOM 0, EDGE black).
Before the rework a fresh module had DEPTH 0, H amount 0 and rates of 28.3 Hz, which drew nothing. A saved
patch keeps its own values either way.

Signal side (audio rate):

- Four oscillators run in `process()`: one per coil (H, V, S) and one for zoom. A coil's RATE knob stores
  `v` and plays 0.1 x 80000^v Hz, so v = 1 is 8 kHz (where the knob used to stop, so every saved patch keeps
  its exact Hz) and the knob's end, v = 1.0812, is 20 kHz. The mapping is the unclamped
  `deflection_yoke::rateHzFromKnob`; the shared `expHzFromNormalized` clamps to 0..1 and is left alone. One FINE
  ratio (+/-50 cents) scales the H, V and S rates together, so circles stay circles. Each rate has a 1 V/oct
  input (clamped to +/-10 V). In FREE, DRIFT adds after pitch and FINE. The resulting FREE frequency
  runs between 1 mHz and 0.45 x the sample rate. The zoom
  oscillator is a sine, Z RATE 0.01 to 20 Hz (default 0.5 Hz).
- WAVE picks sine, triangle, square or DC per coil. DC is a constant +1: through a coil it shifts the raster,
  and through the S coil it turns the picture a fixed angle. PHASE offsets all four oscillators together;
  V PHASE and S PHASE offset their own (5 V on a phase jack is one cycle). V runs a quarter cycle ahead of
  H on its own (H is a sine, V a cosine), so equal rates draw a circle; V PHASE of -0.25 cancels that lead
  and puts the two in phase. RESET clears all four phases.
- A cable on a coil input (H, V, S or zoom) replaces that oscillator: +/-5 V is +/-1, limited to +/-2.
- Level. DEPTH is the master level of the three coils. The H and V channels carry
  `DEPTH x AMOUNT x source x 0.5` in picture widths and heights, so full scale moves the picture by half its
  width (or height) at unity zoom before winding effects. A ±10 V cable at full depth and amount can move
  the raster a whole width or height. The S channel carries `DEPTH x AMOUNT x source`
  as a plain strength, and the renderer multiplies it by the selected S range in radians. The zoom channel carries
  `2 x ZOOM x signal`. The renderer uses zoom = 1 + value, clamped to 0.02 to 4, so zoom near 0 collapses the
  raster toward a point and zoom above 1 overscans. Each sample the module pushes these four values (H, V,
  zoom, S) to its signal ring, one channel each (`DeflectionYokeSignalChannel`).
- Yoke lowpass. The H, V and S channels each pass through a COIL lowpass (one `crt::CoilFilter` per coil, one
  shared cutoff of 500 Hz to 8 kHz, default 3 kHz, with a 1 V/oct COIL input, limited to 10 Hz up to
  0.45 x the sample rate). The gain is 1 / sqrt(1 + (f / fc)^2), so high tones deflect less: at the default
  cutoff about 0.19 at the line rate. Zoom is not filtered.
- CV scalings are in `deflection_yoke_math.hpp`: an amount jack adds +/-5 V for +/-1; DEPTH adds 0.1 per volt;
  a phase jack adds one cycle per 5 V; CURL and TWIST add +/-1 for +/-5 V (the total is limited to +/-3);
  H SIZE, V SIZE, SPOT, PERSIST and GLOW sweep the knob's whole range over +/-5 V; LINES moves one octave per
  5 V, rounded to whole lines; FLIP H and V invert their switch while the gate is above 1 V. An unpatched
  jack reads 0 V, and a voltage that is not finite reads 0.
- Cost. Per sample: four oscillator phases, the wave select, the 1 V/oct on each rate, the amounts, DEPTH, the
  phases, the three coil filters and the ring push. At default settings there is no `pow()` per sample (the
  version before had about five); a cable on FINE or on a RATE input costs one. The slow controls (knob rates
  in Hz, FINE, COIL, LINES, SPOT, PERSIST, GLOW, CURL, TWIST, SIZE, FLIP, EDGE) and the bus publish run every
  32 samples (`kControlDivision`, about 0.7 ms at 48 kHz), and at once after a load or a sample rate change.

Beam side (per render):

- **Scanlines.** The beam paints LINES scanlines per field, top to bottom. Scanline k is a
  left-to-right sweep of the source width. Its colour is the average of the source rows it covers.
  Flips are applied here. With more lines than rows, each line takes one row.
- **Signals.** The renderer reads one field window of the four channels (H, V, zoom, S) and runs each value
  through `sanitiseSignal` (a value that is not finite counts as 0, and anything beyond +/-8 is cut,
  `kWobbleSignalLimit`), so no cable or setting can put a NaN or an infinity into the arithmetic.
- **Landing.** Each cell corner lands where deflection, zoom and the static twist and curl put it
  at that corner's scan time. Each cell's energy is `kWobbleGain x pitch x colour`, where pitch is
  the render height divided by LINES. That energy is spread along the cell's landed path with
  `depositPath`. Pitch is the scanline spacing in pixels, so the average brightness of a full
  white source stays the same whatever LINES, the spot size and the render size are.
- **Two corner paths.** The corner loop (`landRows`) is instantiated twice. A patch that uses neither the S
  coil nor a SIZE below 1 runs the neutral one, which holds only the original arithmetic,
  `px = fw (0.5 + zoom (gx - 0.5 + dx))`, so its frames are the same bytes as before the rework (checked
  against the previous build at the default settings and at a saved-patch set, X 0.85, DEPTH 0.55, RATE 0.35).
  The general one does the new work in this order, all in pixels so a circle stays round: the normal scan,
  scaled by SIZE, plus the H and V coils (`ox = fw ((gx - 0.5) hSize + dx)`, `oy = fh ((gy - 0.5) vSize + dy)`);
  then the S coil rotates (ox, oy) about the centre by S times the selected range in radians, where a positive angle turns the
  picture clockwise on screen; then zoom scales the result about the centre. A window whose S signal stays
  under `kSCoilMinSignal` (1e-5) is drawn as if the coil were off.
- **Collapse brightness.** `depositPath` gives every cell the same energy whatever its path, so a raster
  squeezed onto a line or a point would stack all its light there and go solid white. While a SIZE is below 1,
  a grid of 4 px cells (`kCollapseCellPx`) marks every cell a stroke passes through (a long stroke is sampled
  along its length, at most 32 samples per path, `kCollapseMaxSteps`), and the gain is multiplied by
  `1 + (coverage - 1) x collapse`, where coverage is the marked share of the screen and
  `collapse = 1 - min(H SIZE, V SIZE)`. That gives no compensation at 1, full compensation at 0, and
  a smooth blend between. A collapsed line then reads bright and keeps its colours; a point is a white-hot
  dot and loses its colour. (`kCollapseBoost` is a trim left at 1, so it adds nothing.)
- **Spot.** The Gaussian sigma across the line is SPOT x pitch, with a 0.3 px minimum. The
  default SPOT of 0.20 gives visible lines with dark gaps. Smaller spots make brighter lines
  and darker gaps, as a sharper focus does.
- **Speed.** A cell that lands on a slow stretch of the path deposits its energy onto fewer
  pixels, so it reads brighter. Where the deflection folds the beam back, the energy piles up.
  A cell that moves across many pixels reads dimmer, as a fast beam does.
- **Persistence and glow.** Each render decays the field by `0.9 x PERSIST`, then deposits. GLOW
  is the blur-add amount. The tone map is `1 - exp(-1.6 E)`.
- **Threads.** Corners are computed per scanline in parallel (each thread keeps its own occupancy grid and
  merges it under a lock). Deposits run in parallel over row bands. No two threads write one pixel.

Edge modes apply to where the beam lands:

- **Black.** Cells that land off the screen deposit nothing. Cells outside the source are not drawn.
- **Clamp.** The source is extended with its edge colour. The beam keeps going, so extra cells
  beyond the first and last column, and extra scanlines beyond the first and last line, carry the
  edge colour. The extension stays within one additional raster width and height per side. Deep zoom, CURL and TWIST
  extend the landed border to the viewport within that grid. TWIST uses a wider spot for the synthetic
  border sweeps, proportional to SPOT. The real sweeps retain their original spot and gaps can appear
  where they spread apart. With
  the S coil it also covers the rotation's reach, `half diagonal x (sin t + 1 - cos t) x largest zoom` with
  `t = min(pi/2, largest S x range)`, with range in radians, so a turned raster shows no dark corner. On an axis whose SIZE is
  below 1 there is no extension: a smaller raster shows its own edge, so Clamp jumps from the extended picture
  to the smaller raster as SIZE passes exactly 1.
- **Wrap.** Each path is drawn again at each whole-screen offset that reaches the band, so the
  picture tiles across the screen. A stroke whose box misses the band at that repeat is skipped before
  `depositPath` walks it; without that, the worst Wrap frame (every cell thrown far off the screen) took
  94 s in a test, and now takes under 3 s. The collapse grid wraps too.

Ripples: a sine on one axis gives `f x visible time` ripples per field, where visible time is
LINES x line time (the flyback is dark). At 240 lines that is `f x 15.25 ms`. Measured on a vertical line
with a 0.25 sine on the H signal: 200 Hz gives 3.1, 1 kHz gives 15.3, 5 kHz gives 76.3 (expected 3.05,
15.25, 76.27). Near the line rate the count follows the distance from the line rate, not the frequency:
each scanline meets a tone `d` Hz away a little further along its cycle, so the wave slides down the
picture `d x 15.25 ms` times per field. Measured: 130 Hz below and 130 Hz above the line rate give 2.0
each (expected 1.98), 16 kHz gives 4.1 (4.05), 14 kHz gives 26.4 (26.45). At exactly the line rate
(15,734.26 Hz) every scanline meets the same part of the wave, so the tone itself makes no ripple down
the picture, and 240 per field is not what shows. What shows is the beat of the sampled ring (see the
timing notes): about 12 per field (measured 12.3), at about a sixth of the tone's full swing (18 px
against 112 px in the test).

Folding. The normal scan crosses the picture at about 15,700 picture widths per second (one width per line
time). The H coil folds the picture back where its own speed passes that. Its speed is at most
`pi x COIL x DEPTH x AMOUNT` widths per second (the lowpass caps it), so the H coil can fold only when
COIL x DEPTH x AMOUNT is above about 5 kHz. At the default 3 kHz COIL it never folds (its speed tops out at
0.6 of the scan speed); with COIL at 8 kHz, DEPTH 1 and AMOUNT 1, a tone folds from about 6.4 kHz up, and 1.4
times the scan speed is reached at the line rate. The V coil folds at 60 Hz and 240 lines once
`DEPTH x AMOUNT x 0.5` passes about 0.17 picture heights, because the scan crosses a height in 15.25 ms;
preset 06 sets it to 0.5. The S coil folds at one sine cycle per field once `DEPTH x AMOUNT x range` passes about 0.26 rad, so the
default DEPTH of 0.5 with a full S amount (0.25 rad) sits just under it (preset 07), and DEPTH or the S
amount past that is where the fold-over starts.

Timing notes.

- The field is 262.5 lines (59.94006 Hz, exactly 60000/1001) at 240 lines, and since the video clock (see "Video
  clock") the window is that field at its true fractional length (800.8 samples at 48 kHz), not a whole number
  of samples. A 60 Hz coil (the default before the clock) is not locked to the picture: it runs 0.06 Hz fast and creeps through it, one roll in
  about 17 s at any sample rate (it was one in about 13 s at 48 kHz, and different at 44.1 and 96 kHz, before
  the clock). A coil at a whole multiple of the field rate holds still at 44.1, 48 and 96 kHz alike, an external
  tone from Scan Sync or an oscillator tuned to 59.94006 Hz times N does it exactly, and FINE can trim an
  internal coil.
- 30 Hz is one cycle in two fields, so alternate fields are displaced in opposite directions. With
  persistence both stay visible: two images half a cycle apart (preset 08). How they look depends on the
  PERSIST setting. With field recovery off, the frame cadence of the Display also matters.
- Near the line rate the ring is the limit: at 48 kHz a line lasts 3.05 samples, not a whole number, so the
  sample grid slips against the start of each line by 0.05 sample and the pattern repeats about every 20 lines
  (12.3 per field in the ripple measurement). A tone at the line rate has only 3.05 samples per cycle, so the
  picture shows this sampling beat as well as the tone. This is the "scallops" look and is expected.

The saved module data keys `reverseScan`, `recoverField` and `wideSCoil` are false when absent. In
physical scan reversal, each selected axis reflects its normal coordinate about the centre before curl,
twist, SIZE and coil displacement. Scan time, input picture and X/Y map order stay forward. The
synthetic Clamp border on each reflected axis extends toward the corresponding reversed screen edge.
An axis at SIZE zero contributes no normal deflection in either direction. The legacy flip instead
reverses the source column or row order.

Field recovery, with PERSIST above zero and a complete x1 capture, paints at most one missed field
immediately preceding the current one. The renderer skips a field it already drew and ignores older
missed fields. It uses the captured H, V, S, zoom, Z and BLANK samples with the current input picture,
maps and control settings. FRAME applies one persistence step per exposure. TIMED dates the previous
exposure one exact field period before the current audio timestamp. The RESET input clears that mode’s
stored light, excludes windows from before the reset from recovery, and suppresses a current field
whose visible scan already ended before RESET. The regular current field can contain the reset itself.
Rolling and decimated capture continue to draw one picture per pass.

The S rotation acts on total displacement in pixel space. Wide range doubles the angle per unit of
captured S signal to 1 radian at full internal drive. It also enlarges the Clamp extension budget.
The angle and rotation model are software choices. The 1980 manual describes compression and elongation
with the continuous-wind yoke, and the 2016 revision shows distorted rasters driven at 60 and 180 Hz.
[Raster Manipulation Unit: Operation and Construction](https://www.videohistoryproject.org/raster-manipulation-unit-operation-and-construction)
[Revised construction guide, pp. 30–31](https://cdn.experimentaltvcenter.org/vhp/sites/default/files/pdfs/Wobbulator_doc_appended.pdf#page=30)

The FIELD carrier covers 262.5 lines at the default LINES. At x1 only 240 of those lines are visible,
leaving approximately 31° of the circle in flyback. At x2 the visible interval covers a full period
plus part of the next. With both sizes at zero and FILTER at zero, H FIELD x2 and V FIELD x2 produce
a closed circle at H AMT 0.75, V AMT 1 and V PHASE 0° on a 4:3 picture. V PHASE is an offset from
a built-in +90° lead. For the historical in-phase 2:1 bow tie, set H x4 and V x2 at −90° V PHASE.
H x6 and V x4 similarly close a 3:2 figure.

Presets. `presets/DeflectionYoke/` holds 23 module presets with all 61 parameters. They zero the five
free oscillator phases and reset the locked offsets. Rates are stored as knob values and presets
leave the output bus in place. 00 Neutral clears the raster effects, 01–07 cover single-axis bends,
curl, twist, flip, fold and the S curve. 08 Two Images keeps the 30 Hz free oscillator and enables field recovery. 09 Dancing
Line collapses H and sets the H coil to 243 Hz. 10 Circle and 11 Bow Tie offer the free-running
figures. 12–16 demonstrate Field Fold, Line Weave, Ringing Square, Phosphor Return and Picture
Steering. 17–21 provide Reversed Bend, Double Sine, S Vortex, Closed Circle and Closed Bow Tie.
22 Turning Raster bends a field-locked grid with a steady spin.

Known limits.

- Under S-coil rotation alone (SPIN and ANGLE at zero), a rotated stroke keeps its Gaussian across rows
  and its linear spread along x, so a turned line loses a little light (about 3% at 0.5 rad, 10 to 12%
  at 1.2 rad). Rigid SPIN/ANGLE rotation uses a rotated spot instead.
- Clamp shows the smaller raster when a SIZE is below 1 (it jumps at exactly 1), and a point loses its colour.
- Near the line rate the ring's sample spacing, not the model, limits the picture (see the timing notes).
- The S coil mechanism and its strength are inference (see above).

Render size: the Display renders at its on-screen size (see "Display panel"). Test proofs use
448 x 640, a portrait test raster.

### Scope Trace

- Patch audio or CV to X IN and Y IN and route BUS to Display, Syphon Out or another VRU video input.
  XY maps X and Y to the two axes. Oscilloscope puts time on the horizontal axis and X on the vertical.
  Dual trace draws X above Y, both against time. Polar uses X as angle and Y as radius. Z controls
  beam brightness in all four modes. Factory presets keep the module's allocated bus. A saved
  patch still restores its preferred bus id when available.
- TIME sets the window to `10^(-3 + 2 * TIME)` seconds, from 1 ms to 100 ms. The knob shows
  milliseconds. Scope Trace captures X, Y and Z at the full Rack sample rate. Its dedicated buffer
  holds 131,072 samples per channel and reads up to 38,400 samples for the picture, with up to
  76,800 samples for the X-trigger search. This covers the complete TIME range through 384 kHz.
  Above 384 kHz, the longest displayed window is 38,400 samples divided by the sample rate
  (50 ms at 768 kHz). SWEEP, SYNC and the fallback tone still use the requested TIME. The renderer
  thins long traces to at most 4096 points. The trigger search uses the full-rate capture.
- An unpatched axis uses the corresponding fallback signal. X is a sine at two cycles per TIME
  window (399.05 Hz at the default 5.012 ms). XY and Polar use a continuous Y sine at 1.51 times
  the X frequency, starting a quarter turn ahead. Oscilloscope draws X alone. Dual trace uses a
  Y triangle at the X frequency.
- Oscilloscope and Dual trace wait for a complete window at startup, after RESET and after a
  sample-rate change. XY and Polar free-run with the newest samples as soon as two are available.
  The time modes prefer the newest complete external TRIG window, then the newest X crossing with
  a complete window in the last two window lengths of available history. If neither is available,
  they draw the newest complete window. See "Scope Trace trigger level, SWEEP, SYNC and RESET".
- The mode name is drawn on the panel under the MODE knob (`ScopeModeReadout`). MODE is a
  snap switch with four positions (0 to 3); the param, the knob range and the seqlock
  payload all carry it unchanged.
- Persistence: the trace is drawn as strokes into the node's CRT energy field (`depositPath`). Each
  render decays the field by `0.5 + 0.48 * DECAY`, then tone-maps it with k = 1.6. The graticule goes
  on top, not into the field.
- BEAM is the width of the beam and nothing more. The spot is `crt::BeamSpot::Shape::Round` with
  `sigma = 0.5 + 2.5 x BEAM` px at 480 rows: 0.5 px at BEAM 0, 1.5 px at the default 0.4, 3 px at
  BEAM 1. The energy gain is `kScopeBeamGain` = 2.6 at 480 rows or fewer, times
  `max(1, height / 480)` above that, so a wider beam spreads the same light over more
  pixels and its peak is lower. (Before this, BEAM scaled the energy by
  `0.6 + 0.8 x BEAM` and the spot was a thin two-tap linear one.) The 2.6 was chosen so that a
  horizontal or vertical line at the default BEAM 0.4 has about the brightest pixel the old gain gave it,
  and that is all it holds. `tests/bus_test.cpp` draws the same line with the old law and the new,
  slides it through 16 sub-pixel positions and takes the mean of the brightest pixel. At BEAM 0.4 that
  is 1.013 times the old one for a horizontal line and 1.003 for a vertical line, and a diagonal is 0.81
  (the old two-tap spot lit diagonals more). Away from 0.4 the peak is not held. Against the old
  default line (the old BEAM 0.4 patch, horizontal line), BEAM 0 peaks about 2.6 times as bright and
  BEAM 1 about half as bright (2.567 and 0.511 in `tests/bus_test.cpp`). Against each old patch at its
  own BEAM, the horizontal line's brightest pixel is 3.9 times the old one at BEAM 0 and 0.34 at BEAM 1
  (3.936 and 0.336 in the same test).
  The default beam carries about 2.8 times the old light in total, because it is wider. An old patch
  meets the new beam at the BEAM it was saved with, not at 0.4; those figures are in "Behaviour changes
  for old patches" below.
- Frame height: the sigma and the gain both scale by `max(1, height / 480)`, with the sigma capped at
  8 px (`scopeBeamScale` and `scopeBeamSigmaPx` in `src/video_engine.hpp`), so the beam keeps the same
  width as a fraction of the picture at any size from 480 rows up (a 1080-row frame uses a sigma of
  1.125 to 6.75 px). A spot k times wider spreads each pixel of path over k times the rows, so the gain
  goes up k times to keep the peak where it was. A frame under 480 rows keeps the 480-row size, so
  the beam is not thinner than 0.5 px.
- DWELL (beam dwell, 0 to 1, default 0.5) says how a stroke's energy is shared along the trace. For a
  stroke of `len` pixels, with `base = 0.25 x INTENSITY x Z x gain`:
  `perPx = min(base x pow(meanLen / max(len, 0.25), DWELL), 16 x base)`, and the stroke deposits
  `perPx x max(len, 0.5)`. `meanLen` is the mean length of the window's drawable segments (at least
  0.5 px), taken for each trace in Dual Trace. At DWELL 0 every pixel of path gets `base`, so the
  trace is even. At DWELL 1 every stroke gets the same energy whatever its length, as a CRT beam at
  constant current does: a slow stretch glows and a fast one is dim. A slow stretch can outshine the
  even level by 16 times at most. Because the law is relative to the window's own mean, running the
  whole figure faster leaves its average brightness per pixel where it was, and only the spread along
  the trace changes. The 0.5 px floor on the stroke length makes a stopped beam burn a dot, which
  energy in proportion to length never drew. The Deflection Yoke and Scan Processor do not use this law.
- BLOOM: the shared `crt::Glow`, added before the tone map.
- A node reached twice in one pass reuses its frame, so the trail advances once
  per pass.

### Scope Trace controls and CV

Saved patches and presets address params, inputs and outputs by number, so ids are only ever
appended; `ScopeTrace.cpp` pins them with `static_assert`s. Params 0 to 11, inputs 0 to 5 and the
VIDEO_BUS output keep the ids, ranges and defaults they always had (the BEAM tooltip now reads
"Beam width"). The new ids are params 12 to 21, inputs 6 to 11 and outputs 1 and 2 (the light is
unchanged). A later change appended params 22 to 27 (the attenuverters for DWELL, INTENSITY, DECAY,
BEAM, BLOOM and trigger level) and inputs 12 to 17 (their CV jacks), in that order; a patch saved
before them loads with the new attenuverters at +100 % and the new jacks unpatched, so it draws as it did.

| Control | Param (range, default) | CV input | Attenuverter (label, param) | Value used |
|---|---|---|---|---|
| MODE | 0 (snap 0 to 3, 0) | none | none | XY Lissajous, Oscilloscope, Dual trace, Polar |
| X SCALE | 1 (0 to 2, 0.85) | X_SCALE, 6 | X SCL, 12 | `clamp(knob + att x V/5, 0, 2)` |
| Y SCALE | 2 (0 to 2, 0.85) | Y_SCALE, 7 | Y SCL, 13 | `clamp(knob + att x V/5, 0, 2)` |
| X POS | 3 (-1 to 1, 0) | X_POS, 9 | X POS, 15 | `clamp(knob + att x V/5, -1, 1)` |
| Y POS | 4 (-1 to 1, 0) | Y_POS, 10 | Y POS, 16 | `clamp(knob + att x V/5, -1, 1)` |
| TIME | 5 (0 to 1, 0.35) | TIME, 3 | TIME, 17 | `clamp(knob + att x V/10, 0, 1)`, then the window |
| BEAM | 6 (0 to 1, 0.4) | BEAM, 15 | BEAM, 25 | beam width: `sigma = 0.5 + 2.5 x clamp(knob + att x V/10, 0, 1)` px at 480 rows |
| DECAY | 7 (0 to 1, 0.65) | DECAY, 14 | DECAY, 24 | persistence: `clamp(knob + att x V/10, 0, 1)` |
| HUE | 8 (0 to 1, 0.32) | HUE, 11 | HUE, 18 | `knob + att x V/10`, wrapped into [0, 1) |
| INTENSITY | 9 (0 to 2, 1.2) | INTENSITY, 13 | INTENS, 23 | beam intensity: `clamp(knob + att x V/5, 0, 2)` |
| ROTATE | 10 (-1 to 1, 0) | ROTATION, 8 | ROT, 14 | `knob + att x V/5`, wrapped into [-1, 1) (see below) |
| BLOOM | 11 (0 to 2, 0) | BLOOM, 16 | BLOOM, 26 | glow: `clamp(knob + att x V/5, 0, 2)` |
| (brightness) | none | Z, 2 | Z, 19 | unpatched 1; patched `clamp(1 - max(att, 0) + att x V/5, 0, 2)` |
| TRIG LVL | 20 (-5 to +5 V, 0) | TRIG_LEVEL, 17 | LEVEL, 27 | `clamp(knob + att x V, -5, 5)` volts, see below |
| DWELL | 21 (0 to 1, 0.5) | DWELL, 12 | DWELL, 22 | `clamp(knob + att x V/10, 0, 1)`: how much brighter the beam is where it moves slowly, see the DWELL bullet above |

CV maths lives in `src/cv_param.hpp` (`rasterlab_cv`); `process()` and the tests call the same
functions. Each attenuverter runs from -100 % to +100 % and defaults to +100 %. An unpatched jack reads
0 V, so at the defaults a patch with no CV cable draws exactly what it drew before. Scales, positions,
rotation, INTENSITY and BLOOM move 1/5 of a unit per volt (as on the Deflection Yoke), so +-5 V adds +-1
(INTENSITY and BLOOM run 0 to 2, so 10 V sweeps their whole knob). TIME, HUE, DWELL, DECAY and BEAM
move 1/10 per volt, so 0 to 10 V sweeps the whole knob. The trigger level is already in volts, so its
CV adds volts one for one and the sum stays within +-5 V. There is no smoothing: every jack is read
once per sample. NaN and infinite inputs are treated as 0 V. The TIME jack already worked this way
(knob + V x 0.1), so +100 % reproduces it. HUE wraps instead of clamping, because a colour wheel has
no end: a negative sum comes round from the top, and a knob at 1.0 wraps to 0, which is the same colour.

ROTATE wraps instead of clamping (`rasterlab_cv::modulatedTurn`, `wrapTurn`). The knob runs -1 to +1,
which is -180 to +180 degrees, one full turn being 2 units, so 10 V of CV travel (at +100 %) is one
full turn. Past either end the angle comes round again: +1 and -1 are the same angle, so the picture
does not jump. A steadily rising CV, such as a ramp or saw, spins the picture continuously, and the
knob sets the starting angle. The wrap is floor-based, so negative and large sums work, and a NaN or
infinite sum gives 0. The renderer wraps the same way (`depositScopeTrace`), so the value it receives
is safe even from a caller that did not. Only Scope Trace's rotation changed; `ScopeTraceParams`
is the only user of that field, and the Display, Feedback and Deflection Yoke code paths do not share it.

The Z jack keeps its meaning at +100 %: 0 V blanks, 5 V is full brightness, 10 V is double (bit-identical
to the old `clamp(V/5, 0, 2)`). A smaller positive setting lifts the floor (at 50 %, 0 V is half
bright; 5 V is full at any positive setting), and 0 % leaves the beam full. A negative setting inverts,
fully at -100 % (0 V is full and 5 V blanks); at -50 %, 5 V leaves the beam half bright. With nothing
patched into Z the beam is always full.

### Scope Trace trigger level, SWEEP, SYNC and RESET

- TRIG LVL (-5 to +5 V, default 0) sets level L. The TRIG jack arms at or below L and fires at or
  above L + 10 mV, so 0/10 V gates work at the default level. The first high sample of an already
  high cable does not trigger. Unplugging TRIG invalidates its earlier edges. Each fresh edge marks
  a possible start for the time-mode picture, even during sweep holdoff. A marked window becomes
  drawable after its remaining samples arrive and appears on the next render. With no complete
  external window in the capture buffer, the renderer looks for an X crossing that arms at or
  below L − 0.25 V and fires at or above L + 0.25 V.
- SWEEP rises from -5 V toward +5 V over TIME, then returns to -5 V. SYNC is a 10 V pulse at each
  sweep start. Its nominal duration is 1 ms or half the TIME window, whichever is shorter, and its
  edges fall on audio samples. Both outputs run in all four modes. An edge during the ramp is ignored by SWEEP and SYNC. At the end of a ramp another edge
  can start the next one immediately. With no edge, one idle TIME window elapses before auto-start.
  The sweep follows TRIG when patched and otherwise uses the X signal with thresholds L and
  L + 10 mV. With X and TRIG both unpatched at L = 0, the demo sweep starts once per TIME window
  without an idle interval (241 samples per ramp at the default TIME and 48 kHz). The drawn
  window uses the independent trigger search above.
- RESET arms at or below 0.1 V and fires at or above 2 V. On the edge sample it clears captured
  samples and trigger history, restarts both fallback phases and starts a fresh SWEEP and SYNC.
  The next render clears the old phosphor. The renderer checks both an instance id and a RESET
  serial, so a new module always starts with clean phosphor even on a reused bus, and a same-instance
  data load preserves the trail. Neither the id nor the RESET serial is saved.

### Scope Trace panel

The panel is 20 HP (101.6 mm; it was 12 HP). Small controls and jacks sit on eight columns 12.7 mm
apart, columns 0 to 7 from the left. The four large knobs sit on four columns 25.4 mm apart, each
centred over a pair of the eight columns. Rows are centre y in mm from the top of the panel.

| Row | y | Contents, left to right |
|---|---|---|
| Large knobs | 30 | MODE (the mode name is drawn under it), X SCALE, Y SCALE, ROTATE |
| Small knobs | 50 | X POS, Y POS, TIME, DWELL, INTENSITY (labelled INTENS), HUE, DECAY, BEAM |
| Attenuverters | 68 | X SCL, Y SCL, ROT, X POS, Y POS, TIME, HUE, Z |
| CV jacks | 80 | one under each attenuverter, each labelled CV |
| Small knobs | 97.5 | TRIG LVL (column 0), BLOOM (1) |
| Attenuverters, second set | 94 | columns 2 to 7: DWELL, INTENS, DECAY, BEAM, BLOOM, LEVEL |
| CV jacks, second set | 106 | one under each, labelled CV |
| Signal jacks | 119 | X IN, Y IN, TRIG, RESET, SIG light, SWEEP, SYNC, BUS |

TILT (beam tilt) is a later phase of `docs/scope-trace-audit.md`. It has no param yet, and when it
arrives it takes the next free id (28 and up) and a free spot. The six new CV pairs took the free
columns 2 to 7 below the TRIG LVL and BLOOM row, and the signal jack row moved from 112 to 119 mm
(the panel stays 20 HP wide and exactly 128.5 mm tall). The LEVEL pair modulates the trigger level
and the BLOOM pair modulates BLOOM; their knobs stay in columns 0 and 1. The sketch of this layout is
at `docs/scope-trace-cv-panel.png`. DWELL took
column 3 of the second small-knob row, the slot that was kept for it. The trigger-level row is at
97.5 mm, not 96, so the two-line TRIG LVL label clears the CV jacks above it. The CV jacks sit under
their attenuverters, not under the knobs they modulate; each attenuverter's label names its
control. The INTENSITY knob is labelled INTENS (its tooltip still says Intensity). The full word is
15.8 mm wide, and beside the 10.6 mm DWELL label on a 12.7 mm pitch the two would overlap by
0.5 mm; INTENS is 11.2 mm wide and clears it. SWEEP, SYNC and BUS sit on black output plates
(SWEEP's is wider to fit its label), the same as the other modules.

The two main signal inputs, X IN and Y IN, sit in outlined plates: the output plates' size (9.2 x
11.8 mm), unfilled, with a 0.35 mm dark outline and the label in dark text inside, below the jack.
They used to be plain jacks labelled X/A and Y/B above the jack, directly under the X SCL and Y SCL CV
jacks in the same two columns, and signals were patched into those by mistake. A plate with its
label below the jack is the one thing in the column that reads as the signal input. Their
tooltips read "X in / trace A" and "Y in / trace B" (A and B are the two traces of Dual Trace). TRIG
and RESET stay plain jacks with the label above, and the SIG light and the three output plates are as
before. The two plates are 3.5 mm apart, X IN's is 1.75 mm from the left edge of the panel (BUS's is
1.75 mm from the right), and both stand 6.5 mm below the TRIG LVL and BLOOM knobs above them. Only the
drawing, the label text and the two tooltips changed: the input ids, and every other id, are as they
were.

### Dual LFO Chaos

- CHAOS selects the speed of a Lorenz attractor (sigma 10, rho 28, beta 8/3),
  stepped with RK4 once per audio sample. Speed runs from 0.5 to 32 time units
  per second on a log scale. The X and Y outputs are the attractor's x and y,
  scaled to +/-1 before the output range.
- RATE A and RATE B are exponential (0.01 to 20 Hz). The 1 V/oct inputs are limited to
  ±10 V, and the effective rates are capped at 40 Hz. Phases advance in double precision.
  The unscaled A sine phase-modulates B by up to 1.7 radians.
- CHAOS CV adds 0.1 per volt to the normalized speed control before limiting it to 0–1.
  SLEW applies a one-pole filter to X and Y with up to a 0.2 s time constant.
- An A wrap latches the current smoothed X into S&H and starts a 1 ms, 10 V CLK pulse.
  RANGE affects the five modulation outputs. The CLK low level is always 0 V.
- RESET sets the two phases to 0 and 0.25 cycles. Initialize returns the entire module
  to its initial state. Patches store both phases, the three Lorenz coordinates, the smoothed
  X and Y, the held sample and the remaining clock time.

### Behaviour changes for old patches

- Deflection Yoke (2026-11-08 rebuild): the picture is now drawn as scanlines (LINES, default 240), with dark gaps
  between lines and a 59.94 Hz field with dark flyback. Deflection is twice as large (full scale is
  half the width), and zoom runs from 0.02 to 4 (was 0.05 to 2, and the CV term is doubled). X and Y
  pass through the COIL lowpass (default 3 kHz), so high tones deflect less. Clamp extends the source
  with its edge colour instead of pinning the corners. New params (LINES, SPOT, COIL, PERSIST, GLOW)
  are appended after EDGE. Old patches keep their values for old params, and get the defaults for
  new ones (PERSIST 0.35, GLOW 0.4), so they gain a trail and glow. The old sine-pattern LFO is
  gone, RATE is an exponential audio-rate oscillator, and X/Y BEND inputs carry deflection signals.
  A patch with bend at 0 and depth at 0 looks the same, apart from scanlines and glow.
- Deflection Yoke (2026-11-09 rework): the module gained an S coil, a WAVE per coil, H and V SIZE and a CV jack
  for nearly every control (see "Deflection Yoke"). New params (ids 19 to 27) and inputs (ids 7 to 28) are
  appended and default to neutral, so a saved patch loads with the S coil off, both SIZE at 1 and sine
  waves, and renders the same frames as before. That was checked byte for byte, feeding the renderer one
  fixed signal, with the new controls at their neutral settings and with a saved-patch set (X 0.85,
  DEPTH 0.55, RATE 0.35), built at -O2 and with the plugin's flags. Through the module itself (driven
  offline, with no Rack running), the signals that reach the ring are bit for bit those of the old code
  when the compiler follows strict floating-point rules. With the plugin's `-funsafe-math-optimizations`
  the neutral case is still identical, but a saved patch, a busy one and one with audio-rate cables differ
  in about a quarter of their samples by one or two float ulps (at most 6e-8 on a signal peaking at 0.43),
  because the compiler groups the sums of the old and new code differently. That is rounding, not a change
  in the algorithm. The panel is wider:
  20 HP (101.6 mm) instead of 12 HP (60.96 mm), at the same 128.5 mm height. A patch saved with the 12 HP
  panel can have the module overlap its right-hand neighbours until it is moved. Every old control kept its
  id and is still on the panel, under new labels: X DEFL and Y DEFL are the AMT knobs under H COIL and
  V COIL, X RATE and Y RATE the RATE knobs under them, and the audio-rate deflection inputs are their IN
  jacks. The RATE knobs now reach 20 kHz (they stopped at 8 kHz). A saved knob value keeps its exact Hz,
  but its pointer sits at a different angle, because the same travel now covers a longer range. A fresh
  module starts at DEPTH 0.5, H amount 0.75 and 60 Hz on all three coils (it was DEPTH 0, amount 0 and
  28.3 Hz, which drew the plain picture); a saved patch keeps its own values. RESET clears four phases (it
  cleared three), and the module data gains "sPhase". The six presets were rewritten to store every param,
  and six new ones were added. The signal ring has a fourth channel for the S coil, so its static memory
  grows from 24 to 32 MiB.
- Dual LFO Chaos: RATE knobs read as exponential Hz. A saved RATE value from the
  old linear 0 to 12 Hz scale is read as a knob position, so it will run at a
  different rate. Factory presets encode their intended frequencies on the current scale.
  Patches with the old two-dimensional chaos state start at the deterministic Lorenz seed.
- Scope Trace: the strokes now use the shared CRT beam layer, sampled at 1 px of beam travel (was
  0.5 px) and with the shared glow, so the look is close to the old one. TIME now means the window length (1 to 100 ms), not a decimation
  factor, so the old display does not line up with the new one. The old
  fallback advanced about 34 times slower than its stated 0.18 to 2.9 Hz. It now
  runs at 399.05 Hz at the default TIME (two cycles per window of 5.012 ms).
  The CV and sweep phase appends params 12 to 20 (eight attenuverters and TRIG LVL), inputs 6 to 11
  and the SWEEP and SYNC outputs after the old ids. An old patch loads the defaults (attenuverters
  +100 %, TRIG LVL 0 V, new jacks unpatched), which draw today's picture. Three things differ.
  The panel went from 12 to 20 HP in 4fde1ef, which is already in the base, and phase 2
  does not change the width. Rack does not push neighbouring modules aside, so in an old
  12 HP patch the Scope Trace overlaps whatever sat to its right by 8 HP until one of them
  is moved. The TRIG
  jack thresholds changed from 0.1 V and 2 V to the trigger level L and L + 10 mV (L = 0 V by
  default): a 0/10 V gate still fires on every gate, but a pulse whose low level stays between 0 V and
  0.1 V no longer re-arms, a pulse peaking between 10 mV and 2 V now fires, and a bipolar signal
  fires on every rising crossing of the level. RESET now also wipes the phosphor trail, which is
  visible only at the moment of a RESET.
- Scope Trace (phase 2, the beam): the module appends one param, DWELL (id 21, default 0.5), and BEAM
  now sets the width of the beam instead of scaling its energy. A new module starts at DWELL 0.5, but an
  old patch loads DWELL 0: Rack restores only the param ids a saved file contains, and an old file has no
  id 21, so `ScopeTrace::paramsFromJson` sets DWELL to 0 before the restore (a DWELL the file does hold
  still wins, and Initialize does not come through there and gives 0.5). An old patch therefore keeps
  its even trace and its own BEAM. `tests/bus_test.cpp` cannot check that override, because the test
  build has no Rack SDK and cannot construct the module. The five presets store their own DWELL (0.6,
  0.35, 0.35, 0.6, 0.5) and kept their BEAM. BEAM now means a true Gaussian width, so an old patch draws differently at the
  BEAM it was saved with. The spot is a round Gaussian with a sigma from 0.5 px (BEAM 0) to 3 px
  (BEAM 1) at 480 rows, where the old spot was always two taps wide (0.35 px), and the gain is 2.6 (times
  `max(1, height / 480)` above 480 rows) where the old one was `0.6 + 0.8 x BEAM`. Per pixel of path the new line carries 4.3,
  2.8 and 1.9 times the old light at BEAM 0, 0.4 and 1 (`2.6 / (0.6 + 0.8 x BEAM)`). Most of that is
  width, not peak. Measured on a line and averaged over 16 sub-pixel positions, the brightest pixel is
  3.9 times the old one at BEAM 0 (the spot is 1.4 times as wide as before, 0.50 px against 0.35 px, so the light lands in the
  peak), 1.01 times for a horizontal line and 1.00 for a vertical one at BEAM 0.4 (a diagonal is 0.81;
  the line is about 4.2 times wider) and 0.34 times at BEAM 1 (about 8.4 times wider, and 1.9 times the
  light). The total light is what adds up where strokes overlap, under a long DECAY and in BLOOM, so a
  busy old patch can read brighter overall at the default BEAM although no single line is brighter at
  its centre. A thinner BEAM now draws a brighter line and a wider one a dimmer line, where BEAM used to
  scale the whole trace. At DWELL above 0 (a new module, the presets) the trace is brighter where the
  beam moves slowly (the turns of a sine, the corners of a Lissajous) and dimmer where it moves fast;
  DWELL 0 is the even trace of the old code. A stopped beam, such as a held or repeated sample, now
  burns a dot at any DWELL where it drew nothing before. The INTENSITY knob's panel label is now
  INTENS, to make room for DWELL. If no signal ring slot is free, the module now warns once in the Rack
  log and tries again about once a second; it used to draw nothing, without a word.

## Scan Processor

The module appears in Rack as VRU–02 Scan Processor; the slug, file and type names are `ScanProcessor`.

Code: `src/ScanProcessor.cpp` (module, panel, signal side), `ScanProcessorParams` and
`ScanProcessorSignalChannel` in `src/video_engine.hpp`, the node in `src/video_bus.{hpp,cpp}`, and
`renderScanProcessorFrame` in `src/video_graph_renderer.cpp`. The module is a scan processor of the
kind built in the early 1970s: the picture's brightness is summed
into the vertical deflection of each scanline, so bright areas lift the raster lines and the lines
bunch and spread. It is built on the shared CRT beam layer. Line Field is unchanged.

### Original flat scan

Each scanline is one continuous beam stroke across the source. For a point at ramp `r` along line
`k` (line ramp `L = (k + 0.5) / N`), in screen units (0 to 1 spans the picture):

- `x = H POS + H WIDTH (r + DEFLECT X)`
- `y = V POS + V HEIGHT (L + DEFLECT Y) - LUMA GAIN x luma(r, L)`

Luma is the source averaged over the rows of the line's band (an area average), bilinear in x.
When there are more lines than source rows, it is bilinear in y instead, so there are no steps.
One segment per scan column joins neighbouring points, and each segment is deposited with
`crt::depositPath`. Overlapping lines add light, and a steep lift is dimmer, as in the beam model.

Scan-time behaviour, pinned by `testScanProcessorScanTimePinned` in `tests/bus_test.cpp`. Source luma displaces each scanline
at the real position of each point on it: with a static byte ramp on LIFT IN and no deflection, line k at column x sits
LUMA GAIN x height x luma(x) above its nominal row, and the measured positions agree to 0.23 px (worst case over 384 line
positions, test limit 0.3 px). DEFLECT X is read at each point's own scan time: with a ramp over the field window on the
ring, the left end of each line is where the signal is at that line's scan time, to 0.33 px (test limit 0.5 px; the ramp moves
the lines up to 90 px over the field). The lift is read unrounded when "Full precision between modules" is on and as bytes
when it is off (see "Precision").

- **Scan space.** The beam is drawn with lines as rows and the sweep along columns, so the spot is
  Gaussian across the line (default sigma 0.22 x line pitch, at least 0.3 px). The row kernel reaches
  four rows on either side, for a maximum of nine taps. 90 DEG exchanges the final output axes.
  ANGLE turns the sweep before projection.
- **Energy.** Each segment deposits `0.8 x pitch x INTENSITY x Z factor`, with the same calibration
  as the Deflection Yoke, so brightness is the same whatever the line count. The Z factor is
  `(1 + Z-INTENSITY x (2 luma - 1)) x max(0, 1 + beam Z)`. Beam Z is the Z input, read at audio rate:
  -5 V turns the beam off, 0 V leaves it alone, +5 V doubles it. The monochrome beam is a green/white
  phosphor. COLOR takes the beam colour from the source at each point instead.
- **Scan timing.** DEFLECT X, DEFLECT Y, BLANK and beam Z are read from the signal ring at each point's
  scan time, `(k + r) x line time`, in a field of the chosen line count. While a complete field is
  unavailable or the scan is slow, each captured sample retains its own field phase. With an
  audio-rate input patched, a segment needs samples for both endpoints before it can emit light.
  A module that initially has no signal ring retries once per second.
- **Lift source.** `luma(r, L)` in the `y` formula normally comes from the same picture the line is drawn
  from. With LIFT IN patched it comes from that second picture instead (`ScanProcessorParams::liftBusId`),
  built the same way (band average or bilinear, then bilinear in x). The brightness (`Z-INTENSITY`) and
  the colour still use the BUS IN picture. This lets a round outline keep its shape while its texture
  changes: put the outline on LIFT IN and the textured picture on BUS IN, or the other way round. The
  renderer reads the lift picture as a second borrowed frame in `renderNode`. If LIFT IN is
  unpatched, empty, or this module's own bus, `liftBusId` is 0 and nothing changes: the output is
  byte-identical to the module before LIFT IN (golden hashes in `tests/bus_test.cpp`). A lift picture that
  loops back to this node returns `Status::Cycle`, as for the other second inputs.
- **Blank.** The input gate is high above 1 V. A point with an interpolated gate above 0.5 contributes zero energy. Each segment averages the energy at its two ends.
- **Persistence and glow.** The shared phosphor, as the Deflection Yoke: the field decays by
  `0.9 x PERSIST` each render, then `crt::Glow` and `crt::toneMap` (k = 1.6).
- **Threads.** Points are computed per line in parallel (each thread has its own row buffer).
  The deposit splits the scan rows into bands, so no two threads write one pixel.

### Controls and IDs

`src/scan_processor_layout.hpp` places the 39 HP panel. Its first three columns hold the main controls,
the audio-rate inputs and the two picture inputs. Each control in the banks on the right sits above
its bipolar attenuverter and CV input. The live readout below the preset shows the count after CV.
The original two outputs, ids 0 and 1, publish the same bus token. The SIG light (id 0) indicates an active BUS IN source.

| Param ids | Controls in stored order |
| --- | --- |
| 0–5 | Lift gain, horizontal position, width, vertical position, height, line preset |
| 6–11 | Level, transpose, source colour, Z gain, persistence, glow |
| 12–15 | Count override, spot, slow step, 3D enable |
| 16–24 | Tilt, yaw, roll, depth, perspective, distance, pivot X, Y and Z |
| 25–32 | Visibility, transmission, black level, gamma, bipolar, invert, smoothing, detail |
| 33–39 | Sweep, angle, sampling, timebase, red, green and blue decay |
| 40–61 | Amounts for inputs 10–31 in jack id order |
| 62–68 | DCU mode, split, A height multiplier, A zoom, A pivots X and Y, A picture phase |
| 69–77 | B width, height, position X and Y, zoom, level, pivots X and Y, picture phase |
| 78–83 | White rescan, pedestal, squeeze compensation, historical blank, manual cue, ANGLE CV as cue |
| 84–102 | Independent cue offsets switch, then A and B offsets for width, height, X, Y, zoom, level, pivots X and Y, and phase |

| Input ids | Signals in stored order |
| --- | --- |
| 0–4 | BUS IN, lift gain CV, X, Y, blank |
| 5–9 | Level, horizontal and vertical position, beam Z, LIFT IN |
| 10–16 | Width, height, count, spot, persistence, glow, Z gain |
| 17–25 | Tilt, yaw, roll, depth, perspective, distance, pivot X, Y and Z |
| 26–31 | Transmission, black, gamma, smooth, detail, sweep angle |

The first twelve params and first ten inputs retain their defaults, ranges and ids. BUS IN defaults
to bus 1 when open. An explicit cable from the module's own output to BUS IN reports CYCLE.
If the open bus-1 default resolves to the module's output, it stays empty. Lift and position CV
add one unit per 5 V, level adds 0.3 per volt. A new input adds
`volts × AMT × (max − min) / 5` and the sum stops at the knob limits. COUNT at detent 7 starts from
the original line preset (128, 256, 525 or 1050). Detents 8 through 1050 set the count directly.
COUNT CV offsets that base in both cases. Requests below 8 from older direct bus callers retain
the original 16-line fallback.

The audio thread writes X, Y, blank and Z to the four signal channels at every sample. X and Y
use the original 3 kHz coil filters unless the XY sweep reads them as absolute coordinates. At
±5 V they supply ±0.5 in raster units. Z is in units of 5 V, clamped to −1 through 2. The existing CV
paths run every sample. The new camera, lift shaping, timing, sweep and spot settings refresh every
32 samples. COUNT and the original beam and picture controls are evaluated every sample.
The shared video clock always reads `args.frame`. A change of line count, speed or audio rate
restarts the rolling capture, which can use existing samples on the new clock. SLOW lengthens the
X, Y, Z and BLANK scan up to 128 times. BUS IN and LIFT IN pictures continue to update each render.

### Sweep and surface geometry in 2.8

`src/scan_surface.hpp` works in units of one screen height. The width-to-height ratio scales X before
a rotation and scales it back afterwards. The renderer chooses one of three point builders per band.

- The original flat path keeps the previous arithmetic for unmodified pictures. The extra depth and
  visibility buffers are unused here. A different count, spot or timebase can still use this path.
- WRAP samples the picture rows as in the flat model and changes the coordinates of the sweep.
  ZIGZAG reverses signal time on odd lines while storing points left to right for the depth mesh.
  RAYS uses the row as angle and the column as radius. RINGS exchanges them. SPIRAL sets normalized
  radius to `(line + across) / lines`. XY reads each patched coordinate as `0.5 + input / 10 V`
  before scaling. Either open jack keeps its original raster coordinate.
- TRACE on an angled, polar or XY sweep samples the picture and optional height map bilinearly under
  the path. It skips the row buffers. An out-of-picture sample is blank. In the other sweep modes X
  and Y deflect the beam after the picture lookup. In XY they address the lookup itself.

The profile is the brightness of LIFT IN, or BUS IN when it lifts itself. Subtract BLACK, normalize
by `1 − BLACK`, clamp to 0 through 1 and raise to `1 / GAMMA`. INVERT takes the complement. BI maps
the result to −1 through 1. A prefix sum per sweep supplies symmetric smoothing and the local average
for DETAIL. The latter adds back the original height minus this short average. TRACE RINGS filters
across the closed seam. TRACE SPIRAL takes its filter neighborhood from adjacent turns where
they meet, with open ends at the start and finish. WRAP profiles have open ends. The beam colour
and Z gain continue to use BUS IN.

In 3D the profile times LIFT times DEPTH is the surface height. The view rotates about its adjustable
pivot in X, Y, Z order. The angles are stored in turns and shown in degrees. Positive Z points at the
viewer. The perspective scale is `1 / (1 − LENS × Z / DIST)`. A denominator below 1/12 clips that
point and any segment reaching it. FLAT uses the original vertical lift. A rotated, polar, XY or
3D sweep uses a round Gaussian spot limited to 3 px sigma and at most 17 taps per axis, so vertical
stretches have the same weight profile as horizontal ones. The 90 DEG transpose still follows the entire drawing pass.

`src/scan_visibility.hpp` fills triangles between neighbouring projected lines into an invisible
depth buffer. Rays close the last strip onto the first. The stored value is Z times the perspective
scale, which varies linearly across a projected triangle. A stroke ignores its own adjacent strips.
HIDE rejects portions behind the surface. VEIL attenuates those portions by PASS. At full transmission
the depth pass is skipped. Long segments get up to 64 visibility samples and share their original
energy among the pieces. Workers own disjoint rows for both depth and light, skipping whole blocks
of a line when its bounds miss their rows. A fresh energy field receives the new light in TIMED
mode. The shared exposure rule from the Yoke applies the three decay times before glow and tone mapping.

### Display Control Unit

The right-click **Display Control Unit** menu adds a raster-control workflow to VRU–02. Off uses
the original signal paths and axis transpose. The menu controls are Rack parameters stored in
patches and presets. A only assigns every original scan line to A. A split assigns lines by
their source-row centres and the adjustable split percentage. Alternate lines assigns the first
original line to A and the next to B, even when the path is folded or rotated. Both groups deposit
into the same CRT energy field before persistence, glow and tone mapping.

For each group, multiply width and signed height by its uniform zoom. Scale and invert the raster
about the two pivots, then add H and V position. Set a pivot at 50% for a centred flip, or leave it
at 0% to pin an edge. The lift and 3D paths use the same in-plane controls. A's bipolar height
multiplier works on the panel HEIGHT value. B's height has a −2 to +2 range. At zero, raster height
collapses into one line at the pivot while lift and independent steering can still give it shape.
Horizontal picture phase offsets the wrapped source lookup, including LIFT IN, before deflection.
It lets one group travel through the picture with the raster held still. 90 DEG turns the result
clockwise, carrying a top/bottom split to the right/left of the display. To divide the original
picture into left and right sections, feed it through a quarter-turn counterclockwise in Rotator
before the Scan Processor and switch Scan Processor to 90 DEG.

**White luma rescan** weights the white beam by source luma and the Black pedestal. Z IN,
Z GAIN, blank and group level still act on the beam. The pedestal is the remaining fraction of
beam energy on a black pixel, so 0% gives black and 100% gives a uniform white beam. Squeeze
compensation reduces light as the projected raster area contracts, with a finite floor for the
collapsed line. **Historical BLANK polarity** gives an unblanked beam above 3 V and a cut beam
at or below 3 V when patched. An open cable unblanks the beam.

HEIGHT CV adds two height units per +5 V at full AMT and traverses zero. WIDTH CV adds four units
per +5 V at full AMT, and DEPTH CV adds three units of uniform zoom. DEPTH on the panel still
controls 3D lift. H POS and V POS retain one screen dimension per +5 V, and LEVEL retains 0.3
per volt. PIVOT X/Y CV feed DCU pivot offsets, with the panel PIVOT knobs available for 3D.
A mono cable broadcasts to both groups and a two-channel cable provides independent A and B values.
Per-jack AMT is shared between channels. The 14-value auxiliary bank shares X/Y/Z/BLANK's commit
stamp. It captures the six final geometry and intensity controls for each group and the common cue
on every audio sample. Pivot CV updates with the bus settings; saved pivot and phase endpoints
follow the sampled cue. The same rolling capture handles slow sweeps and partial fields. Each slot
allocates the bank once on a non-audio thread and can reuse it after release. After a slot shortage,
the audio thread retries the slot and the renderer prepares its bank if needed.

**Cue** previews the two ends at 0% and 100% in manual mode. Preview turns off cue CV.
The manual slider interpolates between the ends. By default
A and B travel towards each other's settings. **Use independent cue offsets** makes each group's
100% state its own base plus the offsets specified in **Group A end offsets** and **Group B end
offsets**. Select **ANGLE CV as cue** to add a 0–10 V cue to the manual slider. This reserves the
ANGLE jack for the cue while the panel ANGLE knob continues to turn the sweep.

- For a ramp hold or reversal, take Scan Sync DOWN or ACROSS through a sample-and-hold or an
  offset/attenuverter before a DCU input. Use an offset of +10 V and gain −1 for a reversed 0–10 V
  ramp. For absolute positioning, switch to XY and shift ACROSS or DOWN to −5…+5 V before X or Y.
  A dual-axis joystick or two offsets patched to H/V POS move the raster, or patch them to X/Y
  in XY to locate the beam directly.
- For a repeating marquee, put Rotator upstream of BUS IN, set EDGE to Repeat and sweep Rotator
  X or Y with a slow ramp. Use the independent horizontal picture phases for A/B offsets on that
  moving source. For different pictures in the split, combine them upstream with Bus Mixer and
  a mask, or place two Scan Processors on different branches and combine their pictures afterward.
- A triggered envelope into ANGLE CV can run the cue. An audio envelope into LEVEL can vary the
  current group's intensity; its audio waveform into Z moves brightness point by point. Use
  Colorizer downstream of white rescan to colour the finished luminance.

Scan Sync's clock comes from Rack's sample counter. Match the line count and SLOW, including any
COUNT CV changes, when a cable needs to line up with the sweep. A 48 kHz engine supplies roughly
three samples per line at x1, interpolation fills the space between them, and SLOW gives a
patched waveform more samples per line. Source pictures update at the render cadence. Cable CV,
a software CRT energy field and sampled bus pictures have their own resolution and timing limits.
The module has no input for composite video sync and cannot genlock an external analog camera or
monitor directly.

The raster controls follow the original Display Control Unit and its application examples.
[Rutt/Etra Video Synthesizer Operator's Manual, pp. 5–7, 17–20, 22](https://vasulka.org/archive/Artists5/Rutt-E/VidSynthCont.pdf)
and [Bill Etra's system overview, p. 3](https://vasulka.org/archive/Artists2/Etra%2CBill/general.pdf).

### Tests and benchmark

- `tests/scan_processor_module_test.cpp` exercises the real module and Scan Sync, the legacy ids,
  every new attenuverter, the shared clock up to 384 kHz, projection, lift filtering, visibility,
  colour, blanking, XY, TRACE and precision. It also checks ring allocation retry, startup and
  slow-scan coverage, retained pulse timing and both orders of a return through Frame Delay.
  DCU tests use Scan Sync DOWN against a white stripe at x1 and x8, and check the split, line parity,
  quarter-turn, signed-height collapse, independent poly CV and cue endpoints, rescan, historical
  blank and loading a legacy preset after a DCU preset.
  `tests/render_patch_test.py` drives demos 11 to 13 twice through the real render service and checks
  that the frames move and repeat exactly.
- `make test` checks: flat grey gives 128 evenly spaced, straight lines at the line pitch; a bright
  square lifts the interior lines by LUMA GAIN x luma (32 px measured against 32 px expected); a
  ramp that converges lines gives a brighter bunch than the same energy spread over the pitch (2.4x
  measured); a negative H WIDTH mirrors the bar; ROTATE 90 on a square raster equals the transpose
  of the plain picture; BLANK high gives a black screen; beam Z at -5 V gives a black screen, and +5 V
  at INTENSITY 0.5 gives the same beam energy as 0 V at INTENSITY 1; DEFLECT Y at 1 kHz and 2 kHz gives
  8 and 16 ripples per field, the expected f x visible time (8.14 and 16.27), with the expected
  displacement.
- `make bench`: a 448 x 640 frame at 256 lines takes about 3.2 ms (median, X and Y deflection, on the
  development Mac). The 1050-line case at 576 x 720 takes about 7.5 ms.

## Video Player

Code: `src/VideoPlayer.cpp` (module and 12 HP panel), `src/video_player_engine.{hpp,cpp}` (worker
thread, transport, yt-dlp, loop), `src/video_player_core.{hpp,cpp}` (pure helpers: link and path
classification, YouTube ID, cache path, yt-dlp lookup and arguments, the transport state machine,
status messages, saved settings), `src/video_player_decoder.hpp` (the decoder interface),
`src/video_player_decoder_mac.mm` (AVAssetReader) and `src/video_player_decoder_stub.cpp` (every
other platform: a status message, no crash). The module plays a local file or a YouTube link and puts
the picture on the video bus, and the clip's own soundtrack on the L and R outputs.
`src/video_player_audio.hpp` holds the soundtrack hand-off.

Decisions:

- **Threads.** One worker thread per module opens files, runs yt-dlp, decodes and keeps the playback
  clock. `process()` only calls the engine's lock-free setters (play toggle, stop, loop, speed) and
  getters (`hasFrame`, `isPlaying`, `endCount`), so the audio thread never waits on a file, a child
  process or a lock. The UI thread reads a copy of the state (`snapshot()`) once per drawn frame.
- **Soundtrack (2.1.0).** `FrameSource` has four non-pure calls with silent defaults: `openAudio(rate)`,
  `audioChannels()`, `seekAudio(seconds)` and `readAudio(buffer, frames)`. The AVFoundation decoder
  uses a second `AVAssetReader` with a float PCM track output, which also resamples to Rack's rate and
  reduces anything wider than stereo to two channels; no audio track means `openAudio` returns false
  and the module is silent, with no message. The worker (never the audio thread) reads ahead into an
  `AudioRing` of 2^17 stereo frames, keeping about half a second queued. `process()` calls
  `audioFrame()`, which reads the ring at the SPEED ratio with linear interpolation and never locks or
  allocates. Mono is copied to both sides in the worker.
  - Realigning (seek, loop wrap, start, drift correction) calls `AudioRing::flush()`: it records the
    ring head as a mark and bumps a generation counter. The audio thread sees the new generation,
    fades out over 4 ms on what it was playing (it reads only as far as the mark), jumps to the mark
    and fades in. The worker never rewrites data behind the reader.
  - Sync follows the picture's wall clock. The sound's timeline is mapped onto the picture's
    (`audioOffset_`, `audioHeadLocal_`). Every worker step compares what has played with `mediaNow()`
    and realigns when they differ in the same direction by more than 80 ms
    (`EngineOptions::audioDriftSeconds`) for 200 ms. This avoids resetting during Rack's
    normal block-by-block processing. Realignments are at least 0.5 s apart. A change of Rack's sample rate also realigns, reopening the track at the new rate.
  - Silent while paused, stopped, ended, and at speed 0 (SPEED clamps to 0.25 in the engine, so only
    the reader itself can reach 0). Reverse play does not exist. A ring that runs dry ramps the level
    down over the last 4 ms and gives silence, counted by `audioUnderruns()`. The sound ending before
    the picture also just goes silent.
  - Full scale is +-1 in the engine and +-5 V at the jacks.
  - YouTube needs nothing extra: the single-file `best[ext=mp4][vcodec^=avc1]` format is a muxed
    file that already contains audio, so ffmpeg is not involved either way.
- **Pixels.** Frames go into an external frame slot (`video_external_frame.hpp`), and `process()`
  publishes only the slot id on the bus, as Syphon In does. With no frame the bus is cleared, so a
  removed video or decode error clears the picture. Frames are scaled down to 960 px on the long
  side. The decoder uses the track's pixel dimensions, applies quarter-turn rotation and rounds
  output dimensions to even pixels. It does not correct non-square pixel aspect ratios. If all 64 slots are taken the module still runs, without a picture.
- **Decoder.** AVAssetReader, reached through `FrameSource`, so `make test` runs the whole engine
  against a fake decoder. The decoder creates no thread. Decoding runs on the module's worker thread
  (`engine.cpp:167`) through `decodeSome()`, called from `step()` (`engine.cpp:379`). The track
  lookup, `loadTracksWithMediaType`, waits up to five seconds per track on the worker. With
  `RASTERLAB_SYPHON=1`, the default on Apple silicon, the build targets macOS 12.0 or later (`Makefile:23` and `Makefile:102`). MKV and WebM are refused by file extension with a plain message,
  before any decoding.
- **Transport.** Play toggles (button or rising edge). Stop returns to the first frame and shows it.
  Play after the end restarts from the first frame. With LOOP off the clip stops at the end and holds
  the last frame. With LOOP on it wraps: the decoder rewinds while 8 decoded frames are still waiting
  and each pass has its own timeline offset, so the wrap shows no pause. END fires once per end of
  clip, including each wrap. The last picture holds for its reported sample duration, including
  variable-rate and single-frame clips. If that duration is missing, the decoder's video-track end
  gives the hold time when available, then the engine falls back to the previous frame interval
  or 1/30 s. The picture defines the endpoint even when the audio track is longer.
  Stop takes priority over Play on the same Rack sample. Play edges after Stop toggle as usual.
  Bypass mutes the outputs and clears the video bus while playback continues in the background.
  LOOP is on when the button is lit or the gate is high. SPEED is
  0.25x to 2x on an exponential knob with 1 V per doubling.
- **Seek.** Click or drag the thin progress line in the readout to move around the clip. A 10 px
  strip over the line takes a plain left press (no modifier keys) while a clip is loaded; every other
  press falls through, so the module still drags and the menu still opens. The pointer position
  becomes a clip time along the line, and a drag keeps seeking. `Engine::requestSeek` keeps only the
  newest target, in a flag next to the load request but separate from it: a fast drag skips the
  targets the worker never reached, and a seek never cancels a download. The worker moves the
  decoder (`FrameSource::seek`; AVAssetReader cannot reposition, so the Mac decoder starts a new
  reader with a `timeRange`), then shows the first frame at or after the target. If the target is
  in the last held frame, the Mac decoder can show that frame starting at the requested time.
  Playing keeps playing from there. Paused stays Paused with the new frame. Ready and Ended become
  Paused so Play continues from the sought spot. A seek never fires END and is dropped when a new
  video starts loading. The target stops just before the video track end when available. With
  incomplete timing metadata, the worker can step back and retry. An empty result can fall back
  to the first frame. A frame decode failure clears the picture and shows an error.
  Positions stay relative to the clip start, also when the file's first frame is not at 0. The
  decision: a drag on the line, not a new control. It needs no new panel element or SVG change, and
  the position is not saved in the patch.
- **YouTube.** yt-dlp is found in `/opt/homebrew/bin`, then `/usr/local/bin`, then PATH. The format
  is `best[ext=mp4][vcodec^=avc1][height<=1080]` with `--no-playlist`: one H.264 file that
  AVFoundation plays and no ffmpeg merge. It is saved as `<video ID>.mp4` in
  `asset::user("VideoResearchUnit-video-cache")` and reused on later loads. If a cached copy
  fails to decode, reloading the link can download a replacement. A failed replacement leaves
  the old cache entry in place. The menu's link field also accepts explicit file paths and existing
  relative paths. Other text shows a message and leaves the current source in place. When
  yt-dlp's last line says YouTube refused the request ("HTTP Error 403", `youtubeFailureMayPass`), the
  engine runs yt-dlp again: up to three runs for one link, two seconds apart
  (`EngineOptions::youtubeAttempts`, `youtubeRetryWaitSeconds`). YouTube refuses a download now and
  then that works a moment later, and yt-dlp does not retry a 403 itself. Every other failure is
  shown after the first run. A new source or removing the module ends the pause at once. A missing
  yt-dlp, a failed download and
  "YouTube has no single-file MP4 (H.264) version of this video, so it cannot be played here. Try another video."
  each give a plain message. YouTube often offers a single-file MP4 only up to 360p (not tested
  against a real video), because higher resolutions come as separate video and audio files that need
  ffmpeg to join.
- **Saved state.** The patch stores the bus id and `source` (none, file or youtube), `filePath` and
  `youtubeUrl`. Loading a patch reopens the source and never starts playback. The source and its
  path are saved when a load is requested (`engine.cpp:191-192`), so a missing file keeps its path.
  The file check runs only in `loadSource` (`engine.cpp:466`), for a queued load (`engine.cpp:306`).
  It gives a persistent error, `File not found: <path>`. Only a new load (`engine.cpp:426`) or a
  clear (`engine.cpp:303`) removes it. Reset removes the video.
- **Tests.** `tests/video_player_test.cpp` covers the core helpers. `tests/video_player_engine_test.cpp`
  runs the engine with a fake decoder and fake yt-dlp scripts, so nothing needs yt-dlp installed:
  play, pause, stop, loop and end-of-clip, the wrap timing, speed, a missing file, MKV and WebM,
  URL against file path, finding yt-dlp (missing, search order), download, cache reuse and failures,
  stopping yt-dlp when the module is deleted, clearing and replacing a source, no free frame slot,
  and saving and restoring state. The seek tests cover a seek while playing, paused, from Ready and
  after the end, a flood of targets (only the first and the newest reach the decoder), a target at
  and past the end, a decoder that fails or finds no frame, no video, a load or a download in
  progress, a loop wrap after a seek, no END pulse, and a clip whose first frame is not at 0.
  The soundtrack tests use a fake decoder that plays a sine whose phase follows clip time, and pull
  frames at 48 kHz like Rack: the pitch at 1x, 2x and 0.5x, a stereo pair staying stereo, silence
  when paused, stopped or before Play, no click larger than a threshold at a pause, a seek (playing
  and paused) or a loop wrap, a mono clip on both sides, a clip with no audio track, a soundtrack
  shorter than the picture, and a decoder that stalls (underrun, counted, no click).
  Dragging on the real panel is not covered; it needs a running Rack.

## Camera (VRU–41)

`src/Camera.cpp` publishes a private Syphon picture on its own bus. The engine reads the freeze button
and gate, retries the bus id without waiting, and publishes an external-frame slot number.
The widget's step owns the client and frame-store writes. Each module can mirror or hold its
own picture; a held frame survives device unplug, suspension and catalogue restarts until the user
un-freezes or selects another camera. FIT uses the graph's existing resampler into a renderer-owned
buffer (no per-pass heap allocation), honours non-square pixel aspect ratios (such as 720 × 576 and
720 × 480) while keeping square-pixel paths bit-identical, and centres the result on opaque black.
With FIT off the external-frame path fills the raster as it does for Syphon In. The offline renderer
links a stub client and presents an empty Camera bus. All seven status readouts (`LIVE`, `WAITING`,
`NO CAMERA`, `NO PERMISSION`, `NO PICTURE`, `NO FREE SLOT`, `HELPER FAILED`) are sized to fit whole
within the readout box, checked against Nunito-Bold font metrics (`scripts/check-camera-readout.py`).

`helpers/CameraMain.mm` builds into `helpers/VRU Camera.app`. The host opens the signed app via
LaunchServices whenever the host process has a bundle identifier and the helper bundle exists (a
missing helper reports `HELPER FAILED`). Capture separates session control (`sessionQueue`) from
sample-buffer conversion and publishing (`frameQueue`), drains `frameQueue` synchronously after
`stopRunning`, guards device configuration with `@try/@catch/@finally`, holds the device lock across
`commitConfiguration` and `startRunning`, reads back the actual mode and pixel aspect ratio, and
falls back through ranked candidate modes and default device settings before reporting `NO PICTURE`.
Mode choice (`src/camera_mode.hpp`) is a pure function weighing size and rate together (25, 30, 50 and
60 fps), filtering to video media only and preferring progressive 8-bit formats on ties. The helper
publishes through a private `RLSyphonOpenGLServer` (`RLSyphonServerOptionIsPrivate`), passes the
sanitized property-list-safe server description through bounded, `O_NOFOLLOW`-validated control files
(256 KiB cap, class-checked fields), holds an `NSProcessInfo` activity while capturing, and writes
status only on change plus a ~1 s heartbeat. Default camera latches once when capture starts until the
user chooses again or the device disappears. Shared format ownership follows the order modules joined
that device's session. Leases last 30 s to survive modal dialogs and window drags, with an explicit
quit request when the last subscriber leaves and clean shutdown (1.5 s fallback hard exit) on quit,
idle timeout, `SIGTERM` and host exit. Launch failures and hung workers (stale heartbeat while locked,
verified by `proc_pidpath` before signalling) are bounded to three retries before reporting
`HELPER FAILED` with a **Try again** action. See [Syphon implementation notes](syphon.md#camera-helper).

`make` and `make test-package` run `scripts/check-camera-boundary.py` (with self-test) on both
`plugin.dylib` and `Frameworks/RLSyphon.framework` to reject camera capture, authorisation, CMIO,
CoreMediaIO and ContinuityCapture symbols and links. `make test` and `make test-package` run the
signed helper with `--test-pattern` to verify responsible-process attribution, private server
transport, format ownership, UI-stall lease survival, malformed control files, failure budgets and
clean lifetime without opening a camera. `make tsan` stresses the Camera handoff across the UI, engine
and renderer with an in-process frame fixture.

### Focus (VRU–24)

A single-input processor, bus node type `Focus` carrying `FocusParams` (focus, smear, sharp, converge,
mix). `Focus.cpp` publishes the controls at sample rate. An open BUS IN reads bus 1, which stays empty
if Focus itself owns it. A cabled inactive source emits an empty processor hint so Bus Mixer can
start a return loop with Frame Delay on either side of Focus. A direct self-patch publishes a
cycle with SIG off. Bypass clears the owned bus and forwards BUS IN or the open-input token 1.
Focus retries a missing bus every 256 samples and treats nonfinite control CV as zero modulation.

`renderFocusFrame` uses separable
running-sum filters in `src/focus_filter.hpp`: box windows with fractional ends, two passes each, so
the kernel is a triangle. Order: CONVERGE (red and blue shifted by up to 3% of the width, linear
sampling) while the rows are loaded, then FOCUS (radius up to 6% of the width, rows then columns),
then SMEAR (rows only, a window of 80% behind and 20% ahead, up to 15% of the width in all), then
SHARP (unsharp mask, radius 0.4% of the width with a one-pixel minimum, amount 3 × SHARP), then
MIX against the source. When MIX is 0 or every effect is 0, the renderer copies the source frame
without filtering. Horizontal jobs process four rows at once, and vertical jobs work in 64-column
strips. Scratch planes grow when more pixels are needed, with a third plane for SHARP. Row scratch
depends on width, the largest active filter window and the number of jobs, and column scratch depends
on width. `tests/focus_module_test.cpp` checks routing, bypass, slot recovery and nonfinite CV.
`tests/focus_test.cpp` (in `make test`, also `focus_test <dir> bench` for
timings) checks identity at zero, MIX, FOCUS reach in x and y, the SMEAR tail and that lines stay
apart, SHARP overshoot, CONVERGE direction, and writes `focus_contact_sheet.png`.

### Video Probe (VRU–26)

Picture to voltage, the first module that reads a bus and gives back CV and audio. It publishes nothing to the bus
and has no bus output. `VideoProbe.cpp` owns the knobs, jacks and the preview widget; `src/video_probe_math.hpp`
(namespace `video_probe`, no Rack types) is the per-sample maths and the hand-off, tested by
`tests/video_probe_test.cpp` (in `make test`).

- Frame path. The widget requests a 320 x 240 picture (`kW`, `kH`) from the shared render service.
  `Analyzer::analyze()` turns each successful delivery into four summed-area tables (red, green, blue,
  luma 77/150/29 over 256, as `uint32`), the mean brightness (AVG) and the change from the previous frame's
  luma (MOTION, mean absolute difference times 8, so 12.5% reads 10 V). MOTION is zero on the first delivery
  after a bus change or a signal gap. The same picture is shown in the preview. About 3.7 MB for three slots,
  allocated in the constructor.
- Hand-off. `TripleBuffer` has three `Frame` slots and one atomic index. The widget fills its own slot and
  `publish()` swaps it with the middle slot; `process()` calls `readIndex()` and takes the middle slot only when
  it is marked new. Neither side ever touches a slot the other holds, there is no lock and no allocation, and
  `process()` always reads the latest complete frame. The test runs a writer thread against a reader and checks
  that no frame is torn and none arrives out of order.
- Video to audio. The picture holds still between pictures (about 60 a second, one picture late), and each
  output sample is the picture's brightness along the path that X and Y trace. A sawtooth on X across a left
  to right ramp gives a sawtooth on LUMA at the same frequency, LUMA = X + 5 V, 10 V peak to peak with an
  offset of 5 V. A sawtooth on X at f across N vertical bars gives a tone at N times f. `tests/video_probe_test.cpp`
  checks both: on the ramp LUMA is within 0.05 V of X + 5 V (measured worst case 0.029 V, from the 8-bit ramp
  and the bilinear read), and N = 5 bars at 40 Hz give 5 rising mid-level crossings per cycle with the
  strongest harmonic of f at the fifth.
- FRAME. A fixed 10 V pulse, 1 ms long (48 samples at 48 kHz, the length of Scope Trace's SYNC), each time
  `process()` takes a picture it has not read before (`TripleBuffer::readIndex(bool& fresh)`,
  `FrameClock`). Two pictures published before `process()` looks give one pulse; no new picture gives none.
  A repeat draw or a render that holds an older picture does not trigger FRAME. FRAME reports deliveries
  from the render service, independently of the SCAN clock, LINES and SLOW. The pulse starts on the same engine
  sample that takes the new picture. X, Y, SCAN and SMOOTH can change the read between pulses. A Rack cable
  introduces one engine sample of delay to the receiving module.
- Sampler. X and Y are knob plus AMT times jack, clamped to +/-5 V, which spans the picture (+5 V on Y is the
  top). At each sample `sample()` averages the square of half-width `halfWidthPx(SIZE)` (0.5 px at SIZE 0, so
  exactly bilinear between pixel centres, up to 120 px at SIZE 1, squared taper) with four reads of each table
  in double precision. Near an edge the square is cut and the average is over what is left. SMOOTH is a one-pole
  slew (off at 0, time constant 0.5 ms growing to 1 s) on LUMA, R, G and B. GATE compares the unsmoothed luma
  of the same patch against LEVEL on every audio sample. The hysteresis margin is 0.03 on either side in the
  middle of LEVEL's range and narrows near the ends. Black always closes the gate and white always opens it.
- Delivery and hold. With hidden rendering enabled, the widget's `step()` takes finished pictures even when
  the preview is out of view. The render service caps hidden UI ticks at 30 Hz when no consumer draws.
  With hidden rendering and the render thread both off, `draw()` feeds the Probe. After 250 ms without a draw,
  the Probe holds LUMA, R, G, B, AVG, MOTION and GATE until a fresh delivery. In either mode, a confirmed
  signal loss or bypass also holds those voltages and clears SIG. A pulse already started runs to its
  normal end. Bypass stops the Probe's render requests. Update rates depend on Rack's UI and render settings.
- One render, not two. The probe asks the render service for its picture with `mayDerive` set. With "Render video
  on its own thread" on, while a Display, Syphon Out or API reader has the same bus drawn larger in the same 4:3
  shape, the service does not draw the graph again at 320 x 240: it averages the larger picture down
  (`src/frame_downsample.hpp`, a box average). The probe's values are then those of the larger picture made small,
  which differ a little from the graph drawn small (a Scan Processor's lines are finer at 1080 rows than at 240).
  When the larger consumer goes, the bus is drawn at 320 x 240 again. The UI-driven modes ignore the flag.
  `tests/render_derive_test.cpp`.
- Panel (20 HP): the preview at the top (58.7 x 44 mm), a row of X, Y, SIZE, SMOOTH and LEVEL knobs at y 76, AMT
  trimmers for X and Y and the SIG light at y 90, the X, Y and BUS IN jacks at y 103, and eight outputs on plates
  at y 119 (LUMA, R, G, B, AVG, MOTION, GATE, FRAME), 11.8 mm apart on 11.2 mm plates, MOTION and FRAME in smaller type.
- Params 0–6 are X, Y, SIZE, SMOOTH, LEVEL, X AMT and Y AMT. SCAN, LINES and SLOW are IDs 7–9.
  Older patches and presets that omit them load with SCAN off, LINES 240 and SLOW x1. The four factory
  presets in `presets/VideoProbe/` explicitly store these defaults. Inputs are BUS IN, X and Y. Outputs
  are in the panel order above. IDs are append-only.

### Vector Osc (VRU–25)

CV and audio only: no video bus, no frames. It is the signal source that `docs/scope-trace-audit.md`
asks for ("Vector Osc"), so Scope Trace stays a sink. `VectorOsc.cpp` reads the knobs and jacks, and
`src/vector_osc_math.hpp` (namespace `vector_osc`, no Rack types) does the work in `Engine::process`.

- CV (added in 2.5.0). Every knob except FREQ has a CV jack and an attenuverter, laid out from
  `src/vector_osc_layout.hpp` (16 HP; the panel was 12 HP, and Rack does not push neighbours aside, so in an
  older patch it overlaps a module placed straight after it until one of them is moved). The sums are the
  `...WithCv` functions in `vector_osc_math.hpp`: value = knob + volts x amount x scale, then the knob's own
  limits. Scales: RATIO 1 step a volt (rounded to whole steps), PHASE 0.1 turn a volt, DETUNE, WAVE and LEVEL
  0.1 a volt, FINE and Y WAVE 0.2 a volt, VOICES 0.7 a volt. The attenuverters default to 1, where the
  RATIO, PHASE, DETUNE and WAVE sums are the old expressions value for value (`tests/vector_osc_test.cpp`
  checks this), and a patch saved before them loads them at that default. Ids are append-only: params
  `RATIO_CV_PARAM`, `PHASE_CV_PARAM`, `DETUNE_CV_PARAM`, `WAVE_CV_PARAM`, `FINE_CV_PARAM`, `VOICES_CV_PARAM`,
  `WAVE_Y_CV_PARAM`, `LEVEL_CV_PARAM` after `LEVEL_PARAM`; inputs `FINE_INPUT`, `VOICES_INPUT`,
  `WAVE_Y_INPUT`, `LEVEL_INPUT` after `SYNC_INPUT`. V/OCT has no attenuverter. VOICES can change from sample
  to sample. While detuned, a voice that drops out keeps its phase and rejoins from there. At zero detune
  every voice, including inactive ones, follows the lead voice.
- Two sides, X and Y, each the average of 1 to 8 voices. X runs at FREQ (C4 times 2 to the knob plus
  V/OCT, 0.06 Hz to 8 kHz). Y runs at X times RATIO; the RATIO knob is a snap list of 19 whole and simple
  ratios (`kRatios`), the RATIO jack adds whole steps (1 V per step) and FINE multiplies by up to plus or
  minus one semitone with a signed square taper. The FINE readout and entry use semitones. X and Y
  use a shared double-precision base increment and apply the 0.45 turns per sample cap independently.
  RATIO and FINE change the speed of the free-running Y phase. PHASE (turns, plus 10 V per turn from
  its jack) offsets Y; at 1:1 after SYNC, sine and a quarter turn give a circle.
- Voice k of n has frequency base times 2 to the (DETUNE squared times spread), spread running evenly from
  minus 1 to plus 1 (a single voice sits at 0), so DETUNE 1 puts the outer voices an octave away. Each
  voice's starting phase also gets DETUNE times a fixed constant (`kSkewX`, `kSkewY`), so the bundle opens
  out at once instead of only after the voices have drifted apart. At DETUNE 0 all voices are identical
  and the average equals one voice. Phases start at 0 on initialization, when loading saved params,
  and on a SYNC edge.
- WAVE runs 0 to 1 through sine, triangle, saw and square with a smoothstep cross-fade between
  neighbours; the saw and square use a polynomial step correction so audio-rate figures stay clean. All four
  shapes start at zero (the square at plus 1) and rise, so the quarter-turn relation holds at any WAVE. Y WAVE
  is added to WAVE for Y only.
- Outputs are plus or minus 5 V times LEVEL for X and Y. Z is brightness following inverse beam speed:
  speed is the step between samples of the unit (X, Y) point before LEVEL, divided by the step of a unit
  circle at X's base frequency. The target voltage is 10 V over 1 plus half the speed squared. A resting
  point gives 10 V, a plain circle 6.7 V, and a fast sweep approaches 0 V. Z starts at 10 V after reset and
  lags speed changes with a 2 ms time constant.
- Param, input and output ids are append-only. `tests/vector_osc_test.cpp` (in `make test`) checks the
  circle and its radius, 8 voices against 1 at DETUNE 0 for five wave settings, ranges over a grid of
  settings including NaN and out-of-range values, equal samples after reset, the wave ends, the Z levels
  and the ratio table. `tests/vector_osc_module_test.cpp` checks the real Rack module's FINE entry,
  preset loading and SYNC. Six presets with all AMT values are in `presets/VectorOsc/`.

### Octoscillator (VRU–23)

Added in the private 2.12.0 build, so it is in the first public release, 2.0.0. CV-only: no video bus, texture, frame or signal-ring allocation. Eight
independent Lorenz trajectories (sigma 10, rho 28, beta 8/3) expose X, Y and centered Z, giving
24 mono Rack voltage outputs. A ninth trajectory supplies common movement. RELATE is a convex
blend of each local coordinate with the corresponding common coordinate. At RELATE 1 each
channel takes the common XYZ values directly, then applies its depth and offset. Local trajectories
keep advancing throughout the blend.

`src/octoscillator_math.hpp` owns fixed-size state and pure voltage maths. RK4 advances at Rack's
audio rate, subdividing time steps to at most 0.01 Lorenz time units. SPEED is an exponential time
multiplier (1/256 to 128). SPREAD distributes eight local rates evenly across a four-octave span
at maximum. Each RATE adds ±2 octaves, with final speed bounded to 1/1024–128. The 128× ceiling
sets the integration speed. The rate of swings and crossings depends on the coordinate and the
trajectory, with no single periodic frequency or lock to the raster clock. Staggered Doubling uses
87.5% SPREAD and local RATE offsets from −1.75 to +1.75 octaves, giving successive local rates in
a 2:1 ratio.

SPEED CV adds one octave per volt, and RELATE CV adds 10 percentage points per volt. The module
reads both CVs and the knobs at startup and on each tick of the 32-sample divider. RESET is
evaluated every sample, trips on a rising crossing at 2 V and rearms at 0.1 V or below. It restarts all nine
trajectories at distinct settled seeds while leaving the controls in place. Integration and all
24 output voltages update every sample.

X and Y use tanh scaling at 22 and 28. Z subtracts 25 before tanh scaling at 22. Per-channel DEPTH
(default 0.5) and master LEVEL scale the excursion around the midpoint. RANGE selects nominal
bounds of ±5 V, 0–5 V or ±1 V before per-channel OFFSET (−5 to +5 V). Actual peaks depend on the
motion and depth. A final ±10 V guard bounds emitted CV. At zero depth, unipolar mode holds its
2.5 V midpoint plus OFFSET. The green/red indicator per channel shows the sign and magnitude of the
blended X before depth and offset, sampled every 256 audio samples. Bypass extinguishes the lights.

Panel is 36 HP: a global control/input row, then eight channel strips, each RATE/DEPTH/OFFSET
above X/Y/Z output plates. Tooltip names include channel numbers. There are no hidden output
channel banks or polyphonic-only outputs.

Patch JSON saves all nine XYZ states under `trajectories`, the control divider phase under
`controlClock`, the last sampled controls under `heldControls` when available, and the RESET
Schmitt trigger state under `resetState`. A save copies a coherent snapshot from one audio sample.
The audio thread can skip snapshot publication while a reader copies the previous sample. Old
trajectory-only patches still restore valid states and sample controls on the first active sample.
Invalid trajectories are ignored, invalid held controls are read afresh, and the engine replaces
invalid integration state with the corresponding seed. Exact continuation from the saved sample
requires matching future parameter values, input voltages and sample rate.

Video use: patch directly into other modules' CV inputs, never BUS inputs. For example X1 to
Shapes TURN, Y2 to Color Lab HUE and Z3 to Video Mixer controls. Shapes and many colour parameters
are sampled per frame, so faster movement can alias; Deflection Yoke and Scan Processor capture
selected controls at scan time. Ordinary CV compatibility does not promise every destination
responds within the raster. Existing module IDs/slugs are unchanged.

`make test` includes `build/octoscillator_test`: integration versus a finer-step reference, all
coordinates at 8/44.1/48/96 kHz, bounds and invalid inputs, independent seeds, exact RELATE endpoints
and midpoint, rate laws, output ranges/offsets, deterministic state restoration and reset. The
Rack-SDK module test also checks exact voltage continuation through a CV change, RESET edges after
load, bypass lights, malformed and legacy JSON and all eight Staggered Doubling rates.
