# Video Research Unit module audit · 27 December 2026

The pass covers VRU–01 through VRU–29 in the working tree based on `022ae3f`. Astra and Fable reviewed each module independently. The parent checked the findings against the implementation and targeted reproductions. Sol handled the fixes. The table gives one or two things to check on each module when auditioning this build. The [manual](../README.md) covers the controls and [architecture notes](architecture.md) describe the timing and routing.

## Historical instruments

- **01 · Deflection Yoke** implements the wobbulator functions. In the context menu, select **FLIP reverses scan direction** to reverse the sweep while the coil signals continue in time. With that option off, FLIP mirrors the source. Try **18 Double Sine** and **21 Closed Bow Tie**. Rotation approximates the continuous-wind S coil. The software does not reproduce the exact magnetic response of a particular modified CRT. See the [ETC operating instructions](https://www.videohistoryproject.org/raster-manipulation-unit-operation-and-construction) and [revised construction guide, pp. 30–31](https://cdn.experimentaltvcenter.org/vhp/sites/default/files/pdfs/Wobbulator_doc_appended.pdf#page=30).
- **02 · Scan Processor** offers the Rutt/Etra Display Control Unit in its context menu. Try the split and alternate-line modes with independent A/B modulation. Rack supplies the timing. Direct genlock to an external analog camera or monitor remains unavailable. See the [operator’s manual](https://vasulka.org/archive/Artists5/Rutt-E/VidSynthCont.pdf) and [Bill Etra’s overview](https://vasulka.org/archive/Artists2/Etra%2CBill/general.pdf).
- **10 · Colorizer** offers four-source layering based on [Dave Jones’s 1974–75 design](https://www.videohistoryproject.org/jones-colorizer-history-design). Merge four mono bus tokens into a polyphonic input. Level CV follows the scan. The other colour controls update at picture rate.

These comparisons cover documented operations. Electrical equivalence, the appearance of an individual CRT and real-time performance on a particular Rack system still need physical or live testing. For modules such as Octoscillator, a structural precedent alone does not establish a specific instrument to emulate.

## What to check in Rack

| VRU | Module | Behavior to check |
| --- | --- | --- |
| 01 | Deflection Yoke | Reverse a sweep under modulation. Try the wide S range and previous-field recovery with persistence. |
| 02 | Scan Processor | Compare A only, top/bottom split and alternate lines. Vary the two groups independently. |
| 03 | Scope Trace | Change the timebase, interrupt the input, then check the returning trace and trigger alignment. |
| 04 | Line Field | Modulate relief and tilt, then check the return path through Frame Delay. |
| 05 | Video Oscillator | Check the scan inputs, HOLD controls and output bus when recalling a factory preset. |
| 06 | Ramps | Equal inputs in centered difference mode should give mid-grey. |
| 07 | Video Player | Seek and loop a local clip. Check the 10 ms END pulse at the last picture and each wrap. |
| 08 | Syphon In | Select between servers with identical names and reconnect the selected source. |
| 09 | Color Lab | Compare an open BUS IN, a self-patch and dry bypass. |
| 10 | Colorizer | Compare the gradient with four-source mode. Modulate the level of one source at audio rate. |
| 11 | Wave Shaper | Compare RGB and luma processing at partial MIX and at full MIX. |
| 12 | Keyer | Before gain and inversion, the matte at the threshold should be half open. |
| 13 | Bus Mixer | Start a delayed return on A with B live. When only A has a picture, A passes through. |
| 14 | Feedback | Check hue, dark keying and transformed edges in Blend and Add. |
| 15 | Freeze Frame | Trigger once, hold the gate high and reconnect the source. Check the captured picture and dry bypass. |
| 16 | Display | Switch inputs during playback and compare the displayed first channel with the full polyphonic THRU. Check recording controls. |
| 17 | Syphon Out | Toggle publishing and distinguish input signal, bridge availability and actual output. |
| 18 | Dual LFO Chaos | Check RESET phase, CLK and sample-and-hold at an A wrap. |
| 19 | 1V CV Out | Check the selected voltage limits, slew, reference presets and mute. Rack voltages alone do not calibrate external hardware. |
| 20 | Rotator | Sweep ANGLE across 10 V and check SPIN, folds and edges. |
| 21 | Shapes | Check small rounded shapes, position and aspect across rendering paths. |
| 22 | Video Mixer | Restore a patch with NEXT selected. Check LIVE, CUT, AUTO and bypass. |
| 23 | Octoscillator | Resume with changing SPEED CV. At full RELATE and equal depth/offset, matching axes should agree exactly. |
| 24 | Focus | Start a delayed loop in both processor orders. Check dry bypass and the CYCLE indication on direct self-patching. |
| 25 | Vector Osc | At zero DETUNE, add a voice halfway through a cycle. The figure should retain its amplitude. FINE reads actual semitones. |
| 26 | Video Probe | Switch buses after a gap. The first new picture should give zero MOTION and one FRAME pulse. Check GATE near black and white. |
| 27 | Frame Delay | At 30 fps, increase FRAMES from 3 to 9. The picture should hold without rewinding. The 256 MiB budget applies to float history. |
| 28 | Scan Sync | Type x32 into SLOW and match LINES across modules. A Rack cable adds one sample. A flyback half-line pulse can merge with the next LINE pulse. |
| 29 | Raster | Move one patched axis across a slow picture, split a JOIN across draws, then replace the module on the same bus. Check for trails, gaps and stale pixels. |

## Verification and limits

The checks used the Rack SDK, optimized builds, test renderers and offline patches. They did not include an interactive Rack session. No personal patch, installed plugin or published release was changed.

- **Octoscillator** passed 96 save/load runs spanning all 32 control-update phases at 44.1, 48 and 96 kHz. Those runs diverged before the fix.
- **Focus** started both orders of a delayed return in all 12 schedules. The 192 reference renders across both precision settings matched the previous output byte for byte.
- **Vector Osc** retained a 5 V circle after enabling a second voice at zero detune. More precise phase increments change the saved sample fixture. Across the first second of all six presets the largest measured difference was 3.4 mV.
- **Video Probe** reported no missed handoffs in a three-million-publication stress run. In UI-driven mode with hidden rendering disabled, a 250 ms draw gap makes the outputs hold. Very slow drawing can also cause this.
- **Frame Delay** passed 120 routing cases, including negative controls without a delay. A change from 10 pictures at 1240 × 1240 to a 31-picture history at 500 × 500 previously consumed 314.73 MiB of float storage. The same test now used 253.69 MiB of floats and 15.26 MiB of bytes.
- **Scan Sync** matched an independent integer calculation across 667,520 samples around picture starts and pulse endings at the 24-hour mark. This is a simulated frame position.
- **Raster** produced identical split and contiguous renders for HOLD and JOIN with no axes patched, X only, Y only and both axes. At 768 kHz, 600 lines, a white input filled all 19,200 test pixels. The largest slow-scan batch is 32,768 samples. Longer pauses can still lose samples.

For a direct Video Probe to Raster cable, enable **Compensate one Rack cable** on Raster. It defaults off to preserve existing timing. With it on, 480 rendered frames matched the same signals supplied directly, across four sample rates and four scan speeds. This restores timing only. At 48 kHz, ×1 supplies about three samples per line. In a 320 × 240 half-black, half-white test, the fraction of pixels classified on the correct side of mid-grey rose from 30.51% to 91.86% at ×1. At ×32 it rose from 97.94% to 99.76%. Additional processors can introduce further delay.
