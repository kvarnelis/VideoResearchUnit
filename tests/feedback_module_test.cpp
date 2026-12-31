// Headless Feedback module check against Rack's real Module/JSON code. No GUI or running Rack.
// The "Fade trails fully to black" option: on for a new module and after Initialize, saved in the module's JSON,
// off for any saved data without the key (every patch saved before the option), and carried to the renderer in the
// node's params. Rack calls Module::fromJson for each module it loads from a patch and never for a new one.
#include "../src/Feedback.cpp"
#include "../src/BusMixer.cpp"
#include "../src/FrameDelay.cpp"
#include "video_external_frame.hpp"
#include "video_graph_renderer.hpp"

#include <algorithm>
#include <array>
#include <cstdio>

Plugin* pluginInstance = nullptr;

// Rack sets a module's model when it creates the module; here the test does.
struct F : Feedback {
	F() { model = modelFeedback; }
};

namespace {

void connect(Input& input, float voltage) {
	input.channels = 1;
	input.setVoltage(voltage);
}

struct SolidSource {
	VideoBusOwner bus;
	int external = videoExternalFrameAllocate();

	SolidSource() { videoBusPublishExternalFrame(bus.id(), external); }
	~SolidSource() { videoExternalFrameRelease(external); }

	void publish(int width, int height, unsigned char level) {
		std::vector<unsigned char> rgba(static_cast<size_t>(width) * height * 4u, level);
		for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
		videoExternalFramePublish(external, rgba.data(), width, height, 0);
	}
};

bool solid(const std::vector<unsigned char>& rgba, int width, int height, unsigned char level) {
	if (rgba.size() != static_cast<size_t>(width) * height * 4u) return false;
	for (size_t i = 0; i < rgba.size(); ++i)
		if (rgba[i] != (i % 4u == 3u ? 255 : level)) return false;
	return true;
}

template <typename Check>
void testDelayedReturns(const Module::ProcessArgs& args, Check check) {
	SolidSource source;
	source.publish(64, 48, 180);
	for (bool feedbackFirst : {false, true}) {
		std::array<int, 3> order {0, 1, 2};
		do {
			BusMixer mixer;
			FrameDelay delay;
			F feedback;
			const std::array<Module*, 3> modules {&mixer, &delay, &feedback};
			mixer.params[BusMixer::MIX_PARAM].setValue(1.f);
			connect(mixer.inputs[BusMixer::BUS_A_INPUT], feedbackFirst ? delay.videoBus.voltage() : feedback.videoBus.voltage());
			connect(feedback.inputs[F::VIDEO_BUS_INPUT], feedbackFirst ? mixer.videoBus.voltage() : delay.videoBus.voltage());
			connect(delay.inputs[FrameDelay::VIDEO_BUS_INPUT], feedbackFirst ? feedback.videoBus.voltage() : mixer.videoBus.voltage());
			for (int sample = 0; sample < 4; ++sample)
				for (int index : order) modules[index]->process(args);
			check(!videoBusIsActive(mixer.videoBus.id()), "a delayed return without live B remains dormant");
			connect(mixer.inputs[BusMixer::BUS_B_INPUT], source.bus.voltage());
			for (int sample = 0; sample < 8; ++sample) {
				for (int index : order) modules[index]->process(args);
				if (sample >= 2)
					check(videoBusIsActive(mixer.videoBus.id()) && videoBusIsActive(delay.videoBus.id())
						&& videoBusIsActive(feedback.videoBus.id()), "the cold return stays active on subsequent samples");
			}
			VideoGraphRenderer renderer;
			check(solid(renderer.renderBus(mixer.videoBus.id(), 64, 48), 64, 48, 180)
				&& renderer.hasSignal() && !renderer.hasCycle(), "live B starts the delayed return at MIX 1");
		} while (std::next_permutation(order.begin(), order.end()));
	}

	BusMixer mixer;
	F feedback;
	connect(mixer.inputs[BusMixer::BUS_A_INPUT], feedback.videoBus.voltage());
	connect(mixer.inputs[BusMixer::BUS_B_INPUT], source.bus.voltage());
	connect(feedback.inputs[F::VIDEO_BUS_INPUT], mixer.videoBus.voltage());
	feedback.process(args);
	mixer.process(args);
	check(!videoBusIsActive(mixer.videoBus.id()) && !videoBusIsActive(feedback.videoBus.id()),
		"a Feedback return without a Frame Delay does not make a dormant loop active");
	FrameDelay delay;
	connect(delay.inputs[FrameDelay::VIDEO_BUS_INPUT], feedback.videoBus.voltage());
	delay.process(args);
	check(videoBusIsWaitingDelayedReturn(delay.videoBus.id(), mixer.videoBus.id()),
		"the patched dormant Feedback completes a return through a delay");
	feedback.inputs[F::VIDEO_BUS_INPUT].channels = 0;
	feedback.process(args);
	check(!videoBusIsWaitingDelayedReturn(delay.videoBus.id(), mixer.videoBus.id()),
		"a disconnected Feedback cannot start a return loop");
}

template <typename Check>
void testHistory(const Module::ProcessArgs& args, Check check) {
	SolidSource source;
	VideoGraphRenderer renderer;
	for (float turn : {-0.5f, -0.25f, 0.25f, 0.5f}) {
		const int height = 480;
		const int width = std::abs(turn) == 0.5f ? 640 : height;
		F feedback;
		connect(feedback.inputs[F::VIDEO_BUS_INPUT], source.bus.voltage());
		feedback.params[F::EDGE_PARAM].setValue(2.f);
		feedback.params[F::ROTATE_PARAM].setValue(turn);
		feedback.params[F::GAIN_PARAM].setValue(1.f);
		source.publish(width, height, 255);
		feedback.process(args);
		renderer.renderBus(feedback.videoBus.id(), width, height);
		source.publish(width, height, 0);
		for (int sample = 0; sample < 801; ++sample) feedback.process(args);
		check(solid(renderer.renderBus(feedback.videoBus.id(), width, height), width, height, 255),
			"exact cardinal rotation keeps every valid pixel with BLACK edges");
		feedback.onReset(Module::ResetEvent());
		feedback.process(args);
		check(solid(renderer.renderBus(feedback.videoBus.id(), width, height), width, height, 0),
			"Initialize clears stored Feedback even within the same tick");
	}

	VideoBusOwner replay;
	VideoBusNode snapshot;
	{
		F removed;
		connect(removed.inputs[F::VIDEO_BUS_INPUT], source.bus.voltage());
		removed.process(args);
		check(videoBusReadNode(removed.videoBus.id(), snapshot), "capture Feedback before deletion");
	}
	F replacement;
	connect(replacement.inputs[F::VIDEO_BUS_INPUT], source.bus.voltage());
	replacement.params[F::GAIN_PARAM].setValue(1.f);
	source.publish(64, 48, 255);
	videoBusPublishFeedback(replay.id(), source.bus.id(), snapshot.feedback);
	check(solid(renderer.renderBus(replay.id(), 64, 48), 64, 48, 255), "a stale Feedback snapshot can still draw its source");
	source.publish(64, 48, 0);
	for (int sample = 0; sample < 801; ++sample) replacement.process(args);
	check(solid(renderer.renderBus(replacement.videoBus.id(), 64, 48), 64, 48, 0),
		"the replacement does not read history from a deleted module");
}

} // namespace

