#include "../src/FreezeFrame.cpp"
#include "../src/FrameDelay.cpp"
#include "../src/BusMixer.cpp"
#include "video_external_frame.hpp"
#include "video_graph_renderer.hpp"

#include <algorithm>
#include <array>
#include <cstdio>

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

void captures() {
	Source source;
	source.publish(40);
	FreezeFrame freeze;
	freeze.model = modelFreezeFrame;
	freeze.params[FreezeFrame::HOLD_PARAM].setValue(1.f);
	auto& trig = freeze.inputs[FreezeFrame::TRIG_INPUT];
	auto& clear = freeze.params[FreezeFrame::CLEAR_PARAM];
	Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	auto step = [&] { freeze.process(args); ++args.frame; };
	auto gate = [&](float value) { patch(trig, value); step(); };
	VideoGraphRenderer renderer;
	auto red = [&] {
		const auto& frame = renderer.renderBus(freeze.videoBus.id(), 32, 24);
		return frame.empty() ? -1 : static_cast<int>(frame[0]);
	};

	gate(5.f);
	check(red() == 40, "a startup high gate captures on the first render");
	source.publish(160);
	check(red() == 40, "held picture stays after the live source changes");
	clear.setValue(1.f);
	step();
	clear.setValue(0.f);
	step();
	check(red() == 160, "one-sample CLEAR between renders releases the picture");
	source.publish(180);
	check(red() == 180, "held trigger across CLEAR cannot restore the picture");

	trig.channels = 0;
	step();
	gate(5.f);
	check(red() == 180, "reconnected high trigger captures");
	source.publish(200);
	check(red() == 180, "reconnected trigger actually stored the previous picture");
	videoBusClear(source.bus.id());
	clear.setValue(1.f);
	step();
	clear.setValue(0.f);
	step();
	gate(0.f);
	gate(5.f);
	check(red() == -1, "full hold still requires an active video source");
	source.publish(210);
	step();
	check(red() == 210, "CLEAR works without a source");
	source.publish(220);
	check(red() == 220, "a trigger without a source is discarded");

	clear.setValue(1.f);
	step();
	gate(0.f);
	gate(5.f);
	check(freeze.captureCounter == 0, "a new edge while CLEAR is held is suppressed");
	clear.setValue(0.f);
	gate(0.f);
	gate(5.f);
	source.publish(230);
	check(red() == 230, "post-CLEAR request uses the next render, even if CLEAR never rendered");
	source.publish(240);
	check(red() == 230, "new picture after CLEAR is held");
	freeze.onReset({});
	freeze.params[FreezeFrame::HOLD_PARAM].setValue(1.f);
	step();
	check(red() == 240 && freeze.captureCounter == 0, "Initialize forgets the picture without retriggering a held gate");
	gate(0.f);

	gate(5.f);
	check(red() == 240, "capture after Initialize");
	source.publish(250);
	auto* json = freeze.toJson();
	freeze.fromJson(json);
	json_decref(json);
	gate(0.f);
	check(red() == 250, "loading resets the store");
	freeze.params[FreezeFrame::STROBE_PARAM].setValue(0.001f);
	freeze.strobePhase = 0.5;
	step();
	check(freeze.strobePhase > 0.5, "0.001 Hz strobe advances from half phase at 48 kHz");
	freeze.strobePhase = 1.0 - 1e-9;
	step();
	check(freeze.captureCounter == 1, "slow strobe requests a capture on wrap");

	freeze.onBypass({});
	freeze.processBypass(args);
	check(!videoBusIsActive(freeze.videoBus.id()) && freeze.outputs[0].getVoltage() == source.bus.voltage()
		&& freeze.lights[FreezeFrame::SIGNAL_LIGHT].getBrightness() == 0.f, "open-input bypass clears own bus and forwards bus 1");
	VideoBusOwner cabled;
	patch(freeze.inputs[0], cabled.voltage());
	freeze.processBypass(args);
	check(freeze.outputs[0].getVoltage() == cabled.voltage(), "cabled bypass forwards the exact input token");
}

