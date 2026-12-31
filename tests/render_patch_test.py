#!/usr/bin/env python3
"""Checks build/vru-render-patch on real patches: PNG counts, non-black pictures, byte-identical repeats,
the seed, and the report. Run by `make test`. Usage: tests/render_patch_test.py [path/to/vru-render-patch]"""
import glob, json, os, shutil, struct, subprocess, sys, zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "vru-render-patch")
OUT = os.path.join(ROOT, "build", "render-patch-test")
SIZE = "96x72"
fails = 0
checks = 0


def check(ok, msg):
    global fails, checks
    checks += 1
    if not ok:
        fails += 1
        print("FAIL: " + msg)


def run(patch, out, seed=1, frames=3, seconds=1, thread_mode=False, profile=False):
    shutil.rmtree(out, ignore_errors=True)
    return subprocess.run([TOOL, patch, "--out", out, "--seconds", str(seconds), "--frames", str(frames), "--size", SIZE,
                           "--seed", str(seed), "--fps", "20"] + (["--thread-mode"] if thread_mode else []) + (["--profile"] if profile else []),
                          capture_output=True, text=True)


def pngs(out):
    return sorted(glob.glob(os.path.join(out, "*.png")))


def brightness(path, monochrome=False):
    """Peak RGB channel at each pixel of an 8-bit RGB, non-interlaced PNG."""
    data = open(path, "rb").read()
    check(data[:8] == b"\x89PNG\r\n\x1a\n", path + " is a PNG")
    pos, idat, w, h = 8, b"", 0, 0
    while pos < len(data):
        n, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if kind == b"IHDR":
            w, h = struct.unpack(">II", body[:8])
        elif kind == b"IDAT":
            idat += body
        pos += 12 + n
    raw = zlib.decompress(idat)
    stride = w * 3
    prev = bytearray(stride)
    pixels = bytearray()
    grey = True
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - 3] if i >= 3 else 0
            b = prev[i]
            c = prev[i - 3] if i >= 3 else 0
            if f == 1:
                line[i] = (line[i] + a) & 255
            elif f == 2:
                line[i] = (line[i] + b) & 255
            elif f == 3:
                line[i] = (line[i] + ((a + b) >> 1)) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                line[i] = (line[i] + pr) & 255
        if monochrome and not (line[0::3] == line[1::3] == line[2::3]):
            grey = False
        for x in range(w):
            pixels.append(max(line[x * 3:x * 3 + 3]))
        prev = line
    if monochrome:
        check(grey, path + " has equal RGB channels")
    return pixels


def lit_fraction(path):
    pixels = brightness(path)
    return sum(v > 24 for v in pixels) / len(pixels)


def same_files(a, b):
    fa, fb = pngs(a), pngs(b)
    if [os.path.basename(x) for x in fa] != [os.path.basename(x) for x in fb]:
        return False
    return all(open(x, "rb").read() == open(y, "rb").read() for x, y in zip(fa, fb))


if not os.path.exists(TOOL):
    print("missing " + TOOL)
    sys.exit(1)

# The 2.2.0 test patch: three Displays, each with a picture.
patch = os.path.join(ROOT, "patches", "VRU-2.2.0-test.vcv")
r = run(patch, OUT + "/a")
check(r.returncode == 0, "2.2.0 test patch renders: " + r.stderr[-200:])
check(len(pngs(OUT + "/a")) == 9, "2.2.0 test patch: 3 Displays x 3 frames = 9 PNGs, got %d" % len(pngs(OUT + "/a")))
for p in pngs(OUT + "/a"):
    check(lit_fraction(p) > 0.01, "not black: " + os.path.basename(p))
check("Fundamental/LFO #5: stand-in" in r.stdout, "report lists the Fundamental LFO stand-in")
check("0.125 Hz" in r.stdout, "report gives the LFO's saved frequency")
check("real module" in r.stdout, "report says which modules are real")
profile = run(patch, OUT + "/b", profile=True)
check("NODE 96x72 bus " in profile.stdout and "mean " in profile.stdout, "profile includes node times")
check("NODE " not in r.stdout, "profiling is off by default")
check(same_files(OUT + "/a", OUT + "/b"), "2.2.0 test patch: same options give byte-identical PNGs")
check(open(OUT + "/a/report.txt").read() == r.stdout, "report.txt matches what is printed")
f6 = [p for p in pngs(OUT + "/a") if "display-6-" in p]
check(len(f6) == 3 and open(f6[0], "rb").read() != open(f6[2], "rb").read(), "frames at different times differ")

