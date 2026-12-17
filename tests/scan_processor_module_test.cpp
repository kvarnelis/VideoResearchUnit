// Real Rack controls, signal rings, projection and visibility. No live Rack window required.
#include "../src/ScanProcessor.cpp"
#include "../src/ScanSync.cpp"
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
	static_assert(Scan::COUNT_PARAM == 12 && Scan::H_WIDTH_CV_PARAM == 40 && Scan::PARAMS_LEN == 62);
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
	check(std::all_of(std::begin(knobs), std::end(knobs), once), "one knob for each stored parameter");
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
	visibility();
	pictures();
	std::printf("scan_processor_module_test: %d checks, %d failures\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
