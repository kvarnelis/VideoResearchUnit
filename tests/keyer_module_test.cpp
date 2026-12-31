#include "../src/Keyer.cpp"
#include "../src/FrameDelay.cpp"
#include "../src/BusMixer.cpp"
#include "display_upload.hpp"
#include "video_external_frame.hpp"
#include "video_graph_renderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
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
		Keyer keyer;
		check(keyer.videoBus.id() == 1, "first module owns bus 1");
		keyer.process(args);
		check(!videoBusIsActive(1) && keyer.lights[0].getBrightness() == 0.f, "open bus 1 stays empty when it is the output");
		patch(keyer.inputs[Keyer::VIDEO_BUS_INPUT], keyer.videoBus.voltage());
		keyer.process(args);
		VideoGraphRenderer renderer;
		renderer.renderBus(1, 32, 24);
		check(renderer.hasCycle() && keyer.lights[0].getBrightness() == 0.f, "explicit self patch reaches CYCLE with SIG off");
	}
	VideoBusOwner live;
	videoBusPublishRamps(live.id(), RampsParams {});
	for (bool keyerAfterDelay : {false, true}) {
		for (int order = 0; order < 6; ++order) {
			Keyer keyer;
			FrameDelay delay;
			BusMixer mix;
			patch(mix.inputs[BusMixer::BUS_A_INPUT], keyerAfterDelay ? keyer.videoBus.voltage() : delay.videoBus.voltage());
			patch(mix.inputs[BusMixer::BUS_B_INPUT], live.voltage());
			mix.params[BusMixer::MIX_PARAM].setValue(1);
			patch(keyer.inputs[Keyer::VIDEO_BUS_INPUT], keyerAfterDelay ? delay.videoBus.voltage() : mix.videoBus.voltage());
			patch(delay.inputs[0], keyerAfterDelay ? mix.videoBus.voltage() : keyer.videoBus.voltage());
			Module* modules[] = {&mix, &keyer, &delay};
			bool stable = true;
			for (int i = 0; i < 64; ++i) {
				for (int k = 0; k < 3; ++k) modules[(order % 3 + k * (order < 3 ? 1 : 2)) % 3]->process(args);
				++args.frame;
				if (i >= 32) stable = stable && videoBusIsActive(keyer.videoBus.id())
					&& videoBusIsActive(delay.videoBus.id()) && videoBusIsActive(mix.videoBus.id());
			}
			VideoGraphRenderer renderer;
			const VideoFrame expected = renderer.renderBus(live.id(), 32, 24);
			const VideoFrame output = renderer.renderBus(mix.videoBus.id(), 32, 24);
			check(!output.empty() && output == expected && stable
				&& keyer.lights[0].getBrightness() > 0.f, "live B starts both delayed loop orders in every schedule");
		}
	}
	{
		Keyer keyer;
		BusMixer mix;
		patch(keyer.inputs[Keyer::VIDEO_BUS_INPUT], mix.videoBus.voltage());
		patch(mix.inputs[BusMixer::BUS_A_INPUT], keyer.videoBus.voltage());
		patch(mix.inputs[BusMixer::BUS_B_INPUT], live.voltage());
		for (int i = 0; i < 3; ++i) {
			keyer.process(args);
			mix.process(args);
		}
		check(!videoBusIsActive(keyer.videoBus.id()) && !videoBusIsActive(mix.videoBus.id()),
			"processor hint cannot start a loop without delay");
	}
	std::vector<int> claimed;
	while (int id = videoBusAllocate()) claimed.push_back(id);
	Keyer keyer;
	args.frame = 0;
	keyer.process(args);
	check(keyer.outputs[0].getVoltage() == 0.f && keyer.lights[0].getBrightness() == 0.f,
		"live bus 1 with no allocated output leaves SIG off");
	const int released = claimed.back();
	claimed.pop_back();
	videoBusRelease(released);
	args.frame = 256;
	keyer.process(args);
	check(keyer.outputs[0].getVoltage() == released && videoBusIsActive(released)
		&& keyer.lights[0].getBrightness() > 0.f, "Keyer claims and publishes on the released bus");
	for (int id : claimed) videoBusRelease(id);
}