# The 2.3.0 test patch: five rows, each ending in its own Display. The first row uses Video Probe.
t230 = os.path.join(ROOT, "patches", "VRU-2.3.0-test.vcv")
ta = run(t230, OUT + "/t230a", frames=4, seconds=3)
run(t230, OUT + "/t230b", frames=4, seconds=3)
check(ta.returncode == 0, "2.3.0 test patch renders: " + ta.stderr[-200:])
check(len(pngs(OUT + "/t230a")) == 20, "2.3.0 test patch: 5 Displays x 4 frames = 20 PNGs, got %d" % len(pngs(OUT + "/t230a")))
check("VideoResearchUnit/VideoProbe #3: real module" in ta.stdout, "2.3.0 test patch: the report lists the Video Probe")
check("VideoResearchUnit/FrameDelay #9: real module" in ta.stdout, "2.3.0 test patch: the report lists the Frame Delay")
check("VideoResearchUnit/Feedback #29: real module" in ta.stdout, "2.3.0 test patch: the report lists Feedback")
check(same_files(OUT + "/t230a", OUT + "/t230b"), "2.3.0 test patch: byte-identical on repeat")
for did in (5, 13, 17, 24, 30):
    fr = [p for p in pngs(OUT + "/t230a") if "display-%d-" % did in p]
    check(len(fr) == 4, "2.3.0 test patch: Display %d has 4 frames, got %d" % (did, len(fr)))
    fl = [lit_fraction(p) for p in fr]
    # Rows 3 and 4 fill the picture on purpose; the shape row and the dot row must stay mostly black.
    top = 0.5 if did in (13, 30) else 1.01
    check(all(0.005 < f < top for f in fl), "2.3.0 test patch: Display %d lit but not blown out, got %s" % (did, ", ".join("%.3f" % f for f in fl)))
    check(all(open(fr[i], "rb").read() != open(fr[i + 1], "rb").read() for i in range(len(fr) - 1)),
          "2.3.0 test patch: Display %d changes between frames" % did)

# Two numbered demos.
for name, count in (("2 - Video Oscillator Moire.vcv", 3), ("5 - Octoscillator Garden.vcv", 3)):
    tag = name.split(" ")[0]
    pa = run(os.path.join(ROOT, "patches", name), OUT + "/d" + tag + "a")
    run(os.path.join(ROOT, "patches", name), OUT + "/d" + tag + "b")
    check(pa.returncode == 0, name + " renders")
    check(len(pngs(OUT + "/d" + tag + "a")) == count, name + ": %d PNGs, got %d" % (count, len(pngs(OUT + "/d" + tag + "a"))))
    for p in pngs(OUT + "/d" + tag + "a"):
        check(lit_fraction(p) > 0.01, name + " not black: " + os.path.basename(p))
    check(same_files(OUT + "/d" + tag + "a", OUT + "/d" + tag + "b"), name + ": byte-identical on repeat")
    if tag == "2":
        check("Fundamental/LFO" in pa.stdout and "stand-in" in pa.stdout, name + ": report lists the LFO stand-in")

# The clock demo's last row receives TOP on the stand-in LFO's RESET jack.
clock = os.path.join(ROOT, "patches", "VRU-2.4.0-clock-test.vcv")
with open(clock) as f:
    free_clock = json.load(f)
free_clock["cables"] = [
    cable for cable in free_clock["cables"]
    if (cable["inputModuleId"], cable["inputId"]) != (9, 2)
]
free_clock_path = os.path.join(OUT, "free-clock.vcv")
with open(free_clock_path, "w") as f:
    json.dump(free_clock, f)
locked = run(clock, OUT + "/clock-locked", frames=2, seconds=2)
free = run(free_clock_path, OUT + "/clock-free", frames=2, seconds=2)
check(locked.returncode == free.returncode == 0, "clock demo renders with and without RESET")
for display in (4, 8, 12):
    locked_frames = sorted(glob.glob(os.path.join(OUT, "clock-locked", f"display-{display}-*.png")))
    free_frames = sorted(glob.glob(os.path.join(OUT, "clock-free", f"display-{display}-*.png")))
    check(len(locked_frames) == len(free_frames) == 2, f"clock demo renders both frames on Display {display}")
    for locked_frame, free_frame in zip(locked_frames, free_frames):
        with open(locked_frame, "rb") as a, open(free_frame, "rb") as b:
            check((a.read() != b.read()) == (display == 12), f"RESET changes only the bottom row (Display {display})")

