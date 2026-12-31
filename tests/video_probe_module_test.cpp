#include "../src/VideoProbe.cpp"
#include "video_external_frame.hpp"

#include <cstdio>
#include <vector>

Plugin* pluginInstance = nullptr;

namespace {

using Probe = VideoProbe;
constexpr float kRate = 48000.f;
uint64_t uiTick = 0;
double renderTime = 0.0;
uint64_t tickSource() { return uiTick; }
double timeSource() { return renderTime; }

int failures = 0;
void check(bool ok, const char* message) {
	if (!ok) {
		++failures;
		std::fprintf(stderr, "FAIL: %s\n", message);
	}
}

struct Source {
	VideoBusOwner bus;
	int image = videoExternalFrameAllocate();
	~Source() { videoExternalFrameRelease(image); }

	void publish(int left, int right) {
		std::vector<unsigned char> rgba(16 * 16 * 4);
		for (int i = 0; i < 16 * 16; ++i) {
			const int v = i % 16 < 8 ? left : right;
			rgba[4 * i] = rgba[4 * i + 1] = rgba[4 * i + 2] = v;
			rgba[4 * i + 3] = 255;
		}
		videoExternalFramePublish(image, rgba.data(), 16, 16, renderTime);
		videoBusPublishExternalFrame(bus.id(), image);
	}
};

struct Fixture {
	Probe probe;
	video_probe::PictureFeed feed{&probe};
	Probe::ProcessArgs args {kRate, 1.f / kRate, 0};

	Fixture() {
		for (auto& output : probe.outputs) output.channels = 1;
		probe.inputs[Probe::VIDEO_BUS_INPUT].channels = 1;
	}

	void run(int samples, bool bypass = false) {
		for (int i = 0; i < samples; ++i) {
			if (bypass) probe.processBypass(args);
			else probe.process(args);
			++args.frame;
		}
	}

	void select(float volts) {
		probe.inputs[Probe::VIDEO_BUS_INPUT].setVoltage(volts);
		run(1);
	}

	void tick(bool draw = true) {
		++uiTick;
		renderTime += 1.0 / 60.0;
		feed.step();
		if (renderService().threadMode()) renderService().runTickForTest();
		if (draw) feed.frame();
	}

	void deliver() {
		tick();
		tick();
		run(1);
	}

