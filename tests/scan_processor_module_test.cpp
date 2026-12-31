// Real Rack controls, signal rings, projection and visibility. No live Rack window required.
#include "../src/ScanProcessor.cpp"
#include "../src/ScanSync.cpp"
#include "../src/FrameDelay.cpp"
#include "../src/BusMixer.cpp"
#include "video_external_frame.hpp"
#include "video_graph_renderer.hpp"

#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

Plugin* pluginInstance = nullptr;

namespace {
using Scan = ScanProcessor;
using Args = rack::engine::Module::ProcessArgs;
using Bytes = std::vector<unsigned char>;
constexpr int W = 192, H = 144;
int checks = 0, failures = 0;

void check(bool ok, const char* message) {
	++checks;
	if (!ok) {
		++failures;
		std::fprintf(stderr, "FAIL: %s\n", message);
	}
}

bool near(float a, float b, float epsilon = 1e-5f) {
	return std::abs(a - b) <= epsilon;
}

void connect(Scan& scan, int input, float volts) {
	scan.inputs[input].channels = 1;
	scan.inputs[input].setVoltage(volts);
}

struct Rig {
	Scan scan;
	Args args {};
	Rig() {
		args.sampleRate = 48000.f;
		args.sampleTime = 1.f / args.sampleRate;
	}
	void run(int n = 32) {
		while (n-- > 0) {
			scan.process(args);
			++args.frame;
		}
	}
};

void controls() {
	static_assert(Scan::LUMA_GAIN_PARAM == 0 && Scan::LINES_PARAM == 5 && Scan::GLOW_PARAM == 11);
	static_assert(Scan::VIDEO_BUS_INPUT == 0 && Scan::Z_INPUT == 8 && Scan::LIFT_INPUT == 9);
	static_assert(Scan::VIDEO_BUS_OUTPUT == 0 && Scan::VIDEO_BUS_2_OUTPUT == 1 && Scan::OUTPUTS_LEN == 2);
	static_assert(Scan::COUNT_PARAM == 12 && Scan::H_WIDTH_CV_PARAM == 40 && Scan::DCU_MODE_PARAM == 62 && Scan::PARAMS_LEN == 103);
	static_assert(Scan::H_WIDTH_INPUT == 10 && Scan::INPUTS_LEN == 32);
	Rig r;
	auto& m = r.scan;
	auto& p = m.scanProc;
	r.run(1);
	check(!p.view.active() && !p.beam.active() && p.spot == 0.22f && p.slow == 1, "neutral scan defaults");
	for (int i = 0; i < 4; ++i) {
		m.params[Scan::LINES_PARAM].setValue(i);
		r.run();
		check(p.lines == kLineChoices[i], "the four preset detents still select their old line counts");
	}
	ScanSync sync;
	for (int count : {8, 9, 37, 257, 599, 601, 1050}) {
		for (int step : {0, 3, 7}) {
			m.params[Scan::COUNT_PARAM].setValue(count);
			m.params[Scan::SLOW_PARAM].setValue(step);
			r.run();
			sync.params[ScanSync::LINES_PARAM].setValue(count);
			sync.params[ScanSync::SLOW_PARAM].setValue(step);
			sync.process(r.args);
			const vclock::Clock expected(48000, count, 1 << step);
			check(p.lines == count && m.displayedLines.load() == count && p.slow == (1 << step) &&
				sync.clock.samplesPerField() == expected.samplesPerField(), "COUNT, readout and Scan Sync agree");
		}
	}
	m.params[Scan::COUNT_PARAM].setValue(kUsePreset);
	m.params[Scan::LINES_PARAM].setValue(1.f);
	connect(m, Scan::COUNT_INPUT, 2.5f);
	r.run();
	check(p.lines == 777, "COUNT CV offsets the active preset");
	m.params[Scan::COUNT_CV_PARAM].setValue(-1.f);
	r.run();
	check(p.lines == 8, "negative COUNT amount clamps at the shortest raster");
	m.params[Scan::COUNT_CV_PARAM].setValue(0.f);
	r.run();
	check(p.lines == 256, "zero amount restores the preset");

	// The panel and its CV table must agree, including both ends of each range.
	for (int i = 0; i < Scan::INPUTS_LEN - Scan::H_WIDTH_INPUT; ++i) {
		const auto& c = Scan::controls[i];
		const auto jack = static_cast<Scan::InputId>(Scan::H_WIDTH_INPUT + i);
		auto* q = m.getParamQuantity(c.knob);
		const float middle = (c.lo + c.hi) * 0.5f;
		check(q && (jack == Scan::COUNT_INPUT ? q->minValue == kUsePreset : q->minValue == c.lo) &&
			q->maxValue == c.hi, "CV limits match the knob");
		m.params[c.knob].setValue(middle);
		connect(m, jack, 5.f);
		m.params[Scan::H_WIDTH_CV_PARAM + i].setValue(1.f);
		check(near(m.modulated(jack), c.hi), "positive CV reaches the upper end");
		m.params[Scan::H_WIDTH_CV_PARAM + i].setValue(-1.f);
		check(near(m.modulated(jack), c.lo), "negative amount reaches the lower end");
		m.inputs[jack].channels = 0;
		check(near(m.modulated(jack), middle), "unplugging restores the exact knob value");
	}
	connect(m, Scan::DEFLECT_X_INPUT, std::numeric_limits<float>::quiet_NaN());
	connect(m, Scan::Z_INPUT, std::numeric_limits<float>::infinity());
	connect(m, Scan::GAMMA_INPUT, std::numeric_limits<float>::quiet_NaN());
	check(m.voltage(Scan::DEFLECT_X_INPUT) == 0.f && m.voltage(Scan::Z_INPUT) == 0.f &&
		m.modulated(Scan::GAMMA_INPUT) == m.params[Scan::GAMMA_PARAM].getValue(), "non-finite voltages never enter the projection");
	m.params[Scan::SURFACE_PARAM].setValue(1.f);
	m.params[Scan::YAW_PARAM].setValue(0.125f);
	m.params[Scan::YAW_CV_PARAM].setValue(-0.25f);
	connect(m, Scan::YAW_INPUT, 1.f);
	m.params[Scan::TIMED_PARAM].setValue(1.f);
	m.params[Scan::R_TIME_PARAM].setValue(-2.f);
	m.params[Scan::B_TIME_PARAM].setValue(2.f);
	r.run();
	check(p.view.surface && near(p.view.yaw, 0.075f), "yaw control feeds the camera");
	check(p.beam.timed && p.beam.decay[0] == 0.25f && p.beam.decay[1] == 1.f && p.beam.decay[2] == 4.f,
		"decay dials cover a quarter to four times the time constant");
}

void geometry() {
	using namespace scan_surface;
	Params p;
	auto project = [&](float u, float v, float z) {
		return View(p, 200, 100).project({u, v}, z, 1.f, 1.f, 0.f, 0.f);
	};
	auto q = project(0.25f, 0.75f, 0.2f);
	check(near(q.x, 0.25f) && near(q.y, 0.55f), "flat lift follows the original equation");
	p.surface = true;
	p.perspective = 0.f;
	p.tilt = 0.25f;
	q = project(0.25f, 0.75f, 0.2f);
	check(near(q.x, 0.25f) && near(q.y, 0.3f) && near(q.z, 0.25f), "X turn exchanges depth and height");
	p.tilt = 0.f;
	p.yaw = 0.25f;
	q = project(0.25f, 0.75f, 0.2f);
	check(near(q.x, 0.6f) && near(q.y, 0.75f) && near(q.z, 0.5f), "Y turn respects the display aspect");
	p.yaw = 0.f;
	p.roll = 0.25f;
	q = project(0.75f, 0.5f, 0.25f);
	check(near(q.x, 0.5f) && near(q.y, 1.f) && near(q.z, 0.25f), "Z turn preserves pixel distances");
	p.pivotX = 0.2f;
	p.pivotY = 0.7f;
	p.pivotZ = 0.3f;
	p.tilt = 0.11f;
	p.yaw = -0.32f;
	q = project(0.2f, 0.7f, 0.3f);
	check(near(q.x, 0.2f) && near(q.y, 0.7f) && near(q.z, 0.3f), "the chosen pivot stays fixed under all turns");
	p = Params {};
	p.surface = true;
	p.tilt = 0.f;
	p.perspective = 1.f;
	p.distance = 1.f;
	p.depth = 2.f;
	q = project(0.6f, 0.6f, 0.25f);
	check(q.visible && near(q.x, 0.7f) && near(q.y, 0.7f), "nearer points grow with perspective");
	q = project(0.8f, 0.9f, 0.5f);
	check(!q.visible && std::isfinite(q.x) && std::isfinite(q.z), "points on the camera plane clip safely");
	p = Params {};
	p.angle = 0.25f;
	auto path = [&](float u, float v, int k = 0) { return View(p, 200, 100).path(u, v, k, 8, -0.2f, 0.12f); };
	auto uv = path(0.75f, 0.5f);
	check(near(uv.u, 0.5f) && near(uv.v, 1.f), "sweep angle in square pixels");
	p.angle = 0;
	p.sweep = Rays;
	uv = path(1.f, 0.25f);
	check(near(uv.u, 0.5f) && near(uv.v, 1.f), "a ray reaches the rim");
	p.sweep = Rings;
	uv = path(0.5f, 0.5f);
	check(near(uv.u, 0.375f) && near(uv.v, 0.5f), "rings use the vertical coordinate as radius");
	p.sweep = Spiral;
	uv = path(1.f, 0.f, 2);
	auto next = path(0.f, 0.f, 3);
	check(near(uv.u, next.u) && near(uv.v, next.v), "successive spiral turns meet");
	p.sweep = XY;
	p.patchX = true;
	uv = path(0.8f, 0.6f);
	check(near(uv.u, 0.3f) && near(uv.v, 0.6f), "open Y in XY follows the raster");
	p.patchY = true;
	uv = path(0.8f, 0.6f);
	check(near(uv.u, 0.3f) && near(uv.v, 0.62f), "XY voltages replace both ramps");

	Profile profile;
	p = Params {};
	p.black = 0.2f;
	p.gamma = 2.f;
	p.bipolar = p.invert = true;
	profile.values = {0.1f, 0.4f, 1.f};
	profile.shape(p);
	check(near(profile.values[0], 1.f) && near(profile.values[1], 0.f) && near(profile.values[2], -1.f),
		"black, gamma, inversion and bipolar lift run in order");
	p = Params {};
	p.smooth = 1.f;
	profile.values.assign(101, 0.f);
	profile.values[50] = 1.f;
	profile.shape(p);
	check(near(profile.values[50], 1.f / 13.f) && near(profile.values[44], profile.values[56]),
		"smoothing preserves the centre and area of an impulse");
	p.detail = 1.f;
	profile.values.assign(101, 0.f);
	profile.values[50] = 1.f;
	profile.shape(p);
	check(near(profile.values[50], 1.f / 13.f + 2.f / 3.f), "detail restores short edges independently of smoothing");
}

double energy(const Bytes& f, int channel = 0) {
	double sum = 0;
	for (size_t i = channel; i < f.size(); i += 4) sum += f[i];
	return sum;
}

double centre(const Bytes& f, int axis) {
	double weighted = 0;
	for (int i = 0; i < W * H; ++i) weighted += f[4 * i] * (axis ? i / W : i % W);
	return weighted / std::max(1.0, energy(f)) + 0.5;
}

// The panel table must place every port and every stored control exactly once.
void panel() {
	using Kind = panel_items::Kind;
	int knobs[Scan::PARAMS_LEN] {}, inputs[Scan::INPUTS_LEN] {}, outputs[Scan::OUTPUTS_LEN] {};
	auto count = [&](Kind kind, int id) {
		switch (kind) {
		case Kind::JACK: ++inputs[id]; break;
		case Kind::OUT: ++outputs[id]; break;
		case Kind::LIGHT: case Kind::RULE: case Kind::TEXT: case Kind::LEFT: break;
		default: ++knobs[id]; break;
		}
	};
#define CHECK_SCAN_ITEM(kind, x, y, label, id, extra) count(Kind::kind, id);
	SCAN_PROCESSOR_LAYOUT(CHECK_SCAN_ITEM)
#undef CHECK_SCAN_ITEM
	auto once = [](int n) { return n == 1; };
	check(std::all_of(knobs, knobs + Scan::DCU_MODE_PARAM, once)
		&& std::all_of(knobs + Scan::DCU_MODE_PARAM, knobs + Scan::PARAMS_LEN, [](int n) { return n == 0; }),
		"legacy controls stay on the panel and DCU controls live in the menu");
	check(std::all_of(std::begin(inputs), std::end(inputs), once), "one socket for each input");
	check(std::all_of(std::begin(outputs), std::end(outputs), once), "one socket for each output");
}

void alternating() {
	// An AC signal goes bright in the first half of each sweep. ZIGZAG
	// must put that half on the right on odd lines only.
	const int slot = signalRingAllocate();
	const int lines = 16, slow = 16;
	const vclock::Clock clock(48000, lines, slow);
	signalRingSetSampleRate(slot, 48000);
	for (int i = 0; i < 3 * clock.samplesPerField(); ++i) {
		const float z = 0.82f * std::sin(scan_surface::tau * clock.fromFrame(i).linePhase);
		const float values[kSignalRingChannels] = {0.f, 0.f, 0.f, z};
		signalRingPushAt(slot, values, i);
	}
	ScanProcessorParams p;
	p.lines = lines;
	p.slow = slow;
	p.signalSlotId = slot;
	p.lumaGain = 0.f;
	p.intensity = 0.12f;
	p.persist = 0.f;
	p.glow = 0.f;
	p.spot = 0.08f;
	videoBusPublishRamps(40, RampsParams {});
	VideoGraphRenderer renderer;
	for (int mode : {scan_surface::Raster, scan_surface::Alternating}) {
		p.view.sweep = mode;
		videoBusPublishScanProcessor(41, 40, p);
		const Bytes frame = renderer.renderBus(41, W, H);
		for (int k = 0; k < lines; ++k) {
			const int y = (2 * k + 1) * H / (2 * lines);
			const int left = frame[(y * W + W / 4) * 4 + 1];
			const int right = frame[(y * W + W * 3 / 4) * 4 + 1];
			const bool backwards = mode == scan_surface::Alternating && (k & 1);
			check(backwards ? right > left + 20 : left > right + 20, "ZIGZAG reverses signal time on odd lines only");
		}
	}
	videoBusClear(41);
	videoBusClear(40);
	signalRingRelease(slot);
}

void longFields() {
	// 1050 lines at 384 kHz do not fit a single read even without slow scan.
	// At x128, exercise the reduced-rate history and its interpolation margin.
	for (int factor : {1, 128}) {
		const int id = signalRingAllocate();
		signalRingSetSampleRate(id, 384000.f);
		BeamCapture capture;
		SignalWindow scratch;
		const vclock::Clock clock(384000, 1050, factor);
		const int end = static_cast<int>(clock.samplesPerField() * 1.5);
		const SignalWindow* field = nullptr;
		for (int i = 0; i < end; ++i) {
			const float values[kSignalRingChannels] = {0.f, 0.f, i < clock.samplesPerField() ? 0.f : 1.f, -0.8f};
			signalRingPushAt(id, values, i);
			if (i % 6400 == 0 || i == end - 1) field = capture.read(id, 1050, factor, false, scratch);
		}
		check(field && field->field == 1 && field->length <= (1 << 18) + 3, "long fields keep a bounded rolling history");
		check(field && field->valueAtScanTime(kScanProcessorBlank, 0.25f * clock.fieldSeconds()) == 1.f
			&& field->valueAtScanTime(kScanProcessorBlank, 0.75f * clock.fieldSeconds()) == 0.f
			&& near(field->valueAtScanTime(kScanProcessorZ, 1049.f * clock.lineSeconds()), -0.8f),
			"high-rate BLANK and Z survive even in the last visible line");
		signalRingSetSampleRate(id, 48000.f);
		check(!capture.read(id, 1050, 1, false, scratch) || !capture.field.valid(), "switching back releases the slow field");
		signalRingRelease(id);
	}
}

void captureCoverage() {
	videoBusPublishRamps(40, RampsParams {});
	for (int input : {Scan::BLANK_INPUT, Scan::Z_INPUT, Scan::DEFLECT_X_INPUT}) {
		for (int slow : {0, 7}) {
			Rig r;
			auto& m = r.scan;
			connect(m, Scan::VIDEO_BUS_INPUT, 40);
			connect(m, input, input == Scan::BLANK_INPUT ? 10 : input == Scan::Z_INPUT ? -5 : -3);
			m.params[Scan::SWEEP_PARAM].setValue(input == Scan::DEFLECT_X_INPUT ? scan_surface::XY : scan_surface::Raster);
			m.params[Scan::LUMA_GAIN_PARAM].setValue(0);
			m.params[Scan::COUNT_PARAM].setValue(1050);
			m.params[Scan::SLOW_PARAM].setValue(slow);
			m.params[Scan::PERSIST_PARAM].setValue(0);
			m.params[Scan::GLOW_PARAM].setValue(0);
			VideoGraphRenderer renderer;
			r.run(512);
			for (int change = 0; change < 2; ++change) {
				const Bytes pic = renderer.renderBus(m.videoBus.id(), W, H);
				if (input == Scan::DEFLECT_X_INPUT) {
					int centreLight = 0;
					for (int y = 0; y < H; ++y) centreLight += pic[(y * W + W / 2) * 4 + 1];
					check(centreLight == 0 && energy(pic) > 0, "partial XY scans draw captured positions without centre burn");
				}
				else check(energy(pic) == 0, "muted startup and COUNT/SLOW changes produce no light");
				connect(m, Scan::COUNT_INPUT, -1);
				m.params[Scan::SLOW_PARAM].setValue(7 - slow);
				r.run(32);
			}
		}
	}
	videoBusClear(40);
}

void retainedPhase() {
	for (float rate : {48000.f, 384000.f}) {
		const int slot = signalRingAllocate();
		const int count = rate == 48000.f ? 240 : 1050;
		const int slow = rate == 48000.f ? 2 : 128;
		const vclock::Clock clock(rate, count, slow);
		const int boundary = static_cast<int>(std::ceil(clock.samplesPerField()));
		const int pulse = boundary - 701;
		BeamCapture capture;
		SignalWindow scratch;
		signalRingSetSampleRate(slot, rate);
		float before = 0;
		for (int i = 0; i <= boundary + 100; ++i) {
			const float values[] = {0.f, 0.f, std::max(0.f, 1.f - std::abs(i - pulse) / 16.f), 0.f};
			signalRingPushAt(slot, values, i);
			if (i % 4096 == 0 || i == boundary - 10 || i == boundary + 100) {
				const auto* field = capture.read(slot, count, slow, false, scratch);
				if (i == boundary - 10) before = field->valueAtScanTime(kScanProcessorBlank, pulse / rate);
				if (i == boundary + 100) {
					const float after = field->valueAtScanTime(kScanProcessorBlank, pulse / rate);
					check(before > 0.5f && before == after, "a retained pulse stays in phase across fractional fields and at a stride");
				}
			}
		}
		signalRingRelease(slot);
	}
}

void traceProfiles() {
	scan_surface::Params p;
	p.sweep = scan_surface::Rings;
	p.trace = true;
	p.smooth = 1.f;
	p.detail = 0.7f;
	scan_surface::Profile ring;
	for (int i = 0; i <= 640; ++i)
		ring.values.push_back(0.5f + 0.5f * std::sin(scan_surface::tau * i / 640));
	auto wrap = ring;
	ring.shape(p);
	check(near(ring.values.front(), 0.5f) && ring.values.front() == ring.values.back(),
		"TRACE rings filter across the seam");
	p.trace = false;
	wrap.shape(p);
	check(wrap.values.front() > wrap.values.back() + 0.1f, "WRAP keeps independent open endpoints");

	p.trace = true;
	p.sweep = scan_surface::Spiral;
	const int turn = 128;
	const int halo = scan_surface::Profile::smoothRadius(p, turn + 1);
	scan_surface::Profile earlier, later;
	for (int i = 0; i <= turn + halo; ++i) earlier.values.push_back(i < turn ? 0.2f : 0.8f);
	for (int i = turn - halo; i <= 2 * turn; ++i) later.values.push_back(i < turn ? 0.2f : 0.8f);
	earlier.shape(p, 0, halo);
	later.shape(p, halo, 0);
	check(near(earlier.values[turn], later.values[halo]), "TRACE spiral turn endpoints share the same filtering neighborhood");
}

void routingAndSlotRetry() {
	{
		Rig r;
		VideoGraphRenderer renderer;
		if (r.scan.videoBus.id() == 1) {
			r.run();
			check(!videoBusIsActive(1), "open BUS IN resolving to self stays empty");
		}
		connect(r.scan, Scan::VIDEO_BUS_INPUT, r.scan.videoBus.voltage());
		r.run();
		renderer.renderBus(r.scan.videoBus.id(), W, H);
		check(renderer.hasCycle(), "an explicit self BUS IN reaches cycle detection");
	}
	VideoBusOwner live;
	videoBusPublishRamps(live.id(), RampsParams {});
	auto patch = [](rack::engine::Input& port, float v) {
		port.channels = 1;
		port.setVoltage(v);
	};
	for (bool scanAfterDelay : {false, true}) {
		for (int order = 0; order < 6; ++order) {
			Rig r;
			auto& scan = r.scan;
			FrameDelay delay;
			BusMixer mix;
			patch(mix.inputs[BusMixer::BUS_A_INPUT], scanAfterDelay ? scan.videoBus.voltage() : delay.videoBus.voltage());
			patch(mix.inputs[BusMixer::BUS_B_INPUT], live.voltage());
			mix.params[BusMixer::MIX_PARAM].setValue(1);
			connect(scan, Scan::VIDEO_BUS_INPUT, scanAfterDelay ? delay.videoBus.voltage() : mix.videoBus.voltage());
			patch(delay.inputs[0], scanAfterDelay ? mix.videoBus.voltage() : scan.videoBus.voltage());
			rack::engine::Module* modules[] = {&mix, &scan, &delay};
			for (int i = 0; i < 32; ++i) {
				for (int k = 0; k < 3; ++k) modules[(order % 3 + k * (order < 3 ? 1 : 2)) % 3]->process(r.args);
				++r.args.frame;
			}
			VideoGraphRenderer renderer;
			const Bytes expected = renderer.renderBus(live.id(), W, H);
			const Bytes output = renderer.renderBus(mix.videoBus.id(), W, H);
			check(videoBusIsActive(scan.videoBus.id()) && videoBusIsActive(delay.videoBus.id())
				&& !output.empty() && output == expected, "a live B starts either Scan and Frame Delay order");
		}
	}
	{
		Rig r;
		BusMixer mix;
		connect(r.scan, Scan::VIDEO_BUS_INPUT, mix.videoBus.voltage());
		patch(mix.inputs[BusMixer::BUS_A_INPUT], r.scan.videoBus.voltage());
		patch(mix.inputs[BusMixer::BUS_B_INPUT], live.voltage());
		for (int i = 0; i < 16; ++i) {
			r.run(1);
			mix.process(r.args);
		}
		check(!videoBusIsActive(r.scan.videoBus.id()) && !videoBusIsActive(mix.videoBus.id()),
			"the delayed-return hint cannot start a Scan-only loop");
	}
	std::vector<int> claimed;
	while (const int id = signalRingAllocate()) claimed.push_back(id);
	Rig r;
	check(r.scan.signalSlotId == 0, "constructor observes signal-ring exhaustion");
	signalRingRelease(claimed.back());
	claimed.pop_back();
	r.scan.params[Scan::DCU_MODE_PARAM].setValue(scan_dcu::Single);
	connect(r.scan, Scan::VIDEO_BUS_INPUT, live.voltage());
	r.run(48000);
	check(r.scan.signalSlotId > 0, "audio thread retries allocation after a second");
	VideoGraphRenderer renderer;
	renderer.renderBus(r.scan.videoBus.id(), W, H);
	r.run(2400);
	SignalWindow capture;
	check(r.scan.scanProc.dcu.capture && signalRingReadField(r.scan.signalSlotId, capture, 128, true),
		"render side prepares auxiliary capture after slot retry");
	for (int id : claimed) signalRingRelease(id);
}

double rowCentre(const Bytes& f, int row) {
	double weighted = 0.0;
	double sum = 0.0;
	for (int x = 0; x < W; ++x) {
		const float value = f[(row * W + x) * 4];
		weighted += (x + 0.5) * value;
		sum += value;
	}
	return weighted / std::max(sum, 1.0);
}

void dcu() {
	using namespace scan_dcu;
	Rig r;
	ScanSync sync;
	auto& m = r.scan;
	const auto set = [&](int id, float value) { m.params[id].setValue(value); };
	const int src = videoExternalFrameAllocate();
	VideoBusOwner source;
	Bytes stripe(W * H * 4, 0);
	for (int y = 0; y < H; ++y) {
		for (int x = 0; x < W; ++x) {
			stripe[(y * W + x) * 4 + 3] = 255;
			if (x >= 54 && x <= 61)
				std::fill_n(stripe.data() + (y * W + x) * 4, 3, 255);
		}
	}
	videoExternalFramePublish(src, stripe.data(), W, H, 0.0);
	videoBusPublishExternalFrame(source.id(), src);
	connect(m, Scan::VIDEO_BUS_INPUT, source.voltage());
	set(Scan::LUMA_GAIN_PARAM, 0.f);
	set(Scan::COUNT_PARAM, 240);
	set(Scan::PERSIST_PARAM, 0.f);
	set(Scan::GLOW_PARAM, 0.f);
	set(Scan::DCU_RESCAN_PARAM, 1.f);
	set(Scan::DCU_MODE_PARAM, Single);
	set(Scan::H_WIDTH_PARAM, 0.5f);
	set(Scan::H_WIDTH_CV_PARAM, 0.125f);
	sync.params[ScanSync::LINES_PARAM].setValue(240.f);
	VideoGraphRenderer renderer;
	const auto read = [&] { return Bytes(renderer.renderBus(m.videoBus.id(), W, H)); };
	for (int step : {0, 3}) {
		set(Scan::SLOW_PARAM, step);
		sync.params[ScanSync::SLOW_PARAM].setValue(step);
		const vclock::Clock clock(r.args.sampleRate, 240, 1 << step);
		const int samples = static_cast<int>(std::ceil(clock.samplesPerField()));
		for (int i = 0; i < 3 * samples; ++i) {
			sync.process(r.args);
			connect(m, Scan::H_WIDTH_INPUT, sync.outputs[ScanSync::DOWN_OUTPUT].getVoltage());
			r.run(1);
			if (step && i % 512 == 0) read();
		}
		const auto tapered = read();
		check(std::abs(rowCentre(tapered, 18) - 36.4) < 1.5
			&& std::abs(rowCentre(tapered, 72) - 58.2) < 1.5
			&& std::abs(rowCentre(tapered, 126) - 79.9) < 1.5,
			"Scan Sync DOWN modulates WIDTH within complete and rolling captures");
		check(energy(tapered, 0) == energy(tapered, 1) && energy(tapered, 1) == energy(tapered, 2),
			"white luma rescan has equal RGB channels");
	}
	set(Scan::SLOW_PARAM, 0.f);
	set(Scan::COUNT_PARAM, 24);
	set(Scan::H_WIDTH_PARAM, 1.f);
	m.inputs[Scan::H_WIDTH_INPUT].channels = 0;
	set(Scan::DCU_MODE_PARAM, Split);
	set(Scan::DCU_SPLIT_PARAM, 0.35f);
	set(Scan::DCU_B_WIDTH_PARAM, -1.f);
	set(Scan::DCU_B_CENTER_X_PARAM, 0.5f);
	r.run(2400);
	const auto split = read();
	check(std::abs(rowCentre(split, 21) - 58) < 1 && std::abs(rowCentre(split, 81) - 134) < 1,
		"top and bottom select independent widths and pivot about B centre");
	set(Scan::DCU_MODE_PARAM, Weave);
	r.run(2400);
	const auto weave = read();
	check(std::abs(rowCentre(weave, 3) - 58) < 1 && std::abs(rowCentre(weave, 9) - 134) < 1
		&& std::abs(rowCentre(weave, 15) - 58) < 1, "alternate original scan lines select A, B, A");
	set(Scan::ROTATE_PARAM, 1.f);
	r.run(2400);
	const auto turned = read();
	const auto light = [&](int x, int y) { return turned[(y * W + x) * 4]; };
	check(light(W - 1 - 4, 43) > 100 && light(W - 1 - 12, 100) > 100
		&& light(4, 43) < 20, "DCU ROTATE is a clockwise turn");
	set(Scan::ROTATE_PARAM, 0.f);
	set(Scan::DCU_MODE_PARAM, Single);
	set(Scan::DCU_A_CENTER_Y_PARAM, 0.5f);
	set(Scan::DCU_COMPENSATION_PARAM, 1.f);
	connect(m, Scan::V_HEIGHT_INPUT, -2.5f);
	r.run(2400);
	const auto collapsed = read();
	check(energy(collapsed) > 0 && std::abs(centre(collapsed, 1) - 72) < 1.f,
		"compensated signed height reaches a visible zero about its fixed pivot");

	set(Scan::DCU_MODE_PARAM, Weave);
	set(Scan::DCU_CUE_CV_PARAM, 1.f);
	set(Scan::DCU_CUE_INDEPENDENT_PARAM, 1.f);
	set(Scan::DCU_A_END_ZOOM_PARAM, -0.5f);
	set(Scan::DCU_B_END_LEVEL_PARAM, 1.f);
	connect(m, Scan::ANGLE_INPUT, 10.f);
	connect(m, Scan::V_HEIGHT_INPUT, -5.f);
	m.inputs[Scan::V_HEIGHT_INPUT].channels = 2;
	m.inputs[Scan::V_HEIGHT_INPUT].setVoltage(1.f, 1);
	r.run(2400);
	SignalWindow field;
	check(signalRingReadField(m.signalSlotId, field, 24, true)
		&& near(field.sampleAt(kSignalRingChannels + Height, 1), -1.f)
		&& near(field.sampleAt(kSignalRingChannels + Controls + Height, 1), 1.4f)
		&& near(field.sampleAt(kSignalRingChannels + Zoom, 1), 0.5f)
		&& near(field.sampleAt(kSignalRingChannels + Controls + Intensity, 1), 1.6f),
		"poly height crosses zero independently and the common cue uses independent endpoints");

	set(Scan::DCU_INVERT_BLANK_PARAM, 1.f);
	connect(m, Scan::BLANK_INPUT, 3.f);
	r.run(2400);
	check(energy(read()) == 0, "historical blank closes at 3 V");
	connect(m, Scan::BLANK_INPUT, 10.f);
	r.run(2400);
	const auto open = read();
	set(Scan::DCU_PEDESTAL_PARAM, 0.4f);
	r.run(2400);
	check(energy(read()) > energy(open) && energy(open) > 0, "10 V unblanks and the rescan pedestal lifts black");
	check(m.outputs[Scan::VIDEO_BUS_OUTPUT].getVoltage() == m.outputs[Scan::VIDEO_BUS_2_OUTPUT].getVoltage(),
		"both output sockets carry one DCU beam field");

	Rig restored;
	auto* saved = m.paramsToJson();
	restored.scan.paramsFromJson(saved);
	json_decref(saved);
	check(restored.scan.params[Scan::DCU_MODE_PARAM].getValue() == Weave
		&& restored.scan.params[Scan::DCU_B_END_LEVEL_PARAM].getValue() == 1.f, "Rack stores DCU mode and endpoint parameters");
	auto* legacy = json_load_file("presets/ScanProcessor/00 Original Scan.vcvm", 0, nullptr);
	check(legacy != nullptr, "legacy panel preset is present");
	if (legacy) {
		restored.scan.paramsFromJson(json_object_get(legacy, "params"));
		json_decref(legacy);
	}
	check(restored.scan.params[Scan::DCU_MODE_PARAM].getValue() == Off
		&& restored.scan.params[Scan::DCU_B_END_LEVEL_PARAM].getValue() == 0.f, "legacy preset restores original behavior after DCU");
	videoExternalFrameRelease(src);
}

void visibility() {
	struct Point { float x, y; };
	scan_surface::Visibility z;
	z.resize(20, 16);
	z.clearRows(0, 16);
	const Point a[] = {{2, 2}, {18, 2}}, b[] = {{2, 14}, {18, 14}};
	const float d[] = {0.5f, 0.5f};
	for (int top : {0, 8}) z.strip(a, b, d, d, 3, 0, 1, top, top + 8);
	for (int y : {3, 7, 8, 13}) {
		check(z.occluded(9, y, 0.f, 0, 8, false) && !z.occluded(9, y, 0.7f, 0, 8, false),
			"depth across the band boundary hides only points behind it");
		check(!z.occluded(9, y, 0.f, 3, 8, false) && !z.occluded(9, y, 0.f, 4, 8, false),
			"a line does not occlude itself");
	}
	check(!z.occluded(1, 1, 0.f, 0, 8, false), "points outside the mesh are visible");
	z.clearRows(0, 16);
	z.strip(a, b, d, d, 7, 0, 1, 0, 16);
	check(!z.occluded(9, 7, 0.f, 0, 8, true) && z.occluded(9, 7, 0.f, 0, 8, false),
		"the first ray is adjacent to the last ray");
}

void pictures() {
	Rig r;
	auto& m = r.scan;
	const int bus = m.videoBus.id();
	const int src = videoExternalFrameAllocate(), map = videoExternalFrameAllocate();
	Bytes red(W * H * 4, 0), lift(W * H * 4, 0);
	for (int i = 0; i < W * H; ++i) {
		red[4 * i] = red[4 * i + 3] = lift[4 * i + 3] = 255;
		if (i / W >= H / 2) std::fill_n(lift.data() + i * 4, 3, 255);
	}
	videoExternalFramePublish(src, red.data(), W, H, 0.0);
	videoExternalFramePublish(map, lift.data(), W, H, 0.0);
	videoBusPublishExternalFrame(40, src);
	videoBusPublishExternalFrame(41, map);
	connect(m, Scan::VIDEO_BUS_INPUT, 40.f);
	connect(m, Scan::LIFT_INPUT, 41.f);
	m.params[Scan::COLOR_PARAM].setValue(1.f);
	m.params[Scan::LUMA_GAIN_PARAM].setValue(0.33f);
	m.params[Scan::COUNT_PARAM].setValue(32.f);
	m.params[Scan::SPOT_PARAM].setValue(0.1f);
	m.params[Scan::GLOW_PARAM].setValue(0.f);
	m.params[Scan::INTENSITY_PARAM].setValue(0.2f);
	m.params[Scan::PERSIST_PARAM].setValue(0.f);
	VideoGraphRenderer renderer;
	auto render = [&](int n = 32) -> Bytes {
		r.run(n);
		return renderer.renderBus(bus, W, H);
	};
	const auto clear = render(1000);
	check(m.outputs[0].getVoltage() == bus && m.outputs[1].getVoltage() == bus, "both outputs repeat the video token");
	check(energy(clear) > 0 && !energy(clear, 1) && !energy(clear, 2) && renderer.busRenderCount(41) == 1,
		"the white lift changes only the height of the red picture");
	m.params[Scan::VISIBILITY_PARAM].setValue(scan_surface::Hidden);
	const auto hidden = render();
	m.params[Scan::VISIBILITY_PARAM].setValue(scan_surface::Partial);
	m.params[Scan::TRANSMIT_PARAM].setValue(0.f);
	check(render() == hidden, "VEIL at zero is HIDE");
	m.params[Scan::TRANSMIT_PARAM].setValue(0.38f);
	const auto veil = render();
	check(energy(hidden) > 0 && energy(hidden) < energy(veil) && energy(veil) < energy(clear),
		"PASS returns hidden light progressively");
	m.params[Scan::TRANSMIT_PARAM].setValue(1.f);
	check(render() == clear, "VEIL at one is CLEAR");
	m.params[Scan::SURFACE_PARAM].setValue(1.f);
	m.params[Scan::YAW_PARAM].setValue(-0.1f);
	const auto turned = render();
	check(turned != clear && energy(turned) > 0 && !energy(turned, 1), "3D changes geometry and retains the source colour");
	m.params[Scan::VISIBILITY_PARAM].setValue(scan_surface::Hidden);
	const auto solid = render();
	check(energy(solid) < energy(turned) && energy(solid) > 0, "occlusion acts on the projected surface");
	m.params[Scan::DEPTH_PARAM].setValue(0.f);
	const auto flat = render();
	m.inputs[Scan::LIFT_INPUT].channels = 0;
	check(render() == flat && renderer.busRenderCount(41) == 0, "depth zero removes the effect of a height map");
	m.params[Scan::VISIBILITY_PARAM].setValue(scan_surface::Clear);
	m.params[Scan::SURFACE_PARAM].setValue(0.f);
	m.params[Scan::SWEEP_PARAM].setValue(scan_surface::XY);
	m.params[Scan::LUMA_GAIN_PARAM].setValue(0.f);
	connect(m, Scan::DEFLECT_X_INPUT, 2.5f);
	connect(m, Scan::DEFLECT_Y_INPUT, -2.5f);
	const auto dot = render(1200);
	check(energy(dot) > 0 && std::abs(centre(dot, 0) - W * 0.75) < 1 && std::abs(centre(dot, 1) - H * 0.25) < 1,
		"two constant voltages address a point without an underlying raster");
	m.inputs[Scan::DEFLECT_Y_INPUT].channels = 0;
	const auto line = render(1200);
	check(std::abs(centre(line, 0) - W * 0.75) < 1 && std::abs(centre(line, 1) - H * 0.5) < 1,
		"an open Y restores the sweep down the screen");
	connect(m, Scan::Z_INPUT, -5.f);
	check(energy(render(1200)) == 0, "Z at minus five volts switches the beam off in XY");
	connect(m, Scan::Z_INPUT, 5.f);
	connect(m, Scan::BLANK_INPUT, 1.1f);
	check(energy(render(1200)) == 0, "BLANK overrides positive Z");
	connect(m, Scan::BLANK_INPUT, 0.f);
	m.inputs[Scan::DEFLECT_X_INPUT].channels = 0;
	m.params[Scan::SWEEP_PARAM].setValue(scan_surface::Rings);
	m.params[Scan::SAMPLE_PARAM].setValue(1.f);
	m.params[Scan::SLOW_PARAM].setValue(5.f);
	m.params[Scan::TIMED_PARAM].setValue(1.f);
	const auto rings = render(6000);
	check(energy(rings) > 0 && !energy(rings, 1) && m.scanProc.slow == 32, "the timed slow sweep still paints the source");
	RampsParams ramp;
	ramp.axisA = 0;
	ramp.freqA = 3.f;
	videoBusPublishRamps(42, ramp);
	connect(m, Scan::VIDEO_BUS_INPUT, 42.f);
	connect(m, Scan::LIFT_INPUT, 41.f);
	m.params[Scan::LUMA_GAIN_PARAM].setValue(0.24f);
	m.params[Scan::SLOW_PARAM].setValue(0.f);
	m.params[Scan::ROTATE_PARAM].setValue(1.f);
	for (bool precision : {true, false}) {
		renderer.setFullPrecision(precision);
		for (int sweep : {scan_surface::Rays, scan_surface::Rings, scan_surface::Spiral}) {
			m.params[Scan::SWEEP_PARAM].setValue(sweep);
			m.params[Scan::SAMPLE_PARAM].setValue(0.f);
			const auto wrap = render(800);
			m.params[Scan::SAMPLE_PARAM].setValue(1.f);
			const auto trace = render(800);
			check(trace != wrap && energy(trace) > 0 && energy(wrap) > 0, "TRACE and WRAP give distinct lit pictures");
			check(trace == render(800), "a static trace repeats exactly");
		}
	}
	videoBusPublishColorLab(43, bus, ColorLabParams {});
	connect(m, Scan::LIFT_INPUT, 43.f);
	render();
	check(renderer.hasCycle(), "a loop through LIFT IN is still a cycle");
	connect(m, Scan::LIFT_INPUT, static_cast<float>(bus));
	render();
	check(!renderer.hasCycle() && m.scanProc.liftBusId == 0, "the module's own token in LIFT IN restores the normal");
	for (int i : {40, 41, 42, 43}) videoBusClear(i);
	videoExternalFrameRelease(src);
	videoExternalFrameRelease(map);
}
} // namespace

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	controls();
	geometry();
	panel();
	alternating();
	longFields();
	captureCoverage();
	retainedPhase();
	traceProfiles();
	routingAndSlotRetry();
	dcu();
	visibility();
	pictures();
	std::printf("scan_processor_module_test: %d checks, %d failures\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
