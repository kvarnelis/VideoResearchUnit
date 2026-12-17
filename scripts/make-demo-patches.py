#!/usr/bin/env python3
"""Write the demo patches in patches/. Parameter and port ids come from the module sources
(src/*.cpp) and the Fundamental 2.6.4 sources; check them with scripts/check-patches.py."""
import json, math, os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VRU, FUND, CORE = "VideoResearchUnit", "Fundamental", "Core"
VER = {VRU: "2.0.0", FUND: "2.6.4", CORE: "2.6.6"}
# Rack's default cable colours.
RED, YEL, GREEN, BLUE, PURPLE = "#f3374b", "#ffb437", "#00b56e", "#3695ef", "#8b4ade"
HP = {"ScopeTrace": 20, "VideoOsc": 29, "BusMixer": 8, "Colorizer": 12, "Display": 30, "ScanProcessor": 39,
      "Shapes": 14, "VideoProbe": 20, "Raster": 10, "Ramps": 14, "Rotator": 17, "VideoMixer": 30, "FrameDelay": 7, "Octoscillator": 36, "Feedback": 12, "DeflectionYoke": 37,
      "DualLfoChaos": 8, "VCO": 9, "LFO": 9, "VCA": 5, "8vert": 8, "VideoPlayer": 12,
      "AudioInterface2": 12, "Notes": 16, "ScanSync": 10, "Focus": 14, "FreezeFrame": 8, "WaveShaper": 8, "Keyer": 10}

def hz_norm(hz):  # Dual LFO Chaos rate knob: exponential, 0.01 to 20 Hz
    return math.log(hz / 0.01) / math.log(2000.0)

class Patch:
    def __init__(self, vru_version=None):
        self.mods, self.cables = [], []
        self.vru_version = vru_version
    def add(self, plugin, model, x, y, params=None, data=None):
        m = {"id": len(self.mods) + 1, "plugin": plugin, "model": model, "version": (self.vru_version if plugin == VRU and self.vru_version else VER[plugin]),
             "params": [{"id": k, "value": v} for k, v in sorted((params or {}).items())], "pos": [x, y]}
        if data is not None:
            m["data"] = data
        self.mods.append(m)
        return m["id"]
    def cable(self, out_mod, out_id, in_mod, in_id, color):
        self.cables.append({"id": len(self.cables) + 1, "outputModuleId": out_mod, "outputId": out_id,
                            "inputModuleId": in_mod, "inputId": in_id, "color": color})
    def save(self, name, zoom=1.0):
        doc = {"version": "2.6.6", "zoom": zoom, "gridOffset": [0.0, 0.0],
               "modules": self.mods, "cables": self.cables}
        with open(os.path.join(ROOT, "patches", name), "w") as f:
            json.dump(doc, f, indent=2)
            f.write("\n")

def notes(p, x, y, text):
    return p.add(CORE, "Notes", x, y, data={"text": text})

# ---------------------------------------------------------------- 1. Scope Trace Lissajous
def lissajous():
    p = Patch()
    st = p.add(VRU, "ScopeTrace", 0, 0, {0: 0, 1: 0.85, 2: 0.85, 5: 0.32, 6: 0.42, 7: 0.72, 8: 0.32,
                                        9: 1.25, 21: 0.3, 22: 0.5, 14: 1.0})
    dp = p.add(VRU, "Display", 20, 0)
    notes(p, 50, 0, "Two sine oscillators a fifth apart draw a Lissajous figure on the Scope Trace.\n"
          "A slow LFO detunes the second oscillator a little, so the figure keeps turning inside out.\n"
          "A second LFO swells the beam dwell, and a slow saw turns the whole picture.\n"
          "Try the Scope Trace knobs: DECAY, BEAM, BLOOM and HUE.\n"
          "Try the frequency knob on the first oscillator. A whole number ratio like 3 to 2 makes a still figure.\n"
          "The oscillators also play quietly through the audio output.")
    va = p.add(FUND, "VCO", 0, 1, {2: -12.0})
    vb = p.add(FUND, "VCO", 9, 1, {2: -5.0, 4: 0.001})
    l1 = p.add(FUND, "LFO", 18, 1, {0: 0, 2: -3.5})
    l2 = p.add(FUND, "LFO", 27, 1, {0: 1, 2: -3.0})
    l3 = p.add(FUND, "LFO", 36, 1, {0: 1, 2: -4.3})
    va_ = p.add(FUND, "VCA", 45, 1, {0: 0.2, 1: 0.2})
    au = p.add(CORE, "AudioInterface2", 50, 1)
    p.cable(va, 0, st, 0, YEL); p.cable(vb, 0, st, 1, YEL)
    p.cable(st, 0, dp, 0, BLUE)
    p.cable(l1, 0, vb, 1, GREEN)
    p.cable(l2, 0, st, 12, GREEN)
    p.cable(l3, 2, st, 8, GREEN)
    p.cable(va, 0, va_, 2, RED); p.cable(vb, 0, va_, 5, RED)
    p.cable(va_, 0, au, 0, RED); p.cable(va_, 1, au, 1, RED)
    p.save("1 - Scope Trace Lissajous.vcv")

# ---------------------------------------------------------------- 2. Video Oscillators
def oscillators():
    p = Patch()
    a = p.add(VRU, "VideoOsc", 0, 0, {0: 3.0, 1: 0.5, 2: 0.3, 3: 0.5})
    b = p.add(VRU, "VideoOsc", 30, 0, {0: 5.0, 1: 0.05, 2: 0.2, 3: 0.25})
    mx = p.add(VRU, "BusMixer", 60, 0, {0: 0.5, 1: 4})
    co = p.add(VRU, "Colorizer", 68, 0)
    dp = p.add(VRU, "Display", 0, 1)
    lf = p.add(VRU, "DualLfoChaos", 30, 1, {0: hz_norm(0.11), 1: 0.25, 2: hz_norm(0.07), 3: 0.25})
    sl = p.add(FUND, "LFO", 38, 1, {0: 0, 2: -5.0})
    notes(p, 47, 1, "Two video oscillators are mixed with the Bus Mixer in Difference mode. "
          "Where the two patterns disagree you see moire stripes.\n"
          "The Colorizer paints the grey stripes with colour.\n"
          "Slow LFOs move the stripe frequencies and shift the colours, so the picture never stops flowing.\n"
          "Try the MIX knob and the blend MODE on the Bus Mixer.\n"
          "Try the FREQ knobs on the oscillators and the HUE knobs on the Colorizer.")
    p.cable(a, 0, mx, 0, PURPLE); p.cable(b, 0, mx, 1, PURPLE)
    p.cable(mx, 0, co, 0, PURPLE); p.cable(co, 0, dp, 0, BLUE)
    p.cable(lf, 0, a, 0, YEL)          # LFO A -> oscillator A frequency
    p.cable(lf, 1, b, 0, YEL)          # LFO B -> oscillator B frequency
    p.cable(lf, 3, co, 7, GREEN)       # chaos Y -> Colorizer offset
    p.cable(sl, 0, a, 1, GREEN)        # slow sine -> oscillator A hue
    p.save("2 - Video Oscillator Moire.vcv")