	float out(int id) { return probe.outputs[id].getVoltage(); }
};

void testMode(bool hidden, bool separateThread) {
	auto& renderer = renderService();
	renderer.clear();
	renderer.setHiddenRendering(hidden);
	renderer.setThreadMode(separateThread);
	Source a, b;
	a.publish(255, 0);
	b.publish(0, 0);
	Fixture f;
	f.probe.params[Probe::X_PARAM].setValue(-4.f);
	f.select(a.bus.voltage());
	f.deliver();
	check(f.out(Probe::LUMA_OUTPUT) == 10.f && f.out(Probe::GATE_OUTPUT) == 10.f &&
		f.out(Probe::FRAME_OUTPUT) == 10.f, "the first successful delivery is sampled and pulses");

	f.run(48);
	check(f.out(Probe::FRAME_OUTPUT) == 0.f, "FRAME ends after 1 ms");
	f.feed.frame();
	f.run(1);
	check(f.out(Probe::FRAME_OUTPUT) == 0.f, "a repeated preview draw does not feed or pulse");

	f.select(0.f);
	f.probe.params[Probe::X_PARAM].setValue(4.f);
	f.run(128);
	check(f.out(Probe::LUMA_OUTPUT) == 10.f && f.out(Probe::GATE_OUTPUT) == 10.f &&
		f.probe.lights[Probe::SIGNAL_LIGHT].getBrightness() == 0.f, "an invalid token holds voltages and clears SIG");

	f.select(b.bus.voltage());
	f.deliver();
	check(f.out(Probe::LUMA_OUTPUT) == 0.f && f.out(Probe::MOTION_OUTPUT) == 0.f,
		"the new bus has its own MOTION baseline");
	f.run(48);

	a.publish(64, 64);
	f.select(a.bus.voltage());
	f.feed.step();
	f.run(1);
	check(f.out(Probe::LUMA_OUTPUT) == 0.f && f.out(Probe::FRAME_OUTPUT) == 0.f,
		"returning to a bus cannot replay the cached picture from the earlier selection");
	f.deliver();
	check(f.out(Probe::LUMA_OUTPUT) > 2.f && f.out(Probe::LUMA_OUTPUT) < 3.f &&
		f.out(Probe::MOTION_OUTPUT) == 0.f, "returning bus accepts the newly rendered picture with a reset baseline");

	f.run(48);
	const float beforeCycle = f.out(Probe::LUMA_OUTPUT);
	videoBusPublishDeflectionYoke(a.bus.id(), a.bus.id(), {});
	f.deliver();
	check(f.out(Probe::FRAME_OUTPUT) == 0.f && f.out(Probe::LUMA_OUTPUT) == beforeCycle,
		"a cycle-held preview does not feed a picture or pulse");

	a.publish(255, 0);
	f.probe.params[Probe::X_PARAM].setValue(-4.f);
	f.deliver();
	check(f.out(Probe::LUMA_OUTPUT) == 10.f && f.out(Probe::MOTION_OUTPUT) == 0.f,
		"the first good picture after a confirmed gap has zero MOTION");
	std::array<float, Probe::FRAME_OUTPUT> held{};
	for (int id = 0; id < Probe::FRAME_OUTPUT; ++id) held[id] = f.out(id);
	for (auto& output : f.probe.outputs) output.setChannels(0);
	f.probe.onBypass({});
	f.tick();
	f.run(48, true);
	for (int id = 0; id < Probe::FRAME_OUTPUT; ++id)
		check(f.out(id) == held[id], "bypass restores each voltage after Rack clears the ports");
	check(renderer.registrationCount() == 0 && f.out(Probe::FRAME_OUTPUT) == 0.f &&
		f.out(Probe::LUMA_OUTPUT) == 10.f && f.out(Probe::GATE_OUTPUT) == 10.f &&
		f.probe.lights[Probe::SIGNAL_LIGHT].getBrightness() == 0.f, "bypass drops feed demand and holds measured outputs");

	for (auto& output : f.probe.outputs) output.setChannels(0);
	f.select(a.bus.voltage());
	for (int id = 0; id < Probe::FRAME_OUTPUT; ++id)
		check(f.out(id) == held[id], "leaving bypass restores held voltages before a fresh delivery");
	f.deliver();
	if (!hidden && !separateThread) {
		f.run(static_cast<int>(Probe::kDrawGraceSeconds * kRate) + 1);
		f.probe.params[Probe::X_PARAM].setValue(4.f);
		f.run(1);
		check(f.out(Probe::LUMA_OUTPUT) == 10.f && f.out(Probe::GATE_OUTPUT) == 10.f,
			"with hidden rendering off, loss of draws holds the previous read");
		f.deliver();
		check(f.out(Probe::LUMA_OUTPUT) == 0.f && f.out(Probe::MOTION_OUTPUT) == 0.f,
			"a new draw resumes audio with a new MOTION baseline");
	}
	renderer.setThreadMode(false);
}

void testOldPreset() {
	Probe probe;
	probe.params[Probe::SCAN_PARAM].setValue(1.f);
	probe.params[Probe::LINES_PARAM].setValue(600.f);
	probe.params[Probe::SLOW_PARAM].setValue(7.f);
	json_t* preset = json_pack("[{s:i,s:f}]", "id", Probe::LEVEL_PARAM, "value", .25);
	probe.paramsFromJson(preset);
	json_decref(preset);
	check(probe.params[Probe::SCAN_PARAM].getValue() == 0.f &&
		probe.params[Probe::LINES_PARAM].getValue() == 240.f &&
		probe.params[Probe::SLOW_PARAM].getValue() == 0.f &&
		probe.params[Probe::LEVEL_PARAM].getValue() == .25f, "pre-SCAN presets restore appended defaults");
}

void testWaveformProbe(bool threaded, bool precise) {
	auto& renderer = renderService();
	renderer.clear();
	renderer.setHiddenRendering(true);
	renderer.setThreadMode(threaded);
	renderer.setFullPrecision(precise);
	VideoBusOwner sampler;
	VideoOutputTaps taps;
	const int contour = static_cast<int>(taps.publish(1, sampler.id(), true));
	WaveformBank bank;
	WaveformSamplerParams p;
	p.storeSlotId = bank.slot();
	p.ownerId = bank.owner();
	p.wantedOutputs = 3;
	p.contour = WaveformContour::Signed;
	p.gain = 1.f;
	p.offset = 0.f;
	videoBusPublishWaveformSampler(sampler.id(), p);

	Fixture fixture;
	fixture.select(sampler.voltage());
	fixture.deliver();
	check(fixture.out(Probe::LUMA_OUTPUT) == 0.f && fixture.out(Probe::FRAME_OUTPUT) == 10.f,
		"Probe sees an exact black picture before the first waveform capture");
	fixture.run(48);
	bank.start(24, kRate);
	for (int i = 0; i < 24; ++i) bank.push(0.25f);
	p.captureId = bank.capture();
	videoBusPublishWaveformSampler(sampler.id(), p);
	fixture.deliver();
	const float expected = 10.f * 64.f / 255.f;
	check(std::abs(fixture.out(Probe::LUMA_OUTPUT) - expected) < 1e-4f &&
		fixture.out(Probe::FRAME_OUTPUT) == 10.f, "Probe samples the completed waveform through the byte picture");
	fixture.select(static_cast<float>(contour));
	fixture.deliver();
	check(fixture.out(Probe::LUMA_OUTPUT) == 0.f && fixture.out(Probe::FRAME_OUTPUT) == 10.f,
		"Probe reads the selected contour and clips its signed distance at black");
}

} // namespace

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	auto& renderer = renderService();
	renderer.setTickSource(tickSource);
	renderer.setTimeSource(timeSource);
	renderer.setThreadAutoStart(false);
	testOldPreset();
	testMode(false, false);
	testMode(true, false);
	testMode(false, true);
	for (bool threaded : {false, true})
		for (bool precise : {false, true}) testWaveformProbe(threaded, precise);
	renderer.clear();
	rack::contextSet(nullptr);
	std::printf("video_probe_module_test: %d failures\n", failures);
	return failures ? 1 : 0;
}
