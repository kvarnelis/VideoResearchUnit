#include "../src/Rotator.cpp"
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

void notchIdentity() {
	Source source;
	constexpr int width = 640;
	constexpr int height = 480;
	const std::vector<unsigned char> white(width * height * 4, 255);
	videoExternalFramePublish(source.slot, white.data(), width, height, 0.0);
	videoBusPublishExternalFrame(source.bus.id(), source.slot);
	for (int step : {1, 3}) {
		for (float glide : {0.f, 0.125f}) {
			Rotator rotator;
			rotator.params[Rotator::STEP_PARAM].setValue(step);
			rotator.params[Rotator::GLIDE_PARAM].setValue(glide);
			Module::ProcessArgs args {1024.f, 1.f / 1024.f, 0};
			auto gate = [&](float value) {
				patch(rotator.inputs[Rotator::NOTCH_INPUT], value);
				rotator.process(args);
				++args.frame;
			};
			gate(0.f);
			const int pulses = step == 1 ? 1008 : 504;
			for (int i = 0; i < pulses; ++i) {
				gate(5.f);
				gate(0.f);
			}
			if (glide > 0.f) {
				check(rotator.state.notchTarget - rotator.state.notchPos > 1.0, "fast triggers queue full turns");
				for (int i = 0; i < pulses * 128; ++i) gate(0.f);
			}
			VideoGraphRenderer renderer;
			check(renderer.renderBus(rotator.videoBus.id(), width, height) == white,
				"whole turns of 1/6 or 1/12 steps render the original white image with Black edge");
		}
	}
}

void controls() {
	Source source;
	source.publish(255);
	Rotator rotator;
	Module::ProcessArgs args {1024.f, 1.f / 1024.f, 0};
	auto step = [&] { rotator.process(args); ++args.frame; };
	auto control = [&](int input, float voltage) { patch(rotator.inputs[input], voltage); };
	control(Rotator::NOTCH_INPUT, 0.f);
	control(Rotator::RESET_INPUT, 0.f);
	step();
	for (float invalid : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
			-std::numeric_limits<float>::infinity()}) {
		for (int id = Rotator::ANGLE_INPUT; id < Rotator::INPUTS_LEN; ++id) control(id, invalid);
		step();
		VideoBusNode node;
		check(videoBusReadNode(rotator.videoBus.id(), node), "Rotator publishes with nonfinite control CV");
		const auto& p = node.rotator;
		check(p.angle == 0.f && p.zoom == 1.f && p.offsetX == 0.f && p.offsetY == 0.f
			&& p.pivotX == 0.f && p.pivotY == 0.f && p.edge == 0 && p.folds == 1
			&& rotator.shownStep.load() == 2 && rotator.shownGlide.load() == 0.f,
			"every nonfinite CV uses the knob setting");
		check(rotator.state.spin == 0.0 && rotator.state.notchTarget == 0.0, "nonfinite CV does not cause motion");
	}
	control(Rotator::GLIDE_INPUT, 2.5f);
	control(Rotator::STEP_INPUT, 5.f);
	control(Rotator::NOTCH_INPUT, 5.f);
	step();
	check(rotator.state.notchTarget == 0.25 && rotator.state.notchRate == 0.5,
		"a notch samples STEP and GLIDE CV");
	control(Rotator::GLIDE_INPUT, 0.f);
	control(Rotator::STEP_INPUT, 0.f);
	step();
	check(rotator.state.notchTarget == 0.25 && rotator.state.notchRate == 0.5,
		"changing STEP and GLIDE with NOTCH held leaves the current glide alone");
	control(Rotator::NOTCH_INPUT, 0.f);
	step();
	control(Rotator::ANGLE_INPUT, 2.5f);
	control(Rotator::SPIN_INPUT, 5.f);
	control(Rotator::NOTCH_INPUT, 5.f);
	control(Rotator::RESET_INPUT, 5.f);
	step();
	VideoBusNode node;
	check(videoBusReadNode(rotator.videoBus.id(), node) && node.rotator.angle == 0.25f
		&& rotator.state.spin == 0.0 && rotator.state.notchTarget == 0.0 && rotator.state.notchPos == 0.0,
		"RESET has priority and clears queued motion while ANGLE still applies");
	step();
	check(rotator.state.spin > 0.0 && rotator.state.notchTarget == 0.0,
		"SPIN resumes with RESET held and the simultaneous NOTCH is consumed");
}

