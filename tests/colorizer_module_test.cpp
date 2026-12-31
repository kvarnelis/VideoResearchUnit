#include "../src/Colorizer.cpp"
#include "../src/FrameDelay.cpp"
#include "../src/BusMixer.cpp"
#include "video_external_frame.hpp"
#include "video_graph_renderer.hpp"

#include <array>
#include <cstdio>

Plugin* pluginInstance = nullptr;

namespace {
using Layer = ColorizerLayerParams;
int failures = 0;
Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};

void check(bool ok, const char* message) {
	if (ok) return;
	++failures;
	std::fprintf(stderr, "FAIL: %s\n", message);
}

void patch(Input& input, std::initializer_list<float> voltages) {
	input.channels = 1;
	input.setChannels(static_cast<uint8_t>(voltages.size()));
	int i = 0;
	for (float voltage : voltages) input.setVoltage(voltage, i++);
}

void routing() {
	{
		Colorizer colorizer;
		check(colorizer.videoBus.id() == 1, "first instance owns bus 1");
		colorizer.process(args);
		check(!videoBusIsActive(1) && colorizer.lights[0].getBrightness() == 0.f,
			"open BUS IN normalled to own bus 1 stays empty");
		patch(colorizer.inputs[0], {colorizer.videoBus.voltage()});
		colorizer.process(args);
		VideoGraphRenderer renderer;
		renderer.renderBus(1, 32, 24);
		check(renderer.hasCycle() && colorizer.lights[0].getBrightness() == 0.f,
			"explicit self patch reports a cycle with SIG off");
		colorizer.onBypass({});
		colorizer.processBypass(args);
		check(!videoBusIsActive(1) && colorizer.outputs[0].getVoltage() == 1.f, "bypass clears own bus and passes dry token");
	}

	VideoBusOwner live;
	videoBusPublishRamps(live.id(), RampsParams {});
	for (bool layered : {false, true}) {
		for (bool colorizerAfterDelay : {false, true}) {
			for (int order = 0; order < 6; ++order) {
				Colorizer colorizer;
				colorizer.params[Colorizer::LAYERED_PARAM].setValue(layered ? 1.f : 0.f);
				FrameDelay delay;
				BusMixer mix;
				patch(mix.inputs[BusMixer::BUS_A_INPUT], {colorizerAfterDelay ? colorizer.videoBus.voltage() : delay.videoBus.voltage()});
				patch(mix.inputs[BusMixer::BUS_B_INPUT], {live.voltage()});
				mix.params[BusMixer::MIX_PARAM].setValue(1.f);
				patch(colorizer.inputs[0], {colorizerAfterDelay ? delay.videoBus.voltage() : mix.videoBus.voltage()});
				patch(delay.inputs[0], {colorizerAfterDelay ? mix.videoBus.voltage() : colorizer.videoBus.voltage()});
				Module* modules[] = {&mix, &colorizer, &delay};
				bool stable = true;
				for (int i = 0; i < 64; ++i) {
					for (int k = 0; k < 3; ++k) modules[(order % 3 + k * (order < 3 ? 1 : 2)) % 3]->process(args);
					++args.frame;
					if (i >= 32) stable = stable && videoBusIsActive(colorizer.videoBus.id())
						&& videoBusIsActive(delay.videoBus.id()) && videoBusIsActive(mix.videoBus.id());
				}
				VideoGraphRenderer renderer;
				const VideoFrame expected = renderer.renderBus(live.id(), 32, 24);
				const VideoFrame output = renderer.renderBus(mix.videoBus.id(), 32, 24);
				check(stable && !output.empty() && output == expected && colorizer.lights[0].getBrightness() > 0.f,
					"live B starts both delayed loop paths in all six process orders");
			}
		}
	}

	std::vector<int> slots;
	while (int bus = videoBusAllocate(0)) slots.push_back(bus);
	{
		Colorizer colorizer;
		colorizer.process(args);
		check(colorizer.outputs[0].getVoltage() == 0.f && colorizer.lights[0].getBrightness() == 0.f,
			"no allocated output leaves SIG off even when bus 1 has a picture");
	}
	for (int bus : slots) videoBusRelease(bus);
}

