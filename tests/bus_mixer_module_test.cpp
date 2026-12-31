// Exercise Rack port tokens and module process order, as well as the resulting renderer status.
#include "../src/BusMixer.cpp"
#include "../src/DeflectionYoke.cpp"
#include "../src/FrameDelay.cpp"
#include "../src/Ramps.cpp"
#include "video_graph_renderer.hpp"

#include <cstdio>

Plugin* pluginInstance = nullptr;

namespace {

int failures = 0;

void check(bool condition, const char* message) {
	if (!condition) {
		++failures;
		std::fprintf(stderr, "FAIL: %s\n", message);
	}
}

void connect(Input& input, float voltage) {
	input.channels = 1;
	input.setVoltage(voltage);
}

constexpr int kWidth = 64;
constexpr int kHeight = 48;

VideoGraphRenderer::Status status(int bus) {
	VideoGraphRenderer renderer;
	VideoGraphRenderer::Frame out;
	renderer.beginPass();
	return renderer.renderBusInPass(bus, kWidth, kHeight, out);
}

void testLoop(bool delayFirst) {
	BusMixer mixer;
	Ramps source;
	FrameDelay delay;
	const int mixBus = mixer.videoBus.id();
	const int sourceBus = source.videoBus.id();
	const int delayBus = delay.videoBus.id();
	Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	mixer.params[BusMixer::MIX_PARAM].setValue(1.f);
	for (auto* module : {static_cast<Module*>(&mixer), static_cast<Module*>(&source), static_cast<Module*>(&delay)})
		module->outputs[0].channels = 1;

	// On the first sample the cables may still carry 0 V.
	connect(delay.inputs[FrameDelay::VIDEO_BUS_INPUT], 0.f);
	connect(mixer.inputs[BusMixer::BUS_A_INPUT], 0.f);
	source.process(args);
	mixer.process(args);
	delay.process(args);
	check(!videoBusIsActive(mixBus) && !videoBusIsActive(delayBus), "zero tokens leave both outputs empty");

	connect(delay.inputs[FrameDelay::VIDEO_BUS_INPUT], mixer.outputs[0].getVoltage());
	connect(mixer.inputs[BusMixer::BUS_A_INPUT], delay.outputs[0].getVoltage());
	delay.process(args);
	mixer.process(args);
	check(status(delayBus) == VideoGraphRenderer::Status::Empty && status(mixBus) == VideoGraphRenderer::Status::Empty,
		"a loop without a live B leaves both outputs empty");

	connect(mixer.inputs[BusMixer::BUS_B_INPUT], source.outputs[0].getVoltage());
	for (int sample = 0; sample < 3; ++sample) {
		if (delayFirst) delay.process(args);
		mixer.process(args);
		if (!delayFirst) delay.process(args);
	}

	VideoGraphRenderer renderer;
	const auto expected = renderer.renderBus(sourceBus, kWidth, kHeight);
	const auto& initialDelay = renderer.renderBus(delayBus, kWidth, kHeight);
	bool black = initialDelay.size() == expected.size();
	for (size_t i = 0; i < initialDelay.size(); ++i)
		black = black && initialDelay[i] == (i % 4u == 3u ? 255 : 0);
	check(black && renderer.hasSignal(), "the waiting delay starts with an opaque black picture");
	check(renderer.renderBus(mixBus, kWidth, kHeight) == expected && renderer.hasSignal() && !renderer.hasCycle(),
		"the cold loop starts and MIX 1 shows the live Ramps");
	for (args.frame = 1; args.frame <= 801; ++args.frame) delay.process(args);
	check(renderer.renderBus(delayBus, kWidth, kHeight) == expected && renderer.hasSignal(),
		"the delay stores the loop's first picture");

	// An empty A or a delay listening to someone else must not bootstrap the mixer.
	videoBusClear(mixBus);
	VideoBusOwner silent;
	connect(delay.inputs[FrameDelay::VIDEO_BUS_INPUT], silent.voltage());
	delay.process(args);
	mixer.process(args);
	check(status(delayBus) == VideoGraphRenderer::Status::Empty && status(mixBus) == VideoGraphRenderer::Status::Empty,
		"a stand-alone delay with a silent source does not activate a mixer with live B");

	connect(delay.inputs[FrameDelay::VIDEO_BUS_INPUT], mixer.videoBus.voltage());
	delay.process(args);
	check(videoBusIsWaitingFrameDelay(delayBus, mixBus), "the patched inactive delay records its source");
	delay.inputs[FrameDelay::VIDEO_BUS_INPUT].channels = 0;
	delay.process(args);
	check(!videoBusIsWaitingFrameDelay(delayBus, mixBus), "disconnect clears the dormant routing hint");
}

void testYokeLoop(bool delayFirst, bool mixerFirst) {
	BusMixer mixer;
	DeflectionYoke yoke;
	FrameDelay delay;
	VideoBusOwner source;
	videoBusPublishRamps(source.id(), RampsParams {});
	mixer.params[BusMixer::MIX_PARAM].setValue(1.f);
	connect(mixer.inputs[BusMixer::BUS_B_INPUT], source.voltage());
	connect(mixer.inputs[BusMixer::BUS_A_INPUT], delayFirst ? yoke.videoBus.voltage() : delay.videoBus.voltage());
	connect(yoke.inputs[DeflectionYoke::VIDEO_BUS_INPUT], delayFirst ? delay.videoBus.voltage() : mixer.videoBus.voltage());
	connect(delay.inputs[FrameDelay::VIDEO_BUS_INPUT], delayFirst ? mixer.videoBus.voltage() : yoke.videoBus.voltage());
	Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	for (; args.frame < 4; ++args.frame) {
		if (mixerFirst) mixer.process(args);
		yoke.process(args);
		delay.process(args);
		if (!mixerFirst) mixer.process(args);
	}
	VideoGraphRenderer renderer;
	const auto expected = renderer.renderBus(source.id(), kWidth, kHeight);
	check(renderer.renderBus(mixer.videoBus.id(), kWidth, kHeight) == expected &&
		renderer.hasSignal() && !renderer.hasCycle(), "a cold mixer return starts through Yoke and Frame Delay");
}

void testCyclesAndFallback() {
	BusMixer mixer; // owns bus 1
	VideoBusOwner blank;
	Ramps source;
	Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	const int out = mixer.videoBus.id();

	source.process(args);
	connect(mixer.inputs[BusMixer::BUS_B_INPUT], source.videoBus.voltage());
	mixer.process(args);
	check(status(out) == VideoGraphRenderer::Status::Empty, "unpatched A resolving to the mixer's own bus 1 is empty");

	connect(mixer.inputs[BusMixer::BUS_A_INPUT], mixer.videoBus.voltage());
	mixer.process(args);
	check(status(out) == VideoGraphRenderer::Status::Cycle, "an explicit self-patch on A reports Cycle");

	connect(mixer.inputs[BusMixer::BUS_A_INPUT], source.videoBus.voltage());
	connect(mixer.inputs[BusMixer::BUS_B_INPUT], mixer.videoBus.voltage());
	mixer.process(args);
	check(status(out) == VideoGraphRenderer::Status::Cycle, "an explicit self-patch on B still reports Cycle");

	connect(mixer.inputs[BusMixer::BUS_B_INPUT], blank.voltage());
	mixer.process(args);
	VideoGraphRenderer renderer;
	const auto expected = renderer.renderBus(source.videoBus.id(), kWidth, kHeight);
	check(renderer.renderBus(out, kWidth, kHeight) == expected && renderer.hasSignal(), "empty B passes A through");
	mixer.inputs[BusMixer::BUS_B_INPUT].channels = 0;
	mixer.process(args);
	check(renderer.renderBus(out, kWidth, kHeight) == expected && renderer.hasSignal(), "unpatched B passes A through");

	connect(mixer.inputs[BusMixer::BUS_A_INPUT], blank.voltage());
	connect(mixer.inputs[BusMixer::BUS_B_INPUT], source.videoBus.voltage());
	mixer.process(args);
	check(status(out) == VideoGraphRenderer::Status::Empty, "a silent A with a live B remains empty");
}

void testHintReuse() {
	VideoBusOwner source;
	int delayBus = 0;
	{
		FrameDelay delay;
		delayBus = delay.videoBus.id();
		connect(delay.inputs[FrameDelay::VIDEO_BUS_INPUT], source.voltage());
		delay.process({48000.f, 1.f / 48000.f, 0});
		check(videoBusIsWaitingFrameDelay(delayBus, source.id()), "the dormant delay records its patched source");
	}
	VideoBusOwner replacement;
	check(replacement.id() == delayBus && !videoBusIsWaitingFrameDelay(replacement.id(), source.id()),
		"reusing a released bus never inherits a delay hint");
}

} // namespace

int main() {
	const BusMixerParams defaults;
	check(defaults.busB == 0 && defaults.matteBus == 0, "optional buses default to absent");
	testLoop(false);
	testLoop(true);
	for (bool delayFirst : {false, true})
		for (bool mixerFirst : {false, true}) testYokeLoop(delayFirst, mixerFirst);
	testCyclesAndFallback();
	testHintReuse();
	std::printf("Bus Mixer module: %d failures\n", failures);
	return failures ? 1 : 0;
}
