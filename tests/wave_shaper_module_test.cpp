#include "../src/WaveShaper.cpp"
#include "../src/FrameDelay.cpp"
#include "../src/BusMixer.cpp"
#include "video_graph_renderer.hpp"

#include <cstdio>
#include <vector>

Plugin* pluginInstance = nullptr;

namespace {
int failures = 0;

void check(bool ok, const char* message) {
	if (!ok) {
		++failures;
		std::fprintf(stderr, "FAIL: %s\n", message);
	}
}

void patch(Input& input, float volts) {
	input.channels = 1;
	input.setVoltage(volts);
}

Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};

void routing() {
	{
		WaveShaper shaper;
		check(shaper.videoBus.id() == 1, "first module owns bus 1");
		shaper.process(args);
		check(!videoBusIsActive(1) && shaper.lights[0].getBrightness() == 0.f, "open bus 1 stays empty when it is the output");
		patch(shaper.inputs[WaveShaper::VIDEO_BUS_INPUT], shaper.videoBus.voltage());
		shaper.process(args);
		VideoGraphRenderer renderer;
		renderer.renderBus(1, 32, 24);
		check(renderer.hasCycle() && shaper.lights[0].getBrightness() == 0.f, "explicit self patch reaches CYCLE with SIG off");
	}
	VideoBusOwner live;
	videoBusPublishRamps(live.id(), RampsParams {});
	for (bool shaperAfterDelay : {false, true}) {
		for (int order = 0; order < 6; ++order) {
			WaveShaper shaper;
			FrameDelay delay;
			BusMixer mix;
			patch(mix.inputs[BusMixer::BUS_A_INPUT], shaperAfterDelay ? shaper.videoBus.voltage() : delay.videoBus.voltage());
			patch(mix.inputs[BusMixer::BUS_B_INPUT], live.voltage());
			mix.params[BusMixer::MIX_PARAM].setValue(1);
			patch(shaper.inputs[WaveShaper::VIDEO_BUS_INPUT], shaperAfterDelay ? delay.videoBus.voltage() : mix.videoBus.voltage());
			patch(delay.inputs[0], shaperAfterDelay ? mix.videoBus.voltage() : shaper.videoBus.voltage());
			Module* modules[] = {&mix, &shaper, &delay};
			bool stable = true;
			for (int i = 0; i < 64; ++i) {
				for (int k = 0; k < 3; ++k) modules[(order % 3 + k * (order < 3 ? 1 : 2)) % 3]->process(args);
				++args.frame;
				if (i >= 32) stable = stable && videoBusIsActive(shaper.videoBus.id())
					&& videoBusIsActive(delay.videoBus.id()) && videoBusIsActive(mix.videoBus.id());
			}
			VideoGraphRenderer renderer;
			const VideoFrame expected = renderer.renderBus(live.id(), 32, 24);
			const VideoFrame output = renderer.renderBus(mix.videoBus.id(), 32, 24);
			check(!output.empty() && output == expected && stable
				&& shaper.lights[0].getBrightness() > 0.f, "live B starts both delayed loop orders in every schedule");
		}
	}
	{
		WaveShaper shaper;
		BusMixer mix;
		patch(shaper.inputs[WaveShaper::VIDEO_BUS_INPUT], mix.videoBus.voltage());
		patch(mix.inputs[BusMixer::BUS_A_INPUT], shaper.videoBus.voltage());
		patch(mix.inputs[BusMixer::BUS_B_INPUT], live.voltage());
		for (int i = 0; i < 3; ++i) {
			shaper.process(args);
			mix.process(args);
		}
		check(!videoBusIsActive(shaper.videoBus.id()) && !videoBusIsActive(mix.videoBus.id()),
			"processor hint cannot start a loop without delay");
	}
	std::vector<int> claimed;
	while (int id = videoBusAllocate()) claimed.push_back(id);
	WaveShaper shaper;
	args.frame = 0;
	shaper.process(args);
	check(shaper.outputs[0].getVoltage() == 0.f && shaper.lights[0].getBrightness() == 0.f,
		"live bus 1 with no allocated output leaves SIG off");
	const int released = claimed.back();
	claimed.pop_back();
	videoBusRelease(released);
	args.frame = 256;
	shaper.process(args);
	check(shaper.outputs[0].getVoltage() == released && videoBusIsActive(released)
		&& shaper.lights[0].getBrightness() > 0.f, "Wave Shaper claims and publishes on the released bus");
	for (int id : claimed) videoBusRelease(id);
}

void bypass() {
	VideoBusOwner source;
	VideoBusOwner alternate;
	videoBusPublishRamps(source.id(), RampsParams {});
	videoBusPublishWaveShaper(alternate.id(), source.id(), WaveShaperParams {});
	WaveShaper shaper;
	const int outputBus = shaper.videoBus.id();
	shaper.params[WaveShaper::FOLD_PARAM].setValue(1.f);
	for (bool cabled : {false, true}) {
		if (cabled) patch(shaper.inputs[0], alternate.voltage());
		const int inputBus = cabled ? alternate.id() : source.id();
		VideoGraphRenderer renderer;
		const VideoFrame dry = renderer.renderBus(inputBus, 32, 24);
		shaper.process(args);
		const VideoFrame wet = renderer.renderBus(outputBus, 32, 24);
		check(!wet.empty() && wet != dry, "Wave Shaper processes its source before bypass");
		shaper.onBypass({});
		check(!videoBusIsActive(outputBus) && shaper.lights[0].getBrightness() == 0.f,
			"bypass clears the old publication and SIG");
		shaper.processBypass(args);
		const int bypassBus = videoBusIdFromVoltage(shaper.outputs[0].getVoltage());
		check(bypassBus == inputBus && !videoBusIsActive(outputBus) && renderer.renderBus(bypassBus, 32, 24) == dry,
			"bypass forwards the source token with and without a cable");
		shaper.process(args);
		check(shaper.outputs[0].getVoltage() == shaper.videoBus.voltage()
			&& renderer.renderBus(outputBus, 32, 24) == wet, "unbypass resumes processing on the allocated bus");
	}
}
}

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	routing();
	bypass();
	std::printf("wave_shaper_module_test: %d failures\n", failures);
	return failures != 0;
}