# ---------------------------------------------------------------- 3. Feedback tunnel
def tunnel():
    p = Patch()
    sh = p.add(VRU, "Shapes", 0, 0, {0: 5.0, 1: 0.2, 2: 0.35, 3: 0.3, 12: 0.2, 13: 1})
    fb = p.add(VRU, "Feedback", 14, 0, {0: -0.1, 1: 0.01, 4: 0.025, 5: 0.85})
    wb = p.add(VRU, "DeflectionYoke", 26, 0, {0: 0.85, 2: 0.55, 3: 0.5666123317651051, 5: 0.25,
                                        9: 0.5666123317651051, 12: 0.514678753773118, 13: 2.0, 14: 240.0,
                                        15: 0.2, 16: 0.646240625180289, 17: 0.35, 18: 0.4,
                                        20: 0.5666123317651051, 21: 1.0, 22: 1.0})
    dp = p.add(VRU, "Display", 0, 1)
    lf = p.add(VRU, "DualLfoChaos", 46, 1, {0: hz_norm(0.07), 1: 0.06, 2: hz_norm(0.043), 3: 0.3})
    l1 = p.add(FUND, "LFO", 54, 1, {0: 1, 2: -4.0})
    l2 = p.add(FUND, "LFO", 63, 1, {0: 1, 2: -4.7})
    va = p.add(FUND, "VCA", 72, 1, {0: 0.15, 1: 0.2})
    notes(p, 30, 1, "A white star is fed back into itself, and each pass shrinks, turns and shifts its colour a little. "
          "That makes a glowing tunnel.\n"
          "The Deflection Yoke then bends the picture like a wobbling monitor.\n"
          "Slow LFOs breathe the star's size and points, and sway the tunnel's turn and zoom.\n"
          "Try the Feedback knobs: GAIN, ZOOM, ROTATE and HUE per pass. Press the clear button after big changes.\n"
          "Try the Deflection Yoke DEPTH and RATE knobs.")
    p.cable(sh, 0, fb, 0, PURPLE); p.cable(fb, 0, wb, 0, PURPLE); p.cable(wb, 0, dp, 0, BLUE)
    p.cable(lf, 0, fb, 2, YEL)         # LFO A -> Feedback rotate
    p.cable(lf, 1, fb, 1, YEL)         # LFO B -> Feedback zoom
    p.cable(l1, 0, va, 2, GREEN); p.cable(va, 0, sh, 3, GREEN)   # slow sine, softened -> Shapes size
    p.cable(l2, 0, va, 5, GREEN); p.cable(va, 1, sh, 2, GREEN)   # slow sine, softened -> Shapes point
    p.save("3 - Feedback Tunnel.vcv")

# ---------------------------------------------------------------- 4. Slow Scan Processor
def slow_scan():
    p = Patch()
    vo = p.add(VRU, "VideoOsc", 0, 0, {0: 2.5, 1: 0.5, 2: 0.35})
    sh = p.add(VRU, "Shapes", 30, 0, {0: 6.0, 1: 0.6, 3: 0.4, 12: 0.8})
    mx = p.add(VRU, "BusMixer", 44, 0, {0: 0.5, 1: 0})
    re = p.add(VRU, "ScanProcessor", 52, 0, {0: 0.3, 3: 0.1, 4: 0.8, 5: 1, 6: 0.8, 8: 1, 9: 0.5, 10: 0.5, 11: 0.4})
    dp = p.add(VRU, "Display", 0, 1)
    lf = p.add(VRU, "DualLfoChaos", 30, 1, {0: hz_norm(0.01), 1: 0.08, 2: hz_norm(0.0137), 3: 0.06})
    l1 = p.add(FUND, "LFO", 38, 1, {0: 0, 2: -7.6})    # 193 s
    l2 = p.add(FUND, "LFO", 47, 1, {0: 0, 2: -6.6})    # 98 s
    l3 = p.add(FUND, "LFO", 56, 1, {0: 0, 2: -6.0})    # 64 s
    l4 = p.add(FUND, "LFO", 65, 1, {0: 0, 2: -5.4})    # 42 s
    # 8vert (attenuverter) rows: each LFO is turned down before it reaches a destination with no attenuverter.
    av = p.add(FUND, "8vert", 74, 1, {0: 0.15, 1: 0.2, 2: 0.5})
    notes(p, 91, 0, "This patch is slow on purpose. Leave it running and come back in ten minutes.\n"
          "Scan Processor draws the picture as bright lines that are pushed up by how bright it is underneath.\n"
          "The picture underneath is a video oscillator mixed with a soft grey shape.\n"
          "Six very slow LFOs, with cycles between 40 seconds and 3 minutes, bend the lines, the stripes, "
          "the shape and the colour at unrelated paces, so the same view rarely comes back.\n"
          "Try LUMA GAIN, INTENSITY and PERSIST on the Scan Processor, or turn up the depth on the Dual LFO Chaos.")
    p.cable(vo, 0, mx, 0, PURPLE); p.cable(sh, 0, mx, 1, PURPLE)
    p.cable(mx, 0, re, 0, PURPLE); p.cable(re, 0, dp, 0, BLUE)
    p.cable(l1, 0, vo, 1, GREEN)                         # hue sweeps the whole range
    p.cable(l3, 1, av, 2, YEL); p.cable(av, 2, vo, 0, YEL)   # triangle x 0.5 -> oscillator frequency, +-1
    p.cable(l2, 0, av, 0, YEL); p.cable(av, 0, re, 1, YEL)   # sine x 0.15 -> luma gain, 0.15 to 0.45
    p.cable(l4, 0, av, 1, YEL); p.cable(av, 1, sh, 3, YEL)   # sine x 0.2 -> shape size, 0.3 to 0.5
    p.cable(lf, 0, re, 7, GREEN)                         # slow drift -> vertical position
    p.cable(lf, 1, re, 6, GREEN)                         # slow drift -> horizontal position
    p.save("4 - Slow Scan Processor.vcv")

# ---------------------------------------------------------------- 5. Octoscillator garden
def garden():
    p = Patch()
    sh = p.add(VRU, "Shapes", 0, 0, {0: 4.0, 1: 0.9, 3: 0.3, 8: 1, 9: 6, 10: 0.5, 11: 0.55, 12: 0.5})
    ro = p.add(VRU, "Rotator", 14, 0, {1: 0.06, 2: 0.12, 7: 3, 8: 6, 9: 1, 10: 0.25})
    co = p.add(VRU, "Colorizer", 28, 0)
    dp = p.add(VRU, "Display", 40, 0)
    # Oscillator 3 drives SIZE, which dies away near the bottom of its knob, so its own DEPTH is turned down.
    oc = p.add(VRU, "Octoscillator", 0, 1, {0: -1.0, 3: 0.6, 15: 0.25})
    notes(p, 36, 1, "A ring of soft shapes melts and turns while a kaleidoscope folds them over.\n"
          "The Octoscillator is a set of slow chaotic voltages, and it moves the shape's sides, melt and size, "
          "the kaleidoscope's angle and zoom, and the colours.\n"
          "Nothing repeats, so leave it running.\n"
          "Try the SPEED knob on the Octoscillator, and its LEVEL knob for bigger moves.\n"
          "Try FOLDS on the Rotator and BANDS on the Colorizer.")
    p.cable(sh, 0, ro, 0, PURPLE); p.cable(ro, 0, co, 0, PURPLE); p.cable(co, 0, dp, 0, BLUE)
    p.cable(oc, 0, sh, 0, GREEN)       # osc 1 X -> sides
    p.cable(oc, 3, sh, 8, GREEN)       # osc 2 X -> melt
    p.cable(oc, 6, sh, 3, GREEN)       # osc 3 X -> size
    p.cable(oc, 9, ro, 1, GREEN)       # osc 4 X -> kaleidoscope angle
    p.cable(oc, 13, ro, 3, GREEN)      # osc 5 Y -> kaleidoscope zoom
    p.cable(oc, 15, co, 7, GREEN)      # osc 6 X -> colour offset
    p.cable(oc, 18, sh, 7, GREEN)      # osc 7 X -> shape turn
    p.save("5 - Octoscillator Garden.vcv")

