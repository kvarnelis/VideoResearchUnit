// Exercise the actual Yoke and beam renderer, including routing through the video graph.
#include "../src/DeflectionYoke.cpp"
#include "video_graph_renderer.hpp"

#include <cmath>
#include <cstdio>
#include <vector>

Plugin* pluginInstance = nullptr;

namespace {
using Yoke = DeflectionYoke;
using Args = rack::engine::Module::ProcessArgs;
using Bytes = std::vector<unsigned char>;
int checks = 0, failures = 0;

void check(bool ok, const char* message) {
	++checks;
	if (!ok) {
		++failures;
		std::fprintf(stderr, "FAIL: %s\n", message);
	}
}

void run(Yoke& y, int first, int end, float rate = 48000.f) {
	Args args {};
	args.sampleRate = rate;
	args.sampleTime = 1.f / rate;
	for (int f = first; f < end; ++f) {
		args.frame = f;
		y.process(args);
	}
}

void connect(Yoke& y, int input, float volts) {
	y.inputs[input].channels = 1;
	y.inputs[input].setVoltage(volts);
}

void clocks() {
	static_assert(Yoke::S_PHASE_PARAM == 27 && Yoke::FLIP_V_INPUT == 28 && Yoke::VIDEO_BUS_OUTPUT == 0);
	static_assert(Yoke::PARAMS_LEN == 60 && Yoke::INPUTS_LEN == 39);
	for (float rate : {44100.f, 48000.f, 96000.f}) {
		for (int lines : {120, 240, 525}) {
			Yoke y;
			check(!y.wobble.drive.detailed(), "the unpatched Yoke starts with the original drive");
			y.params[Yoke::H_REF_PARAM].setValue(yoke_drive::Field);
			y.params[Yoke::H_RATIO_PARAM].setValue(2.f);
			y.params[Yoke::V_REF_PARAM].setValue(yoke_drive::Line);
			y.params[Yoke::V_RATIO_PARAM].setValue(7.f);
			y.params[Yoke::Z_REF_PARAM].setValue(yoke_drive::Field);
			y.params[Yoke::Z_RATIO_PARAM].setValue(-3.f);
			y.params[Yoke::ZOOM_PARAM].setValue(0.25f);
			y.params[Yoke::X_BEND_PARAM].setValue(1.f);
			y.params[Yoke::Y_BEND_PARAM].setValue(1.f);
			y.params[Yoke::DEPTH_PARAM].setValue(1.f);
			y.params[Yoke::RESPONSE_PARAM].setValue(0.f);
			y.params[Yoke::LINES_PARAM].setValue(lines);
			const vclock::Clock clock(rate, lines);
			const int stop = static_cast<int>(2 * clock.samplesPerField()) + 10;
			run(y, 0, stop, rate);
			SignalWindow w;
			const bool have = signalRingReadField(y.signalSlotId, w, lines, true);
			check(have && w.field == 1 && w.channels == kYokeSignalChannels, "one stamp covers the original samples and the drive bank");
			if (!have) continue;
			yoke_drive::Tables t;
			yoke_drive::build(t, w, lines, 1, y.wobble.drive);
			const int n = yoke_drive::kSteps;
			check(std::abs(t[0][n * 19] - 0.5 * std::sin(6.0 * M_PI * 19 / (lines + 22.5))) < 1e-5,
				"field x3 follows line count and blanking at every sample rate");
			check(std::abs(t[1][0] - 0.5f) < 1e-5 && std::abs(t[1][n / 16] + 0.5f) < 1e-5 &&
				std::abs(t[1][(lines - 1) * n] - 0.5f) < 1e-5,
				"line x8 stays exact above the audio Nyquist frequency and on the final sweep");
			check(std::abs(t[2][0] - 0.5f) < 1e-5, "zoom at /4 starts the second field one quarter turn on");
			run(y, stop, 2 * stop, rate);
			signalRingReadField(y.signalSlotId, w, lines, true);
			yoke_drive::Tables next;
			yoke_drive::build(next, w, lines, 1, y.wobble.drive);
			check(next[0] == t[0] && next[1] == t[1] && next[2] != t[2], "whole ratios repeat and divided rates continue through successive fields");
		}
	}
	Yoke y;
	y.params[Yoke::H_REF_PARAM].setValue(yoke_drive::Field);
	y.params[Yoke::H_DRIFT_PARAM].setValue(1.f);
	y.params[Yoke::RESPONSE_PARAM].setValue(0.f);
	connect(y, Yoke::Y_BEND_INPUT, -2.5f);
	connect(y, Yoke::RESET_INPUT, 0.f);
	y.params[Yoke::Y_BEND_PARAM].setValue(1.f);
	run(y, 0, 12000);
	SignalWindow w;
	check(signalRingReadField(y.signalSlotId, w, 240, true), "detuned drive captured");
	yoke_drive::Tables t;
	yoke_drive::build(t, w, 240, 1, y.wobble.drive);
	check(t[0][0] > 0.18f, "one Hz drift advances a quarter turn in a quarter second");
	check(std::abs(t[1][98] + 0.125f) < 1e-6f, "a cable replaces the internal drive while preserving amount and depth");
	connect(y, Yoke::RESET_INPUT, 10.f);
	run(y, 12000, 12001);
	check(std::abs(std::remainder(y.motion[0].offset + 12000.0 / y.scanClock.samplesPerField(), 1.0)) < 1e-6,
		"RESET restarts the oscillator without resetting the shared clock");
}

void response() {
	yoke_drive::Params p;
	p.response = 0.f;
	yoke_drive::Winding w;
	check(yoke_drive::Response(p, 48000).process(w, 0.55f) == 0.55f, "filter bypass is exact");
	p.hysteresis = 0.5f;
	const yoke_drive::Response memory(p, 48000);
	const float held = memory.process(w, 0.7f);
	check(held < 0.7f && held == memory.process(w, 0.65f), "hysteresis holds small reversals");
	p.hysteresis = 0.f;
	p.saturation = 0.7f;
	p.asymmetry = 0.8f;
	const yoke_drive::Response shaped(p, 48000);
	check(shaped.process(w, 0.4f) > -shaped.process(w, -0.4f) && shaped.process(w, 1.7f) < 1.01f,
		"saturation bounds the drive and asymmetry changes its polarity response");
	p.response = p.resonance = 1.f;
	bool finite = true;
	for (float freq : {10.f, 600.f, 8000.f, 44100.f}) {
		p.cutoff = freq;
		yoke_drive::Response filter(p, 31468);
		for (int j = 0; j < 40000; ++j) {
			const float v = filter.process(w, j % 7 < 3 ? 2.f : -2.f);
			finite &= std::isfinite(v) && std::abs(v) <= 4.f;
		}
	}
	check(finite, "the high-Q winding remains bounded at the slowest scan");
	beam_response::Params beam;
	beam.timed = true;
	beam.decay[0] = 0.25f;
	beam.decay[2] = 4.f;
	double last = 0.0;
	const beam_response::Exposure whole(beam, 0.7f, 1.0 / 30, last);
	last = 0.0;
	const beam_response::Exposure half(beam, 0.7f, 1.0 / 60, last);
	for (int c = 0; c < 3; ++c) {
		check(std::abs(whole.keep[c] - half.keep[c] * half.keep[c]) < 1e-5 &&
			std::abs(whole.add[c] - half.add[c] * (1.f + half.keep[c])) < 1e-5,
			"one exposure at 30 Hz matches two at 60 Hz");
	}
	check(whole.keep[0] < whole.keep[1] && whole.keep[1] < whole.keep[2], "decay times are independent");
	const beam_response::Exposure again(beam, 0.7f, last, last);
	check(again.keep[1] == 1.f && again.add[1] == 0.f, "repainting the same audio instant adds no light");
}

void slowScan() {
	for (int factor : {2, 8, 128}) {
		BeamCapture history;
		SignalWindow chunk;
		const int id = signalRingAllocate();
		signalRingSetSampleRate(id, 48000);
		const vclock::Clock clock(48000, 240, factor);
		const int end = static_cast<int>(clock.samplesPerField() * 1.5);
		const SignalWindow* field = nullptr;
		for (int f = 0; f < end; ++f) {
			const float values[kSignalRingChannels] = {f < clock.samplesPerField() ? 1.f : 2.f};
			signalRingPushAt(id, values, f);
			if (f % 701 == 0 || f == end - 1) field = history.read(id, 240, factor, false, chunk);
		}
		check(field && field->field == 1 && field->sampleAt(0, 0.25 * field->length) == 2.f &&
			field->sampleAt(0, 0.75 * field->length) == 1.f, "a slow scan replaces the previous field from the top");
		check(field && history.read(id, 240, factor, false, chunk) == field, "the slow field holds with no new audio");
		signalRingRelease(id);
	}
}

constexpr int W = 160, H = 120;
double centroid(const Bytes& frame, int axis, int channel = 0) {
	double sum = 0.0, weighted = 0.0;
	for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
		const float v = frame[(y * W + x) * 4 + channel];
		sum += v;
		weighted += (axis ? y : x) * v;
	}
	return sum > 0.0 ? weighted / sum : -1.0;
}

