// Exercise the actual Yoke and beam renderer, including routing through the video graph.
#include "../src/DeflectionYoke.cpp"
#include "video_graph_renderer.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <set>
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
	static_assert(Yoke::SPIN_PARAM == 60 && Yoke::PARAMS_LEN == 61);
	static_assert(Yoke::SPIN_INPUT == 39 && Yoke::ANGLE_INPUT == 40 && Yoke::INPUTS_LEN == 41);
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

void offsetsAndReset() {
	Yoke y;
	y.params[Yoke::RATE_PARAM].setValue(deflection_yoke::rateKnobFromHz(10.f));
	y.params[Yoke::H_DRIFT_PARAM].setValue(2.f);
	connect(y, Yoke::RATE_INPUT, 1.f);
	run(y, 0, 100);
	check(std::abs(y.xPhase * 480.f - 22.f) < 1e-4, "FREE adds drift after 1 V/oct pitch");
	y.params[Yoke::H_REF_PARAM].setValue(yoke_drive::Field);
	y.inputs[Yoke::RATE_INPUT].channels = 0;
	run(y, 100, 12000);
	const double savedOffset = y.motion[0].offset;
	const double savedPhase = y.xPhase;
	json_t* patch = y.dataToJson();
	Yoke restored;
	restored.params[Yoke::H_REF_PARAM].setValue(yoke_drive::Field);
	restored.dataFromJson(patch);
	json_decref(patch);
	run(restored, 12000, 12001);
	check(std::abs(restored.motion[0].offset - savedOffset) < 1e-6 && restored.xPhase > savedPhase,
		"patch JSON preserves the locked offset and free phase");
	const int bus = y.videoBus.id();
	json_t* preset = json_load_file("presets/DeflectionYoke/00 Neutral.vcvm", 0, nullptr);
	check(preset != nullptr, "factory Neutral preset is available");
	if (preset) {
		y.dataFromJson(json_object_get(preset, "data"));
		json_decref(preset);
		check(y.motion[0].offset == 0.0 && y.videoBus.id() == bus, "factory Neutral clears locked offset and preserves the output bus");
	}
	connect(y, Yoke::RESET_INPUT, 10.f);
	run(y, 12000, 12001);
	y.inputs[Yoke::RESET_INPUT].channels = 0;
	run(y, 12001, 12500);
	connect(y, Yoke::RESET_INPUT, 10.f);
	run(y, 12500, 12501);
	check(std::abs(std::remainder(y.motion[0].offset + 12500.0 / y.scanClock.samplesPerField(), 1.0)) < 1e-6,
		"unplugging RESET rearms it for the next high cable");
}

void spinClock() {
	constexpr float rate = 48000.f;
	const vclock::Clock clock(rate, 240);
	const int samples = static_cast<int>(std::ceil(12 * clock.samplesPerField()));
	for (int slow : {1, 4}) {
		Yoke y;
		y.params[Yoke::SPIN_PARAM].setValue(0.25f);
		connect(y, Yoke::SPIN_INPUT, 1.25f);
		y.params[Yoke::SLOW_PARAM].setValue(slow == 4 ? 2.f : 0.f);
		y.params[Yoke::FINE_PARAM].setValue(1.f);
		y.params[Yoke::DETAIL_PARAM].setValue(1.f);
		y.params[Yoke::H_REF_PARAM].setValue(yoke_drive::Line);
		run(y, 0, samples, rate);
		const double expected = rotatorSpinRate(0.5f) * samples / (rate * slow);
		check(std::abs(y.spinPhase - expected) < 1e-7, "spin follows elapsed video fields and SLOW, independent of FINE, REF and HI RES");
	}

	Yoke y;
	y.getParamQuantity(Yoke::SPIN_PARAM)->setDisplayValue(-0.5f);
	check(y.params[Yoke::SPIN_PARAM].getValue() == -0.5f &&
		y.getParamQuantity(Yoke::SPIN_PARAM)->getDisplayValue() == -0.5f,
		"SPIN uses the Rotator's signed turns-per-second quantity");
	run(y, 0, samples);
	const double before = y.spinPhase;
	check(before > 0.8 && before < 1.0, "negative spin accumulates in the clockwise direction");
	json_t* params = y.paramsToJson();
	json_t* data = y.dataToJson();
	Yoke restored;
	restored.paramsFromJson(params);
	restored.dataFromJson(data);
	json_decref(params);
	json_decref(data);
	check(restored.params[Yoke::SPIN_PARAM].getValue() == -0.5f && restored.spinPhase == before,
		"the SPIN knob and accumulated phase round trip through Rack JSON");
	const float notFinite[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
		-std::numeric_limits<float>::infinity()};
	int first = samples;
	for (float v : notFinite) {
		connect(restored, Yoke::SPIN_INPUT, v);
		connect(restored, Yoke::ANGLE_INPUT, v);
		y.refreshNow = restored.refreshNow = true;
		run(y, first, first + 1);
		run(restored, first, first + 1);
		check(restored.spinPhase == y.spinPhase && restored.wobble.spinAngle == y.wobble.spinAngle,
			"non-finite SPIN and ANGLE voltage read as unpatched");
		++first;
	}

	Args bypass {};
	bypass.sampleRate = rate;
	bypass.sampleTime = 1.f / rate;
	bypass.frame = first + samples;
	y.processBypass(bypass);
	y.onUnBypass({});
	check(y.spinPhase == restored.spinPhase, "bypass leaves spin phase at its last value");
	y.onSampleRateChange({96000.f, 1.f / 96000.f});
	run(y, bypass.frame + 1, bypass.frame + 2, 96000.f);
	check(std::abs(y.spinPhase - restored.spinPhase + 0.5 / 96000.0) < 1e-9,
		"unbypass and sample-rate change advance by only one sample at the new rate");
	connect(y, Yoke::RESET_INPUT, 10.f);
	run(y, bypass.frame + 2, bypass.frame + 3, 96000.f);
	check(y.spinPhase == 0.0 && y.wobble.spinAngle == 0.f, "RESET zeros spin and publishes zero on the same sample");
	run(y, bypass.frame + 3, bypass.frame + 4, 96000.f);
	check(y.spinPhase != 0.0, "spin resumes after the RESET edge");
	y.onReset({});
	check(y.spinPhase == 0.0 && y.params[Yoke::SPIN_PARAM].getValue() == 0.f, "module Initialize zeros spin and restores the knob default");
}

void spinPicture() {
	constexpr int size = 240;
	const int imageSlot = videoExternalFrameAllocate();
	Bytes source(size * size * 4, 255);
	for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
		const size_t i = (y * size + x) * 4;
		source[i] = x < size / 3 ? 240 : 0;
		source[i + 1] = y >= size / 3 && y < 2 * size / 3 ? 180 : 0;
		source[i + 2] = x > y + 27 ? 220 : 0;
	}
	videoExternalFramePublish(imageSlot, source.data(), size, size, 0.0);
	videoBusPublishExternalFrame(40, imageSlot);
	Yoke y;
	y.params[Yoke::X_BEND_PARAM].setValue(0.f);
	y.params[Yoke::GLOW_PARAM].setValue(0.f);
	y.params[Yoke::PERSIST_PARAM].setValue(0.f);
	connect(y, Yoke::VIDEO_BUS_INPUT, 40.f);
	run(y, 0, 1680);
	VideoGraphRenderer renderer;
	const Bytes straight = renderer.renderBus(y.videoBus.id(), size, size);
	connect(y, Yoke::ANGLE_INPUT, 2.5f);
	run(y, 1680, 1712);
	const Bytes quarter = renderer.renderBus(y.videoBus.id(), size, size);

	RotatorParams rotation;
	rotation.angle = 0.25f;
	const int rotatorBus = 41;
	videoBusPublishRotator(rotatorBus, 40, rotation);
	const Bytes rotatedSource = renderer.renderBus(rotatorBus, size, size);
	bool match = straight.size() == source.size() && quarter.size() == source.size() && rotatedSource.size() == source.size();
	int distinct = 0;
	for (int y = 24; match && y < size - 24; y += 12) for (int x = 24; match && x < size - 24; x += 12) {
		if (std::abs(size - 1 - y - x - 27) <= 2 || std::abs(y - 2 * size / 3) <= 2 ||
			std::abs(x - size / 3) <= 2 || std::abs(x - 2 * size / 3) <= 2) continue;
		const size_t turned = (y * size + x) * 4;
		const size_t original = (x * size + size - 1 - y) * 4;
		for (int c = 0; c < 3; ++c) {
			match &= std::abs(quarter[turned + c] - straight[original + c]) <= 8;
			match &= (quarter[turned + c] > 16) == (rotatedSource[turned + c] > 16);
			distinct += std::abs(quarter[turned + c] - straight[turned + c]) > 16;
		}
	}
	check(match && distinct > 30, "ANGLE +2.5 V rotates a non-flat raster counterclockwise at matching interior pixels, within 8 levels");
	connect(y, Yoke::ANGLE_INPUT, 10.f);
	run(y, 1712, 1744);
	check(renderer.renderBus(y.videoBus.id(), size, size) == straight, "ANGLE wraps by a full turn and takes the exact stationary beam path");

	connect(y, Yoke::ANGLE_INPUT, 2.5f);
	run(y, 1744, 1776);
	DeflectionYokeParams cold = y.wobble;
	cold.signalSlotId = 0;
	videoBusPublishDeflectionYoke(y.videoBus.id(), 40, cold);
	check(renderer.renderBus(y.videoBus.id(), size, size) == rotatedSource, "the cold signal fallback also rotates with the Rotator's sign and centre");
	Bytes white(source.size(), 255);
	videoExternalFramePublish(imageSlot, white.data(), size, size, 0.0);
	constexpr int wide = 320;
	const auto drawEdge = [&](DeflectionYokeEdge edge) -> Bytes {
		DeflectionYokeParams params = y.wobble;
		params.edge = static_cast<int>(edge);
		videoBusPublishDeflectionYoke(y.videoBus.id(), 40, params);
		return renderer.renderBus(y.videoBus.id(), wide, size);
	};
	const auto black = drawEdge(DeflectionYokeEdge::Black);
	const auto clamp = drawEdge(DeflectionYokeEdge::Clamp);
	const auto wrap = drawEdge(DeflectionYokeEdge::Wrap);
	const size_t shoulder = (size / 2 * wide + 10) * 4;
	const size_t overlap = (10 * wide + wide / 2) * 4;
	check(black.size() > overlap && black.size() > shoulder && clamp.size() == black.size() &&
		wrap.size() == black.size() && black[shoulder] == 0 && clamp[shoulder] > 16 &&
		wrap[shoulder] == 0 && wrap[overlap] > black[overlap],
		"Clamp extends the turned raster, Black leaves the shoulder clear and Wrap tiles landed strokes");
	videoBusClear(rotatorBus);
	videoBusClear(40);
	videoExternalFrameRelease(imageSlot);
}