# ---------------------------------------------------------------- 6. Muybridge on the Scan Processor
def muybridge():
    p = Patch()
    vp = p.add(VRU, "VideoPlayer", 0, 0, {3: 1})                       # LOOP on
    re = p.add(VRU, "ScanProcessor", 12, 0, {0: 0.3, 3: 0.1, 4: 1.0, 5: 1, 6: 1.2, 9: 0.6, 10: 0.4})
    dp = p.add(VRU, "Display", 51, 0)
    l1 = p.add(FUND, "LFO", 0, 1, {0: 0, 2: -5.0})                      # bipolar, 31 s
    l2 = p.add(FUND, "LFO", 9, 1, {0: 0, 2: -4.3})                      # bipolar, 51 s
    # Scan Processor takes +-5 V as +-1 on LUMA GAIN and 10 V as its whole INTENSITY travel, so a full LFO
    # would fling the picture off the top and then black it out. 8vert turns each LFO down first.
    av = p.add(FUND, "8vert", 18, 1, {0: 0.15, 1: 0.27})
    notes(p, 26, 1, "Muybridge, The Horse in Motion (1878): the first motion study, run through a Scan Processor-style scan processor.\n"
          "This patch needs a clip, and the Video Player starts empty. The demo clip is a separate download on the Video Research Unit release page (the demos zip, in its clip folder). "
          "It is also on Wikimedia Commons: https://commons.wikimedia.org/wiki/File:Muybridge_race_horse_animated.gif (public domain; that file is a GIF, so convert it to MP4 first).\n"
          "Any video file works. Right-click the Video Player, choose Open video file..., then press PLAY. LOOP is already on.\n"
          "Try this: turn LUMA GAIN and INTENSITY on the Scan Processor, change Scanlines, or switch on ROTATE 90. "
          "Two slow LFOs already move LUMA GAIN (between 0.15 and 0.45) and INTENSITY (between 0.8 and 1.6), turned down by the 8vert so the horse stays in frame and lit.")
    p.cable(vp, 0, re, 0, PURPLE); p.cable(re, 0, dp, 0, BLUE)
    p.cable(l1, 0, av, 0, YEL); p.cable(av, 0, re, 1, YEL)   # sine x 0.15 -> luma gain
    p.cable(l2, 0, av, 1, GREEN); p.cable(av, 1, re, 5, GREEN)   # sine x 0.27 -> intensity
    p.save("6 - Muybridge on the Scan Processor.vcv")

# ---------------------------------------------------------------- 7. Loop through a delay
def delay_loop():
    p = Patch()
    # A white matte pentagon. Two slow LFOs, turned down by a VCA, walk it round the middle of the picture.
    sh = p.add(VRU, "Shapes", 0, 0, {0: 5.0, 1: 0.25, 3: 0.2, 13: 1})
    vm = p.add(VRU, "VideoMixer", 14, 0, {10: 0.45, 15: 1})           # FADER 0.45 and ADD: A in full, B at 90%
    ro = p.add(VRU, "Rotator", 44, 0, {0: 0.012, 2: -0.012})           # a little turn and a little shrink on every pass
    fd = p.add(VRU, "FrameDelay", 58, 0, {0: 3.0})                     # three frames
    dp = p.add(VRU, "Display", 0, 1)
    l1 = p.add(FUND, "LFO", 30, 1, {0: 0, 2: -3.3})
    l2 = p.add(FUND, "LFO", 39, 1, {0: 0, 2: -3.0})
    va = p.add(FUND, "VCA", 48, 1, {0: 0.5, 1: 0.5})
    notes(p, 54, 1, "A shape is cabled round a loop: the Video Mixer feeds the Rotator, the Rotator feeds the Frame Delay, "
          "and the Frame Delay comes back into the mixer's second input. Without the delay this loop would be an error. "
          "With it, every picture is built from the last one, three frames old, turned and shrunk a little, "
          "so the shape leaves a spiralling trail.\n"
          "Two slow LFOs walk the shape around, so the trail keeps changing.\n"
          "Try FRAMES on the Frame Delay: longer makes a wider, more broken trail.\n"
          "Try the Video Mixer FADER: higher keeps the trail longer, and near the top it fills the picture. "
          "Try ANGLE and ZOOM on the Rotator.\n"
          "The Display shows the mixer. A second Display on the Frame Delay would show the same trail, three frames late.")
    p.cable(sh, 0, vm, 0, PURPLE)       # shape -> mixer A
    p.cable(vm, 0, dp, 0, BLUE)         # mixer -> Display
    p.cable(vm, 0, ro, 0, PURPLE)       # mixer -> Rotator
    p.cable(ro, 0, fd, 0, PURPLE)       # Rotator -> Frame Delay
    p.cable(fd, 0, vm, 1, PURPLE)       # Frame Delay -> mixer B
    p.cable(l1, 0, va, 2, GREEN); p.cable(va, 0, sh, 4, GREEN)   # slow sine, turned down -> shape X
    p.cable(l2, 0, va, 5, GREEN); p.cable(va, 1, sh, 5, GREEN)   # a second one -> shape Y
    p.save("7 - Loop Through A Delay.vcv")

# ---------------------------------------------------------------- 8. One oscillator bends another
OSC1_FREQ = math.log2(2 * 3.004)     # oscillator 1, A on ROWS: 3.004 cycles down each field (the knob reads 0.5 x 2^knob)
OSC2_FREQ = math.log2(2 * 20.0)      # oscillator 2, A on BARS: 20 bars across the picture
def bend():
    p = Patch()
    # VideoOsc ids: 0 FREQ A, 1 HUE, 2 FB, 3 WAVE A, 4 PATTERN, 5 SAT, 10 RANGE A (1 bars, 0 rows), 12 LOCK A, 15 MIX, 17 FM AMT.
    # Oscillator 1 is the modulator: a grey picture of soft rows, no feedback, A alone.
    o1 = p.add(VRU, "VideoOsc", 0, 0, {0: OSC1_FREQ, 2: 0.0, 3: 0.0, 4: 6, 5: 0.0, 10: 0, 12: 0.8, 15: 0})
    # Oscillator 2 is bent by it: about 20 bars across, A alone, FM AMT well up.
    o2 = p.add(VRU, "VideoOsc", 30, 0, {0: OSC2_FREQ, 1: 0.58, 2: 0.0, 3: 0.0, 4: 6, 10: 1, 12: 1.0, 15: 0, 17: 0.5})
    co = p.add(VRU, "Colorizer", 60, 0)
    dp = p.add(VRU, "Display", 0, 1)
    notes(p, 31, 1, "One oscillator bends another inside the picture.\n"
          "Oscillator 1 (left) draws soft grey rows. Its picture goes into FM IN on oscillator 2. "
          "Oscillator 2 draws about 20 bars across the picture. Where oscillator 1 is bright, the bars bunch together. "
          "Where it is dark, they spread apart. So the bars bend with the shape of the rows.\n"
          "Oscillator 1's LOCK A is a little below full, so its rows drift and the bend rolls down the picture.\n"
          "Try FM AMT on oscillator 2: negative reverses which parts bunch. Try FREQ A on either oscillator, "
          "and LOCK A on oscillator 1 (all the way up stops the roll).\n"
          "The Colorizer paints the grey bars. The Display shows the Colorizer.")
    p.cable(o1, 0, o2, 10, PURPLE)      # oscillator 1 -> oscillator 2 FM IN
    p.cable(o2, 0, co, 0, PURPLE)       # oscillator 2 -> Colorizer
    p.cable(co, 0, dp, 0, BLUE)         # Colorizer -> Display
    p.save("8 - One Oscillator Bends Another.vcv")