void routing() {
	Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	{
		Rotator rotator;
		rotator.process(args);
		check(!videoBusIsActive(rotator.videoBus.id()), "open input defaults to empty when it owns bus 1");
		patch(rotator.inputs[0], rotator.videoBus.voltage());
		rotator.process(args);
		VideoGraphRenderer renderer;
		renderer.renderBus(rotator.videoBus.id(), 32, 24);
		check(renderer.hasCycle() && rotator.lights[Rotator::SIGNAL_LIGHT].getBrightness() == 0.f,
			"explicit self patch reaches CYCLE with SIG off");
	}
	Source source;
	source.publish(160);
	for (bool rotatorAfterDelay : {false, true}) {
		std::array<int, 3> order {0, 1, 2};
		do {
			Rotator rotator;
			FrameDelay delay;
			BusMixer mixer;
			Module* modules[] {&mixer, &delay, &rotator};
			mixer.params[BusMixer::MIX_PARAM].setValue(1.f);
			patch(mixer.inputs[BusMixer::BUS_A_INPUT], rotatorAfterDelay ? rotator.videoBus.voltage() : delay.videoBus.voltage());
			patch(mixer.inputs[BusMixer::BUS_B_INPUT], source.bus.voltage());
			patch(rotator.inputs[0], rotatorAfterDelay ? delay.videoBus.voltage() : mixer.videoBus.voltage());
			patch(delay.inputs[0], rotatorAfterDelay ? mixer.videoBus.voltage() : rotator.videoBus.voltage());
			for (int sample = 0; sample < 8; ++sample) {
				for (int index : order) modules[index]->process(args);
				++args.frame;
			}
			VideoGraphRenderer renderer;
			const auto& output = renderer.renderBus(mixer.videoBus.id(), 32, 24);
			check(!output.empty() && output[0] == 160 && !renderer.hasCycle()
				&& rotator.lights[Rotator::SIGNAL_LIGHT].getBrightness() > 0,
				"live B starts both delayed return orders in every process schedule");
		} while (std::next_permutation(order.begin(), order.end()));
	}

	std::vector<int> buses;
	while (int id = videoBusAllocate()) buses.push_back(id);
	Rotator rotator;
	args.frame = 0;
	rotator.process(args);
	check(rotator.outputs[0].getVoltage() == 0.f
		&& rotator.lights[Rotator::SIGNAL_LIGHT].getBrightness() == 0.f, "bus exhaustion leaves output and SIG off");
	const int bus = buses.back();
	buses.pop_back();
	videoBusRelease(bus);
	args.frame = 256;
	rotator.process(args);
	check(rotator.videoBus.id() == bus && videoBusIsActive(bus), "retry claims a released bus and publishes video");

	rotator.onBypass({});
	check(!videoBusIsActive(bus) && rotator.lights[Rotator::SIGNAL_LIGHT].getBrightness() == 0.f,
		"onBypass clears the owned bus and SIG immediately");
	rotator.processBypass(args);
	check(rotator.outputs[0].getVoltage() == source.bus.voltage(), "open-input bypass forwards bus 1");
	patch(rotator.inputs[0], source.bus.voltage() + 0.25f);
	rotator.processBypass(args);
	check(rotator.outputs[0].getVoltage() == source.bus.voltage() + 0.25f, "cabled bypass forwards the exact input voltage");
	rotator.process(args);
	check(videoBusIsActive(bus) && rotator.outputs[0].getVoltage() == bus, "leaving bypass restores the processed bus");
	for (int id : buses) videoBusRelease(id);
}
}

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	Plugin plugin;
	plugin.slug = "VideoResearchUnit";
	modelRotator->plugin = &plugin;
	plugin.models.push_back(modelRotator);
	rack::plugin::plugins.push_back(&plugin);
	notchIdentity();
	controls();
	routing();
	std::printf("rotator_module_test: %d failures\n", failures);
	return failures != 0;
}