# The loop through a Frame Delay (patch 7): the trail must keep changing, and neither die to black nor fill the picture.
loop = "7 - Loop Through A Delay.vcv"
la = run(os.path.join(ROOT, "patches", loop), OUT + "/l7a", frames=4, seconds=3)
run(os.path.join(ROOT, "patches", loop), OUT + "/l7b", frames=4, seconds=3)
check(la.returncode == 0, loop + " renders: " + la.stderr[-200:])
check("VideoResearchUnit/FrameDelay #4: real module" in la.stdout, loop + ": the report says the Frame Delay is a real module")
lp = pngs(OUT + "/l7a")
check(len(lp) == 4, loop + ": 4 PNGs, got %d" % len(lp))
fractions = [lit_fraction(p) for p in lp]
check(all(0.005 < f < 0.5 for f in fractions), loop + ": every frame is lit but not blown out, got " + ", ".join("%.3f" % f for f in fractions))
check(all(open(lp[i], "rb").read() != open(lp[i + 1], "rb").read() for i in range(len(lp) - 1)), loop + ": each frame differs from the one before")
check(same_files(OUT + "/l7a", OUT + "/l7b"), loop + ": byte-identical on repeat")

# One oscillator bends another (patch 8): oscillator 1's picture on oscillator 2's FM IN. Lit, changing, repeatable.
bend = "8 - One Oscillator Bends Another.vcv"
ba = run(os.path.join(ROOT, "patches", bend), OUT + "/b8a", frames=4, seconds=3)
run(os.path.join(ROOT, "patches", bend), OUT + "/b8b", frames=4, seconds=3)
check(ba.returncode == 0, bend + " renders: " + ba.stderr[-200:])
check("VideoResearchUnit/VideoOsc #2: real module" in ba.stdout, bend + ": the report says oscillator 2 is a real module")
bp = pngs(OUT + "/b8a")
check(len(bp) == 4, bend + ": 4 PNGs, got %d" % len(bp))
check(all(lit_fraction(p) > 0.05 for p in bp), bend + ": every frame is lit")
check(all(open(bp[i], "rb").read() != open(bp[i + 1], "rb").read() for i in range(len(bp) - 1)), bend + ": the picture moves between frames")
check(same_files(OUT + "/b8a", OUT + "/b8b"), bend + ": byte-identical on repeat")

# Demo 9: Shapes -> Video Probe LUMA -> Raster. Compare the reconstructed shape on
# Display 5 with the source on Display 4, allowing for the coarser scan and one-sample cable delay.
demo9 = os.path.join(ROOT, "patches", "9 - A Picture Through A Signal.vcv")
for threaded in (False, True):
    out = os.path.join(OUT, "d9-threaded" if threaded else "d9")
    result = run(demo9, out, frames=2, seconds=1, thread_mode=threaded)
    check(result.returncode == 0 and "Raster #3: real module" in result.stdout, "demo 9 runs Raster")
    source = sorted(glob.glob(os.path.join(out, "display-4-*.png")))
    reconstructed = sorted(glob.glob(os.path.join(out, "display-5-*.png")))
    check(len(source) == len(reconstructed) == 2, "demo 9 writes both Displays in " + out)
    for a, b in zip(source, reconstructed):
        original, scanned = brightness(a), brightness(b)
        foreground = sum(v > 128 for v in original)
        check(foreground > 0.02 * len(original), "demo 9 source contains a visible shape")
        intersection = sum(x > 128 and y > 128 for x, y in zip(original, scanned))
        union = sum(x > 128 or y > 128 for x, y in zip(original, scanned))
        check(intersection > 0.8 * union, "demo 9 preserves the source shape in " + b)
check(same_files(os.path.join(OUT, "d9"), os.path.join(OUT, "d9-threaded")), "demo 9 agrees in both modes at 96x72")