void routing() {
	Yoke y;
	y.params[Yoke::DEPTH_PARAM].setValue(0.f);
	y.params[Yoke::LINES_PARAM].setValue(H);
	y.params[Yoke::GLOW_PARAM].setValue(0.f);
	y.params[Yoke::PERSIST_PARAM].setValue(0.f);
	const int src = videoExternalFrameAllocate(), map = videoExternalFrameAllocate();
	Bytes dot(W * H * 4, 0), white(W * H * 4, 255);
	for (int j = H / 2 - 3; j < H / 2 + 3; ++j)
		for (int i = W / 2 - 3; i < W / 2 + 3; ++i)
			std::fill_n(dot.begin() + 4 * (j * W + i), 4, 255);
	videoExternalFramePublish(src, dot.data(), W, H, 0.0);
	videoExternalFramePublish(map, white.data(), W, H, 0.0);
	videoBusPublishExternalFrame(40, src);
	videoBusPublishExternalFrame(41, map);
	connect(y, Yoke::VIDEO_BUS_INPUT, 40.f);
	connect(y, Yoke::X_MOD_INPUT, 41.f);
	connect(y, Yoke::Y_MOD_INPUT, 41.f);
	run(y, 0, 1000);
	VideoGraphRenderer r;
	const int bus = y.videoBus.id();
	const Bytes centre = r.renderBus(bus, W, H);
	check(r.busRenderCount(41) == 0 && centroid(centre, 0) >= 0, "zero attenuverters do not render the map");
	y.params[Yoke::X_MOD_PARAM].setValue(0.25f);
	y.params[Yoke::Y_MOD_PARAM].setValue(-0.25f);
	run(y, 1000, 2000);
	const Bytes bent = r.renderBus(bus, W, H);
	check(r.busRenderCount(41) == 1 && std::abs(centroid(bent, 0) - centroid(centre, 0) - 20.0) < 0.1 &&
		std::abs(centroid(bent, 1) - centroid(centre, 1) + 15.0) < 0.1,
		"one map feeds opposite signed X and Y offsets and renders once");
	y.params[Yoke::R_SHIFT_PARAM].setValue(0.025f);
	run(y, 2000, 3000);
	const Bytes shifted = r.renderBus(bus, W, H);
	check(std::abs(centroid(shifted, 0, 0) - centroid(shifted, 0, 1) - 4.f) < 0.1, "independent red convergence");
	connect(y, Yoke::Z_INPUT, -5.f);
	run(y, 3000, 4100);
	check(centroid(r.renderBus(bus, W, H), 0) < 0, "Z at -5 V extinguishes the beam");
	connect(y, Yoke::Z_INPUT, 5.f);
	y.params[Yoke::RETRACE_PARAM].setValue(1.f);
	connect(y, Yoke::BLANK_INPUT, 5.f);
	run(y, 4100, 5200);
	check(centroid(r.renderBus(bus, W, H), 0) < 0, "blank overrides bright Z and visible retrace");
	connect(y, Yoke::BLANK_INPUT, 0.f);
	run(y, 5200, 6300);
	const Bytes retraced = r.renderBus(bus, W, H);
	check(retraced[(50 * W + 40) * 4] != 0, "visible retrace lights the return path");
	videoBusPublishColorLab(42, bus, ColorLabParams {});
	connect(y, Yoke::Y_MOD_INPUT, 42.f);
	run(y, 6300, 7400);
	r.renderBus(bus, W, H);
	check(r.hasCycle(), "an unbroken loop through Y MOD is a cycle");
	y.params[Yoke::Y_MOD_PARAM].setValue(0.f);
	run(y, 7400, 8500);
	r.renderBus(bus, W, H);
	check(!r.hasCycle(), "zero Y amount disconnects the loop");
	for (int id : {40, 41, 42}) videoBusClear(id);
	videoExternalFrameRelease(src);
	videoExternalFrameRelease(map);
}
} // namespace

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	clocks();
	response();
	slowScan();
	routing();
	std::printf("deflection_drive_test: %d checks, %d failures\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