# ---------------------------------------------------------------- 9. A picture through a signal and back
def raster_loop():
    p = Patch()
    # Shapes ids: 0 SIDES, 1 ROUND, 3 SIZE, 13 MATTE. Video Probe ids: 7 SCAN, 8 LINES, 9 SLOW. Raster ids: 0 LINES, 1 FILL, 2 SLOW.
    sh = p.add(VRU, "Shapes", 0, 0, {0: 5.0, 1: 0.25, 3: 0.35})
    pr = p.add(VRU, "VideoProbe", 14, 0, {7: 1.0, 8: 120.0, 9: 5.0})
    rs = p.add(VRU, "Raster", 34, 0, {0: 120.0, 1: 1.0, 2: 5.0})
    d1 = p.add(VRU, "Display", 0, 1)
    d2 = p.add(VRU, "Display", 30, 1)
    notes(p, 44, 0, "A picture becomes a signal and the signal becomes a picture again.\n"
          "The Video Probe has SCAN on and nothing in X or Y, so it reads the Shapes picture as a raster on the video clock: "
          "left to right, top to bottom, one picture at a time. Its LUMA output carries that scan as an ordinary 0 to 10 V signal. "
          "LUMA goes into BRIGHT on the Raster, which paints each sample where the clock says it belongs.\n"
          "Both are set to 120 lines and SLOW x32, and the settings must match.\n"
          "SLOW makes a picture take 32 fields of the video clock instead of one, so each line lasts 32 times longer and gets about 98 samples at 48 kHz "
          "instead of 3. A picture comes round every 0.3 seconds. The right-hand Display shows the shape being redrawn from the top down, about 98 columns wide. "
          "Sharper means slower: at SLOW x1 the same patch gives a picture 3 columns wide, 110 times a second. It is a way to hear and process a picture, not a full-resolution path.\n"
          "Try patching LUMA through other modules on its way to BRIGHT (a VCA, a filter, an inverting attenuator), "
          "try FILL on the Raster, and try 60 or 240 lines on both.")
    p.cable(sh, 0, pr, 0, PURPLE)       # Shapes -> Video Probe BUS IN
    p.cable(sh, 0, d1, 0, PURPLE)       # Shapes -> left Display
    p.cable(pr, 0, rs, 0, YEL)          # LUMA -> Raster BRIGHT
    p.cable(rs, 0, d2, 0, PURPLE)       # Raster -> right Display
    p.save("9 - A Picture Through A Signal.vcv")

# ---------------------------------------------------------------- VRU-2.3.0-test: everything new in 2.3.0, one row each
def test_230():
    p = Patch("2.3.0")
    # Row 0, picture to CV. A moving Bars and Rows picture goes into the Video Probe. A slow LFO moves the probe's X
    # across it. The probe's LUMA output drives the FREQ A CV of a second Video Oscillator, so its bars bunch and spread.
    l0 = p.add(FUND, "LFO", 0, 0, {0: 0, 2: -2.6})
    o1 = p.add(VRU, "VideoOsc", 9, 0, {0: math.log2(2 * 4.0), 2: 0.0, 3: 0.0, 4: 6, 10: 1, 12: 0.8, 15: 0})
    pr = p.add(VRU, "VideoProbe", 38, 0, {2: 0.2, 3: 0.1})
    o2 = p.add(VRU, "VideoOsc", 58, 0, {0: 0.6, 1: 0.58, 2: 0.0, 3: 0.0, 4: 6, 10: 1, 12: 1.0, 15: 0})
    d0 = p.add(VRU, "Display", 87, 0)
    p.cable(o1, 0, pr, 0, PURPLE)       # picture -> Probe BUS IN
    p.cable(l0, 0, pr, 1, GREEN)        # slow sine -> Probe X
    p.cable(pr, 0, o2, 0, YEL)          # Probe LUMA -> second oscillator FREQ A CV
    p.cable(o2, 0, d0, 0, BLUE)         # second oscillator -> Display
    # Row 1, a loop through a delay, as patch 7.
    sh = p.add(VRU, "Shapes", 0, 1, {0: 5.0, 1: 0.25, 3: 0.2, 13: 1})
    vm = p.add(VRU, "VideoMixer", 14, 1, {10: 0.45, 15: 1})
    ro = p.add(VRU, "Rotator", 44, 1, {0: 0.012, 2: -0.012})
    fd = p.add(VRU, "FrameDelay", 61, 1, {0: 3.0})
    l1 = p.add(FUND, "LFO", 68, 1, {0: 0, 2: -3.3})
    l2 = p.add(FUND, "LFO", 77, 1, {0: 0, 2: -3.0})
    va = p.add(FUND, "VCA", 86, 1, {0: 0.5, 1: 0.5})
    d1 = p.add(VRU, "Display", 91, 1)
    p.cable(sh, 0, vm, 0, PURPLE); p.cable(vm, 0, d1, 0, BLUE); p.cable(vm, 0, ro, 0, PURPLE)
    p.cable(ro, 0, fd, 0, PURPLE); p.cable(fd, 0, vm, 1, PURPLE)
    p.cable(l1, 0, va, 2, GREEN); p.cable(va, 0, sh, 4, GREEN)
    p.cable(l2, 0, va, 5, GREEN); p.cable(va, 1, sh, 5, GREEN)
    # Row 2, one oscillator bends another, as patch 8.
    b1 = p.add(VRU, "VideoOsc", 0, 2, {0: OSC1_FREQ, 2: 0.0, 3: 0.0, 4: 6, 5: 0.0, 10: 0, 12: 0.8, 15: 0})
    b2 = p.add(VRU, "VideoOsc", 29, 2, {0: OSC2_FREQ, 1: 0.58, 2: 0.0, 3: 0.0, 4: 6, 10: 1, 12: 1.0, 15: 0, 17: 0.5})
    co = p.add(VRU, "Colorizer", 58, 2)
    d2 = p.add(VRU, "Display", 70, 2)
    p.cable(b1, 0, b2, 10, PURPLE); p.cable(b2, 0, co, 0, PURPLE); p.cable(co, 0, d2, 0, BLUE)
    # Row 3, Scan Processor LIFT IN: the oscillator's picture is drawn, a moving shape on LIFT IN lifts the lines.
    s1 = p.add(VRU, "VideoOsc", 0, 3, {0: 3.0, 1: 0.5, 2: 0.0})
    s2 = p.add(VRU, "Shapes", 29, 3, {0: 5.0, 1: 0.25, 3: 0.35, 13: 1})
    m1 = p.add(FUND, "LFO", 43, 3, {0: 0, 2: -3.0})
    m2 = p.add(FUND, "LFO", 52, 3, {0: 0, 2: -2.6})
    mv = p.add(FUND, "VCA", 61, 3, {0: 0.5, 1: 0.5})
    sp = p.add(VRU, "ScanProcessor", 66, 3, {0: 0.4, 3: 0.1, 4: 0.8, 5: 1, 6: 0.8, 8: 1, 9: 0.5, 10: 0.3, 11: 0.4})
    d3 = p.add(VRU, "Display", 105, 3)
    p.cable(s1, 0, sp, 0, PURPLE); p.cable(s2, 0, sp, 9, PURPLE); p.cable(sp, 0, d3, 0, BLUE)
    p.cable(m1, 0, mv, 2, GREEN); p.cable(mv, 0, s2, 4, GREEN)
    p.cable(m2, 0, mv, 5, GREEN); p.cable(mv, 1, s2, 5, GREEN)
    # Row 4, Feedback fading to black: a small moving dot, gain 0.97, "Fade trails fully to black" on.
    f1 = p.add(VRU, "Shapes", 0, 4, {0: 12.0, 1: 1.0, 3: 0.1, 13: 1})
    n1 = p.add(FUND, "LFO", 14, 4, {0: 0, 2: -2.4})
    n2 = p.add(FUND, "LFO", 23, 4, {0: 0, 2: -2.0})
    nv = p.add(FUND, "VCA", 32, 4, {0: 0.7, 1: 0.7})
    fb = p.add(VRU, "Feedback", 37, 4, {5: 0.97}, data={"fadeTrailsToBlack": True})
    d4 = p.add(VRU, "Display", 49, 4)
    p.cable(f1, 0, fb, 0, PURPLE); p.cable(fb, 0, d4, 0, BLUE)
    p.cable(n1, 0, nv, 2, GREEN); p.cable(nv, 0, f1, 4, GREEN)
    p.cable(n2, 0, nv, 5, GREEN); p.cable(nv, 1, f1, 5, GREEN)
    notes(p, 80, 4, "Everything new in 2.3.0, one row each, top to bottom.\n"
          "1. Picture to CV: a moving picture goes into the Video Probe. A slow LFO moves the probe across it, "
          "and its LUMA output sets the pitch of the bars on the second oscillator, so the bars bunch and spread as the probe moves.\n"
          "2. A loop through a Frame Delay: a shape is cabled round a loop and leaves a spiralling trail.\n"
          "3. One Video Oscillator bends another through FM IN.\n"
          "4. Scan Processor LIFT IN: the oscillator's picture is drawn as lines, and the moving shape on LIFT IN lifts them.\n"
          "5. Feedback with Fade trails fully to black: a small dot leaves a trail that fades out completely.\n"
          "Each row ends in its own Display.")
    p.save("VRU-2.3.0-test.vcv")