# Noise: real per-sample noise, seeded. Same seed repeats, another seed differs. An unknown plugin is reported.
noise = os.path.join(ROOT, "tests", "data", "noise-scope.vcv")
na = run(noise, OUT + "/na", seed=7)
run(noise, OUT + "/nb", seed=7)
run(noise, OUT + "/nc", seed=8)
check(na.returncode == 0 and len(pngs(OUT + "/na")) == 3, "noise patch renders 3 PNGs")
check(same_files(OUT + "/na", OUT + "/nb"), "noise: same seed is byte-identical")
check(not same_files(OUT + "/na", OUT + "/nc"), "noise: another seed changes the picture")
check("Fundamental/Noise #1: stand-in" in na.stdout and "every sample" in na.stdout, "report lists the Noise stand-in")
check("Mystery/Widget #4: unsupported, outputs 0 V" in na.stdout, "report lists an unsupported module")
for p in pngs(OUT + "/na"):
    check(lit_fraction(p) > 0.002, "noise picture is not black: " + os.path.basename(p))

# Video Player and Syphon In draw a labelled test card.
muy = run(os.path.join(ROOT, "patches", "6 - Muybridge on the Scan Processor.vcv"), OUT + "/m", frames=1)
check("VideoPlayer #1: no source offline, draws a labelled test card" in muy.stdout, "report lists the Video Player test card")
check(len(pngs(OUT + "/m")) == 1 and lit_fraction(pngs(OUT + "/m")[0]) > 0.05, "Video Player test card is not black")

# Both picture modulation axes, including the legal path through Frame Delay.
locked = "10 - Locked Coils.vcv"
for suffix in ("locked_a", "locked_b"):
    yoke = run(os.path.join(ROOT, "patches", locked), OUT + "/" + suffix, thread_mode=True)
    check(yoke.returncode == 0 and "DeflectionYoke #4: real module" in yoke.stdout, "locked Yoke runs the real module")
    frames = pngs(OUT + "/" + suffix)
    check(len(frames) == 3 and all(lit_fraction(p) > 0.08 for p in frames), "the Yoke demo stays lit")
    check(len(frames) == 3 and open(frames[0], "rb").read() != open(frames[2], "rb").read(), "V drift moves the locked pattern")
check(same_files(OUT + "/locked_a", OUT + "/locked_b"), "the delayed Yoke loop is repeatable")

# Scan Processor uses only real Rack modules in all three studies. Each must
# move, remain visible throughout and produce the same frames on a second run.
for patch, mid in [("11 - Light and Relief.vcv", 3), ("12 - Spiral Study.vcv", 5), ("13 - Drawing by Voltage.vcv", 4)]:
    dest = OUT + "/scan" + patch[:2]
    for suffix in ("a", "b"):
        scan = run(os.path.join(ROOT, "patches", patch), dest + suffix, thread_mode=True)
        check(scan.returncode == 0 and f"ScanProcessor #{mid}: real module" in scan.stdout and
              "unsupported" not in scan.stdout and "stand-in" not in scan.stdout, patch + " uses the real signal path")
        frames = pngs(dest + suffix)
        check(len(frames) == 3 and all(lit_fraction(p) > 0.025 for p in frames), patch + " stays lit")
        check(len({open(p, "rb").read() for p in frames}) == 3, patch + " moves throughout")
    check(same_files(dest + "a", dest + "b"), patch + " repeats exactly")

# Demo 14 uses both signs of one height field. At a fixed instant each
# three-way switch in its playing notes must change the indicated picture.
with open(os.path.join(ROOT, "patches", "14 - Vasulka Sphere II.vcv")) as f:
    sphere = json.load(f)
display = next(m for m in sphere["modules"] if m["model"] == "Display")
home = set()
for channel, (model, param) in enumerate([("DeflectionYoke", 28), ("ScanProcessor", 25), ("Keyer", 3)]):
    display.setdefault("data", {})["selectedInput"] = channel
    module = next(m for m in sphere["modules"] if m["model"] == model)
    control = next(p for p in module["params"] if p["id"] == param)
    default = control["value"]
    pictures = set()
    for value in range(3):
        control["value"] = value
        label = f"sphere {'ABC'[channel]} {model} setting {value}"
        path = os.path.join(OUT, "sphere.vcv")
        with open(path, "w") as f:
            json.dump(sphere, f)
        out = os.path.join(OUT, "sphere")
        result = run(path, out, frames=2, seconds=0.6, thread_mode=True)
        check(result.returncode == 0 and result.stdout.count("ScanProcessor #") == 2 and
              "unsupported" not in result.stdout and "stand-in" not in result.stdout, label + " real modules")
        frames = pngs(out)
        check(len(frames) == 2 and all(0.08 < lit_fraction(p) < 0.8 for p in frames), label + " on black")
        if len(frames) == 2:
            first, last = [open(p, "rb").read() for p in frames]
            check(first != last, label + " moves")
            pictures.add(last)
            if value == default:
                home.add(last)
    control["value"] = default
    check(len(pictures) == 3, model + " switch gives three distinct pictures")
