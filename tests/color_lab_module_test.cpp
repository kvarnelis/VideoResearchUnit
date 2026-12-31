#include "../src/ColorLab.cpp"
#include "../src/FrameDelay.cpp"
#include "../src/BusMixer.cpp"
#include "video_external_frame.hpp"
#include "video_graph_renderer.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>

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
		ColorLab lab;
		check(lab.videoBus.id() == 1, "first module owns bus 1");
		lab.process(args);
		check(!videoBusIsActive(1) && lab.lights[0].getBrightness() == 0.f, "open bus 1 stays empty when it is the output");
		patch(lab.inputs[ColorLab::VIDEO_BUS_INPUT], lab.videoBus.voltage());
		lab.process(args);
		VideoGraphRenderer renderer;
		renderer.renderBus(1, 32, 24);
		check(renderer.hasCycle() && lab.lights[0].getBrightness() == 0.f, "explicit self patch reaches CYCLE with SIG off");
	}
	VideoBusOwner live;
	videoBusPublishRamps(live.id(), RampsParams {});
	for (bool labAfterDelay : {false, true}) {
		for (int order = 0; order < 6; ++order) {
			ColorLab lab;
			FrameDelay delay;
			BusMixer mix;
			patch(mix.inputs[BusMixer::BUS_A_INPUT], labAfterDelay ? lab.videoBus.voltage() : delay.videoBus.voltage());
			patch(mix.inputs[BusMixer::BUS_B_INPUT], live.voltage());
			mix.params[BusMixer::MIX_PARAM].setValue(1);
			patch(lab.inputs[ColorLab::VIDEO_BUS_INPUT], labAfterDelay ? delay.videoBus.voltage() : mix.videoBus.voltage());
			patch(delay.inputs[0], labAfterDelay ? mix.videoBus.voltage() : lab.videoBus.voltage());
			Module* modules[] = {&mix, &lab, &delay};
			bool stable = true;
			for (int i = 0; i < 64; ++i) {
				for (int k = 0; k < 3; ++k) modules[(order % 3 + k * (order < 3 ? 1 : 2)) % 3]->process(args);
				++args.frame;
				if (i >= 32) stable = stable && videoBusIsActive(lab.videoBus.id())
					&& videoBusIsActive(delay.videoBus.id()) && videoBusIsActive(mix.videoBus.id());
			}
			VideoGraphRenderer renderer;
			const VideoFrame expected = renderer.renderBus(live.id(), 32, 24);
			const VideoFrame output = renderer.renderBus(mix.videoBus.id(), 32, 24);
			check(!output.empty() && output == expected && stable
				&& lab.lights[0].getBrightness() > 0.f, "live B starts both delayed loop orders in every schedule");
		}
	}
	{
		ColorLab lab;
		BusMixer mix;
		patch(lab.inputs[ColorLab::VIDEO_BUS_INPUT], mix.videoBus.voltage());
		patch(mix.inputs[BusMixer::BUS_A_INPUT], lab.videoBus.voltage());
		patch(mix.inputs[BusMixer::BUS_B_INPUT], live.voltage());
		for (int i = 0; i < 3; ++i) {
			lab.process(args);
			mix.process(args);
		}
		check(!videoBusIsActive(lab.videoBus.id()) && !videoBusIsActive(mix.videoBus.id()),
			"processor hint cannot start a loop without delay");
	}
	std::vector<int> claimed;
	while (int id = videoBusAllocate(0)) claimed.push_back(id);
	{
		ColorLab lab;
		lab.process(args);
		check(lab.outputs[0].getVoltage() == 0.f && lab.lights[0].getBrightness() == 0.f,
			"live bus 1 with no allocated output leaves SIG off");
	}
	for (int id : claimed) videoBusRelease(id);
}