# ---------------------------------------------------------------- VRU-2.4.0-clock-test: Scan Sync against a free LFO, side by side
def clock_test_240():
    """Three rows, each Video Oscillator (test bars) -> Deflection Yoke -> Display. Only what drives the Yoke's H coil
    input (X_BEND_INPUT, 1) differs. A: Scan Sync DOWN. B: Fundamental LFO saw, free. C: the same LFO, RESET by Scan Sync TOP.
    Ids: ScanSync LINES param 0, outputs TOP 0, DOWN 1. LFO params OFFSET 0 (1 is 0 to 10 V, as DOWN), FREQ 2 (log2 Hz),
    saw output 2, RESET input 2 (read from the installed Fundamental 2.6.4). Yoke: X_BEND 0, Y_BEND 1, DEPTH 2, LINES 14,
    PERSIST 17, GLOW 18, S_BEND 19."""
    p = Patch("2.4.0")
    LFO_HZ = 60.5     # a little off the 59.94 Hz picture rate: a free LFO beats against it about once every 1.8 s
    lfo_params = {0: 1, 2: math.log2(LFO_HZ)}
    yoke_params = {0: 0.5, 1: 0.0, 2: 1.0, 14: 240.0, 17: 0.0}
    osc_params = {4: 5}   # PATTERN 5, Grid
    sync = p.add(VRU, "ScanSync", 16, 0, {0: 240.0})
    for row in range(3):
        if row == 0:
            drv = sync
        else:
            drv = p.add(FUND, "LFO", 16, row, lfo_params)
        osc = p.add(VRU, "VideoOsc", 27, row, osc_params)
        yk = p.add(VRU, "DeflectionYoke", 56, row, yoke_params)
        dp = p.add(VRU, "Display", 93, row)
        p.cable(osc, 0, yk, 0, PURPLE)
        p.cable(yk, 0, dp, 0, BLUE)
        if row == 0:
            p.cable(sync, 1, yk, 1, YEL)      # DOWN -> H coil in
        else:
            p.cable(drv, 2, yk, 1, YEL)       # LFO saw -> H coil in
        if row == 2:
            p.cable(sync, 0, drv, 2, GREEN)   # TOP -> LFO RESET
    notes(p, 0, 0, "Clock test: three rows, the same test picture and the same Deflection Yoke in each. "
          "Only what drives the Yoke's H coil input is different.\n"
          "A, top row. Scan Sync DOWN into the Yoke. Expect: the picture stands still, sheared the same way every picture.\n"
          "B, middle row. A free-running Fundamental LFO saw at 60.5 Hz into the same input. "
          "Expect: the picture rolls, because 60.5 Hz is not the picture rate (59.94 Hz).\n"
          "C, bottom row. The same LFO, but Scan Sync TOP goes into its RESET input, which restarts the saw at the top of every picture. "
          "Expect: the picture stands still.\n"
          "Scan Sync LINES and the Yoke LINES are both 240.\n"
          "Known: DOWN through the Yoke is unsteady in the top rows.")
    p.save("VRU-2.4.0-clock-test.vcv")

def locked_yoke():
    """The shape and the delayed beam steer different axes. No external plugin is needed."""
    p = Patch("2.7.0")
    grid = p.add(VRU, "VideoOsc", 0, 0, {4: 5})
    shape = p.add(VRU, "Shapes", 29, 0, {0: 5, 1: 0.45, 2: 0.25, 3: 0.4, 12: 0.82})
    delay = p.add(VRU, "FrameDelay", 43, 0, {0: 3})
    yoke = p.add(VRU, "DeflectionYoke", 0, 1, {
        0: 0.20, 1: 0.16, 2: 0.82, 13: 2, 14: 180, 15: 0.20, 17: 0.47, 18: 0.34,
        19: 0.31, 21: 0.64, 22: 0.65, 28: 1, 29: 2, 31: 1, 32: 1, 33: 1,
        35: 2, 37: 0.075, 42: 0.095, 43: -0.022, 44: 0.26, 45: 0.34,
        53: -0.0025, 55: 0.003, 56: 1, 57: 1.0, 59: -0.6})
    display = p.add(VRU, "Display", 37, 1)
    notes(p, 50, 0, "H and S follow the field. V makes two cycles on each line. Turn V DRIFT to zero to stop its slow roll.\n"
          "On V REF, choose FIELD instead of LINE. Change the ratio below it. A cable in V IN replaces that oscillator.\n"
          "Shapes bends X. Y gets a small push from the last picture through Frame Delay. Turn Y AMT to zero to see the difference.\n"
          "The Display lets you compare A, the bent grid, with B, the original, and C, the shape.")
    p.cable(grid, 0, yoke, 0, PURPLE)
    p.cable(shape, 0, yoke, 29, YEL)
    p.cable(yoke, 0, delay, 0, RED)
    p.cable(delay, 0, yoke, 30, GREEN)
    p.cable(yoke, 0, display, 0, BLUE)
    p.cable(grid, 0, display, 1, PURPLE)
    p.cable(shape, 0, display, 2, YEL)
    p.save("10 - Locked Coils.vcv")

