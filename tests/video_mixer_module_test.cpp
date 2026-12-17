// Drive the same menu action Rack dispatches while its audio thread publishes mixer nodes.
#include "../src/VideoMixer.cpp"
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
	std::printf("Video Mixer menu and patch settings: %d failures\n", failures);
	return failures ? 1 : 0;
}
