# Video Research Unit

Video Research Unit (VRU) is a video synthesizer you patch in VCV Rack 2. It is one plugin with 41
modules, numbered VRU–01 to VRU–41. Rack's module browser lists them under the brand
"Video Research Unit". Sources make a picture. Processors bend, color and mix it. Display or Syphon
Out shows it. CV from any Rack module can drive the CV inputs. Video Probe turns a picture into CV.
Raster and Waveform Sampler make pictures from CV.

This is version 2.9.0. It has been tested only on Apple silicon Macs.

## Modules

| No. | Module | What it does |
| --- | --- | --- |
| VRU–01 | [Deflection Yoke](#vru01-deflection-yoke) | Bends the raster of a picture with audio-rate deflection signals. |
| VRU–02 | [Scan Processor](#vru02-scan-processor) | Draws a picture in lines, rings or XY sweeps. A second picture can lift the lines into a 3D surface. |
| VRU–03 | [Scope Trace](#vru03-scope-trace) | An oscilloscope and Lissajous source for audio and CV, with phosphor persistence. |
| VRU–04 | [Line Field](#vru04-line-field) | Turns a picture into a field of scan lines raised like a relief. |
| VRU–05 | [Video Oscillator](#vru05-video-oscillator) | Three oscillators that make bars, rows and test patterns, with sound outputs. |
| VRU–06 | [Ramps](#vru06-ramps) | Two layers of grey ramps: horizontal, vertical, radial and angular. |
| VRU–07 | [Video Player](#vru07-video-player) | Plays a video file or a YouTube source, with its soundtrack. |
| VRU–08 | [Syphon In](#vru08-syphon-in) | Receives pictures from other Mac applications through Syphon. |
| VRU–09 | [Color Lab](#vru09-color-lab) | Shifts hue, saturation, brightness and contrast, and posterizes or solarizes. |
| VRU–10 | [Colorizer](#vru10-colorizer) | Maps brightness onto a four-stop color gradient. |
| VRU–11 | [Wave Shaper](#vru11-wave-shaper) | Folds, mirrors and quantizes the brightness of a picture. |
| VRU–12 | [Keyer](#vru12-keyer) | Cuts a matte from a picture by brightness. |
| VRU–13 | [Bus Mixer](#vru13-bus-mixer) | Mixes two pictures: mix, add, multiply, screen, difference, max or matte. |
| VRU–14 | [Feedback](#vru14-feedback) | Feeds a picture back into itself with zoom, turn, shift and hue. |
| VRU–15 | [Freeze Frame](#vru15-freeze-frame) | Holds or strobes a picture. |
| VRU–16 | [Display](#vru16-display) | Shows a picture, full screen if you like, and saves stills and movies. |
| VRU–17 | [Syphon Out](#vru17-syphon-out) | Sends a picture to other Mac applications through Syphon. |
| VRU–18 | [Dual LFO Chaos](#vru18-dual-lfo-chaos) | Two LFOs and a chaos source for CV. |
| VRU–19 | [1V CV Out](#vru19-1v-cv-out) | Scales Rack CV to the ranges video hardware expects. |
| VRU–20 | [Rotator](#vru20-rotator) | Turns, zooms, slides and folds a picture into a kaleidoscope. |
| VRU–21 | [Shapes](#vru21-shapes) | Draws a polygon, star or circle, alone, tiled or in a ring. |
| VRU–22 | [Video Mixer](#vru22-video-mixer) | Four pictures with color, dissolves, wipes and keys. |
| VRU–23 | [Octoscillator](#vru23-octoscillator) | Eight chaotic CV sources with 24 outputs. |
| VRU–24 | [Focus](#vru24-focus) | Softens, smears, sharpens and misconverges a picture. |
| VRU–25 | [Vector Osc](#vru25-vector-osc) | A pair of oscillators that draw moving figures on Scope Trace. |
| VRU–26 | [Video Probe](#vru26-video-probe) | Reads brightness and color from a picture as CV. |
| VRU–27 | [Frame Delay](#vru27-frame-delay) | Shows a picture a few frames late, so a picture can loop through it. |
| VRU–28 | [Scan Sync](#vru28-scan-sync) | Pulses and ramps that follow the picture and its lines. |
| VRU–29 | [Raster](#vru29-raster) | Paints ordinary signals into a picture, line by line. |
| VRU–30 | [Coordinate Processor](#vru30-coordinate-processor) | Generates and transforms picture coordinates. |
| VRU–31 | [Color Components](#vru31-color-components) | Splits and joins RGB, luma and two colour differences. |
| VRU–32 | [Video Arithmetic](#vru32-video-arithmetic) | Combines signed video signals and adjusts their levels. |
| VRU–33 | [Matrix Mixer](#vru33-matrix-mixer) | Makes three separately controlled signed mixes. |
| VRU–34 | [Chroma Keyer](#vru34-chroma-keyer) | Replaces selected colours and supplies a matte. |
| VRU–35 | [Video Filter](#vru35-video-filter) | Splits spatial detail into three signed layers and draws a mono outline. |
| VRU–36 | [Band Separator](#vru36-band-separator) | Splits dark, middle and light values into pictures or masks. |
| VRU–37 | [Video Logic](#vru37-video-logic) | Turns pictures into three bit planes and combines, colors or clocks them. |
| VRU–38 | [Waveform Sampler](#vru38-waveform-sampler) | Captures audio or CV and reads it as a signed picture or contour. |
| VRU–39 | [Texture Generator](#vru39-texture-generator) | Makes repeatable grey or colour noise with independent grain dimensions and drift. |
| VRU–40 | [Video Router](#vru40-video-router) | Routes four sources into two independent switches or brightness stacks. |
| VRU–41 | [Camera](#vru41-camera) | Puts a Mac camera on the video bus. |

They are described in full, grouped by what they do, under [The modules](#the-modules).

## New in 2.9.0

- Twelve new modules, VRU–30 to VRU–41, for 41 in all.
  - Signed video. [Coordinate Processor](#vru30-coordinate-processor),
    [Color Components](#vru31-color-components), [Video Arithmetic](#vru32-video-arithmetic),
    [Matrix Mixer](#vru33-matrix-mixer), [Video Filter](#vru35-video-filter),
    [Band Separator](#vru36-band-separator) and [Video Router](#vru40-video-router) work on pictures as
    signals that can go below black and above white, so they can be added, subtracted, split and joined
    without clipping on the way.
  - Keys and logic. [Chroma Keyer](#vru34-chroma-keyer) replaces chosen colours and supplies a matte.
    [Video Logic](#vru37-video-logic) turns pictures into bit planes and combines, colours or clocks them.
  - Sources. [Waveform Sampler](#vru38-waveform-sampler) reads captured audio or CV as a picture or a
    contour. [Texture Generator](#vru39-texture-generator) makes repeatable grey or colour noise.
    [Camera](#vru41-camera) puts any camera the Mac offers on the video bus.
- Camera uses a small helper application, VRU Camera, inside the plugin folder. The first time you
  choose a camera, macOS asks whether VRU Camera may use it. See [Camera](#vru41-camera).
- Deflection Yoke has SPIN, which turns the whole raster at a set speed, with a CV input and an
  ANGLE input.
- Coordinates can drive Shapes and Ramps, Ramps has signal outputs, and Frame Delay carries signed
  pictures. When one loop is shown at two sizes, Frame Delay now keeps the largest picture.
- A review of all 29 earlier modules fixed a number of defects without changing what existing patches
  draw.
- Eleven new demo patches, 17 to 27, and new presets.
- Every patch saved in 2.8.3 loads and draws as before.

## New in 2.8.3

- Faster rendering. Heavy multi-module patches and a Scope Trace patch drew about 1.2 to 1.5 times faster
  than in 2.8.2, measured at 720×540 and 1440×1080 on Apple silicon. The changes: lock-free render-pool barriers
  with macOS `USER_INITIATED` QoS, zero-copy pooled frame hand-off for Feedback/Frame Delay/Freeze Frame/Syphon,
  a 16-entry Bus Mixer LUT cache, 1D fast paths in Ramps, parallel Scope Trace/Freeze Frame/modulation/float
  conversions, 4-row SIMD horizontal blur in Focus, specialized Rotator/Feedback loops, and faster CRT beam
  splatting, glow, and tone mapping.
- Pictures match 2.8.2 to within rounding, not bit for bit. Most patches differ by one brightness level in a
  few pixels. Feedback loops, keys and folds can enlarge that on isolated pixels. Deflection Yoke, Scan
  Processor, Scope Trace, Focus, Feedback, Rotator and Ramps are the modules affected.
- Fullscreen Display recording: shows a clean top-left breathing red dot and `REC` elapsed-time badge while
  recording (clickable to stop), supports layout-aware `R` (record) and `S` (screenshot) shortcuts (including
  Dvorak/AZERTY/Colemak), keeps bottom controls hidden unless you move to the bottom edge, locks render size
  while recording, and feeds the recorder directly from the render thread to avoid fullscreen transition stutter.

## New in 2.8.2

- Pictures draw faster where a picture is resized, where Rotator folds it, and where Wave Shaper runs
  with "Full precision between modules" on. The pictures themselves are the same as in 2.8.1.
- Keyer now spreads its picture across CPU cores, as most other modules already did, and draws several
  times faster. Its pictures are unchanged too.

## New in 2.8.1

- [Grazing Light](patches/15%20-%20Grazing%20Light.vcv) uses one moving texture to draw a horizon,
  a diamond and a cylinder. [Source and Scan](patches/16%20-%20Source%20and%20Scan.vcv) shows
  the source picture and the horizon side by side.
- [Vasulka Sphere II](patches/14%20-%20Vasulka%20Sphere%20II.vcv) draws a sphere from two scans.
  Press SEL on Display to compare the bent picture on A, the sphere on B and the source disc on C.
  The patch uses only VRU and Rack's Notes module.
- Every knob with exactly three settings is now a labelled switch. Click a word to select it directly
  or click the lever to cycle. The panel highlights the selected word. The four reference switches on Deflection
  Yoke, VISIBILITY on Scan Processor and MODE on Keyer keep their saved values. The existing three-way
  switches on Deflection Yoke, Feedback, Video Mixer and Octoscillator also have clickable labels.

## New in 2.8.0

- [Scan Processor](#vru02-scan-processor) can turn the lifted picture in three dimensions and hide the lines behind a ridge. It can also trace spokes, rings, a spiral or a path drawn by two voltages.
- Set any count from 8 to 1050 lines. Match [Scan Sync](#vru28-scan-sync) to the number under LINES and the same SLOW setting. The four original line presets still work.
- Ten presets and [demos 11 to 13](#demo-patches) explore the new controls. The panel is 39 HP. See [Old patches](#old-patches) for a way to give wider panels room.

## New in 2.7.0

- [Deflection Yoke](#vru01-deflection-yoke) locks each coil and zoom independently to a field or a line.
  A second and third picture can push the beam sideways and up or down. The new controls also cover
  coil response, slow scan, blanking, intensity, retrace and the colour of the trail.
- Five new presets and [demo 10](patches/10%20-%20Locked%20Coils.vcv) show what the controls do.
  The panel is now 37 HP. An older patch with a neighbour immediately on the right may need more space.

## New in 2.6.0

- Display keeps the opening audio while the movie encoder starts. Each take has its own audio buffer,
  so you can restart REC while the previous movie finishes saving.
- Video Mixer safely picks up changes to the ALL averaging option while the patch runs.
- The offline renderer now runs Video Probe and Raster together. Demo 9 shows the reconstructed picture.
- Video Oscillator draws independent rows in parallel. Bars and Rows reuses matching scanlines.
  Test cards update when the pattern, picture size or colour settings change. The feedback control still reads the last picture.
- Focus splits horizontal filtering, vertical filtering and the final mix across the render pool.
  Deflection Yoke and Scan Processor skip short sections of a line that cannot reach the rows being drawn.
- Several modules can read the same finished picture directly. On the audio thread, each bus
  carries only the settings for the module that owns it.
- Rotator and Feedback handle a rounding error at the wrap seam that could crash a high-resolution render.
- The [offline renderer](#seeing-a-patch-without-rack) can report where a patch spends its rendering time.

## New in 2.5.0

- [Vector Osc](#vru25-vector-osc) has a CV jack and an AMT attenuverter for every knob except FREQ, which keeps
  V/OCT. FINE, VOICES, Y WAVE and LEVEL are new jacks; a signal in LEVEL makes the module its own VCA. The panel
  is 16 HP, up from 12.
- [Rotator](#vru20-rotator) has a CV jack for every control: PIVOT X, PIVOT Y, EDGE, FOLDS, STEP and GLIDE are
  new. The word under EDGE, FOLDS, STEP and GLIDE follows the CV. The panel is 17 HP, up from 14, laid out as
  six columns by two rows.
- Heavy patches draw faster. At 1080 lines a patch that took 34 ms a picture takes 21 ms. The Scan Processor,
  Bus Mixer, Wave Shaper, Colorizer and Ramps do less work for each picture, the glow of the beam modules is
  cheaper, and a Mac with 16 or more cores spreads a picture over 12 threads, up from 8. With **Render video on
  its own thread** on, a Video Probe takes its small picture from the Display's larger one and no longer draws
  the chain a second time.
- Shapes can draw on the graphics card using OpenGL. On macOS this is on by default. Display's **Draw Shapes on
  the graphics card** menu setting controls it for all Shapes modules. Shapes reads the picture back from OpenGL
  for CPU processing downstream and uses the CPU renderer whenever OpenGL is unavailable.
- [Frame Delay](#vru27-frame-delay) holds the picture it was showing when FRAMES increases,
  until a newer picture reaches the requested age.
- The SLOW knobs on Video Probe, Raster and Scan Sync move one step for about 25 pixels of drag, where they
  needed over 100.
- If your Mac goes to sleep while a [Display](#vru16-display) picture is full screen, the Display goes back to
  Rack's ordinary window first. Rack's window could be lost after the wake before.
- Display REC takes the newest finished picture at each frame's deadline.
- Display holds the last complete picture when a bus read is interrupted, including reads of a mixer input, a
  lift picture or a modulation picture.
- Display remembers the last picture size you chose across Rack restarts. New Displays and older patches
  without a saved size use that choice, 720 lines at first. A Display with a saved size keeps its own.
- Video Player retries a YouTube download when yt-dlp reports HTTP 403.
- In a patch saved by an earlier version, Vector Osc and Rotator are wider than they were, so each overlaps a
  module placed straight after it until you move one. Nothing else about an old patch changes: with no cable
  in the new jacks, every picture is the same as before.

## New in 2.4.0

- The [Video Oscillator](#vru05-video-oscillator) has a third oscillator, C, with its own FREQ, WAVE, RANGE,
  LOCK and LEVEL.
- Every oscillator has a V/OCT input and a sound output, so the picture and the tone come from the same
  oscillator.
- A new SNOW position on PATTERN draws television static.
- Double-click the picture on a [Display](#vru16-display) to see it full screen. Click or press Esc to come back.
- A picture can become a signal and a signal can become a picture, on the video clock. [Video Probe](#vru26-video-probe)
  has a new SCAN switch and LINES knob: with SCAN on and nothing in X and Y it reads the picture as a raster, one
  sample at a time, left to right and top to bottom. A new module, [Raster](#vru29-raster) (VRU–29), paints
  signals back into a picture the same way. These are for low line counts, for audio, and for processing a
  picture's signal through other modules: at SLOW x1 a line has only about 3 samples at 48 kHz, so the picture is 3
  columns wide; a SLOW knob on Video Probe, Raster and Scan Sync makes it sharper by making it slower (x32 is about 98
  columns and one picture every half second). They are not a full-resolution path. Demo patch 9 shows Video Probe into Raster.
- A new module, [Scan Sync](#vru28-scan-sync) (VRU–28), gives pulses and ramps that follow the picture.
  Behind it is a video clock: the Deflection Yoke, the Scan Processor and the Video Oscillator's scan-time inputs
  now share one exact 59.94 Hz field, not a whole number of samples, so a tone at a whole multiple of the field rate
  stands still at 44.1, 48 and 96 kHz alike.
- The Video Oscillator panel is 29 HP wide, up from 20 HP. Oscillators A, B and C are three identical rows;
  the jacks are a table with columns A, B, C. Patches saved with the old panel load unchanged, and Rack
  moves the modules beside it along the row.
- The [Display](#vru16-display) has a Picture size choice in its right-click menu: 1080, 720 or 540 lines.
  Fewer lines draw faster.
- Pictures are made faster: the work for each picture is shared across a pool of threads that stays running,
  the Scope Trace beam is drawn more cheaply, and Shapes no longer starts threads for every picture.
- New patches: demo `9 - A Picture Through A Signal.vcv`, the self-playing `70s V slow tide.vcv`, and a
  test patch for the video clock, `VRU-2.4.0-clock-test.vcv` (see [Demo patches](#demo-patches)).

## New in 2.3.0

- Two new modules: [Video Probe](#vru26-video-probe) (VRU–26) reads a picture and gives back
  voltages, and [Frame Delay](#vru27-frame-delay) (VRU–27) shows a picture a few frames late, which
  makes it legal to cable a loop.
- A picture can now modulate another module: [FM IN, MOD IN and LIFT IN](#a-picture-as-a-control).
- Feedback has a "Fade trails fully to black" option. See [Feedback](#vru14-feedback).
- Three plugin-wide settings in Display's right-click menu:
  [Keep video running when hidden, Render video on its own thread and Full precision between
  modules](#display-settings).
- The Octoscillator has five presets, and a picture that feeds several modules is drawn once.
- New [demo patches](#demo-patches) and two test patches.
- For developers: version 2 of the [public bus API](#for-developers) and the offline tool
  `vru-render-patch`.

## Install

You need a `.vcvplugin` file. Building from source makes one, as described in
[Building from source](#building-from-source).

1. Quit Rack.
2. Copy `VideoResearchUnit-<version>-mac-arm64.vcvplugin` into `plugins-mac-arm64` in Rack's user folder.
   On a Mac that is `~/Library/Application Support/Rack2`. Help > Open user folder opens it.
3. Start Rack. It unpacks the file. The modules appear in the module browser under
   "Video Research Unit", named VRU–01 to VRU–29.

The plugin's id is `VideoResearchUnit`. It is in the package file name and the plugin folder.

Requirements: VCV Rack 2, an Apple silicon Mac and macOS 12 or later. Windows, Linux and Intel Macs
are untested.

Syphon In, Syphon Out, the Video Player decoder and Display REC use macOS frameworks. In builds
without them they are stand-ins that do nothing, and the Syphon modules report NO SYPHON. Syphon
works inside Rack, both in a loop from Syphon Out to Syphon In and in the system server list. It
has not yet been checked with OBS or Resolume.

## A first patch

Sources feed processors. Processors feed Display or Syphon Out. A small patch looks like this:

```
Video Oscillator BUS   -> Deflection Yoke BUS IN
Deflection Yoke BUS    -> Colorizer BUS IN
Colorizer BUS          -> Display A
Dual LFO Chaos A       -> Video Oscillator FREQ
Dual LFO Chaos B       -> Colorizer CV 1
```

The first three cables carry video. The last two are ordinary CV. They move the oscillator's
frequency and the hue of the first gradient stop.

The [demo patches](#demo-patches) are a faster way in: open one and turn the knobs its notes name.

## How video cables work

A Rack cable is made for sound. It carries one number per audio sample, on at most 16 channels. At
48 kHz that is 768,000 numbers a second. One 1024 x 768 color frame is about 2.4 million numbers,
so a cable cannot carry even one picture a second. Video needs thirty or sixty every second.

So VRU does not send pictures down cables. It sends a bus number.

Every module that makes or changes a picture owns one bus, numbered 1 to 64. Its BUS output
carries that number as a voltage. Bus 3 is 3 V. The module at the other end reads the voltage and
learns which bus to build on.

Inside the plugin sits one shared table with a slot for each bus. Each slot holds a recipe: what
kind of module owns the bus, how its knobs are set right now, and which bus its picture comes
from. Every owner rewrites its recipe on every audio sample, so CV moves the picture smoothly.

Nothing draws the picture until something needs to show it. Display, Syphon Out and Video Probe do
that. Each reads the recipe for its bus, follows the recipes back to the source, and draws the whole
chain in one pass. Here is a small chain:

```
bus 3   Video Oscillator  makes a grid
bus 4   Deflection Yoke   bends bus 3
bus 5   Colorizer         colors bus 4
```

The cable into Display A carries 5 V. Display finds bus 5, 4 and 3, and draws all three. A picture
that feeds several modules is drawn once per pass, not once for each module that reads it.

A few modules also keep pictures in memory. Freeze Frame holds one, Feedback keeps the previous one,
Frame Delay keeps up to 31, and Video Player and Syphon In keep frames that arrive from outside Rack.

### Why VRU is one plugin

The bus table lives in the memory of one plugin. Rack loads every plugin on its own, and each keeps
its own data. There is no supported way for one plugin to read another plugin's table.

A module from another plugin can see the voltage on a VRU video cable. It cannot see the
table, so it cannot find the picture. All it gets is a steady voltage.

That is why every module that makes or changes a picture ships in this one plugin. They share one
table. Split them across two plugins and each plugin would build its own table. A cable between them
would carry a bus number that the other side could not look up.

The cable still does a cable's job. It routes, and Rack saves it with the patch. Developers of other
plugins can still read and write pictures through the [public bus API](#for-developers).

### Telling video jacks from CV jacks

- Video jacks are labeled BUS, BUS IN, BUS A, BUS B and MATTE BUS. Display has inputs A, B and C
  and output THRU. Scan Processor has outputs BUS 1 and BUS 2, and a second video input, LIFT IN.
  Video Mixer has the VIDEO IN inputs A, B, C and D, then PATTERN, KEY and MATTE, and its output BUS.
  Video Oscillator has FM IN. Ramps, Keyer and Color Lab have MOD IN. Deflection Yoke has X MOD and Y MOD.
  Shapes, Ramps and Coordinate Processor have picture inputs X IN and Y IN. Coordinate Processor's X OUT
  and Y OUT, Ramps' A OUT, B OUT, SUM and DIFF, and Video Arithmetic's picture inputs and output all
  carry video bus tokens. The Video Mixer's LIVE outputs are gates.
- Black plates mark outputs, video and CV alike. Inputs sit on the bare panel, except Scope Trace's
  X IN and Y IN, which sit in outlined plates.
- Processors, Bus Mixer and Syphon Out have a green SIG light. It is lit while the input bus has a
  picture, so a dark light means the input points at an empty bus. Video Mixer's is lit while at least
  one of A to D has a picture. Scope Trace has one too. It is dim until X IN or Y IN is patched.

### Patching rules

- Video jacks connect VRU to VRU. Other plugins see only a steady voltage.
- Any change to a video cable's voltage changes which bus it points at. An attenuator, a VCA, an
  offset, a slew limiter and a mixer all do that. Half of 3 V is 1.5 V, which points somewhere else.
- One output can feed many inputs. CV jacks are ordinary, so any Rack module can drive them. The
  VRU CV outputs work with any module too: Octoscillator, Vector Osc, Dual LFO Chaos, 1V CV Out, Video
  Probe, and SWEEP and SYNC on Scope Trace.
- A patch can hold 64 modules that own a bus. That is every module except Display, Syphon Out, Video
  Probe, Octoscillator, Vector Osc, Dual LFO Chaos and 1V CV Out. When all 64 buses are occupied, an additional
  module sends 0 V until it owns a bus. Delete a module to free a bus. Focus and several other
  modules retry automatically. If the additional module still sends 0 V, delete and re-add it.
- A processor with nothing patched on its input shows bus 1. Display A, Video Probe and Syphon Out do
  the same. Bus 1 is usually the first video module you added, so a forgotten cable can hide behind a
  picture that looks right. Bus Mixer is an exception: an empty BUS B or MATTE BUS means absent. So is
  Video Mixer, for every picture input. Display B and C show NO VIDEO until patched. An empty FM IN,
  MOD IN or LIFT IN means no modulation.
- A chain can run 17 modules, one source and 16 processors. A longer chain, or a cable that loops
  back on itself, holds the last good picture, and Display writes CYCLE over it. To feed a picture
  back on purpose, use Feedback, which keeps its own memory of the last frame and needs no loop cable,
  or put a Frame Delay in the loop. A loop that goes through a Frame Delay is not a cycle, and the
  delay does not count toward the 16 levels.

### A picture as a control

Five modules let the brightness of another picture move a control at each pixel.
Each modulation picture has an AMT knob. AMT runs from -1 to 1. Zero is the default,
and a negative amount reverses the effect. With nothing patched, or AMT at zero, the module makes the
same picture as without the input.

| Module | Input | What the picture moves |
| --- | --- | --- |
| Deflection Yoke (VRU–01) | X MOD and Y MOD | Horizontal and vertical beam displacement. Mid-grey leaves the beam where it was. |
| Video Oscillator (VRU–05) | FM IN, with FM AMT | The frequency of oscillator A. |
| Ramps (VRU–06) | MOD IN | The phase of layer A, up to one cycle either way at full AMT. |
| Keyer (VRU–12) | MOD IN | THRESH, so the key opens at a different brightness in different places. |
| Color Lab (VRU–09) | MOD IN | HUE, up to half a turn either way at full AMT. |

The Scan Processor's LIFT IN is a related input: a second picture whose brightness lifts the lines,
while BUS IN still sets their brightness and color.

The picture goes through the usual draw, so it counts toward the 16 levels and a loop through it shows
CYCLE. A picture that is the module's own bus, or a bus with no picture, does nothing. The Video
Oscillator's test cards ignore FM IN.

## The modules

Every module carries a catalogue number. The panel header shows the series name, a rule, the number
and the title. Display's header is a single line (series name at the left of the picture, DISPLAY in the
middle, the number at the right), so its picture keeps its full size. Rack's module browser lists the
same names, for example "VRU–01 Deflection Yoke".

The modules are grouped by what they do, in the order a picture travels. Each entry names the controls
and jacks as they are printed on the panel. Modules with a BUS output put a picture on a numbered
video bus.

| Group | Modules |
| --- | --- |
| [Sources](#sources) | VRU–05 Video Oscillator, VRU–06 Ramps, VRU–21 Shapes, VRU–03 Scope Trace, VRU–07 Video Player, VRU–29 Raster, VRU–41 Camera |
| [Processors](#processors) | VRU–01 Deflection Yoke, VRU–02 Scan Processor, VRU–04 Line Field, VRU–20 Rotator, VRU–24 Focus, VRU–09 Color Lab, VRU–10 Colorizer, VRU–11 Wave Shaper |
| [Mixers and keys](#mixers-and-keys) | VRU–12 Keyer, VRU–13 Bus Mixer, VRU–22 Video Mixer |
| [Coordinates and signals](#coordinates-and-signals) | VRU–30 Coordinate Processor, VRU–31 Color Components, VRU–32 Video Arithmetic, VRU–33 Matrix Mixer, VRU–34 Chroma Keyer, VRU–35 Video Filter, VRU–36 Band Separator, VRU–37 Video Logic, VRU–38 Waveform Sampler, VRU–39 Texture Generator, VRU–40 Video Router |
| [Time and memory](#time-and-memory) | VRU–14 Feedback, VRU–15 Freeze Frame, VRU–27 Frame Delay |
| [Outputs and bridges](#outputs-and-bridges) | VRU–16 Display, VRU–08 Syphon In, VRU–17 Syphon Out, VRU–26 Video Probe, VRU–19 1V CV Out |
| [Modulation](#modulation) | VRU–18 Dual LFO Chaos, VRU–23 Octoscillator, VRU–25 Vector Osc, VRU–28 Scan Sync |

### Sources

#### VRU–05 Video Oscillator

A video oscillator and test-pattern generator. The PATTERN knob picks oscillator, SMPTE-style 75%
bars, EBU-style 75% bars, EBU-style 100% bars, grayscale ramp, grid, Bars and Rows or Snow. Each pattern has a
factory preset in the right-click Preset menu. Factory presets keep the module's output bus. The panel is 29 HP. The left block has three oscillator
rows A, B and C, each with FREQ, WAVE, RANGE and LOCK in the same columns, then BEND and MIX (row A), FB and AMT
(row B) and LEVEL (row C). The right block is a table of input jacks, columns A, B and C, rows FREQ, V/OCT, LOCK and IN; under it the other inputs (WAVE A, FB, HUE, BEND, FM IN); and at the bottom the outputs together: BUS, with the FRAME light above it, and SOUND A, B and C.

Click PATTERN to advance one position, wrapping from Snow to Oscillator. Drag up or down to browse in either direction.
The panel preview shows picture FM at its own resolution. To explore BEND, load **08 Bent Stripes**
and turn BEND down to straighten the zigzags. For all three voices, load **09 Three Wave Weave**
and sweep LEVEL to hear how C stays steady at SOUND C while its contribution to the picture changes.

- Bars and Rows runs two oscillators, A and B, against the television scan. Each can draw bars across
  the picture or rows down it, locked to the scan or free running, with WAVE, BEND (B bends A), MIX and
  SPREAD.
- LOCK is a knob. All the way up the pattern stands still, all the way down it runs free, and in
  between it catches near a whole number of cycles and tears into slanted bands further off.
- IN A, IN B and IN C shift each oscillator's phase, and BEND CV adds to BEND. They are sampled at
  each point of the same video field as the oscillators, so an audio signal can draw its waveform down the bars.
- FREQ CV moves Bars and Rows and the SOUND outputs by 0.4 octave per volt. In the plain Oscillator
  picture, FREQ A CV adds 0.4 frequency units per volt. FRAME follows the plain Oscillator phase in every pattern.
- Oscillator C is a third oscillator with FREQ C, WAVE C, RANGE C, LOCK C and IN C, and CV jacks for
  FREQ C and LOCK C. LEVEL C says how much of it joins the picture, and it is 0 on a new module, so a
  patch looks the same until you turn it up. C joins the way B joins A: with MIX on A it fades from A to
  C, on A + B it averages all three, on A - B it takes C away as well, on A x B it multiplies C in.
  SPREAD moves C's colour two steps round the wheel from A's, scaled by C's share of A + B + C even with
  MIX set to A. C only draws in Bars and Rows.
- V/OCT A, V/OCT B and V/OCT C take one volt per octave: +1 V doubles an oscillator's cycles. They add to
  the knob and the FREQ CV, and do nothing when unpatched.
- SOUND A, SOUND B and SOUND C play each oscillator as audio at its own frequency, 10 V peak to peak,
  with steep edges band-limited. They run in every pattern. On ROWS the pitch is the number of cycles times
  59.94 Hz (100 cycles is about 6 kHz). On BARS it is the number of cycles times the line rate,
  15 734 Hz, so only the lowest settings are heard: a quarter cycle is 3.9 kHz. Above half the sample
  rate the output is silent, not folded down to another note; it fades out from 0.4 to 0.5 of the rate.
  The sound is the free-running wave. LOCK, BEND, the IN jacks and FM IN change the picture only.
- Snow, on PATTERN, is television static: a new grey for every pixel at every field. FB turns it into
  drifting flecks. In Oscillator, Bars and Rows, and Snow, FB mixes in the previous picture with its
  brightness, contrast and saturation adjustments. The controls apply again to the mixture on each pass.
- FM IN takes a second picture that bends oscillator A. In Bars and Rows this is true frequency
  modulation: bright parts of that picture speed A up and dark parts slow it down, so A's bars bunch
  together where the picture is bright and spread apart where it is dark. FM AMT sets how far (zero is
  none, negative reverses it). In the plain Oscillator pattern the picture shifts the phase of the
  carrier. The test cards ignore it. Demo patch 8, One Oscillator Bends Another, is the starter.

#### VRU–06 Ramps

Two grayscale layers. Each layer runs along a horizontal, vertical, radial or angular axis, with CV
for frequency, phase and wave. The wave blends from ramp through triangle and sine to soft square.
MIX selects A alone, the average `(A + B) / 2`, the centered difference `0.5 + (A - B) / 2`
(equal levels give mid grey), or the product `A × B`. These formulas use brightness values from 0 to 1.

With the Angular axis, a fractional frequency can show a seam along the horizontal ray to the right
of center, where the angle wraps. MOD IN takes a second picture whose brightness shifts layer A's
phase at each pixel. AMT sets the depth and its sign sets the direction. At full depth, pure black and
pure white shift by a whole cycle in opposite directions and return to the original phase. Mid grey
leaves the phase unchanged at any depth.

X IN and Y IN take picture coordinates. An open axis follows the raster. With a coordinate cable
patched, positions are measured at pixel centres. With both open, the ordinary BUS linear ramps
start half a pixel earlier, as in older patches.

A OUT and B OUT carry each layer's own waveform before MIX. They follow that layer's AXIS, FREQ,
PHASE and WAVE, including CV and the X and Y picture inputs. A OUT also follows MOD IN and AMT.
SUM gives A + B (0 to 2) and DIFF gives A − B (−1 to 1). All four tap outputs sample at pixel centres.
Presets Radial Coordinate and Crossing Difference are starting points for A OUT and DIFF.

#### VRU–21 Shapes

Draws one closed shape and lets voltages move it. X IN and Y IN accept picture coordinates so a
Coordinate Processor or a picture can steer where Shapes samples its distance field. An open axis
follows the raster. Values beyond the frame are valid positions. Edge softness assumes one raster
pixel, so strong coordinate scaling changes how soft the edges look.

- SIDES runs from 3 to 12 without steps, by blending each polygon into the next. ROUND softens the
  corners until the shape is a circle. POINT pulls the middle of each side inward until the polygon is
  a star. SIZE sets the base polygon's inscribed radius. Positive X moves right by a fraction of the
  picture width and positive Y moves up by a fraction of its height. ASPECT stretches each shape
  along its own axes, preserving area, then TURN rotates it.
- REPEAT tiles it across the screen in a grid. COPIES puts up to eight of it in a ring, RING sets the
  radius of that ring, and MELT lets neighbours fuse like drops. SIZE and RING are measured in cell
  heights when REPEAT is on and in picture heights when it is off. SPREAD always uses picture height.
- SIDES, ROUND, POINT, SIZE, X, Y, ASPECT, TURN, MELT and SPREAD take CV. REPEAT, COPIES and RING are
  knobs only.
- The output is not a silhouette. It is a grey picture in which brightness is the distance from the
  shape's edge: mid grey on the edge, brighter inside, darker outside, with SPREAD setting how fast
  the grey falls away. That one picture gives a hard matte through the Keyer, a soft matte with the
  Keyer's softness, an outline or concentric rings through the Wave Shaper's fold, and a halo through
  the Colorizer. The MATTE switch gives the plain white on black shape for when that is all that is
  wanted.
- Presets: Soft Hexagon and Melting Ring.

#### VRU–03 Scope Trace

An oscilloscope and Lissajous source, 20 HP wide. Patch audio or CV into X IN and Y IN and route BUS
to a Display or another VRU video input. XY maps X and Y to the screen axes, Oscilloscope shows X
against time, Dual trace shows X above Y, and Polar maps X to angle and Y to radius. Unpatched
inputs use internal tones.

- X and Y scale, X and Y position, rotation, hue, timebase and brightness each have a CV jack with an
  attenuverter. The brightness jack is labeled Z. So do DWELL, INTENS, DECAY, BEAM, BLOOM and the
  trigger level (the last jack, labeled LEVEL, adds volts to the level knob). The six lower pairs are
  each labeled with the control they move.
- ROTATE turns all the way around. 10 V of CV is one full turn, so a rising ramp or saw spins the
  picture, and the knob sets the starting angle.
- TIME sets a 1–100 ms window. Oscilloscope and Dual trace wait for a full window and prefer a
  complete TRIG capture, then an X crossing, then the latest samples. RESET clears the trace and
  starts a fresh sweep.
- SWEEP rises from -5 V toward +5 V over one TIME window. SYNC pulses at the start of each sweep.
  Both work in every mode. See [trigger thresholds and timing](docs/architecture.md#scope-trace-trigger-level-sweep-sync-and-reset).
- BEAM sets the width of the beam, a round soft spot. DWELL sets how much brighter the trace is where
  the beam moves slowly. At 0 the line is even. At 1 a stopped beam burns a dot, as on a CRT.
- Presets: XY Lissajous, Audio Scope, Dual Trace, Vector Bloom and Polar Drift.
- Vector Osc is made to feed X IN and Y IN.

#### VRU–07 Video Player

Plays a video file or a YouTube link and puts the picture on its bus and the clip's own sound on the L
and R outputs (±5 V at full scale; a mono clip feeds both, and a clip with no sound track is silent).
Press OPEN FILE, or right-click the module, to choose an mp4, m4v or mov file.

- Jacks cover play/pause, STOP, LOOP and SPEED, which runs from 0.25x to 2x at 1 V per doubling. The
  sound follows SPEED like tape, so 2x is faster and higher, and it is silent while paused or stopped.
  END gives a 10 ms pulse when the final picture finishes, including at each loop wrap. Audio
  ends with the picture if the soundtrack runs longer. Click or drag the progress line to seek.
- Playback uses the macOS decoder. The picture's long side is limited to 960 pixels. The decoder
  applies quarter-turn rotation metadata and uses the file's pixel dimensions for aspect.
- For YouTube, right-click the module and paste a link. VRU runs yt-dlp to download one H.264 mp4 file
  into a cache folder in Rack's user folder and plays that file. Downloads are reused, and the menu
  can open the folder. If YouTube refuses the download (HTTP Error 403), VRU tries twice more before
  it shows the error.
- Install yt-dlp yourself, for example with `brew install yt-dlp`. YouTube often offers a single-file
  mp4 only up to 360p, so expect low resolution. That is untested on a real video.

#### VRU–41 Camera

Connect **BUS** to Display or another video module. Right-click Camera to choose a device or leave it
on **Default camera**. The menu lists cameras that macOS makes available, including built-in cameras,
connected capture devices, Continuity Camera, Desk View and virtual cameras. A patch keeps its chosen
device by ID; if it is unplugged, the module shows its name and waits for it to return. **Default
camera** picks the system's preferred camera once when capture starts and stays latched on that device
until you choose again or the device disappears, so a nearby phone becoming the system default will
not switch cameras mid-patch.

macOS asks to let **VRU Camera** use the camera the first time it opens a device. The signed helper is
bundled with the Apple silicon build and publishes frames through a private server that is not listed
to other applications on the Mac.

**MIRROR** flips left to right. **FIT** keeps the camera's display proportions (including non-square
pixel sources such as 720 × 576 and 720 × 480) and adds opaque black bars where needed; with FIT off,
the picture fills the raster as Syphon In does. Hold **FREEZE** or send a high gate to **GATE** to
hold the last picture; a frozen picture stays held if the camera is unplugged or the device list
restarts, until you un-freeze or choose another camera.

The right-click menu requests a size (640 × 480, 1280 × 720, 1920 × 1080) and frame rate (30, 60, 25
or 50 fps; default 1280 × 720 at 30 fps). The helper picks the closest video mode weighing size and
rate together (preferring progressive and 8-bit formats on ties), and the tooltip and menu show the
actual size and rate whenever the camera runs in a different mode. Modules on the same device share
one helper and one capture; the first module that joined that camera and is still using it sets the
requested size and rate until it leaves.

- **Readouts:** **LIVE**, **WAITING**, **NO CAMERA** (saved camera is disconnected or none found),
  **NO PERMISSION** (open **System Settings → Privacy & Security → Camera** and allow **VRU Camera**),
  **NO PICTURE** (the camera is connected but is not sending a picture this module can use),
  **NO FREE SLOT** (all 64 video buses are in use), and **HELPER FAILED** (the tooltip and menu show
  the reason and offer **Try again**).
- **Lease and release:** While active, the module renews a 30-second lease so file dialogs and window
  drags do not interrupt the camera. When the last Camera module on a device is bypassed, deleted or
  switched away, the module sends an explicit quit request so the camera is released promptly. The
  helper also exits automatically if the host application quits.
- **Hosted Rack:** Camera works in standalone Rack and when Rack runs hosted inside another macOS
  application, provided the host has an application bundle identifier and `helpers/VRU Camera.app` is
  present in the plugin folder. If the helper is missing, the readout shows **HELPER FAILED**.
- **Quarantine and new builds:** If you unpack a downloaded plugin folder by hand, macOS may
  quarantine it and block or translocate the helper; clear quarantine with
  `xattr -dr com.apple.quarantine /path/to/VideoResearchUnit`. Ad-hoc-signed builds receive a fresh
  signature on each build, so installing a new build may prompt for camera permission again (you can
  reset the stored permission with `tccutil reset Camera org.videoresearchunit.camera`).
- **First-run checklist (live hardware check, not covered by automated test-pattern runs):**
  1. Add Camera, wire **BUS** to Display and confirm macOS asks permission for **VRU Camera** (not VCV
     Rack) with the camera usage reason.
  2. Confirm granting, denying (**NO PERMISSION** without launching capture) and re-enabling access in
     **System Settings → Privacy & Security → Camera**.
  3. Confirm each camera you use (built-in, USB/capture adapter, Continuity Camera, Desk View, virtual
     camera) appears in the menu, survives hot-plug, delivers an upright picture and reports its
     actual mode when it differs from the request.
  4. Confirm **MIRROR**, **FIT**, **FREEZE**, file dialogs / window drags (camera stays live past 4 s),
     bypass, removal and quitting Rack release the camera indicator promptly.

#### VRU–29 Raster

Turns ordinary Rack signals into a picture. It is the way back from Video Probe: where Video Probe reads a
picture one sample at a time, Raster paints one sample at a time. It is 10 HP wide, with LINES, FILL, SLOW, six
inputs (BRIGHT, X, Y, R, G, B) and one video bus output, BUS.

- Every audio sample is one place in the picture, taken from the video clock (see Scan Sync). With nothing in
  X and Y, the signal is painted along each line, left to right, top to bottom. Each
  sample covers the stretch of line from halfway back to the previous sample to halfway on to the next, so a
  line is solid, with no dots.
- BRIGHT is brightness: 0 V is black, 10 V is white, and anything outside clips. R, G and B are red, green and
  blue. Each unpatched colour takes BRIGHT. Each channel clips before the grey mix. With no brightness
  or colour signal, the picture is black even when X and Y are moving.
- Raster and Video Probe both cover 16 to 600 lines. Match LINES and SLOW on Video Probe, Raster and
  any Scan Sync in the patch. Turn on SCAN in Video Probe to send a picture to Raster.
- FILL: HOLD paints each sample as a flat block. JOIN runs a straight join from each sample to the next, which
  is smoother when a line has only a few samples.
- X and Y place samples by position instead of by the clock: -5 V to +5 V spans the picture, and +5 V on Y is
  the top. A jack with a cable takes its axis from the signal; an axis with no cable still follows the clock.
  So Y alone on the clock with X patched draws each line with its horizontal position from the signal, and X
  and Y both patched plot points (HOLD) or draw a line from point to point (JOIN). In this mode the picture is
  grey: R, G and B are mixed into one brightness with the Keyer's Rec. 709 weights, because the module keeps
  four channels of signal. Later samples paint over earlier ones, and the picture is flat: no glow or trail.
  (Scope Trace draws a glowing, fading beam from X and Y; Raster does not.)
- At SLOW x1, BUS shows the newest complete field and starts black. At higher SLOW settings, the picture
  builds up as samples arrive. When either axis is patched, each new picture starts with a clear screen.

How much picture there is, and SLOW. At SLOW x1 a line lasts 63.55 us at any LINES setting, so a line has only about 3
samples at 48 kHz and the picture is about 3 columns wide. SLOW (x1 to x128, on Video Probe, Raster, Scan Sync and Deflection Yoke) makes
a picture take K fields of the video clock instead of one: with the same LINES every line lasts K times longer and has
K times the samples. The picture is built over K fields, each field painting its slice into the picture on screen, so you
see a steady picture being refreshed from the top down. Set SLOW and LINES the same on every module that scans or paints
the same picture.

| SLOW | samples a line at 48 kHz | columns across the picture | time for one picture at 240 lines | pictures a second |
| --- | --- | --- | --- | --- |
| x1 | 3.05 | about 3 | 0.017 s | 59.9 |
| x2 | 6.1 | about 6 | 0.033 s | 30 |
| x4 | 12.2 | about 12 | 0.067 s | 15 |
| x8 | 24.4 | about 24 | 0.13 s | 7.5 |
| x16 | 48.8 | about 49 | 0.27 s | 3.7 |
| x32 | 97.6 | about 98 | 0.53 s | 1.9 |
| x64 | 195 | about 195 | 1.07 s | 0.94 |
| x128 | 390 | 320 (the picture Video Probe reads is 320 wide) | 2.1 s | 0.47 |

Samples a line scale with the sample rate (2.80 x K at 44.1 kHz, 6.10 x K at 96 kHz). A picture takes K x (LINES + 22.5)
lines of time, 22.5 of them the flyback, so fewer lines come round faster (120 lines at x1 is about 110 pictures a second,
434 samples a picture). Sharper means slower: every doubling of the columns doubles the time a picture takes.

Raster and Video Probe's SCAN are for low line counts, for audio, and for processing a picture's signal through other
modules. They are not a full-resolution path: even at x32 a picture is about 98 columns wide and comes round every half second.
A higher sample rate gives more columns.

The rule, for both modules. Sample number `f` (Rack's frame counter) is at line `L` and a fraction `u` of the way across
it, from the video clock. It stands for the cell of row band `L` and, across the line, from the midpoint with the sample
before to the midpoint with the sample after (the first sample of a line reaches back to the left edge, the last on to
the right edge). Video Probe with SCAN outputs the average of the picture over that cell. Raster paints that cell with the
sample. When Y follows the clock, Video Probe reads black during flyback and Raster skips those samples. Patching Y keeps
sampling or drawing through flyback at the patched height.

Set LINES and SLOW to the same values on both modules. For a direct cable from Video Probe to Raster, enable **Compensate
one Rack cable** in Raster's context menu to align the arriving voltage with the previous engine frame. The setting defaults
to off. It applies to all of Raster's signal inputs. Additional cable hops or processing can add delay beyond that one sample.

Two ways to start.

- Hear and process a picture: Shapes or a Video Player into Video Probe BUS IN, SCAN on, LINES 120 and SLOW x1.
  LUMA is the scanned picture as a signal, about 435 samples a picture at 48 kHz and about 110 pictures a second, so it has a pitch. Put
  it through a filter, a wavefolder or an inverting attenuator, then into Raster BRIGHT with LINES 120 and SLOW x1, and Display
  shows the processed picture. Demo patch 9 does the first half.
- Draw a picture from a sound: an oscillator or audio into Raster BRIGHT, LINES 60, Display on BUS. The
  signal's waveform is painted along the lines; an oscillator locked to a whole multiple of the picture rate draws
  steady bars.

Limits.

- Video Probe's picture is read at 320 x 240, refreshes with Rack's screen and is one picture late. A moving
  picture can therefore change between lines. A still picture resolves to the averages of the scan cells.
- At SLOW x1 Raster shows the newest complete field, so the picture can be about a field behind the sound
  (17 ms at 240 lines). Above x1 the picture fills a slice at a time. With X or Y patched Raster clears the image
  at the start of each slow picture. At high sample rates a long gap between render passes can drop samples.
- Anything between 0 V and 10 V is a brightness. A bipolar audio signal needs an offset to be seen
  below its zero line.

### Processors

Processors read a picture on BUS IN and put a changed picture on BUS.

#### VRU–01 Deflection Yoke

Bends the raster the way a CRT's deflection coils do. Three coil oscillators, H, V and S, each have
amount, rate, phase and wave. The coil inputs run at audio rate. It also has zoom, curl, twist, flips,
edge, lines, spot, persistence and glow.

Start with **10 - Locked Coils** and select A, B or C on Display. A shows the result, B the grid
and C the shape. Set V DRIFT to zero. The grid stops rolling. Click FIELD on V REF and the waves
run down the picture. Try changing the ratio below the switch. **27 - Turning Raster** uses SPIN
to turn a wobbled grid about the centre.

| Controls | How to use them |
| --- | --- |
| H, V, S, Z | The right section has one column per oscillator. Z here means zoom. In FREE the original RATE knob sets Hz. FIELD counts cycles per picture including flyback. LINE counts cycles per sweep and starts over at the top of the picture. |
| Ratio and DRIFT | The second row divides or multiplies the reference from /16 through x1 to x16. FREE ignores it. DRIFT adds up to 2 Hz either way after V/OCT and FINE. Centre DRIFT and FINE for a steady whole ratio. A divided field can take several pictures to repeat. |
| V/OCT, PHASE and coil inputs | V/OCT and phase CV work in all three modes. A cable in a coil or zoom input replaces its oscillator. DEPTH scales the three coils. At unity zoom, a full-scale H or V coil moves the beam by half the picture width or height before winding effects. Zoom has its own amount. |
| AUTO, HI RES, SLOW | AUTO keeps the original audio-rate drive for free oscillators. Clock lock or coil shaping selects 256 internal steps per line automatically. HI RES uses those steps for free oscillators too. External cables carry Rack samples. SLOW stretches the scan up to x128. New sweeps replace the previous field from the top. Match Scan Sync to LINES and SLOW. |
| SPIN, SPIN CV, ANGLE | SPIN turns the entire raster at up to two turns per second either way. Positive rates turn counterclockwise. SPIN CV adds to the knob, with 5 V full scale. ANGLE adds a wrapped offset, one turn per 10 V. SLOW divides the spin rate. At zero rate the turn holds its position. RESET clears the accumulated turn. |
| X MOD, Y MOD | Patch video buses here. At +1 full white moves half a screen right or down before zoom and S rotation. Black moves the other way. The two amounts are independent of DEPTH. To steer with the output, return it through Frame Delay. |
| COIL, FILTER, RING | COIL sets the cutoff. FILTER blends from direct drive to filtered coils. Try a square wave and bring up RING for overshoot at the corners. Turn FILTER down to let line-rate waves through. A steady DC drive holds its position even at a low cutoff. |
| SAT, CROSS, HYST, ASYM | SAT rounds the peaks and raises the gain of small signals, up to about 5× near zero. CROSS feeds V into H and subtracts H from V. HYST holds the coil during small reversals. ASYM favours one polarity. Use zero to disable each effect. |
| Z IN, BLANK, RETURN | Z IN controls light at audio rate. −5 V turns the beam off, +5 V doubles it. BLANK above 1 V cuts the beam. RETURN reveals the travel between sweeps and wraps with Wrap. |
| COMP, SPOT, SPOT X | COMP at full protects brightness as H SIZE or V SIZE collapses. Turn it down to let the light build up. SPOT sets vertical beam spread. SPOT X adds horizontal spread up to a Gaussian width (sigma) of 8 pixels. |
| EDGE | Clamp extends the edge colours as the raster bends. A narrow SPOT can still leave gaps between sweeps. An axis with reduced SIZE keeps its smaller scan area. Wrap tiles the landed paths. Black leaves the space beyond the raster dark. |
| R/G/B POS, FRAME, TIMED | POS shifts each colour horizontally. FRAME decays once per render. TIMED follows elapsed Rack audio time and enables R/G/B TIME, each a quarter to four times the PERSIST decay time. |

The main coil and beam controls are on the left, with SPIN and ANGLE below the coil inputs. A new Yoke still
has the original H bend, so set DEPTH to zero to see only the picture modulation. Factory module
presets keep the Yoke on its current output bus.

The right-click menu has three saved options. Each starts off.

- **FLIP reverses scan direction** uses FLIP H and FLIP V to scan right to left, bottom to top, or both.
  The picture, modulation and coil signals still advance in scan time. With the option off, FLIP mirrors
  the input picture. Set H SIZE or V SIZE to zero to collapse the corresponding sweep.
- **Recover previous field with persistence** helps when a Display misses alternate fields. With SLOW at
  x1 and PERSIST above zero, the Yoke can add one missed complete field using its recorded coil and
  beam signals and the current input picture and modulation maps.
- **Wide S coil range (2×)** increases the maximum angle of the internal S drive from 0.5 to 1 radian.
  Variable rotation is the Yoke’s approximation of the continuous-wind coil.

For the following recipes, set DRIFT and FINE to zero unless you want the pattern to move. Use a
bright picture to see a collapsed trace and a grid to see bends.

| Effect | Yoke settings |
| --- | --- |
| Reversed bend | H FIELD x1 sine and physical FLIP V. Try **17 Reversed Bend**. |
| Shift, stretch and fold | Select DC on H or V and turn its AMT either way for a steady shift. For centre stretch and compression at the top and bottom, set V FIELD x1 sine, V PHASE −90°, DEPTH 1 and V AMT around −0.3. Increase the magnitude of V AMT to fold the raster. **06 Fold Over** demonstrates a free-running fold. Collapse V SIZE and detune V DRIFT for a vertical roll. |
| Half-speed double image | PERSIST around 0.6 and field recovery on. **08 Two Images** uses H FREE at 30 Hz so the full images drift. Set H FIELD /2 and collapse H SIZE for the locked pair in **18 Double Sine**. |
| Cursive e on its side | Collapse H SIZE. Use sine on H and V, both FIELD x1, with DEPTH 0.8, H AMT 0.55 and V AMT 0.9. Start at V PHASE 0° and vary phase and amount to shape the loop. |
| Closed circle | Collapse both axes. Set H and V to FIELD x2 sine, FILTER to 0 and V PHASE to 0° for quadrature. H AMT 0.75 and V AMT 1 produce equal pixel amplitudes at 4:3. At FIELD x1, flyback hides about 30° of the circle. Try **20 Closed Circle**. |
| Closed 2:1 bow tie and other ratios | Starting from the circle settings, set V PHASE to −90° for in-phase drive and H FIELD x4, V FIELD x2. Try **21 Closed Bow Tie**, then H x6 and V x4 for 3:2. Changing ratio or phase changes the figure. |
| S bend and vortex | Start with **07 S Curve**. Use S FIELD x1 sine and raise S AMT and DEPTH in the wide range for **19 S Vortex**. |
| Audio drive | Patch audio into H, V or S coil inputs. Collapse a sweep to see how its line follows the signal. Use Rack mixers and attenuators to combine and level sources, Color Lab upstream for picture brightness and contrast, and Z IN or COMP for beam brightness. |

The recipes adapt the Experimental Television Center’s raster-manipulation examples. The revision
shows S-coil deflection at 60 and 180 Hz on different sets. [Raster Manipulation Unit: Operation and Construction](https://www.videohistoryproject.org/raster-manipulation-unit-operation-and-construction)
[Revised construction guide, pp. 30–31](https://cdn.experimentaltvcenter.org/vhp/sites/default/files/pdfs/Wobbulator_doc_appended.pdf#page=30)

#### VRU–02 Scan Processor

Patch a picture into BUS IN and either BUS output into Display. Turn LIFT up. Bright areas rise
and the dark parts stay near their scanline. For a second source, put a moving shape into LIFT IN.
Now the shape moves the lines while BUS IN supplies the light and colour. BUS 1 and BUS 2 carry
the same picture. SIG follows the BUS IN source. With BUS IN open, the module reads bus 1.

Start with **11 - Light and Relief**. On Display, A shows the result, B the colour and C the height
map. Turn the AMT knobs under TILT and YAW to zero to hold the camera still. Click VEIL on VISIBILITY
and raise PASS to see the lines behind each ridge. Click CLEAR to see every line. The small knobs
that show a setting advance one step per click. Drag to go either way.

| Controls | What changes |
| --- | --- |
| Line preset, COUNT, SLOW | Park COUNT fully left to select 128, 256, 525 or 1050 on the preset knob. Turn COUNT right to choose 8 through 1050 in single lines. Double-click COUNT to return to the preset. The LINES readout includes CV. SLOW stretches the sweep up to 128 times, giving X, Y, Z and BLANK more samples per line. BUS IN and LIFT IN keep updating as the sweep advances. |
| H POS, V POS, WIDTH, HEIGHT | Place and scale the image. For a horizontal mirror set WIDTH to −1 and H POS to 1. The 90 DEG setting exchanges the axes after drawing. |
| LIFT, BLACK, GAMMA | LIFT sets the height and direction. Raise BLACK to flatten the shadows. GAMMA above one lifts midtones. The controls affect the height map, leaving the source colours alone. |
| NORM, INVERT, UNI, BI | INVERT exchanges high and low areas. In UNI, black rests on the scanline. In BI, middle grey rests there and black and white move in opposite directions. |
| SMOOTH, DETAIL | SMOOTH averages heights along a line. DETAIL brings back short edges. In TRACE, the filters continue across the ring seam and between adjacent turns of the spiral. |
| FLAT, 3D | FLAT lifts lines straight up. In 3D, LIFT becomes height above the surface. DEPTH scales that height. TILT, YAW and ROLL turn it around PIVOT X, Y and Z. LENS adds perspective. DIST moves the camera when LENS is above zero. |
| CLEAR, HIDE, VEIL | CLEAR draws every stroke. HIDE removes strokes behind the surface. VEIL lets PASS set how much of their light gets through. HIDE and VEIL use an extra depth calculation. |
| ROWS, ZIGZAG | ROWS reads each line left to right. ZIGZAG reverses the timing of X, Y, Z and BLANK on alternate lines. Patch a signal into one of them to see the alternating direction. |
| RAYS, RINGS, SPIRAL, ANGLE | RAYS runs from the centre to the rim. RINGS draws concentric circles. Each line in SPIRAL makes one turn and meets the next. ANGLE rotates the sweep in any mode. |
| WRAP, TRACE | WRAP winds the picture rows around the path. TRACE picks up the colour and height under a rotated, polar or XY sweep. The plain, unrotated raster uses its usual line averages in either setting. Try **12 - Spiral Study**. |
| X IN, Y IN, XY | Normally these are filtered deflection signals. In XY each patched axis takes an absolute position, −5 V to +5 V from left to right or top to bottom. An open axis keeps its raster sweep. **13 - Drawing by Voltage** patches Vector Osc to both. Start with LIFT at zero. |
| MONO, RGB, LEVEL, Z GAIN | MONO uses a pale green phosphor. RGB follows BUS IN. LEVEL sets overall light and Z GAIN makes brighter parts of the source shine more strongly. |
| Z IN, BLANK | These act at each point on the sweep. −5 V at Z IN turns the beam off, +5 V doubles its light. BLANK above 1 V cuts it off. |
| SPOT, PERSIST, GLOW | Set line thickness, the trail left behind and the light around the beam. The row spot spans at most 9 rows. The round spot caps its Gaussian width at 3 pixels and spans at most 17 taps per axis. |
| FRAME, TIMED | FRAME decays once per render. TIMED uses elapsed Rack audio time. With PERSIST above zero the three TIME knobs then scale the red, green and blue decay times independently from a quarter to four times the usual length. |

The two banks of knobs with AMT underneath have one CV jack per knob. At full AMT, 5 V adds the
knob's entire range. Centre AMT to remove the modulation, or turn it left to reverse it. COUNT CV
starts at the selected preset when COUNT is parked. The four CV jacks at the left retain their own
scales. LIFT, H POS and V POS add one unit per 5 V. LEVEL covers its whole range in 10 V.

Changing COUNT or SLOW moves the sweep to a new timing grid. With X, Y, Z or BLANK patched, the
beam draws the parts of that sweep for which it has samples. Fast COUNT CV at high SLOW settings
can keep the picture partly drawn.

Right-click the panel and open **Display Control Unit** for a scan mode based on the Rutt/Etra.
**A only** uses the panel's width, height, position and level. **Top / bottom split** assigns the
source rows above the split to A and the rest to B. **Alternate lines** uses A for lines 1, 3, 5…
and B for lines 2, 4, 6… . Open **Group A** and **Group B** in the menu to set zoom, pivot and
horizontal picture phase. A's signed height multiplier can fold the raster through zero. B has
its own signed height, width, position and level. **90 DEG** rotates clockwise in this mode.

Start with **10 DCU White Rescan**, **11 DCU Split Mirror** or **12 DCU Cue Weave** in the module's
preset menu. In White Rescan, the source luma controls a white beam and the Black pedestal adds
light to the darkest parts. In Split Mirror the raster below the 42% split uses B's negative width. In Cue Weave open **Cue** and drag the cue slider to make the two groups move separately.
The 0% and 100% options switch to manual cue so you can inspect either end. With **ANGLE CV as cue** enabled, a 0–10 V
envelope can run the same movement from a trigger. Leave the manual cue at 0% to use its full range.

Match the Scan Sync LINES and SLOW settings to Scan Processor. Patch DOWN into WIDTH CV. Set
WIDTH near 0.5 and its AMT to 0.125, then start at LIFT 0 so the raster's taper is easy to see.
WIDTH, HEIGHT, H POS, V POS, DEPTH (zoom) and LEVEL CV are sampled along the sweep in DCU mode.
A mono CV modulates both groups. Merge separate signals into a polyphonic cable for independent
modulation, A on channel 1 and B on channel 2. See the [DCU patch routes and timing details](docs/architecture.md#display-control-unit).

#### VRU–04 Line Field

Draws horizontal traces whose height comes from the brightness of the source picture. DEPTH sets the
relief, GAIN sets trace brightness, and X TILT, Y TILT and PERSP change the view. Z SPIN sets a static
angle from −180° to +180°. Modulate its jack to turn the field over time.

- LINES sets 8 to 64 traces, capped at the raster height with a minimum of four traces on tiny rasters.
  The renderer samples along each trace, including the right edge, and draws straight segments between
  samples. The traces can overlap and do not hide each other.
- DEPTH, X TILT, Y TILT, Z SPIN and LINES each add 0.1 per volt to their knob position. DEPTH and LINES
  clamp to 0–1, and the three angle controls clamp to −1–1. For Z SPIN that is 18° per volt.
- MIX at zero passes through the source and at full shows the traces alone. INV Z reverses both height
  and shading by default while retaining the source hue contribution.
- Open BUS IN reads bus 1. SIG lights when the input is an active bus other than the output and an
  output bus is allocated. It indicates routing availability, which can include a black picture.
  An explicit self cable reports CYCLE at a display, and an open input on a Line Field assigned bus 1
  stays empty.

Three saved right-click options are off by default. **Rigid Z rotation** turns the field in pixel space
about its center, so a wide field can clip against the top and bottom when turned. The default rotation
fits its axes to the output rectangle. **Invert height only** keeps the original shading when INV Z is
on. **Resolution-scaled strokes** varies stroke weight smoothly with LINES and scales it with raster
height. Scaled strokes can take longer to draw when a detailed source makes many steep segments.
The default uses fixed pixel weights and switches to its thinnest stroke above 65% LINES.

#### VRU–20 Rotator

Turns, zooms and slides the picture about a pivot you can move.

- ANGLE adds one counterclockwise turn per +10 V, so a 0 to 10 V saw wraps seamlessly.
  SPIN adds continuous rotation at up to two turns per second. Positive angles and spin turn
  counterclockwise, and +5 V adds one full-scale unit to the bipolar SPIN setting.
- ZOOM spans 1/8× to 8×. +5 V adds 1.5 octaves, within that range. X and Y move the picture
  right and down with positive CV. +10 V adds one picture width or height to X, Y and the
  respective PIVOT control, within each knob's range.
- NOTCH adds a counterclockwise step of 1/16, 1/12, 1/8, 1/6 or 1/4 turn. Each rising edge
  samples STEP and GLIDE. GLIDE sets the time for one step at constant speed. A new trigger
  adds to the queued turn and sets its speed from the new STEP and GLIDE. At zero GLIDE the
  picture jumps to the accumulated target.
- RESET clears accumulated spin and queued notches, including a simultaneous NOTCH edge.
  ANGLE and its CV still apply, and SPIN resumes on the next sample. Accumulated motion is
  transient and starts at zero when the patch is reopened.
- FOLDS mirrors the picture into 2 to 12 wedges. The fold centre follows PIVOT X/Y plus
  the X/Y slide. ANGLE and ZOOM change the picture within stationary wedges.
  EDGE fills areas outside the source with Black, Hold, Repeat or Mirror.
- Every knob has a CV jack below it. The STEP, GLIDE, FOLDS and EDGE readouts show the
  settings with CV applied. +10 V spans the full range of each from its minimum.
  The NOTCH and RESET trigger jacks are above STEP on the left.
- With BUS IN open, Rotator reads bus 1. Bypass forwards the input token directly
  and pauses accumulated motion.
- Patches saved with the earlier 14 HP panel may need the module to its right moved
  to fit the current 17 HP panel.

#### VRU–24 Focus

Softens, smears, sharpens and misconverges a picture the way an old picture tube did.

BUS IN defaults to bus 1 when open. BUS sends the result on Focus’s own bus, and SIG shows that
Focus has an active source and an allocated bus. A cable from BUS back to BUS IN shows CYCLE at
the Display with SIG off. Rack bypass forwards the source token and turns SIG off.
Focus can sit on either side of Frame Delay in a Bus Mixer return loop.

- FOCUS softens in every direction, with a radius up to about 6% of the picture width.
- SMEAR softens along each line only, mostly trailing to the right, up to about 15% of the width, and
  leaves the lines apart.
- SHARP crisps the edges with a thin bright and dark rim; zero is off.
- CONVERGE shifts red and blue horizontally in opposite directions, by up to 3% of the picture width each.
- MIX blends with the original.
- Each knob has a CV jack and a small CV AMT trimmer. The order is CONVERGE, then FOCUS and SMEAR, then
  SHARP, then MIX. With MIX at zero or all effects at zero, Focus copies the input without filtering.

#### VRU–09 Color Lab

BUS IN takes a picture bus token and defaults to bus 1 when open. BUS sends the result on Color
Lab’s own bus. SIG shows an active source and an allocated output bus. An explicit BUS-to-BUS IN
self-patch reports CYCLE at the Display and leaves SIG off. Rack bypass passes the source token
through, including bus 1 when BUS IN is open, and turns SIG off.

Color Lab applies these adjustments in order.

| Control | What it does |
| --- | --- |
| CHAN | Rearranges channels as RGB, GRB, GBR or BRG. |
| HUE | Shifts hue in turns. The knob and CV sum is limited to −1 to +1 turn before MOD IN, then the final hue wraps. |
| SAT, BRIGHT | Multiply HSV saturation and value, respectively. Each ranges from 0× to 2×, with 1× neutral. |
| CONTR | Scales RGB around mid-grey, from 0× to 2×, with 1× neutral. |
| POST | Off at minimum. Above the off range, clockwise increases the number of levels per channel from 2 to 32. |
| SOLAR | Blends each channel above halfway toward its inverse. Below halfway it leaves the channel alone. |
| INV | Reverses each channel. |
| MIX | Blends the original RGB at 0% with the processed RGB at 100%. |

HUE CV adds 0.1 turn per volt. SAT and BRIGHT CV add 0.1 to their multipliers per volt. MIX CV adds
10 percentage points per volt. Each sum stays within its knob’s range. MOD IN uses the Rec. 709
luma of a second picture. With AMT at +1, black shifts hue −½ turn and white shifts it +½ turn,
with zero shift at halfway luma. Negative AMT reverses the direction. An empty MOD bus, zero AMT
or a direct patch from Color Lab’s own output to MOD IN has no effect.

With neutral adjustments and no hue shift, RGB retains its input levels. CHAN can reorder those
levels exactly at full MIX. Color Lab’s processed output is opaque, including at 0% MIX.

#### VRU–10 Colorizer

In Gradient mode, Colorizer maps brightness to four hue and level stops. HUE CV adds 0.1 turn per volt,
SAT CV adds 0.1 per volt, and OFFSET CV shifts luma by 0.1 per volt. Hue wraps around the color wheel.
BANDS chooses Smooth or 2–8 bands, each colored at its center. BANDS CV adds 0.7 steps per volt before
rounding. Shifted luma wraps when it exceeds 1, and exact 1 keeps the top color in Smooth mode.

For **Four-source mode**, choose it in the module’s right-click menu or load the **Four-Source Color Layers**
preset. Connect up to four video BUS outputs to channels 1–4 of Rack’s Merge and patch its output to BUS IN.
Any channel can work on its own. The panel shows four video level and clip controls, plus master contrast
and brightness. Use **Four-source controls → Source 1–4** for RGB, saturation and pedestal. At each pixel,
the channel with the brightest resulting luma supplies the entire color. Clip cuts away pixels darker than
its threshold, letting another source show through.

Each CV 1–4 jack addresses one source. A mono cable modulates its level at scan time, so an audio oscillator
can draw stripes inside the picture. For more controls, use a poly cable with lanes 1–7 for level, red, green,
blue, saturation, pedestal and clip. Each adds 0.1 per volt. The SAT and OFFSET positions carry master
contrast and brightness CV in this mode. Rack bypass passes the first BUS IN token through dry.

The four-source control set and layering are based on Dave Jones’s account of his 1974–75 four-channel
colorizer at the Experimental Television Center. [Jones Colorizer – History of the Design](https://www.videohistoryproject.org/jones-colorizer-history-design)

#### VRU–11 Wave Shaper

Shapes the picture's brightness values. RGB mode shapes each channel independently. Luma mode
shapes weighted brightness into grey, reducing color as MIX increases.

- DRIVE scales around mid-grey. BIAS then shifts the result up or down by as much as half
  the black-to-white range, moving where the folds and mirror fall.
- FOLD blends toward a repeating triangle. At full FOLD, each whole-number input maps to black
  and each halfway point maps to white. MIRROR follows with a single V centered on mid-grey.
  At full MIRROR, mid-grey maps to black and black and white map to white.
- CONTR scales around mid-grey after MIRROR, then clamps to black and white. QUANT is off at
  minimum. Once engaged, it rounds to one of 2–64 levels, with more levels clockwise.
- MIX fades from the original RGB to the result. DRIVE CV adds 0.2 per volt. BIAS and FOLD
  CV add 0.1 per volt, and MIX CV adds 10 percentage points per volt. Each sum stays inside
  the knob's range.
- Unpatched BUS IN reads bus 1. SIG lights when a different input bus has an active node
  and Wave Shaper has an output bus. Rack bypass passes the input token straight through.

The **02 Luma Poster** preset uses 50 levels. **04 Four Grey Levels** gives a stronger step effect.

### Mixers and keys

#### VRU–12 Keyer

Cuts a matte from the picture's luma. SOFT sets the width of the transition centred on THRESH.
A pixel at the threshold gives a half-open matte before GAIN and INV. The matte is clamped after
GAIN, then INV can reverse it.

- Set MODE to MATTE for the greyscale mask, COLOR for the mask painted with HUE, or FILL for the
  source picture multiplied by the mask. MIX blends that RGB with the original. The bus carries
  the matte in alpha at every MIX setting, and Display shows the resolved RGB as opaque.
- THR, SOFT, GAIN and MIX CV add 0.1 per volt, within the knob's range. A picture on MOD IN shifts
  the threshold at each pixel. Positive AMT lowers the threshold in dark areas and raises it in
  light areas. Negative AMT reverses that direction.

#### VRU–13 Bus Mixer

Blends BUS A and BUS B. A needs a picture. If B has no picture, A passes through.

- In Mix, Add, Multiply, Screen, Difference and Max, MIX fades from A to the selected blend of A
  and B. With a picture at MATTE BUS, MATTE sets how much the picture's brightness replaces MIX
  at each pixel. At zero, MIX sets the blend. At full MATTE, brightness sets it.
- In Matte mode, MATTE BUS brightness selects A at black and B at white, with a fade between them.
  MIX and MATTE have no effect while that picture is available. Without a matte picture, MIX fades
  from A to B as in Mix mode.
- INV M reverses the matte brightness in any mode that uses it. The MIX and MATTE CV jacks add
  0.1 per volt to the corresponding knobs, within their normal ranges.
- To start a feedback loop, patch BUS out through a Frame Delay back to BUS A and feed a live
  picture into BUS B. You can put Feedback or Deflection Yoke on either side of the delay.
  The delay begins with a black picture.

#### VRU–22 Video Mixer

The place where pictures meet, take their colors and are laid over one another. It is 30 HP wide. Four
pictures come in on A to D. One is live and one is next.

- FADER moves from the live picture to the next one, and at the far end the two swap, as on a T-bar
  fader, so a triangle LFO on FADER goes back and forth between them.
- CUT swaps them at once on a trigger. AUTO moves the fader at the rate set by TIME, 0.02 s to 20 s for a full sweep. Starting halfway takes half as long.
- NEXT picks the next input by button, by TRIG (a trigger that steps to the following input) or by
  NEXT CV, where 0 to 10 V picks A to D in four equal bands. NEXT CV takes precedence over the button and
  trigger and can select an empty input. With ADVANCE on, each finished transition cues the following
  available picture.
- An input with a picture lights red while live and green while next. Its LIVE output sends a 10 V gate
  while live, so sound can follow the picture.
- BLACK, with CV, fades everything to black, last of all.
- An unpatched or inactive input reads as black when selected. NEXT steps only to inputs that have
  a picture. If a CUT or an AUTO take happens while the FADER knob is away from the
  end it started at, the new picture shows whole and stays so until the knob comes back to that end,
  instead of jumping to a part-way mix.
- Presets: Four Colors, Wipe Clock and Gradient Colors.

The transition. MODE picks DISSOLVE, ADD or WIPE.

- A dissolve is a crossfade. In ADD the next picture fades up over the live one, which then fades out,
  so halfway both are at full strength and their colors add where they overlap.
- WIPE sweeps a threshold through the greys of the picture in PATTERN, so any picture is a wipe. A
  Ramps layer gives straight and diagonal wipes, a Video Oscillator gives blinds, a Shapes picture
  gives an iris in the shape you set, and a camera or Feedback picture gives organic ones. SOFT sets
  the wipe's edge. With nothing in PATTERN, a wipe uses the next picture's own greys. The next picture
  then arrives brightest parts first, keyed in over the old one.
- The ALL button (lit while on) shows every patched picture at once. Each input has a LEVEL knob (0 to 100%,
  100% at first); a picture is coloured as usual, scaled by its LEVEL and added to the others, and the sum
  stops at white. A LEVEL of 0 takes a picture out. The right-click menu item "ALL mode averages instead of
  adds" divides by the number of patched pictures instead. While ALL is on, MODE, FADER, CUT, AUTO, NEXT and
  ADVANCE leave the ALL picture alone. The fader and trigger controls still update the live and next
  selections used when ALL turns off. LEVEL only applies in ALL. Each input with a picture lights red
  and sends a LIVE gate in ALL, even at LEVEL 0.

Color. Each input has a HUE knob and a COLOR button.

- With COLOR on, the input is read as a grey picture and its brightness takes that hue: black stays
  black and white becomes the full color. With COLOR off, the picture passes in its own colors. The four
  hues start a quarter turn apart round the color wheel.
- SAT, with CV, sets the strength of all the colors at once. At zero every colored input is plain grey.
- SHIFT is one CV input that moves all four hues round the wheel together. 10 V is once round, as on the
  Rotator's ANGLE.
- Click COLOR to step an input through Off, Hue and Gradient. Its light is dark, white or amber. In
  Gradient, the brightness runs through four colors: black, the input's hue, a hue SPAN further round
  the wheel, and white at the top. SPAN, with CV, is one knob for all four inputs. At zero a Gradient
  input is one hue from black up to white. SAT and SHIFT work on it as they do on Hue.
- The Colorizer keeps its four-stop gradient and its bands: patch one before an input for false color
  and leave that input's COLOR off.

Key. A KEY input lays a picture over the mix, and the mixer cuts the hole for it.

- THRESH, with CV, sets the brightness at which the key opens, and the key's SOFT sets how gradual its
  edge is. They are the same THRESH and SOFT as on the Keyer.
- With nothing in MATTE, the KEY picture's own brightness cuts the hole. A picture in MATTE cuts it
  instead, so one picture gives the shape and another fills it.
- FILL picks what shows in the hole: the KEY picture itself, or a flat color from the key's own KEY HUE
  knob. INV turns the matte inside out.
- KEY ON, a button with a GATE input, switches the layer on and off at the next frame.
- The key comes after the transition and before BLACK, where a hardware video mixer has its last keyer,
  so cuts and wipes go on underneath it.

### Coordinates and signals

#### VRU–30 Coordinate Processor

X and Y run from 0 to 1 across and down the picture. Unpatched inputs generate the raster positions
at pixel centres. A patched input takes the brightness of a picture or a signed coordinate field.
SCALE 2 doubles the picture, positive ROTATE turns it counter-clockwise, and positive OFFSET moves
it right or down. MIRROR X copies the right half to the left. MIRROR Y copies the bottom half to the top.
Patch X OUT and Y OUT to Shapes or Ramps to draw from those coordinates.

#### VRU–31 Color Components

SOURCE chooses PICTURE, three RGB inputs or LUMA with BLUE DIFF and RED DIFF. BUS carries the
assembled picture and six jacks expose its components. Use Signed to delay each colour difference
and keep luma live. Use Axes at both ends of a Coordinate Processor to rotate the two differences
around neutral at the current picture aspect.

#### VRU–32 Video Arithmetic

MODE combines A and B by adding, subtracting, multiplying, taking the absolute difference, minimum
or maximum. GAIN scales the result, GAIN IN multiplies that gain per pixel, and OFFSET moves the
level up or down. RECTIFY can pass both signs, keep the positive half or take the absolute value.
GAMMA changes the curve while keeping its sign. Signed connections preserve levels below black
and above white. The Display and ordinary picture effects clip to black and white.

#### VRU–33 Matrix Mixer

Each row combines A, B and C with three signed gains and an offset. A new mixer routes A, B and C
to outputs 1, 2 and 3. Every control has CV at one unit per 5 V. To add three signals, set all three
gains in one row to 1. For a picture inversion around midpoint, set its gain to −1 and offset to 1.

#### VRU–34 Chroma Keyer

KEY selects a dominant primary colour or a target HUE. TOLERANCE sets the fully selected range,
SOFT fades its edge, and MIN SAT protects grey and weakly coloured areas. White on MATTE shows
where BACK replaces FRONT. Send that matte through Frame Delay or Video Arithmetic, then use it in
Bus Mixer's Matte mode to compose with the edited matte.

#### VRU–35 Video Filter

LOW is the soft picture. BAND and HIGH carry middle and fine detail centred on zero. Add all three
in Matrix Mixer to reconstruct the input: byte pictures add back exactly, float or signal sources
match within float error (which at a Display can occasionally be one byte level), and layers that
reach the ±1024 safety limit no longer add back. FINE and BROAD set the two reaches and exchange
roles if they cross. DIRECTION works across, down or both ways. EDGE outlines the strongest colour
transition. Ordinary colour modules cut off levels below black on BAND and HIGH.

#### VRU–36 Band Separator

LOW and HIGH divide the brightness scale. SOFT widens both transitions. PICTURE sends the share of
the original picture in each band and MASK sends its weight alone. Sum DARK, MIDDLE and LIGHT in
Matrix Mixer for the original picture. Give each band a different Frame Delay to combine three times.

#### VRU–37 Video Logic

QUANT splits A into eight brightness steps. Patch BIT 2, BIT 1 and BIT 0 to another Video Logic's
A, B and C in BITS mode to reassemble them. AND, OR, XOR and NOT use THRESH to decide which
parts of a picture are high. A > B compares the two brightness levels directly, with THRESH
setting the bias. BUS shows the result in Grey, RGB, Spectrum or a Custom palette. CYCLE rotates
the palette entries while the bit outputs keep their original values. Edit the eight custom
colors in the context menu.

COUNT and SHIFT run across the picture, down separate columns, or at the video field rate.
DIVIDE sets the number of clock steps per change. An open A lets COUNT run freely and gives
SHIFT its own repeating sequence. B clears parts of the register and RESET clears the whole
grid. With A and B open, the mapped 320 × 240 cells match across every render size regardless of
when a Display is opened, how often it redraws, or DIVIDE changes. A patched A or B is sampled
from each render size's picture, so wired cells can differ between sizes.

#### VRU–38 Waveform Sampler

IN records audio or CV over 0.5–200 ms. FREE captures continuously. TRIG starts a capture on a
trigger or on a rising zero crossing when TRIG is open. HOLD keeps the last complete capture.
BUS reads that waveform across the screen, down it, outward from the centre or around the
centre as an angle. X IN and Y IN replace the screen coordinates with other pictures.
CONTOUR shows the filled area, its outline or a signed distance. Use BUS to warp coordinates
with Video Arithmetic or enable a contour on Display.

#### VRU–39 Texture Generator

WIDTH and HEIGHT set grain dimensions. RATE and SOFT range from held blocks to changing clouds.
DRIFT X and Y move the texture right or down at positive settings. With OFFSET at zero, A and B
supply independent signed noise for moving coordinates. BUS can blend three noise fields into colour.
SEED repeats the pattern after RESET.

#### VRU–40 Video Router

OUT 1 and OUT 2 each have a FROM and their own mode. In Switch, FROM selects a source by knob or
CV. A control picture divides its brightness into bands that select the patched sources in order.
In Stack, FROM sets the top source, KEY sets where each layer begins to cover, and SOFT blends
the transition. The last patched source is the background. OUT 1's selected source is drawn even
with no cable on OUT 1, and a loop or over-deep chain on a source used by either output blanks both.

These processors preserve signed levels between signal modules. Display limits levels to black
through white. Each patched extra output claims an id from the shared 64-bus pool and keeps that
reservation when unplugged.

### Time and memory

#### VRU–14 Feedback

Feeds the previous output back into the picture. ZOOM, ROTATE and X/Y transform that history, and
HUE shifts its colour on each pass. CLAMP holds the edge pixels, WRAP tiles the picture, and BLACK
samples black outside the frame. A half turn fits a rectangle and a quarter turn fits a square at
the default zoom and offsets.

- ADD sums the live input and the scaled history, with gain up to 1.2. BLEND crossfades from the
  input to history, reaching full history at gain 1. KEY fades dark areas of the transformed history
  toward black below the threshold. At zero KEY is off.
- The seven CV jacks add to their knobs within the knobs' ranges. +1 V adds 36° to ROTATE or HUE,
  a tenth of the frame to X or Y, and 0.1 to GAIN or KEY. +10 V doubles ZOOM before clamping.
  A rising 2 V pulse at CLEAR or a press of the CLEAR button empties history. Initialize clears it too
  and turns on the fade option.
- SIG follows the active input bus. If the source goes away, output goes to NO VIDEO and Feedback
  holds its history until the source returns. With BUS IN unpatched it listens on bus 1.
  The clock ticks every 1/60 second of audio time. Feedback steps once per rendered tick and skips
  ticks in which it is not rendered.
- "Fade trails fully to black" keeps the history in floating point so a trail can die away to pure
  black. With 8-bit history, rounding can hold a dim grey (about level 10 at gain 0.95, 25 at 0.98,
  and 50 at 0.99). A new Feedback has the option on. Patches saved before the option existed load
  with it off. The plugin-wide "Full precision between modules" setting uses floating-point history
  regardless of this option.

#### VRU–15 Freeze Frame

Mixes a captured picture with the live input. BUS IN reads bus 1 when open. A
live source is required for output, even at full HOLD. Bypass forwards the
source token.

- TRIG requests one capture on a rising edge at 2 V. Below 0.1 V or unplugging
  re-arms it. STROBE requests captures periodically from 0 to 12 Hz on the knob.
  STROBE CV adds 0.25 Hz per volt, with a combined range of 0 to 24 Hz. Edges and
  strobe periods without a live source are ignored.
- The first render through the module after a request supplies the picture and
  sets its stored size. Multiple requests between renders can produce one
  capture. Other readers resample that picture. If Video Probe captures first
  at 320 × 240, a larger Display will scale up the stored picture.
- The frozen fraction is HOLD × BLEND. Each CV input adds 0.1 per volt to its
  knob, clamped to 0–1. Until a picture is captured, the live picture passes
  through. The red lamp indicates HOLD. Green SIG indicates a live source and
  an allocated output bus.
- CLEAR drops the picture even with no source connected and blocks capture
  while pressed. A fresh trigger or strobe after release can capture again.
  Initialize and patch or preset load start with an empty store.
- Manual Hold and Clear Ready start dry. Frozen Full sets the held fraction
  to 100%, and Ghost Freeze sets it to 31.5%. Send TRIG to capture with these
  presets. Slow Strobe captures at 1.5 Hz and uses the full held picture.

#### VRU–27 Frame Delay

Shows its input picture a few frames later, 1 to 30 of them (a frame is 1/60 of a second). It is 7 HP
wide, with FRAMES, a CV jack and a CV AMT trimmer. Presets include Short Echo, Slow Trail, Half
Second and Signed Trail.

- It is what lets you cable a loop. A picture that goes round a loop with no delay in it is an error
  (Display writes CYCLE), but a loop that goes through a Frame Delay is fine: the delay shows the
  picture from a few frames back, so each picture is built from the last one. Put a Video Mixer, a
  Rotator or any other chain in the loop and the picture feeds on itself. Demo patch 7, Loop Through A
  Delay, is the starter.
- Until the delay has a picture that old it shows black, so a loop starts from nothing. If its source
  stops, the delay stops showing a picture (NO VIDEO), as Feedback does. Resetting the module clears
  what it holds.
- When FRAMES is turned up while it runs, by hand or by CV, the delay holds the picture it was showing
  until a newer picture reaches the requested age. Turning FRAMES down lets the picture advance immediately
  if enough history is available.
- The delay is counted in 60ths of a second of audio time, not in screen frames. If Rack draws slower
  than 60 a second, the delay is still the same length in time, so some frames are never shown. Every
  Display, every picture size and the Syphon Out see the same delayed picture.
- With a live picture on Bus Mixer B, a return to A can start through several Frame Delays or through a
  delay and processors such as Focus. Bypass sends the input token straight through. Bypassing the only delay
  in a live loop makes it a cycle.
- Each Frame Delay keeps up to 31 pictures plus the last picture it showed if that frame has fallen out of
  the ring. With full precision on, new pictures that would exceed the 256 MiB float history limit are stored
  as 8-bit. A signed source, such as Video Arithmetic or Ramps DIFF, keeps its float levels below black
  and above white through the delay. If the signed history would exceed 256 MiB, Frame Delay stores
  clipped pictures and says so in the FRAMES tooltip and context menu. Freeze Frame and Feedback
  continue to work on ordinary pictures.

### Outputs and bridges

#### VRU–16 Display

Shows a bus inside Rack. It has three video inputs, A, B and C.

- The SEL button, or the right-click Input menu, picks which input is on screen. The screen reads the
  first channel. THRU passes every channel of the selected input, including when Display is bypassed,
  so a Merge cable can continue to downstream modules. Open A previews bus 1 and sends 0 V from THRU.
- Picture size, in the right-click menu, sets the most lines the picture may have: 1080 (1440 x 1080),
  720 (960 x 720) or 540 (720 x 540). Rack remembers the size you last chose in any Display: a new Display
  starts at it (720 until you choose one), and so does a patch saved before 2.4.0, which has no size of
  its own. A size saved in a patch always wins. Panel width, Rack zoom and screen pixel density set the
  actual render height between 480 lines and the selected maximum. REC holds the size of its first
  picture throughout the take. Fewer lines draw faster, so pick 720 or 540 when a heavy patch stutters.
- Double-click the picture to fill your whole screen with it, scaled to fit with black around it. Click
  anywhere or press Esc to go back. Rack's own window returns to how it was. Full screen uses the screen
  Rack is on; it does not use a second display. If your Mac goes to sleep while the picture is full
  screen, it goes back to Rack's ordinary window first, so the window is there when the Mac wakes.
- SHOT saves a PNG. REC records an H.264 .mov, and a second press stops it. Files go to
  `~/Pictures/Video Research Unit` unless you pick another folder in the right-click menu. REC needs
  macOS.
- L and R are audio inputs for REC only. Patch a cable into L, R or both before you press REC and the
  movie gets a stereo sound track (AAC): ±5 V is full level, anything louder is clipped. One cable alone
  is heard on both sides. On a take with audio, changing which channels are patched changes the stereo
  routing. With both channels open at the start, the whole take stays video-only even if you patch
  audio later. Audio sets the clock for a take with sound, so pausing Rack pauses that movie and its
  elapsed timer. Video-only takes use wall time. If Rack's audio sample rate changes while recording
  sound, the take stops and saves the audio captured at the original rate. For sound alongside Syphon,
  send Rack's audio out through your audio interface or a loopback device.
- The right-click Panel width menu offers 12, 16, 20 and 24 HP, or full height, the default.
- The right-click menu also holds plugin-wide settings. See [Display settings](#display-settings).

#### VRU–08 Syphon In

Brings in a picture from a Mac app that publishes a Syphon server. Choose the server in the
right-click menu. Servers with the same name show their system identifiers. If a server restarts,
Syphon In reconnects by name when it has a single match. The screen shows the received picture size
or the status of the selected server.

Turn Receive off or choose None to stop reception and clear the frame. **Keep video running when
hidden** also applies to Syphon In. The bus keeps the sender's RGB values and treats the picture
as opaque.

#### VRU–17 Syphon Out

Publishes a bus as a Syphon server that other Mac apps can pick up. Frames are 4:3, either 1024 x 768
or 1440 x 1080, chosen in the right-click menu. The server name is `VRU – <label or module id>`.
SIG shows whether the input bus is active even with PUBLISH off. LINK shows that the Syphon bridge is available.
OUT shows that the module recently had a picture ready in the draw path. Publish Off, bypass and loss of the
input picture withdraw the server. When Rack skips drawing Syphon Out, clients keep the last
picture and OUT goes dark. Keep the module visible for continuous delivery.

#### VRU–26 Video Probe

Turns a picture into voltages. It is the one module that works from picture to sound instead of sound
to picture. It is 20 HP wide. It has four presets: Photocell, Wide Average, Audio Scan and Bright Spot
Gate. All four set SCAN off, LINES to 240 and SLOW to x1.

The read point. BUS IN takes any video bus. X and Y move a read point over the picture: -5 V is the
left (or bottom) edge, +5 V the right (or top) edge, and anything beyond stays at the edge. The X and Y
knobs set where the point rests, and the X and Y jacks add to it (each jack has a small AMT knob that
scales or flips it). SIZE reads a square patch instead of a point and gives its average, up to the
picture's full height. SMOOTH slows LUMA, R, G and B (off at the bottom, a one-second time constant at the top).

The outputs.

- LUMA (brightness), R, G and B give what is under the point, 0 to 10 V, at every audio sample. Swept
  slowly it is a photocell moved across the screen. Swept at audio rate by an oscillator, an LFO or Scope
  Trace's SWEEP output, the picture becomes a waveform you can modulate with or listen to.
- AVG and MOTION update with each picture. AVG is the average brightness of the whole picture.
  MOTION is the mean change since the previous picture (12.5% of full brightness reads 10 V).
  It reads zero on the first picture after a bus change or a signal gap.
- GATE compares the unsmoothed brightness under the read point to LEVEL every audio sample.
  It switches between 0 V and 10 V with a small margin around LEVEL.
- FRAME pulses at 10 V for 1 ms when the audio side takes a new picture. X, Y, SCAN and SMOOTH
  can change the read between pulses. FRAME can clock a sample and hold or a sequencer.

The panel shows the picture with the read point and patch drawn on it. SIG is lit while pictures
arrive.

SCAN and LINES. With the SCAN switch on, an axis with no cable in its jack follows the video clock instead of its
knob. With nothing in X or Y, the whole picture is read as a raster: left to right and top to bottom, once per
picture, at LINES lines (16 to 600; 240 is 59.94 pictures a second). Each audio sample is the average of the picture over
the cell that sample stands for (see Raster for the rule), so SIZE only ever widens that cell. At SLOW x1 a line is only
about 3 samples at 48 kHz, so the scanned picture comes out as about 3 columns by LINES rows; SLOW (x1 to x128) makes a
picture K fields long so each line has K times the samples (see the table under Raster). When Y follows the clock, the flyback reads black and the preview marker disappears. A patched Y keeps
reading through flyback. Set LINES and SLOW to match the Raster or Scan Sync you are patching to.
A direct Rack cable delays the signal by one engine sample. With SCAN off, X and Y set the read point.

The rule from picture to sound: the output is the picture's brightness along the path that X and Y
trace, and the picture underneath refreshes about 60 times a second, one picture late. Sweeping X at a
frequency f across a picture of N vertical bars gives a tone at N times f.

Limits.

- The picture is read at 320 x 240 and is redrawn with the screen, which is 60 times a second unless
  you changed Rack's frame rate. The read point moves at audio rate, but the picture under it only
  changes at the picture rate.
- LUMA, RGB, AVG, MOTION and GATE hold their last voltages on signal loss or bypass. SIG goes dark
  and any FRAME pulse already in progress finishes. With hidden rendering and the render thread both off,
  the Probe holds after a quarter second without a draw. With the default hidden rendering enabled,
  it keeps receiving pictures while scrolled out of view, at up to 30 per second when nothing is on screen.

Two ways to start.

- Control a sound from a film: Video Player BUS into Video Probe BUS IN, an LFO into X, and LUMA to a
  filter's cutoff. The brightness along a line through the film now moves the filter.
- Hear a picture: Scope Trace SWEEP into X, a slow LFO into Y, and LUMA to an audio output. LUMA is 0 to
  10 V, so put a DC blocker or a mixer with an offset control before loud speakers. Each sweep of the
  screen plays one line of the picture, and the slow LFO moves that line up and down.

Demo patch `VRU-2.3.0-test.vcv` has a Video Probe row that uses LUMA to set the pitch of a second
oscillator's bars.

#### VRU–19 1V CV Out

Eight mono lanes scale ordinary Rack CV for routing through Rack's Audio module to a
DC-coupled hardware interface. RANGE sets a shared limit of 0–1 V, ±1 V, 0–5 V, or ±5 V
at the Rack jacks.

- LVL multiplies the first input channel by 0 to 1 and defaults to 0.1. INV reverses the
  input's sign before OFF adds an offset from −1 to +1 V. With IN unpatched, the input
  contribution is 0 V, so OFF can supply a constant within the selected range.
- SLW smooths changes in the limited voltage when turned up. At zero it bypasses smoothing.
  Changing RANGE applies the new limits on the first sample, even at maximum slew.
- The green light follows the output's position between the lower and upper limits. In a
  bipolar range, 0 V is halfway up the scale. The red light indicates clipping or invalid
  lane data. Invalid lane data sets that lane to 0 V immediately.
- CAL sends a fixed 0 V, 0.5 V, or 1 V reference to all eight Rack outputs, bypassing lane
  controls. Measure the downstream voltage at the hardware jack to check the interface's
  gain and offset. The module supplies the Rack reference and has no interface adjustment.
- SAFE in Mute immediately sets all outputs to 0 V, including when CAL is active. This
  controls Rack voltage. Board-level voltage depends on the downstream signal path.
  Randomize skips RANGE, CAL and SAFE. Initialize restores 0–1 V, CAL Off and SAFE Run.

The factory presets 00 0-1V Safe and 01 Bipolar Safe select 0–1 V and ±1 V with SAFE
in Run. Presets 02 through 04 select the three fixed references. Preset 05 Safe Mute
sets SAFE to Mute.

### Modulation

None of these modules carries a video bus. Their outputs are ordinary Rack CV, so patch them to
anything.

#### VRU–18 Dual LFO Chaos

A and B produce sine waves. A also phase-modulates B, even when DEP A is zero. RATE A and
RATE B cover 0.01–20 Hz before their 1 V/oct inputs, which accept ±10 V and can raise the
effective rate up to 40 Hz.

CHAOS sets the pace of a deterministic Lorenz trajectory. The CHAOS input adds one full knob
turn per 10 V. SLEW smooths X and Y. Each A cycle updates S&H with the current smoothed X
and produces a 10 V, 1 ms pulse at CLK. RANGE selects ±5 V or 0–10 V for A, B, X, Y and S&H.
DEP A and DEP B scale their respective outputs around 0 V or 5 V.

A rising RESET signal at 2 V sets A to phase zero and B to a quarter-cycle. Bring RESET to
0.1 V or below to rearm it. Rack's Initialize command also resets the chaos trajectory,
smoothing, S&H and clock.

#### VRU–23 Octoscillator

Eight chaotic CV channels with three outputs each (X, Y and Z), 24 in all.

- SPEED changes the pace of the motion, and its CV input adds one octave per volt. SPREAD
  distributes the eight local rates, and each channel's RATE adds its own adjustment. With
  Staggered Doubling, each local trajectory advances twice as fast as the previous one. The
  128× speed ceiling is a time multiplier. The motion is irregular, so it has no fixed frequency.
- RELATE blends each independent trajectory into a shared one. At 100% all channels use the same
  XYZ values before depth and offset. The RELATE input adds 10 percentage points per volt. A rising
  edge at RESET restarts all nine trajectories. The knobs, SPEED CV and RELATE CV update every 32
  samples. RESET and the outputs are evaluated every sample.
- Each channel's DEPTH and the master LEVEL scale the motion around the range midpoint. RANGE
  selects nominal bounds of ±5 V, 0–5 V or ±1 V before OFFSET. The trajectories can peak inside
  those bounds. The 0–5 V midpoint is 2.5 V, so zero depth holds 2.5 V plus OFFSET.
- The green/red indicators show the sign and magnitude of each blended X before depth and offset.
  Bypass turns them off.
- Patch the outputs to position, rotation, colour, keying and mixer controls. Start with small DEPTH
  settings.
- Very fast CV works spatially only on destinations with scan-time capture (such as Deflection Yoke);
  frame-sampled controls can alias.
- Presets: Slow Together, Eight Own Drifts, Fast Jitter, Staggered Doubling and Gentle Fine Mod.

#### VRU–25 Vector Osc

A pair of oscillators made to feed Scope Trace's X IN and Y IN, so the XY picture is a rich figure that
moves by itself. It is 16 HP wide (12 HP before the CV jacks below were added; in an older patch it
overlaps a module placed straight after it until one of them is moved).

- FREQ sets X, with a V/OCT jack.
- RATIO sets how fast Y runs compared with X and snaps to whole and simple ratios (1:4 up to 9:1); FINE
  moves it up to a semitone off the chosen ratio so the figure turns slowly, and the RATIO jack steps
  along the list (1 V per step). RATIO and FINE change Y's speed while its phase keeps running. Use SYNC
  to restart from the phase set by PHASE. Each voice on each axis is capped at 45% of the sample rate.
- PHASE turns Y against X: at 1:1 with a sine wave, a quarter turn (the default) draws a circle.
- VOICES (1 to 8) stacks that many copies of each side, slightly detuned and averaged, and DETUNE sets
  how far they spread (zero is one clean line). The figure becomes a bundle of traces that slowly
  breathes.
- WAVE runs each voice from sine through triangle and saw to square; Y WAVE makes Y's shape differ from
  X's. LEVEL scales X and Y.
- Every knob except FREQ has a CV jack under it with an AMT attenuverter (minus 100% to plus 100%, 100% by
  default): RATIO (1 V per step), FINE and Y WAVE (5 V is the whole way), PHASE (10 V is one turn), VOICES
  (10 V sweeps 1 to 8), DETUNE, WAVE and LEVEL (10 V is full). To control the amplitude with an
  envelope, turn LEVEL to zero, leave its AMT at 100%, and patch the envelope into LEVEL CV. FREQ's jack
  is V/OCT.
- Loading a preset or patch and sending a rising edge to SYNC each restart every voice and reset Z to
  10 V.
- X and Y are ±5 V at full LEVEL. Z runs from 0 to 10 V and measures how fast the trace moves before
  LEVEL is applied. It stays brighter during slow motion and dims during fast motion, with a 2 ms
  time constant that makes brightness lag changes in speed. Patch Z to Scope Trace's Z CV jack.

For a circle, patch X and Y into Scope Trace in XY Lissajous mode. Choose sine on both axes, RATIO 1:1,
FINE 0, PHASE 90°, and DETUNE 0, then send a SYNC pulse. Set Scope Trace's TIME to at least one cycle
of X (about 15.3 ms at the default FREQ). On a 4:3 display, set X SCALE to about three quarters of
Y SCALE with ROTATION at zero so the circle has equal radii in pixels.

#### VRU–28 Scan Sync

Pulses and ramps that follow the picture, so ordinary Rack signals can stand still on a scan module.
It is 10 HP wide, with LINES and SLOW knobs and four mono CV outputs.

- TOP starts a 10 V pulse on the first sample at or after each picture starts. Its width is 1 ms or
  half the picture period, whichever is shorter. DOWN ramps from 0 V at the top to 10 V at the
  bottom of the visible picture and holds at 10 V through flyback.
- LINE pulses at 10 V for the first 1 ms or half of each line, whichever is shorter. ACROSS ramps
  from 0 V to 10 V along each line. Both include the 22.5 flyback lines. At x1 and 48 kHz a line is
  only 3.05 samples long, so LINE and ACROSS are coarse. The final half-line pulse can join the next
  picture's first pulse. At x32 the pulses can have a gap, but Rack can sample across that gap, so
  LINE is still unsuitable for counting lines by rising edges.
- Match both LINES and SLOW to the receiving scan. Scan Sync and Scan Processor cover 8 to 1050
  lines, Raster and Video Probe cover 16 to 600, and Deflection Yoke covers 120 to 600. Match the
  effective count after presets and CV. Scan Sync has no CV inputs, so changing the count by CV on
  another module can break alignment. Use 240 lines and x1 with fixed-clock clients such as Video
  Oscillator's scan-sampled inputs and Colorizer's level CV.
- Each Rack cable adds one sample of delay. A TOP edge already occurs up to one sample after the ideal
  boundary due to sampling. A reset module receives it one more sample later, and another cable from
  that module to the scanner adds a further sample. Directly patched DOWN similarly reaches a
  deflection input one sample after the source produces it. The Yoke's coil filter also smooths the
  jump across the first few lines.
- Scan Sync anchors timing to Rack engine frame zero. Changing LINES, SLOW or the sample rate maps
  the current frame onto the new clock immediately, so phase can jump or a pulse can change length.
  See [Video clock](docs/architecture.md#video-clock).

## Patching ideas

- **A loop.** Put a Frame Delay in a loop with a Video Mixer and a Rotator, as in demo patch 7. Each
  picture is built from the last, turned and shrunk a little, so a shape leaves a spiralling trail. A
  Feedback module does something similar without a loop cable.
- **One picture bends another.** Send one Video Oscillator into FM IN on a second, as in demo patch 8. Or
  send a Shapes or Ramps picture into the MOD IN of a Color Lab, a Keyer or Ramps, or into the LIFT IN
  of a Scan Processor.
- **Picture to sound, and back.** Video Probe turns any picture into voltages. Use LUMA to drive a filter
  or a pitch, or sweep X at audio rate to hear the picture. Send the same voltages back into a
  Video Oscillator's FREQ or into a Deflection Yoke, and the sound bends the picture that made it.
- **A picture through a signal.** Video Probe with SCAN on reads a picture as a stream of samples, any Rack
  module can process that stream, and Raster paints it back as a picture, as in demo patch 9. It is coarse (about three
  samples a line) and meant for low line counts.
- **Sound to picture.** Audio into Scope Trace's X IN and Y IN draws it. Audio into a Deflection Yoke
  coil, a Scan Processor or the Video Oscillator's IN A and IN B bends a picture at audio rate. See
  [Latency](#latency-sound-bending-a-picture).
- **Shapes as a matte.** A Shapes picture through a Keyer, a Wave Shaper fold or a Colorizer gives a
  matte, an outline or a halo. As the PATTERN of a Video Mixer wipe it gives an iris.
- **Slow movement.** Octoscillator and Dual LFO Chaos outputs on Rotator, Shapes, Colorizer and Video
  Mixer controls make a picture that never repeats, as in demo patch 5.

### Latency: sound bending a picture

Sound that bends a picture is not instant. Deflection Yoke and Scan Processor (on the video clock, see
Scan Sync) and the Video Oscillator's IN A, IN B and BEND read the sound over a window one field long (16.7 ms at the default 240 lines), so a
sample shows up on a Display between 0.04 ms and about 33 ms after it was made (about 17 ms typically),
before the monitor's own delay. With "Render video on its own thread" on, add one more tick: about 50 ms
worst and 25 ms typical before the screen. Scope Trace draws the newest samples and is a frame behind
at most (up to 17 ms). The derivation is in `docs/architecture.md`, "Latency: from a sample to the
screen".

## Display settings

These right-click menu settings apply to the whole plugin and are saved with Rack's plugin settings.

- **Keep video running when hidden** (on by default). Every picture keeps advancing while no Display is
  on screen. Beam trails, the Video Oscillator and Feedback carry on, so a Display you scroll back to
  shows no jump. SHOT and REC also work while the Display is scrolled out of view, and so does Video
  Probe. If no Display, Syphon Out or Video Probe is on screen at all, the pictures are made 30 times a
  second instead of 60. With this setting and threaded rendering both off, Display needs to be drawn
  on screen or in fullscreen to feed SHOT and REC.
- **Render video on its own thread** (off by default). The pictures are made on a thread of their own,
  60 a second at a steady pace, so a slow video graph does not stall Rack's interface and a slow
  interface does not stall the video. The Display shows the newest finished picture, so it is up to one
  picture late. SHOT, REC and Video Probe take their pictures from that thread even with hidden
  rendering turned off. Turn it off again at
  any time to go back to drawing on Rack's interface thread.
- **Full precision between modules** (off by default). Modules normally pass each other pictures with
  256 levels per color. With this on, Color Lab, Colorizer, Wave Shaper, Keyer, Bus Mixer, Video Mixer,
  Freeze Frame, Frame Delay, Ramps, Shapes, the Video Oscillator, Rotator, Feedback, Deflection Yoke,
  Line Field, Focus, Scope Trace and Scan Processor hand each other pictures with fine steps and round to
  8 bits only where a picture leaves the graph. A gain of 0.25 followed by 2.0 then keeps its levels,
  and a loop through a Frame Delay, a Rotator or a Feedback fades smoothly to black. Pictures from Video
  Player and Syphon In are 8-bit to begin with. The cost is memory: it uses about four times as much
  while it is on. A Frame Delay stores an incoming picture as 8-bit if its float history would exceed 256 MiB,
  and its tooltip says so.

## Demo patches

The numbered demo patches are not inside the plugin. They are ordinary patch files in a separate
download on the release page, `VideoResearchUnit-demos-<version>.zip` (in this repository they are in
`patches/`). Unzip it and open any patch with File > Open in VCV Rack. The numbered demos use only VRU and the
free VCV Fundamental and Core modules. Each patch has a Notes module that says what to try.

| Patch | What it shows |
| --- | --- |
| `1 - Scope Trace Lissajous.vcv` | Two oscillators a fifth apart draw a Lissajous figure on Scope Trace, and LFOs detune and turn it. |
| `2 - Video Oscillator Moire.vcv` | Two Video Oscillators mixed in Difference mode in the Bus Mixer make moiré stripes, painted by a Colorizer. |
| `3 - Feedback Tunnel.vcv` | A Shapes star fed back into itself through Feedback makes a glowing tunnel, bent by a Deflection Yoke. |
| `4 - Slow Scan Processor.vcv` | A slow patch for leaving running: a Scan Processor draws a Video Oscillator and a Shapes picture as lines, moved by very slow LFOs. |
| `5 - Octoscillator Garden.vcv` | An Octoscillator moves a Shapes ring, a Rotator's kaleidoscope folds and a Colorizer, so nothing repeats. |
| `6 - Muybridge on the Scan Processor.vcv` | A film clip drawn as lines by a Scan Processor. It needs a video (see below). |
| `7 - Loop Through A Delay.vcv` | A Video Mixer, Rotator and Frame Delay in a loop leave a spiralling trail behind a moving shape. |
| `8 - One Oscillator Bends Another.vcv` | One Video Oscillator sends its picture into FM IN of a second, so the second one's bars bunch and spread. |
| `9 - A Picture Through A Signal.vcv` | A Video Probe with SCAN on reads a Shapes picture as a signal, and a Raster paints that signal back into a picture. |
| `10 - Locked Coils.vcv` | A grid bends around a shape. A delayed copy of the picture drives the other axis. |
| `11 - Light and Relief.vcv` | Two pictures set the colour and height of a rotating surface. Compare them with Display B and C. |
| `12 - Spiral Study.vcv` | A star lifts a spiral. Switch between WRAP and TRACE to change how the stripes travel along it. |
| `13 - Drawing by Voltage.vcv` | Vector Osc draws an XY path across a colour field. |
| [14 - Vasulka Sphere II.vcv](patches/14%20-%20Vasulka%20Sphere%20II.vcv) | Two Scan Processors bend rows and a spiral around a sphere. Deflection Yoke bends the whole picture. |
| [15 - Grazing Light.vcv](patches/15%20-%20Grazing%20Light.vcv) | A rippling horizon, a diamond and an open cylinder, all in black and white. Use SEL to change views. |
| [16 - Source and Scan.vcv](patches/16%20-%20Source%20and%20Scan.vcv) | Two Displays show the source picture and the horizon from demo 15 side by side. |
| [17 - A Picture As Coordinates.vcv](patches/17%20-%20A%20Picture%20As%20Coordinates.vcv) | A ramp and a shape become X and Y coordinate fields for Video Arithmetic. |
| [18 - Contours in a Signed Loop.vcv](patches/18%20-%20Contours%20in%20a%20Signed%20Loop.vcv) | Ramps steers Shapes through Coordinate Processor. A second Display shows a signed Frame Delay loop, with its clipped picture on input B. |
| [19 - Late Color.vcv](patches/19%20-%20Late%20Color.vcv) | Keeps luma live while delaying the two colour differences. An Axes branch rotates the differences. |
| [20 - Three Times.vcv](patches/20%20-%20Three%20Times.vcv) | Separates three brightness bands, delays them separately and adds them in Matrix Mixer. |
| [21 - Same Brightness.vcv](patches/21%20-%20Same%20Brightness.vcv) | Compares chroma and luma keying on a grey figure and green field of the same brightness. |
| [22 - Through Moving Water.vcv](patches/22%20-%20Through%20Moving%20Water.vcv) | Two signed textures bend a star. A second Display shows the texture in colour. |
| [23 - Two Arrangements.vcv](patches/23%20-%20Two%20Arrangements.vcv) | One texture arranges four moving sources in two ways. An LFO moves the second arrangement through the sources. |
| [24 - Soft and Detail.vcv](patches/24%20-%20Soft%20and%20Detail.vcv) | Delays the soft layer and keeps the detail live. A second Display reconstructs the undelayed source. |
| [25 - Sound Horizon.vcv](patches/25%20-%20Sound%20Horizon.vcv) | A captured waveform draws a polar contour and bends the coordinates of a polygon. |
| [26 - Bit Echo.vcv](patches/26%20-%20Bit%20Echo.vcv) | Separately delayed bits become a colour picture. A second Display shows the shape's field-count trail. |
| [27 - Turning Raster.vcv](patches/27%20-%20Turning%20Raster.vcv) | The Yoke bends a grid and spins the whole raster through its phosphor trail. |
| `70s V slow tide.vcv` | A patch that plays itself for leaving running: one film through a Frame Delay, Feedback and a Rotator, moved by slow LFOs. It needs a video (see below) and the free Marbles module from Audible Instruments. |

`Folded-Aurora.vcv` and `Scan-Landscape.vcv` are two older patches in `patches/` that are not in the
download. Two test patches, `VRU-2.2.0-test.vcv` and `VRU-2.3.0-test.vcv`, hold one row for each
feature added in those versions: Vector Osc, the Video Oscillator hold knobs and the Video Mixer gradient
for 2.2.0, and Video Probe, a Frame Delay loop, FM IN, LIFT IN and Feedback's fade option for 2.3.0.
Each row ends in its own Display. `VRU-2.4.0-clock-test.vcv` has three rows that show the video clock: a Deflection Yoke driven by
Scan Sync stands still, driven by a free-running LFO it rolls, and with Scan Sync resetting that LFO it
stands still again.

The demo `6 - Muybridge on the Scan Processor.vcv` needs a video. The same zip has a `clip` folder
with Eadweard Muybridge's "The Horse in Motion" (1878, public domain) as an MP4, plus its credits.
Right-click the Video Player, choose "Open video file...", and pick the MP4. Any other video works
too. The original GIF is on Wikimedia Commons:
https://commons.wikimedia.org/wiki/File:Muybridge_race_horse_animated.gif

### Playing Vasulka Sphere II

Use SEL to follow the picture backwards through the patch.

- **A · Deflection Yoke.** H REF starts at FIELD. Click LINE to move the bend inside each sweep.
  Return to FIELD and click the ratio below it once to go from ×2 to ×3.
- **B · Scan Processors.** The left one draws rows, the right one a spiral. On the left,
  click HIDE to remove the rows that curve out of sight. CLEAR brings them back. In VEIL,
  turn PASS to set how much of those rows you see. Each scan controls its own strokes.
- **C · Keyer.** MATTE gives the disc a sharp rim. Try COLOR and FILL, then go back to B.
  The two colour gradients change while the outline of the sphere stays round.

Shapes makes a disc that fades evenly from white at the centre to black at the edge. Both inputs
of the first Bus Mixer take that disc. SCREEN turns the slope into a parabola. Both Scan Processors
read it at LIFT IN with GAMMA at 2. Opposite LIFT settings form the two halves of the sphere.
The same LFOs move both cameras so their rims meet.

### Grazing Light and Source and Scan

At [18:46 in Steina and Woody Vasulka’s *Objects*](https://www.youtube.com/watch?v=_wBu_q3cRrI&t=1126s),
two small white peaks rise above a rippling horizon. Go back to [18:27](https://www.youtube.com/watch?v=_wBu_q3cRrI&t=1107s)
to see the shore. Steina describes sheep feeding on seaweed in Iceland in her account of the related
[*Variation on Grazing*, pp. 7–8](https://www.espacemultimediagantner.cg90.net/wp-content/uploads/2015/01/GUIDE_EXPO_VASULKA.pdf#page=7).
These patches make their own moving picture in VRU. They need no movie or network connection.

In **15**, leave SEL on **A** and watch the two peaks cross. The Scan Processor wraps the picture
around 188 rings viewed almost edge-on. Light builds where the lines crowd together.
Turn COUNT down toward 90 to see the gaps. Try VEIL and raise PASS to bring back the hidden lines.
**B** and **C** use the Deflection Yokes on the fourth and fifth rows. Two sine ramps a quarter
cycle apart bend the picture into a cylinder. Tapering the two signals toward the ends produces
the diamond. Turn AMT under S COIL on the corresponding Yoke to tilt the form.

In **16**, watch the spots on the left screen become peaks on the right. Each SEL works independently.

| SEL | Left Display | Right Display |
| --- | --- | --- |
| A | The moving picture at BUS IN sets the light. | The finished horizon, with focus, contrast and grain. |
| B | The greys at LIFT IN set the height. | The scan before the final processing. |
| C | The two moving Shapes on their own. | The frozen frame of Snow that supplies the water texture. |

Set the left Display to **B** and keep the right on **A**. Turn MIX on the first Bus Mixer to the
right of the Scan Processor from 0.317 toward zero. The ripples flatten while the light keeps moving.
At zero, SCREEN combines a ramp with itself to give `1 − r²`, where `r` is the ring radius.
GAMMA at 2 takes the square root, giving the dome its profile.

## Old patches

Patches saved by earlier versions load in 2.8.3. The new controls preserve the original settings and
cables. The wrap seam in Rotator and Feedback now samples the start of the image when rounding used
to carry it past the end. This fixes a crash and can change a few pixels in an old picture.

Deflection Yoke grew from 20 to 37 HP in 2.7.0 and Scan Processor from 13 to 39 HP in 2.8.0.
If a panel overlaps its neighbour, move the panels in Rack or use the optional helper in this
repository. Run it with just a source path to see how many modules would move. With a second
path it saves a new copy and refuses to overwrite an existing file. It shifts the neighbours
to the right together and preserves the cables. Compressed Rack patches require `zstd`.

```sh
python3 scripts/space-vru-panels.py "Original.vcv"
python3 scripts/space-vru-panels.py "Original.vcv" "Roomier copy.vcv"
```

Version 2.1.0 gave two modules new internal names: Wobbulator is now DeflectionYoke and RuttEtra is now
ScanProcessor. Panels, names and every parameter are unchanged, but a patch saved with 2.0.0 that uses the
Deflection Yoke or the Scan Processor will not find them until it is migrated. Run
`python3 scripts/migrate-slug.py --dry-run` to see what it would change, then run it without `--dry-run`
while Rack is closed. It backs up every file it touches to `~/VRU-migration-backups/` first, with a restore
script. Patches that use neither module are unaffected.

Three changes to Scope Trace affect patches saved before them.

- DWELL did not exist. A patch saved before DWELL loads it at 0, the even trace that patch was made
  with. A new Scope Trace starts at DWELL 0.5.
- ROTATE wraps around instead of stopping at plus or minus 180 degrees. A patch whose rotation knob plus
  CV stayed inside the range draws the same. A patch that drove it past the end now keeps turning.
- BEAM is now a true Gaussian width, so an old patch draws wider, softer lines. Where strokes
  overlap, under a long DECAY and with BLOOM, it can also look brighter overall.

`docs/scope-trace-audit.md`, section 8, has the numbers. `docs/architecture.md` lists every
behavior change under "Behaviour changes for old patches".

## Known limits

- VRU has been tested only on Apple silicon Macs. Windows, Linux and Intel Macs are untested. VRU is in
  active development.
- Syphon works inside Rack but has not been checked with OBS or Resolume. The Syphon Out server label
  has no panel control yet.
- Pictures refresh about 60 times a second, with Rack's interface. Video Probe reads a 320 x 240
  picture, one picture late. Sound that bends a picture is late by the amounts under
  [Latency](#latency-sound-bending-a-picture).
- Pictures between modules are 8-bit unless "Full precision between modules" is on. Pictures from
  Video Player and Syphon In, and Video Probe's read, are 8-bit either way.
- A patch has 64 buses and a chain runs 17 modules, one source and 16 processors.
- YouTube playback needs yt-dlp, usually gives low resolution and is untested on a real video. REC
  needs macOS.
- The Video Mixer has no BORDER along the wipe's edge or hue CV for each input. The Rotator has no perspective tilt.
- Fast CV works spatially only on destinations that read signals at each point of the scan (such as
  Deflection Yoke). Frame-sampled controls can alias.

## Building from source

You need the Rack SDK that matches your Rack version and the Xcode command line tools.

```sh
./scripts/download-rack-sdk.sh 2.6.6     # use the version that matches your Rack
export RACK_DIR="$PWD/Rack-SDK"
make
make dist                                # recreates dist and writes the .vcvplugin there
make test-package VRU_DIR=dist/VideoResearchUnit  # check the unpacked plugin on macOS
make install                             # builds, then copies the plugin into Rack's plugins folder
make test                                # unit tests, bus API tests, demo patch render check, Display capture and Syphon round trip
make tsan                                # thread checks for the render service, beam modules, clock and buffers
make bench                               # render timing benchmarks
```

Syphon is linked by default on Apple silicon Macs. `Frameworks/RLSyphon.framework` is a copy of
Syphon-Framework with every symbol renamed to an `RLSyphon` prefix, so it cannot clash with another
Syphon copy in Rack. `scripts/build-syphon-framework.sh` rebuilds it from the pinned commit and
needs python3. To build without Syphon, run `RASTERLAB_SYPHON=0 make`.

If a build fails with a tapi error such as "unknown architecture", try setting
`DEVELOPER_DIR=/Library/Developer/CommandLineTools`.

`make release-extras` builds the demo download from `patches/`. Run it after `make dist` because
the Rack SDK replaces the whole `dist` directory. Use a separate build directory for each version
when keeping several builds.

`make test-package` loads the plugin in `VRU_DIR` with the Rack SDK. It checks model registration,
the bus API, the beam and clock panels, and every three-position control in the catalogue.
It clicks the switch labels and checks undo and redo. It needs the Rack component SVGs. Set `RACK_RESOURCES`
to your Rack application's `Contents/Resources` directory if you use a different location from
`/Applications/VCV Rack 2 Pro.app`. This test runs without a window or a patch open.

## For developers

How it is built:

- Rack calls `process()` at audio rate. Keep that path to reading CV, updating atomics and writing
  ordinary voltages. Drawing belongs on the UI side.
- The bus table has 64 nodes, in `src/video_bus.hpp` and `src/video_bus.cpp`. Each owner publishes
  its node, plain data, from `process()`. `src/video_graph_renderer.cpp` resolves a bus by walking
  source nodes back to a source, up to 16 levels deep, and returns the last good frame on a cycle.
  Frame Delay is the one node it treats as a leaf, which is why a loop through it is legal.
- Display, Syphon Out and Video Probe ask the render service for pictures; a module that is not drawn
  registers from `step()` and the service renders for it. Syphon Out uploads the frame as an OpenGL
  texture in `drawFramebuffer()`, only when drawn. Syphon In and Video Player write incoming frames into
  external frame slots.

### The public bus API

Another plugin can read and write pictures on the VRU bus through two headers, `include/vru_bus.h` and
`include/vru_bus_client.hpp`. Version 1 has an 8-bit read and a way to publish a source's pictures.
Version 2 adds to it without changing it:

- a float read (`readFrameF32`), with pictures from 0 to 1;
- a tick (`readFrameEx`, `readFrameF32Ex`), which says whether a picture is new since your last read;
- the native size of a source (`getNativeSize`).

A client built against version 1 keeps working, and a client built for version 2 falls back to version
1 when VRU is older. `docs/VIDEO-BUS.md` describes both versions and ships inside the .vcvplugin. The
headers are under the MIT license (see [License](#license)).

### Seeing a patch without Rack

`build/vru-render-patch` renders what each Display in a `.vcv` patch would show. Build it with
`make build/vru-render-patch` (macOS, needs `RACK_DIR`), then run:

```sh
export DYLD_LIBRARY_PATH="$RACK_DIR"   # libRack.dylib is found there
build/vru-render-patch PATCH.vcv --out DIR [--seconds 2] [--frames 4] [--size 640x480] [--seed 1] [--fps 60] [--thread-mode] [--precision] [--profile] [--hash]
```

It reads plain JSON patches and zstd tar patches (the second needs `zstd` and `tar` on the PATH). It
builds the real VRU module classes from `src/*.cpp`, loads each module's saved params and data, connects
the cables and runs every `process()` at 48 kHz, so it cannot drift from the plugin. The plugin's render
service (the one the Display uses) then draws the selected input of every Display, `--fps` times a
second, and the tool writes `--frames` PNGs at evenly spaced times to
`DIR/display-<module id>-frame-<n>-<ms>ms.png`. It also writes `DIR/report.txt`, which says for every
module whether it ran for real, was a stand-in, or was unsupported. Read it before you trust a picture.
The same patch, options and seed give byte-identical PNGs. With `--thread-mode` the service's
thread-mode tick is driven synchronously. Video Probe samples its bus at 320 × 240 and can drive Raster,
as in demo 9. In thread mode, a Probe can sample a larger Display picture of the same bus averaged down
to that size, as in Rack.

For timing, build the separate optimized tool with `make render-bench`. For example, with
`DYLD_LIBRARY_PATH` set as above, run

```sh
build/vru-render-bench "patches/4 - Slow Scan Processor.vcv" --out build/profile --thread-mode --profile --size 1280x960
```

`--profile` writes the mean and longest render of each bus to the report. A node's time excludes its
inputs. A shared input counts once. With `--thread-mode`, the TICK line also reports the time for the
whole render service, including the 95th percentile. These times exclude Rack's interface, playback,
audio processing and PNG encoding. `--hash` prints a checksum of each Display picture to standard output.

Its limits:

- Video Player and Syphon In have no source
  offline, so they draw a labelled color-bar test card. Syphon Out is not built, because it has no
  output a Display could show.
- Other plugins cannot run. Fundamental LFO, VCO, Noise, VCA, 8vert and Merge have stand-ins, listed in the
  report. LFO and VCO read their saved FREQ (and FINE) and make plain waves. The LFO follows RESET
  and the VCO follows V/OCT. The port orders of the VCA and 8vert stand-ins and the output order of
  Noise are from memory of Fundamental, not from its source. Anything else outputs 0 V and is reported as
  unsupported. Core modules are ignored.
- Cables between real modules and from the Merge stand-in to a real module carry polyphony. Other stand-ins and Display use the first channel.
- Time is simulated: a Feedback or phosphor picture depends on `--fps`. The default is 60, which is about
  what Rack's UI draws, and it is slow at large sizes. A Display still renders at its own size, not the
  size on screen.

### Where to read more

- `docs/architecture.md`: how the bus model, the renderer and each module work, and why.
- `docs/VIDEO-BUS.md`: how the VRU Video Bus works and what other plugin developers can and cannot do
  with it, including "Version 2".
- `docs/syphon.md`: notes on the Syphon bridge and the renamed framework.
- `docs/module-ideas.md`: candidate modules.
- `docs/scope-trace-audit.md`: the Scope Trace audit.

Open items:

- Check Syphon Out and Syphon In with OBS and Resolume.
- Add a panel control for the Syphon Out server label. The patch field `serverLabel` is read today.
- Move more processors, Feedback included, from CPU frames to shader-native texture rendering.
- Add CV attenuverters and CV inputs for more color controls.

## License

GPL-3.0-or-later. See `LICENSE`. The bundled Syphon framework keeps its own license in
`Frameworks/RLSyphon-LICENSE.txt`.

The two public bus headers, `include/vru_bus.h` and `include/vru_bus_client.hpp`, are under the MIT
license (`include/LICENSE-MIT`) so that other plugin developers, including closed-source and commercial
ones, can copy them into their plugins. Everything else in this repository is GPL-3.0-or-later.