int main() {
	int fails = 0, checks = 0;
	auto check = [&](bool v, const char* msg) { ++checks; if (!v) { ++fails; std::fprintf(stderr, "FAIL: %s\n", msg); } };
	rack::engine::Module::ProcessArgs args{};
	args.sampleRate = 48000.f;
	args.sampleTime = 1.f / 48000.f;

	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	Plugin plugin;
	plugin.slug = "VideoResearchUnit";
	modelFeedback->plugin = &plugin;
	modelFeedback->slug = "Feedback";
	// Module::fromJson looks its model up in Rack's plugin list, so list this one.
	plugin.models.push_back(modelFeedback);
	rack::plugin::plugins.push_back(&plugin);

	// A video source for the module to read, so process() publishes a node.
	VideoBusOwner source;
	ShapesParams shape;
	videoBusPublishShapes(source.id(), shape);
	auto publishedFade = [&](Feedback& m) {
		m.inputs[Feedback::VIDEO_BUS_INPUT].setVoltage(source.voltage());
		m.process(args);
		VideoBusNode node;
		if (!videoBusReadNode(m.videoBus.id(), node) || node.type != VideoBusNodeType::Feedback) return -1;
		return node.feedback.fadeToBlack;
	};

	// A new module has the option on, and says so on the bus.
	{
		F fresh;
		check(fresh.fadeToBlack.load(), "a new module has the option on");
		check(publishedFade(fresh) == 1, "a new module publishes fadeToBlack = 1");

		// It is saved under its own key.
		json_t* saved = fresh.dataToJson();
		json_t* key = json_object_get(saved, "fadeTrailsToBlack");
		check(key && json_is_true(key), "the option is saved as true");
		json_decref(saved);

		// Turned off, it saves false and loads false; turned on, true.
		fresh.fadeToBlack.store(false);
		saved = fresh.dataToJson();
		key = json_object_get(saved, "fadeTrailsToBlack");
		check(key && json_is_false(key), "the option is saved as false");
		F loaded;
		loaded.dataFromJson(saved);
		check(!loaded.fadeToBlack.load(), "saved false loads false");
		check(publishedFade(loaded) == 0, "off publishes fadeToBlack = 0");
		json_decref(saved);
		fresh.fadeToBlack.store(true);
		saved = fresh.dataToJson();
		loaded.dataFromJson(saved);
		check(loaded.fadeToBlack.load(), "saved true loads true");
		json_decref(saved);
	}

	// Saved data from before the option: a bus id and no key. It loads with the option off.
	{
		json_t* old = json_pack("{s:i}", "busId", 5);
		F m;
		check(m.fadeToBlack.load(), "constructed on");
		m.dataFromJson(old);
		check(!m.fadeToBlack.load(), "data without the key loads with the option off");
		json_decref(old);
		json_t* legacy = json_pack("{s:f}", "outputBusVoltage", 0.5);
		F n;
		n.dataFromJson(legacy);
		check(!n.fadeToBlack.load(), "legacy bus-voltage data loads with the option off");
		json_decref(legacy);
		json_t* empty = json_object();
		F o;
		o.dataFromJson(empty);
		check(!o.fadeToBlack.load(), "empty data loads with the option off");
		json_decref(empty);
	}

	// Rack's own Module::fromJson: a patch module with no data object at all is off; one with the key follows it.
	{
		F fresh;
		json_t* whole = fresh.toJson();
		json_object_del(whole, "data");
		F m;
		m.fromJson(whole);
		check(!m.fadeToBlack.load(), "a patch module with no data object loads with the option off");
		json_decref(whole);

		fresh.fadeToBlack.store(true);
		whole = fresh.toJson();
		F n;
		n.fadeToBlack.store(false);
		n.fromJson(whole);
		check(n.fadeToBlack.load(), "a patch module saved with the option on loads on");
		json_decref(whole);

		// A preset or patch whose data lacks the key turns it off, whatever the module had before.
		json_t* noKey = fresh.toJson();
		json_object_del(json_object_get(noKey, "data"), "fadeTrailsToBlack");
		F p;
		p.fadeToBlack.store(true);
		p.fromJson(noKey);
		check(!p.fadeToBlack.load(), "loading data without the key turns the option off");
		json_decref(noKey);
	}

	// Initialize turns it on, from either state.
	{
		F m;
		m.fadeToBlack.store(false);
		m.onReset(rack::engine::Module::ResetEvent());
		check(m.fadeToBlack.load(), "Initialize turns the option on");
	}

	testDelayedReturns(args, check);
	testHistory(args, check);

	std::printf("Feedback module: %d checks, %d failures\n", checks, fails);
	return fails ? 1 : 0;
}