void steadyWindings() {
	for (bool cable : {false, true}) {
		Yoke y;
		y.params[Yoke::DETAIL_PARAM].setValue(1.f);
		y.params[Yoke::X_WAVE_PARAM].setValue(deflection_yoke::kWaveDc);
		y.params[Yoke::X_BEND_PARAM].setValue(1.f);
		y.params[Yoke::DEPTH_PARAM].setValue(1.f);
		y.params[Yoke::RESONANCE_PARAM].setValue(1.f);
		y.params[Yoke::COIL_PARAM].setValue(0.f);
		connect(y, Yoke::COIL_INPUT, -6.f);
		if (cable) connect(y, Yoke::X_BEND_INPUT, 5.f);
		run(y, 0, 3000);
		SignalWindow field;
		if (!signalRingReadField(y.signalSlotId, field, 240, true)) {
			check(false, "steady winding capture");
			continue;
		}
		yoke_drive::Tables t;
		yoke_drive::build(t, field, 240, 1, y.wobble.drive);
		check(std::all_of(t[0].begin(), t[0].end(), [](float x) { return std::abs(x - 0.5f) < 1e-6; }),
			"DC winding starts at equilibrium even at 10 Hz cutoff and full RING");
	}
}

void windingHistory() {
	Yoke y;
	y.params[Yoke::X_BEND_PARAM].setValue(1.f);
	y.params[Yoke::DEPTH_PARAM].setValue(1.f);
	y.params[Yoke::HYSTERESIS_PARAM].setValue(1.f);
	y.params[Yoke::RESPONSE_PARAM].setValue(0.f);
	connect(y, Yoke::X_BEND_INPUT, 5.f);
	const int boundary = static_cast<int>(std::ceil(vclock::Clock(48000, 240).samplesPerField()));
	run(y, 0, boundary - 3);
	connect(y, Yoke::X_BEND_INPUT, 0.5f);
	run(y, boundary - 3, 2 * boundary + 10);
	SignalWindow previous, current;
	const bool both = signalRingReadField(y.signalSlotId, current, 240, true) &&
		signalRingReadField(y.signalSlotId, previous, 240, true, current.field - 1);
	check(both, "hysteresis can use the actual prior field");
	if (!both) return;
	yoke_drive::Tables first, repeat;
	yoke_drive::build(first, current, 240, 1, y.wobble.drive, &previous);
	yoke_drive::build(repeat, current, 240, 1, y.wobble.drive, &previous);
	check(std::abs(first[0][0] - 0.2f) < 1e-6 && first == repeat,
		"hysteresis retains the previous reversal at TOP and repeats deterministically");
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

void retainedDrive() {
	Yoke y;
	y.params[Yoke::H_REF_PARAM].setValue(yoke_drive::Field);
	y.params[Yoke::H_RATIO_PARAM].setValue(-1.f);
	y.params[Yoke::SLOW_PARAM].setValue(7.f);
	y.params[Yoke::X_BEND_PARAM].setValue(1.f);
	y.params[Yoke::DEPTH_PARAM].setValue(1.f);
	y.params[Yoke::RESPONSE_PARAM].setValue(0.f);
	const double spf = vclock::Clock(48000, 240, 128).samplesPerField();
	BeamCapture capture;
	SignalWindow chunk;
	int frame = 0;
	auto advance = [&](double fieldTime) {
		const SignalWindow* field = nullptr;
		const int target = static_cast<int>(fieldTime * spf);
		while (frame < target) {
			const int end = std::min(frame + 1024, target);
			run(y, frame, end);
			frame = end;
			field = capture.read(y.signalSlotId, 240, 128, true, chunk);
		}
		return field;
	};
	const auto* field = advance(0.97);
	check(field != nullptr, "initial slow drive capture");
	if (!field) return;
	yoke_drive::Tables t;
	yoke_drive::build(t, *field, 240, 128, y.wobble.drive);
	const int lower = 180 * yoke_drive::kSteps;
	const float old = t[0][lower];
	connect(y, Yoke::X_BEND_INPUT, -5.f);
	y.params[Yoke::H_REF_PARAM].setValue(yoke_drive::Free);
	field = advance(1.15);
	check(field != nullptr, "new slow drive capture");
	if (!field) return;
	yoke_drive::build(t, *field, 240, 128, y.wobble.drive);
	check(t[0][10 * yoke_drive::kSteps] == -0.5f && t[0][lower] == old && old > 0.4f,
		"a newly patched coil changes swept lines only, retaining divided carrier phase below");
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
void edgeModes() {
	const int slot = videoExternalFrameAllocate();
	Bytes white(W * H * 4, 255);
	videoExternalFramePublish(slot, white.data(), W, H, 0.0);
	videoBusPublishExternalFrame(40, slot);
	Yoke y;
	connect(y, Yoke::VIDEO_BUS_INPUT, 40.f);
	y.params[Yoke::X_BEND_PARAM].setValue(0.f);
	y.params[Yoke::DEPTH_PARAM].setValue(1.f);
	y.params[Yoke::LINES_PARAM].setValue(H);
	y.params[Yoke::EDGE_PARAM].setValue(0.f);
	y.params[Yoke::PERSIST_PARAM].setValue(0.f);
	y.params[Yoke::GLOW_PARAM].setValue(0.f);
	int frame = 0;
	auto render = [&] {
		run(y, frame, frame + 2000);
		frame += 2000;
		VideoGraphRenderer renderer;
		return Bytes(renderer.renderBus(y.videoBus.id(), W, H));
	};
	y.params[Yoke::LINE_CURL_PARAM].setValue(1.f);
	const Bytes curled = render();
	check(std::count(curled.begin(), curled.end(), 0) == 0, "Clamp extends curled borders");
	y.params[Yoke::LINE_CURL_PARAM].setValue(0.f);
	y.params[Yoke::TWIST_PARAM].setValue(1.f);
	const Bytes twisted = render();
	int darkPixels = 0;
	int darkPerimeter = 0;
	for (int row = 0; row < H; ++row) for (int column = 0; column < W; ++column) {
		if (twisted[(row * W + column) * 4] != 0) continue;
		++darkPixels;
		darkPerimeter += row == 0 || row == H - 1 || column == 0 || column == W - 1;
	}
	// Sharp, unevenly spaced real sweeps leave isolated dark pixels. The viewport
	// edge should still receive light nearly everywhere with glow and persistence off.
	check(darkPerimeter < (2 * (W + H) - 4) / 50 && darkPixels < W * H / 100,
		"Clamp covers twisted margins while retaining narrow scanline gaps");
	y.params[Yoke::TWIST_PARAM].setValue(0.f);
	y.params[Yoke::ZOOM_PARAM].setValue(0.4f);
	connect(y, Yoke::ZOOM_INPUT, -5.f);
	const Bytes zoomed = render();
	check(std::count(zoomed.begin(), zoomed.end(), 0) == 0, "Clamp reaches the viewport at 0.2x zoom");
	y.params[Yoke::H_SIZE_PARAM].setValue(0.f);
	const Bytes collapsed = render();
	check(collapsed[0] == 0 && collapsed[(H / 2 * W + W / 2) * 4] > 0, "Clamp respects collapsed SIZE");

	Bytes black(W * H * 4, 0);
	for (int i = 3; i < static_cast<int>(black.size()); i += 4) black[i] = 255;
	videoExternalFramePublish(slot, black.data(), W, H, 0.0);
	y.params[Yoke::H_SIZE_PARAM].setValue(1.f);
	y.params[Yoke::ZOOM_PARAM].setValue(0.f);
	y.params[Yoke::X_BEND_PARAM].setValue(1.f);
	y.params[Yoke::RETRACE_PARAM].setValue(1.f);
	y.params[Yoke::EDGE_PARAM].setValue(1.f);
	connect(y, Yoke::X_BEND_INPUT, 5.f);
	const Bytes returned = render();
	check(returned[(H / 2 * W + W / 4) * 4] > 0 && returned[(H / 2 * W + 3 * W / 4) * 4] > 0,
		"a shifted RETURN remains visible on both sides with Wrap");
	videoBusClear(40);
	videoExternalFrameRelease(slot);
}

void historicalReversal() {
	const int slot = videoExternalFrameAllocate();
	Bytes white(W * H * 4, 255);
	videoExternalFramePublish(slot, white.data(), W, H, 0.0);
	videoBusPublishExternalFrame(40, slot);
	Yoke y;
	connect(y, Yoke::VIDEO_BUS_INPUT, 40.f);
	y.params[Yoke::LINES_PARAM].setValue(H);
	y.params[Yoke::PERSIST_PARAM].setValue(0.f);
	y.params[Yoke::GLOW_PARAM].setValue(0.f);
	y.params[Yoke::H_REF_PARAM].setValue(yoke_drive::Field);
	y.params[Yoke::V_REF_PARAM].setValue(yoke_drive::Line);
	y.params[Yoke::Y_BEND_PARAM].setValue(0.15f);
	y.params[Yoke::RESPONSE_PARAM].setValue(0.f);
	int frame = 0;
	auto render = [&] {
		run(y, frame, frame + 1600);
		frame += 1600;
		VideoGraphRenderer r;
		return Bytes(r.renderBus(y.videoBus.id(), W, H));
	};
	const Bytes normal = render();
	y.params[Yoke::FLIP_H_PARAM].setValue(1.f);
	y.params[Yoke::FLIP_V_PARAM].setValue(1.f);
	check(render() == normal, "legacy FLIP mirrors white source without changing the scan");
	y.reverseScan.store(true);
	const Bytes both = render();
	connect(y, Yoke::FLIP_H_INPUT, 10.f);
	const Bytes v = render();
	connect(y, Yoke::FLIP_H_INPUT, 0.f);
	connect(y, Yoke::FLIP_V_INPUT, 10.f);
	const Bytes h = render();
	check(v != normal && h != normal && both != h && both != v,
		"physical FLIP reverses each normal sweep and gates invert each switch");

	y.params[Yoke::X_BEND_PARAM].setValue(0.f);
	y.params[Yoke::Y_BEND_PARAM].setValue(0.f);
	y.params[Yoke::LINE_CURL_PARAM].setValue(1.f);
	y.params[Yoke::EDGE_PARAM].setValue(0.f);
	connect(y, Yoke::FLIP_V_INPUT, 0.f);
	const Bytes clamped = render();
	check(std::count(clamped.begin(), clamped.end(), 0) == 0, "reversed Clamp extends the correct borders");

	y.params[Yoke::LINE_CURL_PARAM].setValue(0.f);
	y.params[Yoke::X_BEND_PARAM].setValue(0.5f);
	y.params[Yoke::X_WAVE_PARAM].setValue(deflection_yoke::kWaveDc);
	y.params[Yoke::Y_WAVE_PARAM].setValue(deflection_yoke::kWaveDc);
	y.params[Yoke::Y_BEND_PARAM].setValue(0.5f);
	y.params[Yoke::V_SIZE_PARAM].setValue(0.f);
	y.params[Yoke::H_SIZE_PARAM].setValue(0.f);
	y.reverseScan.store(false);
	const Bytes collapsed = render();
	y.reverseScan.store(true);
	check(render() == collapsed && centroid(collapsed, 0) > W / 2 && centroid(collapsed, 1) > H / 2,
		"both collapsed scans keep the DC coil displacement under reversal");

	Bytes dot(white.size(), 0);
	Bytes map(white.size(), 0);
	for (int row = 0; row < H; ++row) for (int x = 0; x < W; ++x) {
		const int i = (row * W + x) * 4;
		dot[i] = std::abs(x - W / 2) < 3 && std::abs(row - H / 4) < 3 ? 255 : 0;
		dot[i + 3] = map[i + 3] = 255;
		std::fill_n(map.begin() + i, 3, row < H / 2 ? 255 : 0);
	}
	const int mapSlot = videoExternalFrameAllocate();
	videoExternalFramePublish(slot, dot.data(), W, H, 0.0);
	videoExternalFramePublish(mapSlot, map.data(), W, H, 0.0);
	videoBusPublishExternalFrame(41, mapSlot);
	connect(y, Yoke::Y_MOD_INPUT, 41.f);
	y.params[Yoke::FLIP_H_PARAM].setValue(0.f);
	y.params[Yoke::H_SIZE_PARAM].setValue(1.f);
	y.params[Yoke::V_SIZE_PARAM].setValue(1.f);
	y.params[Yoke::Y_MOD_PARAM].setValue(0.2f);
	y.params[Yoke::DEPTH_PARAM].setValue(0.f);
	check(std::abs(centroid(render(), 1) - 0.85 * H) < 1.5,
		"physical scan reversal preserves the chronological picture and modulation samples");
	videoBusClear(41);
	videoExternalFrameRelease(mapSlot);

	videoBusClear(40);
	videoExternalFrameRelease(slot);
}

void historicalSRangeAndState() {
	Yoke y;
	y.reverseScan.store(true);
	y.recoverField.store(true);
	y.wideSCoil.store(true);
	json_t* saved = y.dataToJson();
	Yoke copy;
	const int copyBus = copy.videoBus.id();
	copy.dataFromJson(saved);
	check(copy.reverseScan.load() && copy.recoverField.load() && copy.wideSCoil.load(), "historical options round-trip through module data");
	json_decref(saved);
	json_t* legacy = json_object();
	copy.dataFromJson(legacy);
	json_decref(legacy);
	check(!copy.reverseScan.load() && !copy.recoverField.load() && !copy.wideSCoil.load() && copy.videoBus.id() == copyBus,
		"old module data selects legacy rendering and leaves the allocated bus intact");

	const int slot = videoExternalFrameAllocate();
	Bytes white(W * H * 4, 255);
	videoExternalFramePublish(slot, white.data(), W, H, 0.0);
	videoBusPublishExternalFrame(40, slot);
	connect(y, Yoke::VIDEO_BUS_INPUT, 40.f);
	y.params[Yoke::LINES_PARAM].setValue(H);
	y.params[Yoke::H_SIZE_PARAM].setValue(0.f);
	y.params[Yoke::V_SIZE_PARAM].setValue(0.f);
	y.params[Yoke::X_BEND_PARAM].setValue(0.5f);
	y.params[Yoke::X_WAVE_PARAM].setValue(deflection_yoke::kWaveDc);
	y.params[Yoke::S_BEND_PARAM].setValue(1.f);
	y.params[Yoke::S_WAVE_PARAM].setValue(deflection_yoke::kWaveDc);
	y.params[Yoke::DEPTH_PARAM].setValue(1.f);
	y.params[Yoke::GLOW_PARAM].setValue(0.f);
	y.params[Yoke::PERSIST_PARAM].setValue(0.f);
	int frame = 0;
	auto angle = [&] {
		run(y, frame, frame + 2000);
		frame += 2000;
		VideoGraphRenderer r;
		const Bytes point = r.renderBus(y.videoBus.id(), W, H);
		return std::atan2(centroid(point, 1) + 0.5 - H / 2, centroid(point, 0) + 0.5 - W / 2);
	};
	for (int detail : {0, 1}) {
		y.params[Yoke::DETAIL_PARAM].setValue(detail);
		y.wideSCoil.store(false);
		const double standard = angle();
		y.wideSCoil.store(true);
		check(std::abs(standard - 0.5) < 0.035 && std::abs(angle() - 1.0) < 0.035,
			"S coil rotates through one radian in Wide on both drive paths");
	}
	videoBusClear(40);
	videoExternalFrameRelease(slot);
}

void historicalCircle() {
	Yoke y;
	const int bus = y.videoBus.id();
	json_t* preset = json_load_file("presets/DeflectionYoke/20 Closed Circle.vcvm", 0, nullptr);
	check(preset != nullptr, "factory Closed Circle preset is available");
	if (!preset) return;
	y.paramsFromJson(json_object_get(preset, "params"));
	y.dataFromJson(json_object_get(preset, "data"));
	json_decref(preset);
	check(y.videoBus.id() == bus, "historical preset retains the current bus");
	y.params[Yoke::GLOW_PARAM].setValue(0.f);

	const int slot = videoExternalFrameAllocate();
	Bytes white(W * H * 4, 255);
	videoExternalFramePublish(slot, white.data(), W, H, 0.0);
	videoBusPublishExternalFrame(40, slot);
	connect(y, Yoke::VIDEO_BUS_INPUT, 40.f);
	auto coverage = [&] {
		VideoGraphRenderer r;
		const Bytes image = r.renderBus(bus, W, H);
		std::array<bool, 36> bins {};
		for (int row = 0; row < H; ++row) for (int x = 0; x < W; ++x) {
			const double dx = x + 0.5 - W / 2;
			const double dy = row + 0.5 - H / 2;
			if (image[(row * W + x) * 4] > 10 && std::abs(std::hypot(dx, dy) - 42.0) < 3.0) {
				const double angle = std::atan2(dy, dx);
				const int bin = std::clamp(static_cast<int>((angle / M_PI + 1.0) * 18.0), 0, 35);
				bins[bin] = true;
			}
		}
		return std::count(bins.begin(), bins.end(), true);
	};
	run(y, 0, 1600);
	check(coverage() == 36, "the x2 preset draws the complete round figure at 4:3");
	y.params[Yoke::H_RATIO_PARAM].setValue(0.f);
	y.params[Yoke::V_RATIO_PARAM].setValue(0.f);
	run(y, 1600, 3200);
	check(coverage() < 36, "at x1 the visible part of a field leaves an opening in the circle");

	videoBusClear(40);
	videoExternalFrameRelease(slot);
}

void historicalFieldRecovery() {
	constexpr int width = 320, height = 240;
	const vclock::Clock clock(48000.f, height);
	const int slot = videoExternalFrameAllocate();
	Bytes white(width * height * 4, 255);
	videoExternalFramePublish(slot, white.data(), width, height, 0.0);
	videoBusPublishExternalFrame(40, slot);
	auto branch = [](const Bytes& image, bool right) {
		int lit = 0;
		for (int y = height / 2 - 20; y <= height / 2 + 20; ++y)
			for (int x = right ? width / 2 : 0; x < (right ? width : width / 2); ++x)
				lit += image[(y * width + x) * 4] > 10;
		return lit;
	};
	for (bool external : {false, true}) for (bool timed : {false, true}) {
		Yoke legacy, recovery;
		recovery.recoverField.store(true);
		for (Yoke* y : {&legacy, &recovery}) {
			connect(*y, Yoke::VIDEO_BUS_INPUT, 40.f);
			y->params[Yoke::X_BEND_PARAM].setValue(0.75f);
			y->params[Yoke::DEPTH_PARAM].setValue(0.7f);
			y->params[Yoke::H_SIZE_PARAM].setValue(0.f);
			y->params[Yoke::PERSIST_PARAM].setValue(0.6f);
			y->params[Yoke::GLOW_PARAM].setValue(0.f);
			y->params[Yoke::H_REF_PARAM].setValue(external ? yoke_drive::Free : yoke_drive::Field);
			y->params[Yoke::H_RATIO_PARAM].setValue(-1.f);
			y->params[Yoke::TIMED_PARAM].setValue(timed);
		}
		int frame = 0;
		auto advance = [&](int end) {
			for (; frame < end; ++frame) {
				if (external) {
					const float volt = 5.f * std::sin(M_PI * frame / clock.samplesPerField());
					connect(legacy, Yoke::X_BEND_INPUT, volt);
					connect(recovery, Yoke::X_BEND_INPUT, volt);
				}
				run(legacy, frame, frame + 1);
				run(recovery, frame, frame + 1);
			}
		};
		VideoGraphRenderer every, everyRecovery, alternateLegacy, alternateRecovery;
		for (int f = 1; f <= 10; ++f) {
			advance(static_cast<int>(clock.samplesPerField() * f) + 10);
			const Bytes dense = every.renderBus(legacy.videoBus.id(), width, height);
			check(everyRecovery.renderBus(recovery.videoBus.id(), width, height) == dense,
				"field recovery leaves consecutive renders identical in FRAME and TIMED");
			if (f % 2 != 0) continue;
			const Bytes before = alternateLegacy.renderBus(legacy.videoBus.id(), width, height);
			const Bytes after = alternateRecovery.renderBus(recovery.videoBus.id(), width, height);
			check(branch(before, false) > 0 && branch(before, true) == 0 &&
				branch(after, false) > 0 && branch(after, true) > 0,
				"recover the missing half-speed branch from clocked or externally captured drive");
		}
		if (timed) {
			const Bytes repeated = alternateRecovery.renderBus(recovery.videoBus.id(), width, height);
			check(alternateRecovery.renderBus(recovery.videoBus.id(), width, height) == repeated,
				"rerendering at the same audio time does not add a timed exposure");
		}
		connect(recovery, Yoke::RESET_INPUT, 10.f);
		advance(frame + 1);
		const Bytes cleared = alternateRecovery.renderBus(recovery.videoBus.id(), width, height);
		check(branch(cleared, false) == 0 && branch(cleared, true) == 0,
			"reset removes the trail and suppresses a pre-reset field");
		connect(recovery, Yoke::RESET_INPUT, 0.f);
		advance(static_cast<int>(clock.samplesPerField() * 11) + 10);
		const Bytes restarted = alternateRecovery.renderBus(recovery.videoBus.id(), width, height);
		check((branch(restarted, false) > 0) != (branch(restarted, true) > 0),
			"recovery does not reintroduce a pre-reset branch on the next exposure");
	}
	videoBusClear(40);
	videoExternalFrameRelease(slot);
}

void spinSpotAndSpotX() {
	// Defect 1: beam spot and SPOT X must rotate with the raster without brightness pulsing or hard gaps.
	const int whiteSlot = videoExternalFrameAllocate();
	const int gridSlot = videoExternalFrameAllocate();
	auto publishTestSources = [&](int w, int h) {
		Bytes white(static_cast<size_t>(w) * h * 4, 255);
		Bytes grid(static_cast<size_t>(w) * h * 4, 0);
		for (int y = 0; y < h; ++y) {
			for (int x = 0; x < w; ++x) {
				const size_t i = (static_cast<size_t>(y) * w + x) * 4;
				const bool onLine = (x % 32 < 2) || (y % 32 < 2);
				grid[i] = grid[i + 1] = grid[i + 2] = onLine ? 255 : 0;
				grid[i + 3] = 255;
			}
		}
		videoExternalFramePublish(whiteSlot, white.data(), w, h, 0.0);
		videoExternalFramePublish(gridSlot, grid.data(), w, h, 0.0);
	};
	videoBusPublishExternalFrame(40, whiteSlot);
	videoBusPublishExternalFrame(41, gridSlot);

	auto interiorStats = [](const Bytes& img, int w, int h) {
		// Inscribed disc of radius 0.35 * min(w, h) about the centre stays strictly inside the raster at every angle.
		const float cx = w * 0.5f, cy = h * 0.5f;
		const float r2 = (0.35f * std::min(w, h)) * (0.35f * std::min(w, h));
		double sum = 0.0;
		int count = 0;
		int minV = 255, maxV = 0, minX = -1, minY = -1;
		for (int y = 0; y < h; ++y) {
			for (int x = 0; x < w; ++x) {
				const float dx = x - cx, dy = y - cy;
				if (dx * dx + dy * dy > r2) continue;
				const int v = img[(static_cast<size_t>(y) * w + x) * 4];
				sum += v;
				if (v < minV) { minV = v; minX = x; minY = y; }
				maxV = std::max(maxV, v);
				++count;
			}
		}
		return std::array<double, 5>{count ? sum / count : 0.0, static_cast<double>(minV), static_cast<double>(maxV),
			static_cast<double>(minX), static_cast<double>(minY)};
	};

	const int sizes[2][2] = {{640, 480}, {1440, 1080}};
	const float spots[2] = {0.24f, 0.6f};
	for (const auto& sz : sizes) {
		const int w = sz[0], h = sz[1];
		publishTestSources(w, h);
		for (float sp : spots) {
			for (int srcIdx = 0; srcIdx < 2; ++srcIdx) {
				const int srcBus = srcIdx == 0 ? 40 : 41;
				Yoke y;
				y.params[Yoke::X_BEND_PARAM].setValue(0.f);
				y.params[Yoke::DEPTH_PARAM].setValue(0.f);
				y.params[Yoke::GLOW_PARAM].setValue(0.f);
				y.params[Yoke::PERSIST_PARAM].setValue(0.f);
				y.params[Yoke::LINES_PARAM].setValue(240.f);
				y.params[Yoke::SPOT_PARAM].setValue(sp);
				connect(y, Yoke::VIDEO_BUS_INPUT, static_cast<float>(srcBus));
				run(y, 0, 1680);

				int nextFrame = 1680;
				auto renderDeg = [&](float deg) {
					VideoGraphRenderer r;
					if (deg == 0.f) {
						y.inputs[Yoke::ANGLE_INPUT].channels = 0;
					}
					else {
						connect(y, Yoke::ANGLE_INPUT, deg / 36.f);
					}
					y.refreshNow = true;
					run(y, nextFrame, nextFrame + 32);
					nextFrame += 32;
					return r.renderBus(y.videoBus.id(), w, h);
				};

				const Bytes f0 = renderDeg(0.f);
				const Bytes f01 = renderDeg(0.1f);
				const Bytes f30 = renderDeg(30.f);
				const Bytes f45 = renderDeg(45.f);
				const Bytes f90 = renderDeg(90.f);
				const auto s0 = interiorStats(f0, w, h);
				const auto s01 = interiorStats(f01, w, h);
				const auto s30 = interiorStats(f30, w, h);
				const auto s45 = interiorStats(f45, w, h);
				const auto s90 = interiorStats(f90, w, h);

				// Quarter turn must match upright mean level and min/max line profile closely.
				const double tol90 = srcIdx == 0 ? 2.5 : 3.5;
				check(std::abs(s90[0] - s0[0]) <= tol90,
					"rotated spot keeps mean brightness at 90 degrees");
				if (srcIdx == 0) {
					// On a white field, 30 and 45 degrees must not suffer dark scanline breakup.
					const double tolOblique = (w == 640 && sp < 0.3f) ? 14.0 : 5.0;
					check(std::abs(s30[0] - s0[0]) <= tolOblique && std::abs(s45[0] - s0[0]) <= tolOblique,
						"rotated spot keeps mean brightness at 30 and 45 degrees on white field");
					check(s30[1] >= s0[1] - 25.0 && s45[1] >= s0[1] - 25.0 && s90[1] >= s0[1] - 5.0,
						"rotated spot preserves scanline valley profile without hard dark gaps");
				}
				else {
					const double tolGrid = std::max(2.5, s0[0] * 0.15);
					check(std::abs(s30[0] - s0[0]) <= tolGrid && std::abs(s45[0] - s0[0]) <= tolGrid,
						"rotated spot keeps line grid mean brightness at 30 and 45 degrees");
				}
				// Continuity through angle zero at 0.1 degrees.
				const double tol01 = (w == 640 && sp < 0.3f && srcIdx == 0) ? 10.0 : 3.0;
				check(std::abs(s01[0] - s0[0]) <= tol01,
					"rotated spot approaches stationary brightness continuously at 0.1 degrees");
			}
		}
	}

	// SPOT X at 90 degrees must blur vertically (along the vertical scanlines), not horizontally.
	{
		constexpr int w = 240, h = 240;
		Bytes stripe(w * h * 4, 0);
		// Vertical 2-pixel stripe at x = 120..121 in source -> rotates 90 deg CCW to horizontal stripe near y = 119.
		for (int y = 0; y < h; ++y) {
			for (int x = 120; x <= 121; ++x) {
				const size_t i = (y * w + x) * 4;
				stripe[i] = stripe[i + 1] = stripe[i + 2] = 255;
				stripe[i + 3] = 255;
			}
		}
		videoExternalFramePublish(whiteSlot, stripe.data(), w, h, 0.0);
		Yoke y;
		y.params[Yoke::X_BEND_PARAM].setValue(0.f);
		y.params[Yoke::DEPTH_PARAM].setValue(0.f);
		y.params[Yoke::GLOW_PARAM].setValue(0.f);
		y.params[Yoke::PERSIST_PARAM].setValue(0.f);
		y.params[Yoke::LINES_PARAM].setValue(240.f);
		y.params[Yoke::SPOT_PARAM].setValue(0.24f);
		connect(y, Yoke::VIDEO_BUS_INPUT, 40.f);
		connect(y, Yoke::ANGLE_INPUT, 2.5f);  // 90 deg CCW
		run(y, 0, 1680);
		VideoGraphRenderer r0, r1;
		const Bytes sharp = r0.renderBus(y.videoBus.id(), w, h);
		y.params[Yoke::SPOT_X_PARAM].setValue(1.5f);
		y.refreshNow = true;
		run(y, 1680, 1712);
		const Bytes blurred = r1.renderBus(y.videoBus.id(), w, h);
		// Measure vertical spread at x = 120 (along the vertical scanline crossing the horizontal stripe).
		auto countLitRows = [&](const Bytes& img) {
			int lit = 0;
			for (int row = 90; row < 150; ++row) {
				if (img[(row * w + 120) * 4] > 20) ++lit;
			}
			return lit;
		};
		const int sharpRows = countLitRows(sharp);
		const int blurredRows = countLitRows(blurred);
		check(sharpRows <= 4 && blurredRows >= sharpRows + 4,
			"SPOT X at 90 degrees blurs vertically along the rotated scanline");
	}
	videoBusClear(40);
	videoBusClear(41);
	videoExternalFrameRelease(whiteSlot);
	videoExternalFrameRelease(gridSlot);
}

void spinPresetsAndOldJson() {
	// Defect 2: every Yoke factory preset sets every parameter, and loading an old-format preset
	// (with or without a data block) onto a spinning Yoke stops SPIN and zeroes spinPhase.
	int presetCount = 0;
	bool allHaveEveryParam = true;
	for (const auto& entry : std::filesystem::directory_iterator("presets/DeflectionYoke")) {
		if (entry.path().extension() != ".vcvm") continue;
		++presetCount;
		json_error_t err {};
		json_t* root = json_load_file(entry.path().c_str(), 0, &err);
		if (!root) {
			allHaveEveryParam = false;
			continue;
		}
		json_t* params = json_object_get(root, "params");
		std::set<int> ids;
		if (json_is_array(params)) {
			size_t idx = 0;
			json_t* item = nullptr;
			json_array_foreach(params, idx, item) {
				json_t* idJ = json_object_get(item, "id");
				if (json_is_integer(idJ)) ids.insert(static_cast<int>(json_integer_value(idJ)));
			}
		}
		if (static_cast<int>(ids.size()) != Yoke::PARAMS_LEN) {
			allHaveEveryParam = false;
		}
		for (int id = 0; id < Yoke::PARAMS_LEN; ++id) {
			if (!ids.count(id)) allHaveEveryParam = false;
		}
		json_decref(root);
	}
	check(presetCount >= 23 && allHaveEveryParam,
		"every DeflectionYoke factory preset explicitly sets all 61 parameters");

	// Load 22 Turning Raster, run so spinPhase != 0, then load an old-format preset (params 0..59 only).
	auto loadFile = [](Yoke& y, const char* path) {
		json_error_t err {};
		json_t* root = json_load_file(path, 0, &err);
		if (!root) return false;
		y.fromJson(root);
		json_decref(root);
		return true;
	};
	for (bool withData : {true, false}) {
		Yoke y;
		y.model = modelDeflectionYoke;
		check(loadFile(y, "presets/DeflectionYoke/22 Turning Raster.vcvm"), "load 22 Turning Raster preset");
		run(y, 0, 4800);
		check(y.params[Yoke::SPIN_PARAM].getValue() != 0.f && y.spinPhase != 0.0,
			"22 Turning Raster runs with nonzero SPIN and spinPhase");
		// Synthesize an old 2.8.3-format preset JSON (params 0..59 only, optional data block without spinPhase).
		json_t* oldJ = json_object();
		json_object_set_new(oldJ, "plugin", json_string("VideoResearchUnit"));
		json_object_set_new(oldJ, "model", json_string("DeflectionYoke"));
		json_t* paramsJ = json_array();
		for (int id = 0; id < Yoke::SPIN_PARAM; ++id) {
			json_t* p = json_object();
			json_object_set_new(p, "id", json_integer(id));
			json_object_set_new(p, "value", json_real(y.getParamQuantity(id)->getDefaultValue()));
			json_array_append_new(paramsJ, p);
		}
		json_object_set_new(oldJ, "params", paramsJ);
		if (withData) {
			json_t* dataJ = json_object();
			json_object_set_new(dataJ, "phase", json_real(0.125));
			json_object_set_new(dataJ, "yPhase", json_real(0.25));
			json_object_set_new(dataJ, "zPhase", json_real(0.375));
			json_object_set_new(dataJ, "sPhase", json_real(0.5));
			json_object_set_new(oldJ, "data", dataJ);
		}
		y.fromJson(oldJ);
		json_decref(oldJ);
		check(y.params[Yoke::SPIN_PARAM].getValue() == 0.f && y.spinPhase == 0.0,
			"old-format preset without SPIN resets SPIN to 0 and zeroes spinPhase");
		run(y, 4800, 9600);
		check(y.spinPhase == 0.0 && y.wobble.spinAngle == 0.f,
			"old-format preset stops the raster from turning");
		if (withData) {
			// Verify old phases loaded cleanly on a fresh module too.
			Yoke fresh;
			fresh.model = modelDeflectionYoke;
			json_t* oldPatch = json_object();
			json_object_set_new(oldPatch, "plugin", json_string("VideoResearchUnit"));
			json_object_set_new(oldPatch, "model", json_string("DeflectionYoke"));
			json_t* pArr = json_array();
			json_t* p0 = json_object();
			json_object_set_new(p0, "id", json_integer(Yoke::X_BEND_PARAM));
			json_object_set_new(p0, "value", json_real(0.33));
			json_array_append_new(pArr, p0);
			json_object_set_new(oldPatch, "params", pArr);
			json_t* dObj = json_object();
			json_object_set_new(dObj, "phase", json_real(0.25));
			json_object_set_new(oldPatch, "data", dObj);
			fresh.fromJson(oldPatch);
			json_decref(oldPatch);
			check(std::abs(fresh.params[Yoke::X_BEND_PARAM].getValue() - 0.33f) < 1e-6f &&
				fresh.xPhase == 0.25 && fresh.params[Yoke::SPIN_PARAM].getValue() == 0.f && fresh.spinPhase == 0.0,
				"old patch loads saved params and phases identically with zero spin");
		}
	}
}

void spinClampCorners() {
	// Defect 3: Clamp must leave no dark corner pixels on a turned raster even when zoom is in 0.50..0.68.
	const int whiteSlot = videoExternalFrameAllocate();
	videoBusPublishExternalFrame(40, whiteSlot);
	struct Case { int w, h; float zoom; float deg; const char* label; };
	const Case cases[] = {
		{320, 240, 0.50f, 45.f, "4:3 320x240 zoom 0.5 ANGLE 1.25 V (45 deg) Clamp leaves no dark corners"},
		{320, 180, 0.55f, 60.f, "16:9 320x180 zoom 0.55 ANGLE 60 deg Clamp leaves no dark corners"},
		{640, 360, 0.55f, 60.f, "16:9 640x360 zoom 0.55 ANGLE 60 deg Clamp leaves no dark corners"},
	};
	for (const Case& c : cases) {
		Bytes white(static_cast<size_t>(c.w) * c.h * 4, 255);
		videoExternalFramePublish(whiteSlot, white.data(), c.w, c.h, 0.0);
		Yoke y;
		y.params[Yoke::X_BEND_PARAM].setValue(0.f);
		y.params[Yoke::DEPTH_PARAM].setValue(0.f);
		y.params[Yoke::GLOW_PARAM].setValue(0.f);
		y.params[Yoke::PERSIST_PARAM].setValue(0.f);
		y.params[Yoke::EDGE_PARAM].setValue(static_cast<float>(DeflectionYokeEdge::Clamp));
		y.params[Yoke::H_SIZE_PARAM].setValue(1.f);
		y.params[Yoke::V_SIZE_PARAM].setValue(1.f);
		y.params[Yoke::ZOOM_PARAM].setValue(1.f);
		// zoom = 1 + 2 * ZOOM_PARAM * (ZOOM_INPUT / 5) -> ZOOM_INPUT = 2.5 * (zoom - 1)
		connect(y, Yoke::ZOOM_INPUT, 2.5f * (c.zoom - 1.f));
		connect(y, Yoke::ANGLE_INPUT, c.deg / 36.f);
		connect(y, Yoke::VIDEO_BUS_INPUT, 40.f);
		run(y, 0, 1680);
		VideoGraphRenderer r;
		const Bytes img = r.renderBus(y.videoBus.id(), c.w, c.h);
		int minCorner = 255;
		const int xs[2] = {0, c.w - 4};
		const int ys[2] = {0, c.h - 4};
		for (int by : ys) for (int bx : xs) {
			for (int dy = 0; dy < 4; ++dy) for (int dx = 0; dx < 4; ++dx) {
				const size_t i = (static_cast<size_t>(by + dy) * c.w + (bx + dx)) * 4;
				minCorner = std::min(minCorner, static_cast<int>(img[i]));
			}
		}
		check(minCorner > 40, c.label);
	}
	videoBusClear(40);
	videoExternalFrameRelease(whiteSlot);
}

void unbypassMatchesHead() {
	// Defect 4: un-bypass between divider ticks must keep cached RATE/FINE until the next divider tick,
	// matching HEAD's oscillator phases bit for bit.
	constexpr float rate = 48000.f;
	constexpr double sampleTime = 1.0 / rate;
	Yoke headRef;
	run(headRef, 0, 10, rate);
	// During bypass (no process calls), HEAD does not refresh on un-bypass, so running 10 more samples
	// between divider ticks (samples 10..20, still < 32) advances at the cached default rate (kHomeHz).
	run(headRef, 10, 20, rate);
	// Independently compute HEAD's exact expected xPhase for 20 samples at kHomeHz.
	double expectedX = 0.0;
	const float headXHz = deflection_yoke::oscillatorHz(deflection_yoke::rateHzFromKnob(headRef.params[Yoke::RATE_PARAM].getValue()), rate);
	for (int i = 0; i < 20; ++i) {
		expectedX += static_cast<double>(headXHz) * static_cast<float>(sampleTime);
		expectedX -= std::floor(expectedX);
	}
	check(std::memcmp(&headRef.xPhase, &expectedX, sizeof(double)) == 0,
		"encoded HEAD expected xPhase matches unmodified zero-spin reference bit for bit");

	Yoke y;
	run(y, 0, 10, rate);
	Args bypass {};
	bypass.sampleRate = rate;
	bypass.sampleTime = static_cast<float>(sampleTime);
	bypass.frame = 10;
	y.params[Yoke::RATE_PARAM].setValue(0.95f);
	y.params[Yoke::FINE_PARAM].setValue(1.f);
	y.processBypass(bypass);
	y.onUnBypass({});
	run(y, 10, 20, rate);
	check(std::memcmp(&y.xPhase, &headRef.xPhase, sizeof(double)) == 0 &&
		std::memcmp(&y.yPhase, &headRef.yPhase, sizeof(double)) == 0 &&
		std::memcmp(&y.zPhase, &headRef.zPhase, sizeof(double)) == 0 &&
		std::memcmp(&y.sPhase, &headRef.sPhase, sizeof(double)) == 0,
		"un-bypass with RATE/FINE changed during bypass matches HEAD oscillator phases bit for bit");
}

void spinColdWrapMatchesRunning() {
	// Defect 5: cold Wrap path (before first scan capture) must match the running beam path's screen-grid tiling.
	constexpr int w = 320, h = 240;
	const int slot = videoExternalFrameAllocate();
	Bytes grey(w * h * 4, 255);
	for (size_t i = 0; i < grey.size(); i += 4) {
		grey[i] = grey[i + 1] = grey[i + 2] = 100;
	}
	videoExternalFramePublish(slot, grey.data(), w, h, 0.0);
	videoBusPublishExternalFrame(40, slot);

	DeflectionYokeParams p;
	p.signalSlotId = 0;  // cold path: no scan capture yet
	p.spinAngle = 0.25f; // 90 deg CCW
	p.edge = static_cast<int>(DeflectionYokeEdge::Wrap);
	videoBusPublishDeflectionYoke(41, 40, p);
	VideoGraphRenderer r;
	const Bytes coldWrap = r.renderBus(41, w, h);
	const size_t shoulderL = (static_cast<size_t>(h / 2) * w + 10) * 4;
	const size_t shoulderR = (static_cast<size_t>(h / 2) * w + (w - 11)) * 4;
	const size_t center = (static_cast<size_t>(h / 2) * w + w / 2) * 4;
	const size_t overlapT = (static_cast<size_t>(10) * w + w / 2) * 4;
	const size_t overlapB = (static_cast<size_t>(h - 11) * w + w / 2) * 4;
	check(coldWrap.size() == grey.size() &&
		coldWrap[shoulderL] == 0 && coldWrap[shoulderR] == 0 &&
		coldWrap[center] >= 95 && coldWrap[center] <= 105 &&
		coldWrap[overlapT] >= 190 && coldWrap[overlapB] >= 190,
		"cold Wrap path tiles turned source on screen grid (dark shoulders and additive top/bottom overlap)");
	videoBusClear(41);
	videoBusClear(40);
	videoExternalFrameRelease(slot);
}

void spinObliqueGeometryAndSeparatedLines() {
	// 1. 4:3 picture at 30 degrees against independently computed rigid Euclidean positions
	//    (ruling out aspect shear and centre error), including points near the edges.
	constexpr int w = 320, h = 240;
	const int slot = videoExternalFrameAllocate();
	Bytes dots(w * h * 4, 0);
	for (size_t i = 3; i < dots.size(); i += 4) dots[i] = 255;
	struct Pt { int x, y; };
	// Centre and near-edge markers whose rotated positions stay cleanly inside 320x240 at 30 deg CCW.
	const Pt markers[] = {
		{160, 120},
		{40, 120},
		{280, 120},
		{160, 30},
		{160, 210},
		{75, 45},
		{245, 195},
	};
	for (const Pt& m : markers) {
		for (int dy = -2; dy <= 2; ++dy) for (int dx = -2; dx <= 2; ++dx) {
			const size_t i = (static_cast<size_t>(m.y + dy) * w + (m.x + dx)) * 4;
			dots[i] = dots[i + 1] = dots[i + 2] = 255;
		}
	}
	videoExternalFramePublish(slot, dots.data(), w, h, 0.0);
	videoBusPublishExternalFrame(40, slot);

	Yoke y;
	y.params[Yoke::X_BEND_PARAM].setValue(0.f);
	y.params[Yoke::DEPTH_PARAM].setValue(0.f);
	y.params[Yoke::GLOW_PARAM].setValue(0.f);
	y.params[Yoke::PERSIST_PARAM].setValue(0.f);
	y.params[Yoke::LINES_PARAM].setValue(240.f);
	y.params[Yoke::SPOT_PARAM].setValue(0.2f);
	connect(y, Yoke::VIDEO_BUS_INPUT, 40.f);
	connect(y, Yoke::ANGLE_INPUT, 30.f / 36.f);  // 30 deg CCW
	run(y, 0, 1680);
	VideoGraphRenderer r;
	const Bytes turned = r.renderBus(y.videoBus.id(), w, h);

	const double rad = 30.0 * M_PI / 180.0;
	const double c = std::cos(rad), s = std::sin(rad);
	bool allExact = true;
	double maxErr = 0.0;
	for (const Pt& m : markers) {
		// In the beam renderer, cell (x, k) has midpoint (x + 0.5, k + 0.5) and rotates rigidly
		// about (w/2, h/2), while crt::splat centres pixel i at integer coordinate i.
		const double ox = (m.x + 0.5) - w * 0.5;
		const double oy = (m.y + 0.5) - h * 0.5;
		const double expX = w * 0.5 + (ox * c + oy * s);
		const double expY = h * 0.5 + (oy * c - ox * s);
		double sum = 0.0, sx = 0.0, sy = 0.0;
		const int ix = static_cast<int>(std::lround(expX));
		const int iy = static_cast<int>(std::lround(expY));
		for (int py = std::max(0, iy - 6); py <= std::min(h - 1, iy + 6); ++py) {
			for (int px = std::max(0, ix - 6); px <= std::min(w - 1, ix + 6); ++px) {
				const double v = turned[(static_cast<size_t>(py) * w + px) * 4];
				sum += v;
				sx += px * v;
				sy += py * v;
			}
		}
		if (sum <= 0.0) { allExact = false; continue; }
		const double err = std::hypot(sx / sum - expX, sy / sum - expY);
		maxErr = std::max(maxErr, err);
		allExact &= err < 0.75;
	}
	check(allExact, "4:3 30-degree turn matches independently computed Euclidean positions within 0.75 px (no shear or centre error)");

	// Also verify the 0.5 px centre relationship vs Rotator at 30 deg:
	// Rotator pivots around ((w-1)/2, (h-1)/2) and places pixel i at i, whereas the beam
	// pivots around (w/2, h/2) with cell midpoints at i + 0.5 (shifting the landed centre by +0.5 px on both axes).
	RotatorParams rp;
	rp.angle = 30.f / 360.f;
	videoBusPublishRotator(41, 40, rp);
	const Bytes rotImg = r.renderBus(41, w, h);
	auto centroidNear = [&](const Bytes& img, int cx, int cy) {
		double sum = 0.0, sx = 0.0, sy = 0.0;
		for (int py = cy - 6; py <= cy + 6; ++py) for (int px = cx - 6; px <= cx + 6; ++px) {
			const double v = img[(static_cast<size_t>(py) * w + px) * 4];
			sum += v; sx += px * v; sy += py * v;
		}
		return std::pair<double, double>{sx / sum, sy / sum};
	};
	const auto beamCtr = centroidNear(turned, 160, 120);
	const auto rotCtr = centroidNear(rotImg, 160, 120);
	check(std::abs((beamCtr.first - rotCtr.first) - 0.5) < 0.35 &&
		std::abs((beamCtr.second - rotCtr.second) - 0.5) < 0.35,
		"beam centre (w/2, h/2) relates to Rotator centre ((w-1)/2, (h-1)/2) by +0.5 px per axis");

	// 2. Wide raster with separated lines at a quarter turn: stroke width and position match upright.
	{
		constexpr int ww = 640, wh = 480, lines = 120;
		Bytes white(ww * wh * 4, 255);
		videoExternalFramePublish(slot, white.data(), ww, wh, 0.0);
		Yoke sep;
		sep.params[Yoke::X_BEND_PARAM].setValue(0.f);
		sep.params[Yoke::DEPTH_PARAM].setValue(0.f);
		sep.params[Yoke::GLOW_PARAM].setValue(0.f);
		sep.params[Yoke::PERSIST_PARAM].setValue(0.f);
		sep.params[Yoke::LINES_PARAM].setValue(static_cast<float>(lines));  // pitch = 4.0 px
		sep.params[Yoke::SPOT_PARAM].setValue(0.2f);  // sigma = 0.8 px
		connect(sep, Yoke::VIDEO_BUS_INPUT, 40.f);
		run(sep, 0, 1680);
		VideoGraphRenderer r0, r90;
		const Bytes up = r0.renderBus(sep.videoBus.id(), ww, wh);
		connect(sep, Yoke::ANGLE_INPUT, 2.5f);  // 90 deg CCW
		sep.refreshNow = true;
		run(sep, 1680, 1712);
		const Bytes q90 = r90.renderBus(sep.videoBus.id(), ww, wh);

		// Upright horizontal scanlines sit at y = 4*k + 2; at 90 deg CCW they sit at x = 320 + (4*k + 2 - 240) = 82 + 4*k.
		int matchedPeaks = 0;
		double upWidthSum = 0.0, q90WidthSum = 0.0;
		for (int k = 40; k < 80; ++k) {
			const int py = 4 * k + 2;
			const int px = 82 + 4 * k;
			const int upPeak = up[(static_cast<size_t>(py) * ww + ww / 2) * 4];
			const int upValley = up[(static_cast<size_t>(py + 2) * ww + ww / 2) * 4];
			const int qPeak = q90[(static_cast<size_t>(wh / 2) * ww + px) * 4];
			const int qLeft = q90[(static_cast<size_t>(wh / 2) * ww + (px - 1)) * 4];
			const int qRight = q90[(static_cast<size_t>(wh / 2) * ww + (px + 1)) * 4];
			const int qValley = q90[(static_cast<size_t>(wh / 2) * ww + (px + 2)) * 4];
			if (upPeak > 180 && qPeak > 180 && std::abs(upPeak - qPeak) <= 6 &&
				qPeak > qLeft && qPeak > qRight &&
				upValley < 80 && qValley < 80) {
				++matchedPeaks;
			}
			// Measure width across the 4-pixel pitch window using pixels above half-peak.
			int uw = 0, qw = 0;
			for (int d = -2; d <= 1; ++d) {
				if (up[(static_cast<size_t>(py + d) * ww + ww / 2) * 4] > upPeak / 2) ++uw;
				if (q90[(static_cast<size_t>(wh / 2) * ww + (px + d)) * 4] > qPeak / 2) ++qw;
			}
			upWidthSum += uw;
			q90WidthSum += qw;
		}
		check(matchedPeaks == 40 && std::abs(upWidthSum - q90WidthSum) <= 4.0,
			"separated scanlines at 90 degrees match upright stroke position, peak/valley contrast and width");
	}
	videoBusClear(41);
	videoBusClear(40);
	videoExternalFrameRelease(slot);
}

void spinInteractionsAndFloat() {
	// Spin together with: active H/V/S coils, border extension (Clamp + twist/curl/zoom<0.5),
	// RETRACE (Black and Wrap), H/V SIZE < 1, full-precision (float) rendering, and RESET with nonzero ANGLE.
	constexpr int w = 240, h = 180;
	const int slot = videoExternalFrameAllocate();
	Bytes white(w * h * 4, 255);
	videoExternalFramePublish(slot, white.data(), w, h, 0.0);
	videoBusPublishExternalFrame(40, slot);

	// 1. Active H, V and S coils + spin.
	{
		Yoke y;
		y.params[Yoke::X_BEND_PARAM].setValue(0.4f);
		y.params[Yoke::Y_BEND_PARAM].setValue(0.35f);
		y.params[Yoke::S_BEND_PARAM].setValue(0.5f);
		y.params[Yoke::DEPTH_PARAM].setValue(0.6f);
		y.params[Yoke::GLOW_PARAM].setValue(0.f);
		y.params[Yoke::PERSIST_PARAM].setValue(0.f);
		connect(y, Yoke::VIDEO_BUS_INPUT, 40.f);
		run(y, 0, 1680);
		VideoGraphRenderer r0, r1;
		const Bytes base = r0.renderBus(y.videoBus.id(), w, h);
		connect(y, Yoke::ANGLE_INPUT, 1.25f);  // 45 deg
		y.refreshNow = true;
		run(y, 1680, 1712);
		const Bytes spun = r1.renderBus(y.videoBus.id(), w, h);
		int lit = 0;
		for (size_t i = 0; i < spun.size(); i += 4) lit += spun[i] > 32;
		check(spun != base && lit > w * h / 4, "spin composes cleanly with active H, V and S coils");
	}

	// 2. Border extension: Clamp with twist, curl, and zoom < 0.5 while spinning.
	{
		for (int mode = 0; mode < 3; ++mode) {
			Yoke y;
			y.params[Yoke::X_BEND_PARAM].setValue(0.f);
			y.params[Yoke::DEPTH_PARAM].setValue(mode < 2 ? 0.6f : 0.f);
			y.params[Yoke::GLOW_PARAM].setValue(0.f);
			y.params[Yoke::PERSIST_PARAM].setValue(0.f);
			y.params[Yoke::EDGE_PARAM].setValue(static_cast<float>(DeflectionYokeEdge::Clamp));
			if (mode == 0) y.params[Yoke::TWIST_PARAM].setValue(0.7f);
			else if (mode == 1) y.params[Yoke::LINE_CURL_PARAM].setValue(0.8f);
			else {
				y.params[Yoke::ZOOM_PARAM].setValue(1.f);
				connect(y, Yoke::ZOOM_INPUT, -1.5f);  // zoom = 0.4 < 0.5
			}
			connect(y, Yoke::ANGLE_INPUT, 1.25f);  // 45 deg
			connect(y, Yoke::VIDEO_BUS_INPUT, 40.f);
			run(y, 0, 1680);
			VideoGraphRenderer r;
			const Bytes img = r.renderBus(y.videoBus.id(), w, h);
			int minCorner = 255;
			for (int by : {0, h - 3}) for (int bx : {0, w - 3})
				for (int dy = 0; dy < 3; ++dy) for (int dx = 0; dx < 3; ++dx)
					minCorner = std::min(minCorner, static_cast<int>(img[(static_cast<size_t>(by + dy) * w + (bx + dx)) * 4]));
			check(minCorner > 30, "spin with Clamp border extension (twist, curl, zoom < 0.5) fills corners");
		}
	}

	// 3. RETRACE with spin in Black and Wrap modes.
	{
		Bytes dark(w * h * 4, 0);
		for (size_t i = 3; i < dark.size(); i += 4) dark[i] = 255;
		videoExternalFramePublish(slot, dark.data(), w, h, 0.0);
		for (DeflectionYokeEdge edge : {DeflectionYokeEdge::Black, DeflectionYokeEdge::Wrap}) {
			Yoke y;
			y.params[Yoke::X_BEND_PARAM].setValue(0.f);
			y.params[Yoke::DEPTH_PARAM].setValue(0.f);
			y.params[Yoke::GLOW_PARAM].setValue(0.f);
			y.params[Yoke::PERSIST_PARAM].setValue(0.f);
			y.params[Yoke::RETRACE_PARAM].setValue(1.f);
			y.params[Yoke::EDGE_PARAM].setValue(static_cast<float>(edge));
			connect(y, Yoke::ANGLE_INPUT, 2.5f);  // 90 deg CCW
			connect(y, Yoke::VIDEO_BUS_INPUT, 40.f);
			run(y, 0, 1680);
			VideoGraphRenderer r;
			const Bytes img = r.renderBus(y.videoBus.id(), w, h);
			int lit = 0;
			for (size_t i = 0; i < img.size(); i += 4) lit += img[i] > 8;
			check(lit > w * h / 6, "RETRACE draws visible rotated return strokes in Black and Wrap while spinning");
		}
		videoExternalFramePublish(slot, white.data(), w, h, 0.0);
	}

	// 4. H SIZE or V SIZE below 1 while spinning.
	{
		Yoke y;
		y.params[Yoke::X_BEND_PARAM].setValue(0.f);
		y.params[Yoke::DEPTH_PARAM].setValue(0.f);
		y.params[Yoke::GLOW_PARAM].setValue(0.f);
		y.params[Yoke::PERSIST_PARAM].setValue(0.f);
		y.params[Yoke::H_SIZE_PARAM].setValue(0.35f);
		y.params[Yoke::V_SIZE_PARAM].setValue(0.6f);
		connect(y, Yoke::ANGLE_INPUT, 2.5f);  // 90 deg CCW
		connect(y, Yoke::VIDEO_BUS_INPUT, 40.f);
		run(y, 0, 1680);
		VideoGraphRenderer r;
		const Bytes img = r.renderBus(y.videoBus.id(), w, h);
		// With H SIZE 0.35 and V SIZE 0.6 turned 90 deg, horizontal span is 0.6*180=108 px (x in 66..174)
		// and vertical span is 0.35*240=84 px (y in 48..132). Centre is lit; outside box is dark.
		const int ctr = img[(static_cast<size_t>(h / 2) * w + w / 2) * 4];
		const int topOut = img[(static_cast<size_t>(10) * w + w / 2) * 4];
		const int sideOut = img[(static_cast<size_t>(h / 2) * w + 10) * 4];
		check(ctr > 100 && topOut == 0 && sideOut == 0,
			"reduced H SIZE and V SIZE rotate cleanly with spin");
	}

	// 5. Full-precision (float) rendering on both warm beam path and cold Wrap path.
	{
		Yoke y;
		y.params[Yoke::X_BEND_PARAM].setValue(0.f);
		y.params[Yoke::DEPTH_PARAM].setValue(0.f);
		y.params[Yoke::GLOW_PARAM].setValue(0.f);
		y.params[Yoke::PERSIST_PARAM].setValue(0.f);
		y.params[Yoke::EDGE_PARAM].setValue(static_cast<float>(DeflectionYokeEdge::Wrap));
		connect(y, Yoke::ANGLE_INPUT, 1.25f);  // 45 deg
		connect(y, Yoke::VIDEO_BUS_INPUT, 40.f);
		run(y, 0, 1680);
		VideoGraphRenderer rByte, rFloat;
		const Bytes b = rByte.renderBus(y.videoBus.id(), w, h);
		VideoGraphRenderer::Frame ff;
		rFloat.setFullPrecision(true);
		rFloat.beginPass();
		const auto stWarm = rFloat.renderBusInPass(y.videoBus.id(), w, h, ff, true);
		float maxDiff = 0.f;
		for (size_t i = 0; i < b.size() && i < ff.precise.size(); ++i) {
			maxDiff = std::max(maxDiff, std::abs(ff.precise[i] - static_cast<float>(b[i])));
		}
		check(stWarm == VideoGraphRenderer::Status::Ok && ff.precise.size() == b.size() && maxDiff <= 1.5f,
			"spinning beam path renders identically in full-precision float mode within rounding");
		// Cold Wrap float path.
		DeflectionYokeParams cold = y.wobble;
		cold.signalSlotId = 0;
		videoBusPublishDeflectionYoke(42, 40, cold);
		const Bytes cb = rByte.renderBus(42, w, h);
		VideoGraphRenderer::Frame cf;
		rFloat.beginPass();
		const auto stCold = rFloat.renderBusInPass(42, w, h, cf, true);
		float coldDiff = 0.f;
		for (size_t i = 0; i < cb.size() && i < cf.precise.size(); ++i) {
			coldDiff = std::max(coldDiff, std::abs(cf.precise[i] - static_cast<float>(cb[i])));
		}
		check(stCold == VideoGraphRenderer::Status::Ok && cf.precise.size() == cb.size() && coldDiff <= 1.5f,
			"cold Wrap path renders identically in full-precision float mode within rounding");
		videoBusClear(42);
	}

	// 6. RESET with a nonzero ANGLE patched zeroes spinPhase while keeping ANGLE's offset.
	{
		Yoke y;
		y.params[Yoke::SPIN_PARAM].setValue(0.5f);
		connect(y, Yoke::ANGLE_INPUT, 2.5f);  // +0.25 turn
		run(y, 0, 4800);
		check(y.spinPhase > 0.01 && std::abs(y.wobble.spinAngle - 0.25f) > 0.01f,
			"nonzero SPIN + ANGLE advances combined angle away from ANGLE alone");
		connect(y, Yoke::RESET_INPUT, 10.f);
		run(y, 4800, 4801);
		check(y.spinPhase == 0.0 && std::abs(y.wobble.spinAngle - 0.25f) < 1e-6f,
			"RESET with nonzero ANGLE zeroes spinPhase while keeping ANGLE offset intact");
	}
	videoBusClear(40);
	videoExternalFrameRelease(slot);
}

} // namespace

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	Plugin plugin;
	plugin.slug = "VideoResearchUnit";
	modelDeflectionYoke->plugin = &plugin;
	modelDeflectionYoke->slug = "DeflectionYoke";
	plugin.models.push_back(modelDeflectionYoke);
	rack::plugin::plugins.push_back(&plugin);
	clocks();
	offsetsAndReset();
	spinClock();
	spinPicture();
	spinSpotAndSpotX();
	spinPresetsAndOldJson();
	spinClampCorners();
	unbypassMatchesHead();
	spinColdWrapMatchesRunning();
	spinObliqueGeometryAndSeparatedLines();
	spinInteractionsAndFloat();
	steadyWindings();
	windingHistory();
	response();
	slowScan();
	retainedDrive();
	routing();
	edgeModes();
	historicalReversal();
	historicalSRangeAndState();
	historicalFieldRecovery();
	historicalCircle();
	std::printf("deflection_drive_test: %d checks, %d failures\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