void seam() {
	VideoBusOwner ramps, flat;
	videoBusPublishRamps(ramps.id(), RampsParams {});
	ColorLabParams grey;
	grey.contrast = 0.f;
	videoBusPublishColorLab(flat.id(), ramps.id(), grey);
	Colorizer colorizer;
	patch(colorizer.inputs[0], {flat.voltage()});
	colorizer.params[Colorizer::SAT_PARAM].setValue(0.f);
	for (int i = 0; i < 4; ++i) colorizer.params[Colorizer::LEVEL1_PARAM + i].setValue(i / 3.f);
	VideoGraphRenderer renderer;
	renderer.setFullPrecision(true);
	const float offsets[] = {0.f, 0.499f, 0.5f, 0.501f};
	const unsigned char expected[] = {128, 255, 255, 0};
	for (int i = 0; i < 4; ++i) {
		colorizer.params[Colorizer::OFFSET_PARAM].setValue(offsets[i]);
		colorizer.process(args);
		const auto& frame = renderer.renderBus(colorizer.videoBus.id(), 32, 24);
		check(frame.size() == 32 * 24 * 4 && frame[0] == expected[i],
			"fractional luma stays on its own side of the wrap, including exact 1");
	}
}

struct Picture {
	VideoBusOwner bus;
	int slot = videoExternalFrameAllocate();
	void row(std::array<unsigned char, 4> values) {
		std::array<unsigned char, 16> rgba {};
		for (int i = 0; i < 4; ++i) {
			rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = values[i];
			rgba[i * 4 + 3] = 255;
		}
		videoExternalFramePublish(slot, rgba.data(), 4, 1, args.frame);
		videoBusPublishExternalFrame(bus.id(), slot);
	}
	~Picture() { videoExternalFrameRelease(slot); }
};