def light_and_relief():
    """The colour of each stroke and its height come from different pictures."""
    p = Patch("2.8.0")
    paint = p.add(VRU, "Ramps", 0, 0, {0: 1, 1: 1/3, 4: 0, 5: 0.54, 7: 2/3, 8: 1})
    lift = p.add(VRU, "Ramps", 14, 0, {0: 2, 1: 0.55, 2: 0.18, 3: 2/3, 4: 3, 5: 0.75, 7: 2/3, 8: 3})
    scan = p.add(VRU, "ScanProcessor", 0, 1, {
        0: 0.30, 1: 0.13, 2: 0.74, 3: 0.20, 4: 0.72, 6: 0.53, 8: 1, 9: 0.16, 10: 0.34,
        11: 0.14, 12: 64, 13: 0.082, 15: 1, 16: 0.15, 17: -0.027, 18: -0.015, 19: 0.92,
        20: 0.53, 21: 2.2, 25: 1, 28: 0.87, 31: 0.48, 36: 1, 37: 0.35, 39: -0.25, 47: 0.036, 48: 0.107})
    colour = p.add(VRU, "Colorizer", 28, 0, {
        0: 0.65, 1: 0.53, 2: 0.07, 3: 0.94, 4: 0.48, 5: 0.96, 6: 1.0, 7: 0.75, 8: 0.9})
    motion = p.add(VRU, "DualLfoChaos", 40, 0, {0: hz_norm(0.051), 1: 0.54, 2: hz_norm(0.084), 3: 0.56})
    display = p.add(VRU, "Display", 39, 1)
    notes(p, 48, 0, "Display A shows the relief. B is its colour. C is the grey picture that lifts it.\n"
          "Turn LIFT down to flatten the surface. Unplug LIFT IN and the colours supply their own heights.\n"
          "Click VEIL under VISIBILITY, then turn PASS to bring back the lines behind each ridge. CLEAR shows every line.\n"
          "The two LFOs rock the camera. Turn the AMT knobs under TILT and YAW to zero to hold it still.")
    p.cable(paint, 0, colour, 0, PURPLE)
    p.cable(colour, 0, scan, 0, BLUE)
    p.cable(lift, 0, scan, 9, YEL)
    p.cable(motion, 0, scan, 17, GREEN)
    p.cable(motion, 1, scan, 18, GREEN)
    p.cable(motion, 0, lift, 1, RED)
    p.cable(scan, 0, display, 0, BLUE)
    p.cable(colour, 0, display, 1, PURPLE)
    p.cable(lift, 0, display, 2, YEL)
    p.save("11 - Light and Relief.vcv")


def spiral_study():
    """Rotate the sweep through a picture. The beam can read it or wrap it."""
    p = Patch("2.8.0")
    picture = p.add(VRU, "Ramps", 0, 0, {0: 0, 1: 0.77, 3: 2/3, 4: 1, 5: 0.58, 7: 2/3, 8: 1})
    colour = p.add(VRU, "Colorizer", 14, 0, {
        0: 0.65, 1: 0.53, 2: 0.8, 3: 0.07, 4: 0.16, 5: 0.75, 6: 0.85, 7: 1.0, 8: 0.9})
    lift = p.add(VRU, "Shapes", 26, 0, {0: 7, 1: 0.12, 2: 0.61, 3: 0.55, 7: 0.12, 12: 0.69})
    motion = p.add(VRU, "DualLfoChaos", 40, 0, {0: hz_norm(0.048), 1: 0.63, 2: hz_norm(0.087), 3: 0.85})
    scan = p.add(VRU, "ScanProcessor", 0, 1, {
        0: 0.17, 1: 0.095, 2: 0.81, 3: 0.13, 4: 0.79, 6: 0.27, 8: 1, 9: 0.29, 10: 0.52,
        11: 0.18, 12: 46, 13: 0.063, 31: 0.25, 33: 4, 34: 0.012, 35: 0, 36: 1, 39: 1.05, 61: 0.33})
    display = p.add(VRU, "Display", 39, 1)
    notes(p, 48, 0, "The stripes on Display B wrap around a spiral. The star on C pulls the lines up. A shows both.\n"
          "Turn ANGLE to rotate the spiral. Click WRAP to try TRACE. The beam now picks up the colours it passes over.\n"
          "Try RAYS and RINGS on the sweep selector, then vary COUNT and SPOT. Turn LIFT to zero to see the path.")
    p.cable(picture, 0, colour, 0, PURPLE)
    p.cable(colour, 0, scan, 0, BLUE)
    p.cable(lift, 0, scan, 9, YEL)
    p.cable(motion, 0, scan, 31, GREEN)
    p.cable(motion, 1, lift, 7, RED)
    p.cable(motion, 1, picture, 4, GREEN)
    p.cable(scan, 0, display, 0, BLUE)
    p.cable(colour, 0, display, 1, PURPLE)
    p.cable(lift, 0, display, 2, YEL)
    p.save("12 - Spiral Study.vcv")


def drawing_by_voltage():
    """Vector Osc addresses a picture in XY, and the video clock defines the exposure."""
    p = Patch("2.8.0")
    picture = p.add(VRU, "Ramps", 0, 0, {0: 2, 1: 0.49, 3: 2/3, 4: 3, 5: 0.5, 7: 2/3, 8: 1})
    colour = p.add(VRU, "Colorizer", 14, 0, {
        0: 0.72, 1: 0.48, 2: 0.1, 3: 0.99, 4: 0.54, 5: 0.88, 6: 0.95, 7: 0.68, 8: 0.93})
    vector = p.add(VRU, "VectorOsc", 26, 0, {0: 0.29, 1: 8, 2: 0.50, 3: 0.25, 4: 2, 5: 0.1, 8: 0.79})
    scan = p.add(VRU, "ScanProcessor", 0, 1, {
        0: 0, 6: 0.15, 8: 1, 9: 0.26, 10: 0.45, 11: 0.16, 12: 96, 13: 0.14, 14: 4,
        33: 5, 35: 1, 36: 1, 37: 0.65, 38: 0.05, 39: -0.44})
    display = p.add(VRU, "Display", 39, 1)
    notes(p, 42, 0, "With XY and TRACE, Vector Osc draws across the picture on Display B and picks up its colours.\n"
          "Change RATIO and FINE on Vector Osc, then turn LIFT up a little. Try WRAP to colour each pass in sequence.\n"
          "Unplug X or Y to restore a regular sweep on that axis. SLOW sets how long the signal takes to fill one picture.")
    p.cable(picture, 0, colour, 0, PURPLE)
    p.cable(colour, 0, scan, 0, BLUE)
    p.cable(vector, 0, scan, 2, RED)
    p.cable(vector, 1, scan, 3, GREEN)
    p.cable(scan, 0, display, 0, BLUE)
    p.cable(colour, 0, display, 1, PURPLE)
    p.save("13 - Drawing by Voltage.vcv")