check(len(home) == 3, "the three starting views of the sphere are different")

# Demo 15 shares one moving texture between a lifted horizon and two Yokes.
# Live snow can change a frame on its own, so look for movement above its level.
with open(os.path.join(ROOT, "patches", "15 - Grazing Light.vcv")) as f:
    grazing = json.load(f)
display = next(m for m in grazing["modules"] if m["model"] == "Display")
check(display["data"]["selectedInput"] == 0, "Grazing Light opens on the horizon")
views = set()
for channel, name in enumerate(("Horizon", "Diamond", "Cylinder")):
    display["data"]["selectedInput"] = channel
    path = os.path.join(OUT, "grazing.vcv")
    with open(path, "w") as f:
        json.dump(grazing, f)
    dest = os.path.join(OUT, "grazing_" + name)
    result = run(path, dest, thread_mode=True)
    check(result.returncode == 0 and "unsupported" not in result.stdout and
          "stand-in" not in result.stdout and "test card" not in result.stdout, name + " uses real modules")
    pictures = [brightness(p, monochrome=True) for p in pngs(dest)]
    check(len(pictures) == 3, name + " renders three frames")
    if len(pictures) != 3:
        continue
    views.add(bytes(pictures[0]))
    for picture in pictures:
        lit = sum(v > 24 for v in picture) / len(picture)
        check(0.20 < lit < 0.85 and max(picture) > 180, name + " has highlights and shadows")
        if channel == 0:
            w, h = map(int, SIZE.split("x"))
            check(max(picture[:w * (h // 6)]) < 32, "the horizon leaves a dark sky")
            check(max(picture[y * w + x] for y in range(h // 3, h // 2)
                      for x in range(2 * w // 5, 3 * w // 5)) > 180, "the bright ridge is in frame")
    changed = sum(abs(a - b) > 30 for a, b in zip(pictures[0], pictures[-1]))
    check(changed > len(pictures[0]) // 200, name + " moves above the noise floor")
check(len(views) == 3, "Grazing Light has three distinct views")

# Demo 16 taps the same signals. Watching a source in parallel must leave
# the finished picture alone, including the first capture of frozen snow.
with open(os.path.join(ROOT, "patches", "16 - Source and Scan.vcv")) as f:
    study = json.load(f)
screens = sorted((m for m in study["modules"] if m["model"] == "Display"), key=lambda m: m["pos"][0])
check(len(screens) == 2 and all(m["data"]["selectedInput"] == 0 for m in screens),
      "Source and Scan opens on the light signal and finished horizon")
study_views = set()
for channel in range(3):
    for display in screens:
        display["data"]["selectedInput"] = channel
    path = os.path.join(OUT, "source.vcv")
    with open(path, "w") as f:
        json.dump(study, f)
    dest = os.path.join(OUT, "source")
    result = run(path, dest, thread_mode=True)
    check(result.returncode == 0 and len(pngs(dest)) == 6, "Source and Scan renders two Displays")
    for display in screens:
        files = sorted(glob.glob(os.path.join(dest, f'display-{display["id"]}-*.png')))
        if len(files) != 3:
            continue
        frames = [open(p, "rb").read() for p in files]
        study_views.add(frames[0])
        if display == screens[-1] and channel == 0:
            check(frames == [open(p, "rb").read() for p in pngs(OUT + "/grazing_Horizon")],
                  "watching the input preserves the original horizon")
        if display == screens[-1] and channel == 2:
            check(len(set(frames)) == 1 and lit_fraction(files[0]) > 0.5, "the original snow stays frozen")
        else:
            check(len(set(frames)) == 3, "the source and scan signals move")
check(len(study_views) == 6, "the two monitors show six different stages")

# A second Display downstream of THRU must see the selected bus. An open
# input A can show bus 1 locally but must not send a token down the cable.
thru_path = os.path.join(OUT, "thru.vcv")
for selected, connected in [(0, True), (1, True), (2, True), (0, False)]:
    nodes = [{"id": i, "plugin": "VideoResearchUnit", "model": name}
             for i, name in enumerate(("Ramps", "Display", "Display"), 1)]
    nodes[1]["data"] = {"selectedInput": selected}
    cables = [{"id": 1, "outputModuleId": 2, "outputId": 0, "inputModuleId": 3, "inputId": 0}]
    if connected:
        cables.append({"id": 2, "outputModuleId": 1, "outputId": 0, "inputModuleId": 2, "inputId": selected})
    with open(thru_path, "w") as f:
        json.dump({"version": "2.6.6", "modules": nodes, "cables": cables}, f)
    dest = os.path.join(OUT, "thru")
    result = run(thru_path, dest, frames=1, seconds=0.1)
    pictures = pngs(dest)
    check(result.returncode == 0 and len(pictures) == (2 if connected else 1),
          f"THRU selected={selected}, connected={connected} sends a token only for a cable")
    if connected and len(pictures) == 2:
        check(lit_fraction(pictures[0]) > 0.01 and
              open(pictures[0], "rb").read() == open(pictures[1], "rb").read(),
              f"THRU repeats the selected picture on input {selected}")

# Two separate pictures on poly BUS IN, with the first lane intentionally empty.
layered_path = os.path.join(OUT, "layered-colorizer.vcv")
with open(os.path.join(ROOT, "presets", "Colorizer", "01 Four-Source Color Layers.vcvm")) as f:
    colorizer = json.load(f)
colorizer["id"] = 4
nodes = [{"id": 1, "plugin": "VideoResearchUnit", "model": "Ramps"},
         {"id": 2, "plugin": "VideoResearchUnit", "model": "Ramps", "params": [{"id": 0, "value": 1}]},
         {"id": 3, "plugin": "Fundamental", "model": "Merge"},
         colorizer,
         {"id": 5, "plugin": "VideoResearchUnit", "model": "Display"}]
outputs = [{"outputModuleId": 3, "outputId": 0, "inputModuleId": 4, "inputId": 0},
           {"outputModuleId": 4, "outputId": 0, "inputModuleId": 5, "inputId": 0}]
layered_pictures = set()
for sources in ((1, 2), (1,), (2,)):
    cables = outputs + [{"outputModuleId": i, "outputId": 0, "inputModuleId": 3, "inputId": 2 * i - 1}
                        for i in sources]
    for i, cable in enumerate(cables, 1):
        cable["id"] = i
    with open(layered_path, "w") as f:
        json.dump({"modules": nodes, "cables": cables}, f)
    dest = os.path.join(OUT, "layered")
    result = run(layered_path, dest, frames=1, seconds=0.1)
    files = pngs(dest)
    check(result.returncode == 0 and "Merge #3: stand-in" in result.stdout and len(files) == 1,
          f"offline Colorizer renders Merge sources {sources}")
    if len(files) == 1:
        check(lit_fraction(files[0]) > 0.1, f"Merge sources {sources} produce a visible picture without lane 1")
        with open(files[0], "rb") as f:
            layered_pictures.add(f.read())
check(len(layered_pictures) == 3, "both independent Merge pictures contribute to the offline composite")

# Demo 18 uses coordinates, a Ramps tap and a signed feedback loop.
contours = os.path.join(ROOT, "patches", "18 - Contours in a Signed Loop.vcv")
contour_ui = os.path.join(OUT, "contours-ui")
contour_thread = os.path.join(OUT, "contours-thread")
ui_result = run(contours, contour_ui, seconds=2)
thread_result = run(contours, contour_thread, seconds=2, thread_mode=True)
check(ui_result.returncode == thread_result.returncode == 0 and len(pngs(contour_ui)) == 6,
      "demo 18 draws both Displays over three capture ticks")
check(same_files(contour_ui, contour_thread), "demo 18's UI and thread modes draw the same pictures")
for display in (5, 10):
    files = sorted(glob.glob(os.path.join(contour_ui, f"display-{display}-*.png")))
    check(len(files) == 3 and all(lit_fraction(frame) > 0.12 for frame in files),
          f"demo 18 Display {display} shows a lit picture at each capture")
    check(len({open(frame, "rb").read() for frame in files}) == 3,
          f"demo 18 Display {display} changes at each capture")

# Bad input.
bad = subprocess.run([TOOL, "/nonexistent.vcv", "--out", OUT + "/x"], capture_output=True, text=True)
check(bad.returncode != 0, "a missing patch is an error")

print("render_patch_test: %d checks, %d failures" % (checks, fails))
sys.exit(1 if fails else 0)