void presetsAndBypass() {
	VideoBusOwner source;
	VideoBusOwner alternate;
	videoBusPublishRamps(source.id(), RampsParams {});
	videoBusPublishColorLab(alternate.id(), source.id(), ColorLabParams {});
	ColorLab lab;
	const int outputBus = lab.videoBus.id();
	for (const std::string name : {"00 Neutral", "01 Hot Solar", "02 Poster Swap", "03 Invert Wash"}) {
		json_t* preset = json_load_file(("presets/ColorLab/" + name + ".vcvm").c_str(), 0, nullptr);
		check(preset != nullptr, "factory preset is readable");
		if (!preset) continue;
		lab.params[ColorLab::MOD_AMOUNT_PARAM].setValue(0.8f);
		lab.paramsFromJson(json_object_get(preset, "params"));
		json_decref(preset);
		check(lab.params[ColorLab::MOD_AMOUNT_PARAM].getValue() == 0.f && lab.videoBus.id() == outputBus,
			"factory preset resets MOD AMT and keeps the allocated bus");
	}
	lab.params[ColorLab::INVERT_PARAM].setValue(1.f);
	for (bool cabled : {false, true}) {
		if (cabled) patch(lab.inputs[ColorLab::VIDEO_BUS_INPUT], alternate.voltage());
		const int inputBus = cabled ? alternate.id() : source.id();
		VideoGraphRenderer renderer;
		const VideoFrame dry = renderer.renderBus(inputBus, 32, 24);
		lab.process(args);
		const VideoFrame wet = renderer.renderBus(outputBus, 32, 24);
		check(!wet.empty() && wet != dry, "Color Lab processes its source before bypass");
		lab.onBypass({});
		check(!videoBusIsActive(outputBus), "bypass event clears the old publication");
		lab.processBypass(args);
		const int bypassBus = videoBusIdFromVoltage(lab.outputs[ColorLab::VIDEO_BUS_OUTPUT].getVoltage());
		check(bypassBus == inputBus && !videoBusIsActive(outputBus) && renderer.renderBus(bypassBus, 32, 24) == dry,
			"bypass forwards the source token with and without a cable");
		lab.onUnBypass({});
		lab.process(args);
		check(lab.outputs[ColorLab::VIDEO_BUS_OUTPUT].getVoltage() == lab.videoBus.voltage()
			&& renderer.renderBus(outputBus, 32, 24) == wet, "unbypass resumes processing on the allocated bus");
	}
	lab.params[ColorLab::MOD_AMOUNT_PARAM].setValue(1.f);
	patch(lab.inputs[ColorLab::MOD_INPUT], lab.videoBus.voltage());
	lab.process(args);
	VideoBusNode node;
	check(videoBusReadNode(outputBus, node) && node.colorLab.modBusId == 0, "Color Lab ignores its own output at MOD IN");
}

void neutralPictures() {
	constexpr int width = 256;
	constexpr int height = 256;
	std::vector<unsigned char> picture(width * height * 4);
	for (size_t i = 0; i < picture.size() / 4; ++i) {
		picture[4 * i] = static_cast<unsigned char>(i);
		picture[4 * i + 1] = static_cast<unsigned char>(i / 256);
		picture[4 * i + 2] = static_cast<unsigned char>(i * 97);
		picture[4 * i + 3] = 91;
	}
	VideoBusOwner source;
	const int external = videoExternalFrameAllocate();
	videoExternalFramePublish(external, picture.data(), width, height, 0.);
	videoBusPublishExternalFrame(source.id(), external);
	std::array<VideoBusOwner, 16> chain;
	for (bool precision : {false, true}) {
		VideoGraphRenderer renderer;
		renderer.setFullPrecision(precision);
		for (size_t i = 0; i < chain.size(); ++i) {
			ColorLabParams neutral;
			neutral.hue = static_cast<int>(i % 3) - 1;
			videoBusPublishColorLab(chain[i].id(), i ? chain[i - 1].id() : source.id(), neutral);
		}
		auto expected = picture;
		for (size_t i = 3; i < expected.size(); i += 4) expected[i] = 255;
		const auto& identity = renderer.renderBus(chain.back().id(), width, height);
		check(identity.size() == expected.size() && std::equal(identity.begin(), identity.end(), expected.begin()),
			"16 neutral stages preserve every RGB level and write opaque alpha at either precision");

		const int orders[4][3] = {{0, 1, 2}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}};
		for (int mode = 0; mode < 4; ++mode) {
			for (float mix : {0.f, 0.5f, 1.f}) {
				ColorLabParams lab;
				lab.hue = -1.f;
				lab.channelMode = mode;
				lab.mix = mix;
				videoBusPublishColorLab(chain[0].id(), source.id(), lab);
				VideoFrame output;
				renderer.beginPass();
				const auto status = renderer.renderBusInPass(chain[0].id(), width, height, output, true);
				bool matches = status == VideoGraphRenderer::Status::Ok && output.size() == picture.size()
					&& output.precise.size() == (precision ? picture.size() : 0);
				for (size_t i = 0; matches && i < picture.size(); ++i) {
					const auto channel = i % 4;
					float level = 255.f;
					if (channel < 3) {
						level = (1.f - mix) * picture[i] + mix * picture[i - channel + orders[mode][channel]];
					}
					matches = precision ? output.precise[i] == level : output[i] == static_cast<unsigned char>(level);
				}
				check(matches, "channel permutation and MIX preserve exact RGB levels and fractional float levels");
			}
		}
	}
	videoExternalFrameRelease(external);
}
}

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	routing();
	presetsAndBypass();
	neutralPictures();
	std::printf("color_lab_module_test: %d failures\n", failures);
	return failures != 0;
}