def vasulka_sphere_ii():
    """Fold rows and a spiral over opposite faces of one sphere."""
    p = Patch("2.8.1")
    # Shapes measures a radius in half-heights. With SIZE = SPREAD = R,
    # grey falls linearly from 1 at the centre to 0 at distance R in frame
    # heights. Screening this cone with itself gives 1 - (distance / R)^2.
    radius = 0.405
    cone = p.add(VRU, "Shapes", 0, 0, {
        0: 8, 1: 1, 3: math.sqrt(radius / 2.5), 12: math.log(radius / 0.004) / math.log(500)})
    height = p.add(VRU, "BusMixer", 14, 0, {0: 1, 1: 3})
    edge = p.add(VRU, "Keyer", 22, 0, {0: 0.026, 1: 0.04, 3: 0, 5: 0.701, 6: 0.313})
    light = p.add(VRU, "Colorizer", 32, 0, {
        0: 0.68, 1: 0.611, 2: 0.526, 3: 0.421, 4: 0, 5: 0.94, 6: 0.82, 7: 1, 8: 0.86})
    shadow = p.add(VRU, "Colorizer", 44, 0, {
        0: 0.89, 1: 0.885, 2: 0.002, 3: 0.069, 4: 0, 5: 0.74, 6: 0.89, 7: 1, 8: 0.96})
    motion = p.add(VRU, "DualLfoChaos", 56, 0, {0: hz_norm(0.047), 1: 0.32, 2: hz_norm(0.079), 3: 0.24})
    combine = p.add(VRU, "BusMixer", 64, 0, {0: 0.70, 1: 3})
    display = p.add(VRU, "Display", 72, 0)
    notes(p, 102, 0, "VASULKA SPHERE II\n\nSEL on Display\nA   Bent sphere\nB   Rows and spiral\nC   Source disc\n\n"
          "A   Yoke / H REF\nSwap FIELD and LINE.\n\n"
          "B   Left scan / VISIBILITY\nCompare HIDE and CLEAR.\nIn VEIL, turn PASS.\n\n"
          "C   Keyer / MODE\nFILL softens the rim.\nMATTE brings it back.")

    # GAMMA 2 takes the square root. Opposite lifts give the two signs of
    # z = sqrt(R^2 - distance^2). Share the camera CV so the rims stay together.
    view = {8: 1, 9: 0.15, 10: 0.21, 15: 1, 16: 0.109, 17: 0.04, 18: -0.025, 20: 0.24,
            21: 2.8, 28: 2, 35: 1, 36: 1, 47: 0.235, 48: 0.422, 49: -0.19}
    front = p.add(VRU, "ScanProcessor", 0, 1, {**view,
        0: radius, 6: 0.275, 11: 0.118, 12: 48, 13: 0.066, 25: 2, 26: 0.33, 33: 0,
        34: 0.029, 37: -0.3, 39: 0.84})
    back = p.add(VRU, "ScanProcessor", 40, 1, {**view,
        0: -radius, 6: 0.157, 11: 0.115, 12: 25, 13: 0.069, 25: 0, 33: 4, 37: 0.8, 39: -0.25})
    yoke = p.add(VRU, "DeflectionYoke", 81, 1, {
        0: 0.145, 1: 0.106, 2: 0.48, 14: 396, 15: 0.245, 17: 0.163, 18: 0.1, 19: 0.106,
        21: 0.94, 22: 0.94, 28: 1, 29: 2, 31: 1, 32: 1, 33: 1, 35: 0, 36: 0.072,
        37: -0.036, 39: -0.046, 42: 0.082, 44: 0.48, 45: 0.18, 47: 0.14,
        53: -0.0021, 55: 0.0021, 56: 1, 57: 0.53, 59: -0.38})
    p.cable(cone, 0, height, 0, PURPLE)
    p.cable(cone, 0, height, 1, PURPLE)
    p.cable(height, 0, edge, 0, PURPLE)
    p.cable(motion, 0, edge, 4, GREEN)
    for scan, colour, channel in ((front, light, 0), (back, shadow, 1)):
        p.cable(edge, 0, colour, 0, PURPLE)
        p.cable(motion, 1, colour, 4, RED)
        p.cable(colour, 0, scan, 0, BLUE)
        p.cable(height, 0, scan, 9, YEL)
        p.cable(motion, 0, scan, 17, GREEN)
        p.cable(motion, 1, scan, 18, RED)
        p.cable(motion, 0, scan, 19, GREEN)
        p.cable(scan, 0, combine, channel, BLUE)
    p.cable(combine, 0, yoke, 0, BLUE)
    p.cable(height, 0, yoke, 29, YEL)
    p.cable(yoke, 0, display, 0, BLUE)
    p.cable(combine, 0, display, 1, BLUE)
    p.cable(light, 0, display, 2, PURPLE)
    p.save("14 - Vasulka Sphere II.vcv", zoom=0.8)