void layers() {
	Picture pictures[4];
	pictures[0].row({255, 255, 0, 0});
	pictures[1].row({0, 128, 0, 0});
	pictures[2].row({0, 0, 255, 0});
	pictures[3].row({0, 0, 0, 255});
	Colorizer colorizer;
	colorizer.model = modelColorizer;
	auto set = [&](int source, int control, float value) {
		colorizer.params[Colorizer::layerParam(source, control)].setValue(value);
	};
	for (int i = 0; i < 4; ++i) {
		for (int c = 0; c < 3; ++c) set(i, c, i == c || i == 3 ? 1.f : 0.f);
	}
	colorizer.params[Colorizer::LAYERED_PARAM].setValue(1.f);
	patch(colorizer.inputs[0], {pictures[0].bus.voltage(), pictures[1].bus.voltage(), pictures[2].bus.voltage(), pictures[3].bus.voltage()});
	VideoGraphRenderer renderer;
	auto pixel = [&](int index, int red, int green, int blue) {
		colorizer.process(args);
		++args.frame;
		const auto& frame = renderer.renderBus(colorizer.videoBus.id(), 4, 1);
		return frame.size() == 16 && frame[index * 4] == red && frame[index * 4 + 1] == green
			&& frame[index * 4 + 2] == blue && frame[index * 4 + 3] == 255;
	};
	for (bool fullPrecision : {false, true}) {
		renderer.setFullPrecision(fullPrecision);
		check(pixel(0, 255, 0, 0) && pixel(1, 0, 128, 0) && pixel(2, 0, 0, 255) && pixel(3, 255, 255, 255),
			"four distinct sources win as whole RGB pixels in both precision settings");
	}
	set(1, Layer::Clip, 0.6f);
	check(pixel(1, 255, 0, 0), "input luma clip exposes another picture underneath");
	set(1, Layer::Clip, 0.f);
	set(1, Layer::Level, 0.f);
	check(pixel(1, 255, 0, 0), "independent video level can take source out of the layer");
	set(1, Layer::Level, 1.f);
	set(1, Layer::Pedestal, 0.25f);
	check(pixel(1, 0, 192, 0), "pedestal lifts video before brightest selection");
	set(1, Layer::Saturation, 0.f);
	check(pixel(1, 137, 137, 137), "saturation zero preserves resulting luma as grey");
	set(1, Layer::Saturation, 1.f);
	patch(colorizer.inputs[0], {0.f, pictures[1].bus.voltage()});
	check(pixel(1, 0, 192, 0), "channel two works without channel one");
	colorizer.params[Colorizer::LAYER_CONTRAST_PARAM].setValue(0.f);
	patch(colorizer.inputs[Colorizer::OFFSET_INPUT], {2.f});
	check(pixel(1, 179, 179, 179), "master contrast and brightness CV act after selection");
	colorizer.params[Colorizer::LAYER_CONTRAST_PARAM].setValue(1.f);
	patch(colorizer.inputs[Colorizer::OFFSET_INPUT], {0.f});

	patch(colorizer.inputs[Colorizer::HUE2_INPUT], {0.f, 10.f});
	check(pixel(1, 192, 192, 0), "red uses independent poly CV lane on source two");
	patch(colorizer.inputs[0], {0.f, colorizer.videoBus.voltage(), pictures[2].bus.voltage()});
	pixel(1, 192, 192, 0);
	check(renderer.hasCycle(), "a cycle on a later source lane reaches the graph");

	json_t* saved = colorizer.toJson();
	Colorizer restored;
	restored.model = modelColorizer;
	const auto restoredOwner = restored.videoBus.id();
	restored.fromJson(saved);
	check(restored.params[Colorizer::LAYERED_PARAM].getValue() == 1.f && restored.videoBus.id() == restoredOwner
		&& restored.params[Colorizer::layerParam(1, Layer::Pedestal)].getValue() == 0.25f,
		"saved patch restores mode and channel controls with unique bus");
	json_object_del(saved, "params");
	json_object_del(saved, "data");
	restored.fromJson(saved);
	check(restored.params[Colorizer::LAYERED_PARAM].getValue() == 0.f, "old patch returns to gradient mode");
	json_decref(saved);
}

void oscillatorCV() {
	Picture white;
	white.row({255, 255, 255, 255});
	Colorizer colorizer;
	colorizer.params[Colorizer::LAYERED_PARAM].setValue(1.f);
	colorizer.params[Colorizer::layerParam(0, Layer::Level)].setValue(0.5f);
	patch(colorizer.inputs[0], {white.bus.voltage()});
	auto& cv = colorizer.inputs[Colorizer::HUE1_INPUT];
	patch(cv, {0.f});
	for (int i = 0; i < 3000; ++i) {
		cv.setVoltage(4.f * std::sin(2.f * 3.14159265f * args.frame / 80.f));
		colorizer.process(args);
		++args.frame;
	}
	VideoGraphRenderer renderer;
	auto crossings = [&](int height) {
		const auto& frame = renderer.renderBus(colorizer.videoBus.id(), 4, height);
		int count = 0;
		for (size_t i = 4; i < frame.size(); i += 4) count += (frame[i] >= 128) != (frame[i - 4] >= 128);
		return count;
	};
	const int lines = crossings(240);
	check(lines >= 17 && lines <= 19 && std::abs(crossings(84) - lines) <= 1 && std::abs(crossings(480) - lines) <= 1,
		"600 Hz level CV creates scan-time stripes at a fixed field rate across picture sizes");
}
}

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	Plugin plugin;
	plugin.slug = "VideoResearchUnit";
	plugin.addModel(modelColorizer);
	rack::plugin::plugins.push_back(&plugin);
	routing();
	seam();
	layers();
	oscillatorCV();
	rack::plugin::plugins.pop_back();
	std::printf("colorizer_module_test: %d failures\n", failures);
	return failures != 0;
}