void bypass() {
	VideoBusOwner source;
	VideoBusOwner alternate;
	videoBusPublishRamps(source.id(), RampsParams {});
	videoBusPublishKeyer(alternate.id(), source.id(), KeyerParams {});
	Keyer keyer;
	const int outputBus = keyer.videoBus.id();
	keyer.params[Keyer::GAIN_PARAM].setValue(0.f);
	for (bool cabled : {false, true}) {
		if (cabled) patch(keyer.inputs[0], alternate.voltage());
		const int inputBus = cabled ? alternate.id() : source.id();
		VideoGraphRenderer renderer;
		const VideoFrame dry = renderer.renderBus(inputBus, 32, 24);
		keyer.process(args);
		const VideoFrame wet = renderer.renderBus(outputBus, 32, 24);
		check(!wet.empty() && wet != dry, "Keyer processes its source before bypass");
		keyer.onBypass({});
		check(!videoBusIsActive(outputBus) && keyer.lights[0].getBrightness() == 0.f,
			"bypass clears the old publication and SIG");
		keyer.processBypass(args);
		const int bypassBus = videoBusIdFromVoltage(keyer.outputs[0].getVoltage());
		check(bypassBus == inputBus && !videoBusIsActive(outputBus) && renderer.renderBus(bypassBus, 32, 24) == dry,
			"bypass forwards the source token with and without a cable");
		keyer.process(args);
		check(keyer.outputs[0].getVoltage() == keyer.videoBus.voltage()
			&& renderer.renderBus(outputBus, 32, 24) == wet, "unbypass resumes processing on the allocated bus");
	}
}
void matteAndPresentation() {
	VideoBusOwner source;
	const int slot = videoExternalFrameAllocate();
	const std::array<unsigned char, 4> white {255, 255, 255, 255};
	videoExternalFramePublish(slot, white.data(), 1, 1, 0.0);
	videoBusPublishExternalFrame(source.id(), slot);
	Keyer keyer;
	const int bus = keyer.videoBus.id();
	patch(keyer.inputs[Keyer::MOD_INPUT], keyer.videoBus.voltage());
	keyer.params[Keyer::MOD_AMOUNT_PARAM].setValue(1.f);

	VideoGraphRenderer renderer;
	std::vector<unsigned char> scratch;
	const std::vector<unsigned char> opaque(white.begin(), white.end());
	check(display_upload::opaquePixels(opaque, scratch) == opaque.data() && scratch.empty(),
		"opaque frames need no upload copy");
	keyer.params[Keyer::GAIN_PARAM].setValue(0.f);
	keyer.params[Keyer::MIX_PARAM].setValue(0.f);
	keyer.process(args);
	const auto dry = renderer.renderBus(bus, 1, 1);
	check(dry == std::vector<unsigned char>({255, 255, 255, 0}), "dry RGB retains zero matte alpha on the bus");
	if (dry.size() == 4) {
		const auto* upload = display_upload::opaquePixels(dry, scratch);
		check(std::equal(white.begin(), white.end(), upload) && dry[3] == 0, "Display uploads dry white without modifying bus alpha");
	}

	keyer.params[Keyer::GAIN_PARAM].setValue(1.f);
	keyer.params[Keyer::MIX_PARAM].setValue(1.f);
	keyer.params[Keyer::THRESH_PARAM].setValue(1.f);
	keyer.process(args);
	VideoBusNode node;
	check(videoBusReadNode(bus, node) && node.keyer.modBusId == 0, "the Keyer's own MOD IN token is ignored");
	const auto half = renderer.renderBus(bus, 1, 1);
	check(half == std::vector<unsigned char>({127, 127, 127, 127}), "luma equal to Threshold gives half matte before gain and inversion");
	if (half.size() == 4) {
		const auto* upload = display_upload::opaquePixels(half, scratch);
		check(upload[0] == 127 && upload[1] == 127 && upload[2] == 127 && upload[3] == 255 && half[3] == 127,
			"Display uploads half matte without applying it a second time");
	}

	keyer.params[Keyer::GAIN_PARAM].setValue(2.f);
	keyer.params[Keyer::INVERT_PARAM].setValue(1.f);
	keyer.params[Keyer::THRESH_PARAM].setValue(0.f);
	keyer.process(args);
	check(renderer.renderBus(bus, 1, 1) == std::vector<unsigned char>({0, 0, 0, 0}), "gain clamps before matte inversion");

	keyer.params[Keyer::INVERT_PARAM].setValue(0.f);
	keyer.params[Keyer::MODE_PARAM].setValue(1.f);
	keyer.params[Keyer::HUE_PARAM].setValue(0.f);
	keyer.process(args);
	check(renderer.renderBus(bus, 1, 1) == std::vector<unsigned char>({255, 25, 25, 255}), "byte COLOR retains truncated paint values");
	renderer.setFullPrecision(true);
	renderer.beginPass();
	VideoFrame paint;
	check(renderer.renderBusInPass(bus, 1, 1, paint, true) == VideoGraphRenderer::Status::Ok && paint.precise.size() == 4
		&& paint.precise[0] == 255.f && std::abs(paint.precise[1] - 25.5f) < 0.0001f
		&& std::abs(paint.precise[2] - 25.5f) < 0.0001f && paint.precise[3] == 255.f,
		"full-precision COLOR retains fractional paint channels");
	videoExternalFrameRelease(slot);
}

void presets() {
	Keyer keyer;
	keyer.model = modelKeyer;
	for (const char* path : {"presets/Keyer/00 Soft Matte.vcvm", "presets/Keyer/01 Hard White Key.vcvm",
		"presets/Keyer/02 Green Color Matte.vcvm", "presets/Keyer/03 Inverted Fill.vcvm"}) {
		json_t* preset = json_load_file(path, 0, nullptr);
		check(preset != nullptr, "Keyer preset opens");
		if (!preset) continue;
		keyer.params[Keyer::MOD_AMOUNT_PARAM].setValue(0.9f);
		keyer.paramsFromJson(json_object_get(preset, "params"));
		check(keyer.params[Keyer::MOD_AMOUNT_PARAM].getValue() == 0.f, "preset resets AMT");
		json_decref(preset);
	}
}

}

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	routing();
	bypass();
	matteAndPresentation();
	presets();
	std::printf("keyer_module_test: %d failures\n", failures);
	return failures != 0;
}
