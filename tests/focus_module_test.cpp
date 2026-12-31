#include "../src/Focus.cpp"
#include "../src/FrameDelay.cpp"
#include "../src/BusMixer.cpp"
#include "video_external_frame.hpp"
#include "video_graph_renderer.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>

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

struct Source {
	VideoBusOwner bus;
	int slot = videoExternalFrameAllocate();

	~Source() { videoExternalFrameRelease(slot); }

	void publish(unsigned char level) {
		const unsigned char pixels[] {level, level, level, 255};
		videoExternalFramePublish(slot, pixels, 1, 1, 0.0);
		videoBusPublishExternalFrame(bus.id(), slot);
	}
};

void controls() {
	Source source;
	source.publish(160);
	Focus focus;
	Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	focus.params[Focus::FOCUS_PARAM].setValue(0.25f);
	focus.params[Focus::SMEAR_PARAM].setValue(0.5f);
	focus.params[Focus::SHARP_PARAM].setValue(0.75f);
	focus.params[Focus::CONVERGE_PARAM].setValue(-0.25f);
	focus.params[Focus::MIX_PARAM].setValue(0.75f);

	for (float invalid : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
			-std::numeric_limits<float>::infinity()}) {
		for (int input = Focus::FOCUS_INPUT; input < Focus::INPUTS_LEN; ++input) patch(focus.inputs[input], invalid);
		focus.process(args);
		VideoBusNode node;
		check(videoBusReadNode(focus.videoBus.id(), node) && node.type == VideoBusNodeType::Focus
			&& node.focus.focus == 0.25f && node.focus.smear == 0.5f && node.focus.sharp == 0.75f
			&& node.focus.converge == -0.25f && node.focus.mix == 0.75f,
			"nonfinite CV leaves every knob setting intact");
	}

	patch(focus.inputs[Focus::FOCUS_INPUT], 2.5f);
	patch(focus.inputs[Focus::CONVERGE_INPUT], 2.5f);
	focus.params[Focus::FOCUS_CV_PARAM].setValue(-1.f);
	focus.process(args);
	VideoBusNode node;
	check(videoBusReadNode(focus.videoBus.id(), node) && node.focus.focus == 0.f && node.focus.converge == 0.25f,
		"finite CV retains the FOCUS attenuverter and bipolar CONVERGE scaling");
}

void routing() {
	Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	{
		Focus focus;
		focus.process(args);
		check(!videoBusIsActive(focus.videoBus.id()), "open input defaults to empty when it owns bus 1");
		patch(focus.inputs[0], focus.videoBus.voltage());
		focus.process(args);
		VideoGraphRenderer renderer;
		renderer.renderBus(focus.videoBus.id(), 32, 24);
		check(renderer.hasCycle() && focus.lights[Focus::SIGNAL_LIGHT].getBrightness() == 0.f,
			"explicit self patch reaches CYCLE with SIG off");
	}
	Source source;
	source.publish(160);
	for (bool focusAfterDelay : {false, true}) {
		std::array<int, 3> order {0, 1, 2};
		do {
			Focus focus;
			FrameDelay delay;
			BusMixer mixer;
			Module* modules[] {&mixer, &delay, &focus};
			mixer.params[BusMixer::MIX_PARAM].setValue(1.f);
			patch(mixer.inputs[BusMixer::BUS_A_INPUT], focusAfterDelay ? focus.videoBus.voltage() : delay.videoBus.voltage());
			patch(mixer.inputs[BusMixer::BUS_B_INPUT], source.bus.voltage());
			patch(focus.inputs[0], focusAfterDelay ? delay.videoBus.voltage() : mixer.videoBus.voltage());
			patch(delay.inputs[0], focusAfterDelay ? mixer.videoBus.voltage() : focus.videoBus.voltage());
			for (int sample = 0; sample < 8; ++sample) {
				for (int index : order) modules[index]->process(args);
				++args.frame;
			}
			VideoGraphRenderer renderer;
			const auto& output = renderer.renderBus(mixer.videoBus.id(), 32, 24);
			check(!output.empty() && output[0] == 160 && !renderer.hasCycle()
				&& focus.lights[Focus::SIGNAL_LIGHT].getBrightness() > 0,
				"live B starts both delayed return orders in every process schedule");
		} while (std::next_permutation(order.begin(), order.end()));
	}

	{
		Focus focus;
		BusMixer mixer;
		mixer.params[BusMixer::MIX_PARAM].setValue(1.f);
		patch(mixer.inputs[BusMixer::BUS_A_INPUT], focus.videoBus.voltage());
		patch(mixer.inputs[BusMixer::BUS_B_INPUT], source.bus.voltage());
		patch(focus.inputs[0], mixer.videoBus.voltage());
		for (int sample = 0; sample < 8; ++sample) {
			mixer.process(args);
			focus.process(args);
			++args.frame;
		}
		check(!videoBusIsActive(mixer.videoBus.id()) && !videoBusIsActive(focus.videoBus.id()),
			"waiting Focus cannot start a return loop without a delay");
	}

	{
		Focus focus;
		FrameDelay delay;
		BusMixer mixer;
		videoBusPublishWaitingFrameDelay(delay.videoBus.id(), focus.videoBus.id());
		videoBusPublishFocus(focus.videoBus.id(), mixer.videoBus.id(), FocusParams{});
		check(videoBusIsWaitingDelayedReturn(delay.videoBus.id(), mixer.videoBus.id()),
			"waiting delay recognizes Focus after it has published an active node");
	}

	std::vector<int> buses;
	while (int id = videoBusAllocate()) buses.push_back(id);
	Focus focus;
	args.frame = 0;
	focus.process(args);
	check(focus.outputs[0].getVoltage() == 0.f
		&& focus.lights[Focus::SIGNAL_LIGHT].getBrightness() == 0.f, "bus exhaustion leaves output and SIG off");
	const int bus = buses.back();
	buses.pop_back();
	videoBusRelease(bus);
	args.frame = 256;
	focus.process(args);
	check(focus.videoBus.id() == bus && videoBusIsActive(bus), "retry claims a released bus and publishes video");

	focus.onBypass({});
	check(!videoBusIsActive(bus) && focus.lights[Focus::SIGNAL_LIGHT].getBrightness() == 0.f,
		"onBypass clears the owned bus and SIG immediately");
	focus.processBypass(args);
	check(focus.outputs[0].getVoltage() == source.bus.voltage(), "open-input bypass forwards bus 1");
	patch(focus.inputs[0], source.bus.voltage() + 0.25f);
	focus.processBypass(args);
	check(focus.outputs[0].getVoltage() == source.bus.voltage() + 0.25f, "cabled bypass forwards the exact input voltage");
	focus.process(args);
	check(videoBusIsActive(bus) && focus.outputs[0].getVoltage() == bus, "leaving bypass restores the processed bus");
	for (int id : buses) videoBusRelease(id);
}
}

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	Plugin plugin;
	plugin.slug = "VideoResearchUnit";
	modelFocus->plugin = &plugin;
	plugin.models.push_back(modelFocus);
	rack::plugin::plugins.push_back(&plugin);
	controls();
	routing();
	std::printf("focus_module_test: %d failures\n", failures);
	return failures != 0;
}