def grazing_light(source_view=False):
    """Three monochrome forms from a moving picture, or the inputs beside the scan."""
    p = Patch("2.8.1")
    # Each Display renders its selected branch. Put the playing controls beside it.
    right = [0] * 5

    def add(row, model, params=None, data=None):
        mid = p.add(VRU, model, right[row], row, params, data)
        right[row] += HP[model]
        return mid

    def pair(a, b, mixer, matte=None):
        p.cable(a, 0, mixer, 0, BLUE)
        p.cable(b, 0, mixer, 1, PURPLE)
        if matte is not None:
            p.cable(matte, 0, mixer, 2, YEL)

    def cycles(n):
        return math.log2(4 * n) / 6

    # The top row can stay on screen during performance. A uses RGB with
    # equal channels, avoiding the green tint of the MONO phosphor.
    if source_view:
        notes(p, 0, 0, "SOURCE AND SCAN\n\nLeft SEL\nA   BUS IN\nB   LIFT IN\nC   Two peaks\n\n"
              "Right SEL\nA   Horizon\nB   Bare scan\nC   Frozen snow\n\n"
              "Keep right on A.\nSet left to B.\nTurn MIX just\nright of Scan\ntoward zero.")
    else:
        notes(p, 0, 0, "GRAZING LIGHT\n\nDisplay SEL\nA   Horizon\nB   Diamond\nC   Cylinder\n\n"
              "A   Scan Processor\nCOUNT 188 to 90\nopens the lines.\nTry VEIL, then\nturn PASS.\n\n"
              "B + C   Yokes\nTurn AMT under\nS COIL to tilt.")
    right[0] = HP["Notes"]
    screen = {"selectedInput": 0, "panelHp": 30, "pictureLines": 540}
    if source_view:
        monitor = add(0, "Display", data=screen.copy())
    display = add(0, "Display", data=screen)
    finish = 3 if source_view else 0
    grain_mix = add(finish, "BusMixer", {0: 0.023})
    print_level = add(finish, "WaveShaper", {0: 1.457, 1: 0.416})
    spot = add(finish, "Focus", {0: 0.043, 1: 0.031, 2: 0.01, 4: 0.842})
    scan = add(0, "ScanProcessor", {
        0: 0.968, 1: -0.2, 2: 1.45, 3: 0.96, 4: 0.643, 6: 1.48, 8: 1, 9: 0.435,
        10: 0.446, 11: 0.067, 12: 188, 13: 0.1, 15: 1, 16: 0.245, 19: 1.025,
        20: 0.037, 21: 3.5, 25: 0, 28: 2, 31: 0.102, 33: 3, 34: 0.254, 35: 0, 36: 1, 61: 0.063})
    height = add(0, "BusMixer", {0: 0.317})
    light = add(0, "BusMixer", {0: 1, 1: 5})

    # A single capture of snow at two magnifications. The unipolar B output
    # stays above the trigger threshold, so only its first edge takes a frame.
    snow = add(1, "VideoOsc", {2: 0, 4: 7, 5: 0})
    hold = add(1, "FreezeFrame", {0: 1})
    drift = add(1, "DualLfoChaos", {0: hz_norm(0.0203), 1: 0.189, 2: hz_norm(0.039), 3: 0.112})
    crossing = add(1, "DualLfoChaos", {0: hz_norm(0.031), 1: 0.473, 2: hz_norm(0.016), 3: 0.145})
    tide = add(1, "DualLfoChaos", {0: hz_norm(0.031), 1: 0.819, 2: hz_norm(0.061), 3: 0.42, 6: 0})
    p.cable(snow, 0, hold, 0, BLUE)
    p.cable(drift, 1, crossing, 0, RED)
    p.cable(crossing, 1, tide, 0, RED)
    p.cable(tide, 1, hold, 2, RED)
    near = add(1, "Shapes", {0: 3.87, 1: 0.64, 3: 0.18762, 4: -0.036, 5: 0.316, 6: -0.70177, 7: 0.046, 12: 0.44864})
    far = add(1, "Shapes", {0: 4.3, 1: 0.6, 3: 0.17664, 4: -0.029, 5: 0.195, 6: -0.59715, 7: -0.032, 12: 0.42175})
    peaks = add(1, "BusMixer", {0: 1, 1: 5})
    p.cable(crossing, 0, near, 4, GREEN)
    p.cable(drift, 1, near, 5, RED)
    p.cable(crossing, 1, far, 4, RED)
    p.cable(crossing, 0, far, 5, GREEN)
    pair(near, far, peaks)
    # Each successive ring has radius r. SCREEN of (1-r) with itself gives
    # 1-r². GAMMA 2 takes its square root after the moving relief is mixed in.
    slope = add(1, "Ramps", {0: 1, 1: cycles(0.5), 2: 0.5, 3: 1 / 3})
    bowl = add(1, "BusMixer", {0: 1, 1: 3})
    taper = add(1, "BusMixer", {0: 0.87, 1: 2})
    relief = add(1, "BusMixer", {0: 1, 1: 5})
    pair(slope, slope, bowl)
    pair(taper, peaks, relief)
    pair(bowl, relief, height)

    # Drift the coarse texture under a bank of ripples. A separate, slower
    # key moves the edge of the surf across the foreground.
    swell = add(2, "Rotator", {1: 0.041, 2: 0.975, 7: 3})
    grain = add(2, "Focus", {0: 0.108, 1: 0.138})
    ripples = add(2, "Ramps", {0: 1, 1: cycles(14.3), 2: 0.25, 3: 0.66, 9: 0.504})
    water = add(2, "BusMixer", {0: 0.146})
    bank = add(2, "Ramps", {0: 1, 1: cycles(0.558), 2: 0.322, 3: 0.844, 9: 0.057})
    shore = add(2, "BusMixer", {0: 1, 1: 2})
    dim = add(2, "WaveShaper", {0: 0.284, 1: -0.716})
    wash = add(2, "Ramps", {2: 0.77, 3: 0.667, 5: cycles(0.785), 6: 0.161, 8: 3, 9: 0.078})
    wave = add(2, "Keyer", {0: 0.164, 1: 0.184, 7: 0.113})
    surf = add(2, "BusMixer", {0: 1, 1: 6})
    level = add(2, "WaveShaper", {0: 0.41, 1: -0.283})
    crest = add(2, "BusMixer", {0: 0.121})
    p.cable(hold, 0, swell, 0, BLUE)
    p.cable(drift, 0, swell, 3, GREEN)
    p.cable(drift, 1, swell, 4, RED)
    p.cable(swell, 0, grain, 0, BLUE)
    for ramp in (ripples, bank, wash):
        p.cable(grain, 0, ramp, 6, YEL)
    p.cable(drift, 0, ripples, 1, GREEN)
    pair(grain, ripples, water)
    pair(water, bank, shore)
    p.cable(shore, 0, dim, 0, BLUE)
    p.cable(wash, 0, wave, 0, BLUE)
    p.cable(tide, 0, wave, 1, GREEN)
    p.cable(water, 0, wave, 5, YEL)
    pair(dim, water, surf, wave)
    p.cable(water, 0, level, 0, BLUE)
    pair(level, wave, crest)
    pair(crest, bowl, taper)

    # Return a little live snow at the output. The small glints themselves
    # come from the frozen texture, so they travel with the water.
    spray = add(3, "Rotator", {1: -0.017, 2: 0.708, 7: 3})
    scatter = add(3, "Focus", {0: 0.038, 1: 0.016})
    glints = add(3, "Keyer", {0: 0.835, 1: 0.063, 7: 0.04})
    reflections = add(3, "BusMixer", {0: 1, 1: 5})
    p.cable(hold, 0, spray, 0, BLUE)
    p.cable(drift, 0, spray, 3, GREEN)
    p.cable(crossing, 1, spray, 4, RED)
    p.cable(spray, 0, scatter, 0, BLUE)
    p.cable(scatter, 0, glints, 0, BLUE)
    p.cable(bank, 0, glints, 5, YEL)
    pair(surf, glints, reflections)
    pair(reflections, peaks, light)
    p.cable(light, 0, scan, 0, BLUE)
    p.cable(height, 0, scan, 9, YEL)
    p.cable(drift, 0, scan, 31, GREEN)
    p.cable(scan, 0, spot, 0, BLUE)
    p.cable(spot, 0, print_level, 0, BLUE)
    pair(print_level, snow, grain_mix)
    p.cable(grain_mix, 0, display, 0, BLUE)

    if source_view:
        # Tap the two pictures at the actual inputs. No duplicate oscillators
        # or extra scan, so each spot can be followed across both monitors.
        p.cable(light, 0, monitor, 0, BLUE)
        p.cable(height, 0, monitor, 1, YEL)
        p.cable(peaks, 0, monitor, 2, PURPLE)
        p.cable(scan, 0, display, 1, YEL)
        p.cable(hold, 0, display, 2, PURPLE)
        p.save("16 - Source and Scan.vcv", zoom=0.7)
        return

    # The two Yokes turn off the normal horizontal scan. Two sine ramps
    # a quarter cycle apart wind the picture into an open cylinder. Tapering
    # both excursions to mid-grey at the poles makes the pointed diamond.
    windows = add(3, "Ramps", {1: cycles(2.67), 2: 0.307, 3: 0.763, 5: cycles(1.382),
                                6: 0.051, 7: 0.853, 8: 3, 9: 0.038})
    glass = add(3, "BusMixer", {0: 0.323})
    folds = add(3, "BusMixer", {0: 0.461})
    diamond = add(3, "DeflectionYoke", {
        0: 0, 1: -0.071, 2: 0.9, 13: 2, 14: 272, 15: 0.224, 17: 0.253, 18: 0.095, 19: -0.296,
        21: 0, 22: 0.803, 24: 3, 25: 3, 42: 0.644, 43: -0.369, 51: 0.393, 52: 0.52, 56: 1})
    silver = add(3, "Focus", {0: 0.047, 1: 0.037, 4: 0.8})
    sine = add(4, "Ramps", {1: cycles(0.922), 2: 0.307, 3: 2 / 3})
    cosine = add(4, "Ramps", {1: cycles(0.922), 2: 0.057, 3: 2 / 3})
    grey = add(4, "WaveShaper", {0: 0})
    triangle = add(4, "Ramps", {0: 1, 3: 1 / 3})
    x = add(4, "BusMixer", {0: 1, 1: 6})
    y = add(4, "BusMixer", {0: 1, 1: 6})
    image = add(4, "BusMixer", {0: 0.196})
    bend = add(4, "BusMixer", {0: 0.126})
    cylinder = add(4, "DeflectionYoke", {
        0: 0, 1: 0.006, 2: 0.95, 13: 2, 14: 244, 15: 0.34, 17: 0.413, 18: 0.134, 19: 0.198,
        21: 0, 22: 0.556, 24: 3, 25: 3, 42: 0.846, 43: -0.336, 51: 0.911, 52: 0.43, 56: 1})
    edge = add(4, "Focus", {0: 0.042, 1: 0.029, 4: 0.875})
    for ramp in (windows, sine, cosine):
        p.cable(drift, 0, ramp, 1, GREEN)
    p.cable(crossing, 1, windows, 4, RED)
    p.cable(water, 0, windows, 6, YEL)
    p.cable(sine, 0, grey, 0, BLUE)
    pair(grey, sine, x, triangle)
    pair(grey, cosine, y, triangle)
    pair(windows, light, glass)
    pair(y, glass, folds)
    pair(light, glass, image)
    pair(cosine, light, bend)
    for channel, yoke, source, x_map, y_map, focus in (
            (1, diamond, glass, x, folds, silver), (2, cylinder, image, sine, bend, edge)):
        p.cable(source, 0, yoke, 0, BLUE)
        p.cable(x_map, 0, yoke, 29, YEL)
        p.cable(y_map, 0, yoke, 30, PURPLE)
        p.cable(yoke, 0, focus, 0, BLUE)
        p.cable(focus, 0, display, channel, PURPLE if channel == 1 else YEL)
    p.save("15 - Grazing Light.vcv", zoom=0.7)


if __name__ == "__main__":
    os.makedirs(os.path.join(ROOT, "patches"), exist_ok=True)
    lissajous(); oscillators(); tunnel(); slow_scan(); garden(); muybridge(); delay_loop(); bend(); raster_loop(); locked_yoke()
    light_and_relief(); spiral_study(); drawing_by_voltage(); vasulka_sphere_ii()
    grazing_light(); grazing_light(source_view=True)
    test_230(); clock_test_240()