void ownership() {
	uint64_t oldGeneration = 0;
	int slot = freezeFrameAllocateSlot(oldGeneration);
	const std::vector<unsigned char> oldPicture {40, 40, 40, 255};
	const std::vector<unsigned char> picture {160, 160, 160, 255};
	check(freezeFrameCaptureIfNew(slot, oldGeneration, 1, oldPicture, 1, 1), "original generation can capture");
	freezeFrameReleaseSlot(slot);
	uint64_t generation = 0;
	check(freezeFrameAllocateSlot(generation) == slot, "released slot is reused");
	check(!freezeFrameCaptureIfNew(slot, oldGeneration, 50, oldPicture, 1, 1)
		&& freezeFrameInvalidate(slot, oldGeneration) == 0, "late capture and clear cannot touch a reused slot");
	check(freezeFrameCaptureIfNew(slot, generation, 2, picture, 1, 1)
		&& !freezeFrameCaptureIfNew(slot, generation, 1, oldPicture, 1, 1), "a late render cannot replace a newer capture");
	const auto held = freezeFrameReadShared(slot, generation);
	check(held && held->rgba == picture && !freezeFrameReadShared(slot, oldGeneration), "only the current owner reads its capture");
	const uint64_t cleared = freezeFrameInvalidate(slot, generation);
	check(!freezeFrameReadShared(slot, cleared)
		&& !freezeFrameCaptureIfNew(slot, generation, 3, oldPicture, 1, 1), "CLEAR invalidates old in-flight capture requests");
	freezeFrameReleaseSlot(slot);
}

void routing() {
	Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	{
		FreezeFrame freeze;
		freeze.process(args);
		check(!videoBusIsActive(freeze.videoBus.id()), "open input defaults to empty when it owns bus 1");
		patch(freeze.inputs[0], freeze.videoBus.voltage());
		freeze.process(args);
		VideoGraphRenderer renderer;
		renderer.renderBus(freeze.videoBus.id(), 32, 24);
		check(renderer.hasCycle() && freeze.lights[FreezeFrame::SIGNAL_LIGHT].getBrightness() == 0.f,
			"explicit self patch reaches CYCLE with SIG off");
	}
	Source source;
	source.publish(160);
	for (bool freezeAfterDelay : {false, true}) {
		std::array<int, 3> order {0, 1, 2};
		do {
			FreezeFrame freeze;
			FrameDelay delay;
			BusMixer mixer;
			Module* modules[] {&mixer, &delay, &freeze};
			mixer.params[BusMixer::MIX_PARAM].setValue(1.f);
			patch(mixer.inputs[BusMixer::BUS_A_INPUT], freezeAfterDelay ? freeze.videoBus.voltage() : delay.videoBus.voltage());
			patch(mixer.inputs[BusMixer::BUS_B_INPUT], source.bus.voltage());
			patch(freeze.inputs[0], freezeAfterDelay ? delay.videoBus.voltage() : mixer.videoBus.voltage());
			patch(delay.inputs[0], freezeAfterDelay ? mixer.videoBus.voltage() : freeze.videoBus.voltage());
			for (int sample = 0; sample < 8; ++sample) {
				for (int index : order) modules[index]->process(args);
				++args.frame;
			}
			VideoGraphRenderer renderer;
			const auto& output = renderer.renderBus(mixer.videoBus.id(), 32, 24);
			check(!output.empty() && output[0] == 160 && !renderer.hasCycle()
				&& freeze.lights[FreezeFrame::SIGNAL_LIGHT].getBrightness() > 0,
				"live B starts both delayed return orders in every process schedule");
		} while (std::next_permutation(order.begin(), order.end()));
	}

	std::vector<int> buses;
	while (int id = videoBusAllocate()) buses.push_back(id);
	std::array<int, kFreezeFrameSlotCount> slots {};
	for (int& slot : slots) {
		uint64_t generation;
		slot = freezeFrameAllocateSlot(generation);
	}
	FreezeFrame freeze;
	args.frame = 0;
	freeze.process(args);
	check(freeze.freezeSlotId == 0 && freeze.outputs[0].getVoltage() == 0.f
		&& freeze.lights[FreezeFrame::SIGNAL_LIGHT].getBrightness() == 0.f, "exhaustion leaves both resources unavailable and SIG off");
	const int bus = buses.back();
	buses.pop_back();
	videoBusRelease(bus);
	args.frame = 256;
	freeze.process(args);
	check(freeze.freezeSlotId == 0 && freeze.videoBus.id() == bus && videoBusIsActive(bus),
		"the reclaimed bus passes live video while the store is exhausted");
	freezeFrameReleaseSlot(slots.back());
	args.frame = 512;
	freeze.process(args);
	check(freeze.freezeSlotId == slots.back(), "Freeze Frame retries and claims a released store slot");
	slots.back() = 0;
	for (int slot : slots) freezeFrameReleaseSlot(slot);
	for (int id : buses) videoBusRelease(id);
}
}

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	Plugin plugin;
	plugin.slug = "VideoResearchUnit";
	modelFreezeFrame->plugin = &plugin;
	plugin.models.push_back(modelFreezeFrame);
	rack::plugin::plugins.push_back(&plugin);
	captures();
	ownership();
	routing();
	std::printf("freeze_frame_module_test: %d failures\n", failures);
	return failures != 0;
}
