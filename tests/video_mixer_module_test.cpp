// Drive the same menu action Rack dispatches while its audio thread publishes mixer nodes.
#include "../src/VideoMixer.cpp"
#include "../src/BusMixer.cpp"
#include "../src/FrameDelay.cpp"
#include "../src/Focus.cpp"
#include <array>
#include <limits>
#include <atomic>
#include <cstdio>
#include <memory>
#include <thread>

Plugin* pluginInstance = nullptr;

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	context.event = new rack::widget::EventState;
	rack::contextSet(&context);

	VideoBusOwner source;
	videoBusPublishShapes(source.id(), ShapesParams{});
	VideoMixer mixer;
	mixer.inputs[VideoMixer::PICTURE_INPUT].channels = 1;
	mixer.inputs[VideoMixer::PICTURE_INPUT].setVoltage(source.voltage());
	mixer.params[VideoMixer::ALL_PARAM].setValue(1.f);
	std::unique_ptr<ui::MenuItem> item(VideoMixerWidget::averageMenuItem(&mixer));
	auto toggle = [&]() { item->onAction(rack::event::Action{}); };
	rack::engine::Module::ProcessArgs args{};
	args.sampleRate = 48000.f;
	args.sampleTime = 1.f / args.sampleRate;
	auto publishes = [&](bool average) {
		mixer.process(args);
		VideoBusNode node;
		return videoBusReadNode(mixer.videoBus.id(), node) && node.type == VideoBusNodeType::VideoMixer
			&& node.videoMixer.mode == 3 && node.videoMixer.average == average;
	};
	int failures = 0;
	auto check = [&](bool passed, const char* message) {
		if (!passed) {
			++failures;
			std::fprintf(stderr, "FAIL: %s\n", message);
		}
	};

	json_t* legacy = json_object();
	mixer.dataFromJson(legacy);
	json_decref(legacy);
	check(publishes(false), "a fresh mixer loading old patch data adds");
	toggle();
	check(publishes(true), "the menu switches the published node to averaging");
	json_t* saved = mixer.dataToJson();
	check(json_is_true(json_object_get(saved, "allAverages")), "averaging saves under its original key");
	toggle();
	check(publishes(false), "the menu switches back to addition");
	json_t* added = mixer.dataToJson();
	check(json_is_false(json_object_get(added, "allAverages")), "addition saves as false");
	mixer.dataFromJson(saved);
	check(publishes(true), "saved averaging reaches the bus");
	mixer.dataFromJson(added);
	check(publishes(false), "saved addition reaches the bus");
	json_decref(saved);
	json_decref(added);

	// The handshake only starts the two loops. There is deliberately no ordering between
	// menu actions and process() until join(), as in a running patch.
	std::atomic<bool> ready{false};
	std::atomic<bool> start{false};
	std::thread audio([&]() {
		rack::contextSet(&context);
		ready.store(true);
		while (!start.load()) std::this_thread::yield();
		for (args.frame = 0; args.frame < 12000; ++args.frame) mixer.process(args);
	});
	while (!ready.load()) std::this_thread::yield();
	start.store(true);
	for (int i = 0; i < 12001; ++i) {
		toggle();
		if (i % 16 == 0) std::this_thread::yield();
	}
	audio.join();
	check(publishes(true), "an odd number of menu actions leaves averaging on");
	auto patch = [](Input& input, float voltage) {
		input.channels = 1;
		input.setVoltage(voltage);
	};
	auto gate = [&](int input) { return mixer.outputs[VideoMixer::LIVE_OUTPUT + input].getVoltage(); };
	for (int i = 0; i < kVideoMixerInputs; ++i) {
		mixer.inputs[VideoMixer::PICTURE_INPUT + i].channels = 0;
	}
	mixer.params[VideoMixer::ALL_PARAM].setValue(0.f);
	mixer.process(args);
	check(!videoBusIsActive(mixer.videoBus.id()) && gate(0) == 0.f, "an empty mixer never raises A LIVE");

	// A is already publishing when the saved sources arrive a few samples later.
	VideoBusOwner delayedNext;
	patch(mixer.inputs[VideoMixer::PICTURE_INPUT], source.voltage());
	patch(mixer.inputs[VideoMixer::PICTURE_INPUT + 3], delayedNext.voltage());
	json_t* restored = json_pack("{s:i,s:i}", "onAir", 2, "next", 3);
	mixer.dataFromJson(restored);
	mixer.process(args);
	VideoBusNode recalled;
	check(videoBusReadNode(mixer.videoBus.id(), recalled) && recalled.videoMixer.onAir == 2
		&& recalled.videoMixer.inputBus[2] == 0 && mixer.state.next == 3 && gate(2) == 0.f,
		"startup keeps the saved pair and an absent live input reads as black without a tally");
	videoBusPublishShapes(delayedNext.id(), ShapesParams{});
	mixer.process(args);
	check(mixer.state.next == 3 && mixer.lights[VideoMixer::PICTURE_LIGHT + 6].getBrightness() > 0.f, "saved next tallies when its picture arrives");
	videoBusClear(delayedNext.id());
	mixer.process(args);
	check(mixer.state.next == 0 && mixer.lights[VideoMixer::PICTURE_LIGHT + 6].getBrightness() == 0.f,
		"idle next moves and its old tally clears when the picture disappears");
	mixer.dataFromJson(restored);
	for (int i = 0; i < 2500; ++i) mixer.process(args);
	check(mixer.state.next == 0, "startup grace expires for a source that never publishes");
	json_decref(restored);

	mixer.state.mix = 0.4f;
	mixer.state.take = 0.4;
	mixer.state.taking = true;
	mixer.state.flipped = true;
	mixer.state.armed = false;
	legacy = json_object();
	mixer.dataFromJson(legacy);
	json_decref(legacy);
	check(!mixer.state.taking && mixer.state.take == 0.0 && mixer.state.mix == 0.f
		&& !mixer.state.flipped && mixer.state.armed && mixer.state.onAir == 0 && mixer.state.next == 1
		&& !mixer.allAverages, "legacy recall restores defaults and ends an in-progress take");
	mixer.allAverages = true;
	mixer.onReset({});
	check(!mixer.allAverages, "Initialize restores addition");

	patch(mixer.inputs[VideoMixer::PICTURE_INPUT + 1], source.voltage());
	mixer.params[VideoMixer::ALL_PARAM].setValue(1.f);
	mixer.params[VideoMixer::LEVEL_PARAM + 1].setValue(0.f);
	mixer.process(args);
	check(gate(0) == 10.f && gate(1) == 10.f && gate(2) == 0.f, "ALL tallies available pictures at any LEVEL");
	mixer.onBypass({});
	check(!videoBusIsActive(mixer.videoBus.id()) && gate(0) == 0.f && gate(1) == 0.f
		&& mixer.outputs[VideoMixer::VIDEO_BUS_OUTPUT].getVoltage() == 0.f
		&& mixer.lights[VideoMixer::ALL_LIGHT].getBrightness() == 0.f, "bypass clears the published picture, gates and lights");
	patch(mixer.inputs[VideoMixer::PICTURE_INPUT + 2], mixer.videoBus.voltage());
	mixer.process(args);
	check(gate(2) == 0.f, "a direct self patch stays absent even in ALL");
	mixer.processBypass(args);
	check(!videoBusIsActive(mixer.videoBus.id()) && gate(0) == 0.f, "bypassed processing clears stale publication");
	check(videoMixerInputFromVolts(std::numeric_limits<float>::infinity()) == 3
		&& videoMixerInputFromVolts(std::numeric_limits<float>::max()) == 3
		&& videoMixerShiftedHue(0.25f, std::numeric_limits<float>::infinity()) == 0.25f, "extreme CV cannot overflow NEXT or poison hue");

	// Try every audio processing order for both placements of the delay.
	for (bool delayFirst : {false, true}) {
		std::array<int, 3> order{0, 1, 2};
		do {
			BusMixer busMixer;
			VideoMixer videoMixer;
			FrameDelay delay;
			patch(busMixer.inputs[BusMixer::BUS_B_INPUT], source.voltage());
			patch(busMixer.inputs[BusMixer::BUS_A_INPUT], delayFirst ? videoMixer.videoBus.voltage() : delay.videoBus.voltage());
			patch(videoMixer.inputs[VideoMixer::PICTURE_INPUT], delayFirst ? delay.videoBus.voltage() : busMixer.videoBus.voltage());
			patch(delay.inputs[FrameDelay::VIDEO_BUS_INPUT], delayFirst ? busMixer.videoBus.voltage() : videoMixer.videoBus.voltage());
			Module* modules[] = {&busMixer, &videoMixer, &delay};
			for (int tick = 0; tick < 12; ++tick) {
				for (int index : order) modules[index]->process(args);
			}
			check(videoBusIsActive(busMixer.videoBus.id()) && videoBusIsActive(videoMixer.videoBus.id())
				&& videoBusIsActive(delay.videoBus.id()), "a live B seeds its delayed Video Mixer return in any process order");
		} while (std::next_permutation(order.begin(), order.end()));
	}
	{
		std::vector<int> slots;
		for (int id = videoBusAllocate(0); id != 0; id = videoBusAllocate(0)) slots.push_back(id);
		VideoMixer waiting;
		patch(waiting.inputs[VideoMixer::PICTURE_INPUT], source.voltage());
		waiting.process(args);
		check(waiting.videoBus.id() == 0 && waiting.outputs[VideoMixer::LIVE_OUTPUT].getVoltage() == 0.f,
			"an exhausted pool cannot publish or raise gates");
		videoBusRelease(slots.back());
		slots.pop_back();
		args.frame = 256;
		waiting.process(args);
		check(videoBusIsActive(waiting.videoBus.id()), "the mixer claims a newly available bus");
		for (int id : slots) videoBusRelease(id);
	}

	{
		BusMixer busMixer;
		FrameDelay first, second;
		Focus near, middle, far;
		Module* chain[] = {&first, &second, &near, &middle, &far};
		const int buses[] = {busMixer.videoBus.id(), first.videoBus.id(), second.videoBus.id(),
			near.videoBus.id(), middle.videoBus.id(), far.videoBus.id()};
		for (int i = 0; i < 5; ++i) patch(chain[i]->inputs[0], static_cast<float>(buses[i]));
		patch(busMixer.inputs[BusMixer::BUS_A_INPUT], far.videoBus.voltage());
		patch(busMixer.inputs[BusMixer::BUS_B_INPUT], source.voltage());
		for (int sample = 0; sample < 8; ++sample) {
			busMixer.process(args);
			for (int i = 4; i >= 0; --i) chain[i]->process(args);
		}
		check(videoBusIsActive(busMixer.videoBus.id()) && videoBusIsActive(far.videoBus.id()),
			"a live B starts a cold return through two delays and three processors");
		videoBusPublishWaitingProcessor(far.videoBus.id(), middle.videoBus.id());
		videoBusPublishWaitingProcessor(middle.videoBus.id(), busMixer.videoBus.id());
		check(!videoBusIsWaitingDelayedReturn(far.videoBus.id(), busMixer.videoBus.id()),
			"a dormant processor chain without a delay cannot seed a mixer");
		videoBusPublishWaitingFrameDelay(middle.videoBus.id(), far.videoBus.id());
		check(!videoBusIsWaitingDelayedReturn(far.videoBus.id(), busMixer.videoBus.id()),
			"a separate delay cycle cannot seed a mixer");
	}
	{
		FrameDelay delay;
		auto& frames = delay.params[FrameDelay::FRAMES_PARAM];
		frames.setValue(3.f);
		check(delay.paramQuantities[FrameDelay::FRAMES_PARAM]->getString() == "Frames: 3 frames (50 ms)",
			"FRAMES displays the frame unit once and includes milliseconds");
		patch(delay.inputs[FrameDelay::VIDEO_BUS_INPUT], source.voltage());
		patch(delay.inputs[FrameDelay::FRAMES_INPUT], std::numeric_limits<float>::quiet_NaN());
		delay.process(args);
		VideoBusNode node;
		check(videoBusReadNode(delay.videoBus.id(), node) && node.frameDelay.frames == 3,
			"nonfinite FRAMES CV leaves the knob value intact");
		delay.onBypass(Module::BypassEvent{});
		check(!videoBusIsActive(delay.videoBus.id()), "entering bypass clears stale delay publication");
		delay.processBypass(args);
		check(delay.outputs[FrameDelay::VIDEO_BUS_OUTPUT].getVoltage() == source.voltage()
			&& delay.lights[FrameDelay::SIGNAL_LIGHT].getBrightness() == 0.f,
			"bypass sends the input token dry and turns SIG off");
	}
	{
		std::vector<int> rings;
		std::vector<int> buses;
		for (int id = frameRingAllocateSlot(); id != 0; id = frameRingAllocateSlot()) rings.push_back(id);
		for (int id = videoBusAllocate(); id != 0; id = videoBusAllocate()) buses.push_back(id);
		FrameDelay delay;
		patch(delay.inputs[FrameDelay::VIDEO_BUS_INPUT], source.voltage());
		delay.process(args);
		check(delay.videoBus.id() == 0 && delay.ringId() == 0
			&& delay.lights[FrameDelay::SIGNAL_LIGHT].getBrightness() == 0.f,
			"an exhausted delay remains dark");
		videoBusRelease(buses.back());
		buses.pop_back();
		args.frame += 256;
		delay.process(args);
		check(delay.videoBus.id() > 0 && !videoBusIsActive(delay.videoBus.id())
			&& delay.lights[FrameDelay::SIGNAL_LIGHT].getBrightness() == 0.f,
			"a bus alone does not let the delay publish");
		frameRingReleaseSlot(rings.back());
		rings.pop_back();
		args.frame += 256;
		delay.process(args);
		check(delay.ringId() > 0 && videoBusIsActive(delay.videoBus.id()),
			"the live input is delayed after both resources become available");
		for (int id : rings) frameRingReleaseSlot(id);
		for (int id : buses) videoBusRelease(id);
	}

	std::printf("Video Mixer menu and patch settings: %d failures\n", failures);
	return failures ? 1 : 0;
}
