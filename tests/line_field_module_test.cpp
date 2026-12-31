#include "../src/LineField.cpp"
#include "../src/FrameDelay.cpp"
#include "../src/BusMixer.cpp"
#include "video_external_frame.hpp"
#include "video_graph_renderer.hpp"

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
		LineField field;
		check(field.videoBus.id() == 1, "first module owns bus 1");
		field.process(args);
		check(!videoBusIsActive(1) && field.lights[0].getBrightness() == 0.f, "open bus 1 stays empty when it is the output");
		patch(field.inputs[0], field.videoBus.voltage());
		field.process(args);
		VideoGraphRenderer renderer;
		renderer.renderBus(1, 32, 24);
		check(renderer.hasCycle() && field.lights[0].getBrightness() == 0.f, "explicit self patch reaches CYCLE with SIG off");
	}
	VideoBusOwner live;
	videoBusPublishRamps(live.id(), RampsParams {});
	for (bool fieldAfterDelay : {false, true}) {
		for (int order = 0; order < 6; ++order) {
			LineField field;
			FrameDelay delay;
			BusMixer mix;
			patch(mix.inputs[BusMixer::BUS_A_INPUT], fieldAfterDelay ? field.videoBus.voltage() : delay.videoBus.voltage());
			patch(mix.inputs[BusMixer::BUS_B_INPUT], live.voltage());
			mix.params[BusMixer::MIX_PARAM].setValue(1);
			patch(field.inputs[0], fieldAfterDelay ? delay.videoBus.voltage() : mix.videoBus.voltage());
			patch(delay.inputs[0], fieldAfterDelay ? mix.videoBus.voltage() : field.videoBus.voltage());
			Module* modules[] = {&mix, &field, &delay};
			for (int i = 0; i < 32; ++i) {
				for (int k = 0; k < 3; ++k) modules[(order % 3 + k * (order < 3 ? 1 : 2)) % 3]->process(args);
				++args.frame;
			}
			VideoGraphRenderer renderer;
			const VideoFrame expected = renderer.renderBus(live.id(), 32, 24);
			const VideoFrame output = renderer.renderBus(mix.videoBus.id(), 32, 24);
			check(!output.empty() && output == expected && videoBusIsActive(field.videoBus.id()) && videoBusIsActive(delay.videoBus.id())
				&& field.lights[0].getBrightness() > 0.f, "live B starts both delayed loop orders in every schedule");
		}
	}
	{
		LineField field;
		BusMixer mix;
		patch(field.inputs[0], mix.videoBus.voltage());
		patch(mix.inputs[BusMixer::BUS_A_INPUT], field.videoBus.voltage());
		patch(mix.inputs[BusMixer::BUS_B_INPUT], live.voltage());
		for (int i = 0; i < 3; ++i) {
			field.process(args);
			mix.process(args);
		}
		check(!videoBusIsActive(field.videoBus.id()) && !videoBusIsActive(mix.videoBus.id()),
			"processor hint cannot start a loop without delay");
	}
	std::vector<int> claimed;
	while (int id = videoBusAllocate(0)) claimed.push_back(id);
	{
		LineField field;
		field.process(args);
		check(field.outputs[0].getVoltage() == 0.f && field.lights[0].getBrightness() == 0.f,
			"live bus 1 with no allocated output leaves SIG off");
	}
	for (int id : claimed) videoBusRelease(id);
}

void patchSettings() {
	LineField field;
	field.model = modelLineField;
	auto* count = field.getParamQuantity(LineField::LINES_PARAM);
	check(count->getDisplayValue() == 38.f && count->getValue() == 0.55f,
		"line count tooltip displays an integer without snapping the saved setting");
	const int bus = field.videoBus.id();
	field.rigidZRotation = field.invertHeightOnly = field.scaledStrokes = true;
	json_t* saved = field.dataToJson();
	field.rigidZRotation = field.invertHeightOnly = field.scaledStrokes = false;
	field.dataFromJson(saved);
	json_decref(saved);
	check(field.rigidZRotation && field.invertHeightOnly && field.scaledStrokes && field.videoBus.id() == bus,
		"right-click settings and bus survive a patch round trip");
	for (const std::string name : {"00 Classic Terrain", "01 Tall Luma Peaks", "02 Dense Wireframe", "03 Ghost Mix", "04 Inverted Valley"}) {
		json_t* preset = json_load_file(("presets/LineField/" + name + ".vcvm").c_str(), 0, nullptr);
		check(preset != nullptr, "factory preset is readable");
		if (!preset) continue;
		field.rigidZRotation = field.invertHeightOnly = field.scaledStrokes = true;
		field.fromJson(preset);
		json_decref(preset);
		check(field.videoBus.id() == bus && !field.rigidZRotation && !field.invertHeightOnly && !field.scaledStrokes,
			"factory preset preserves the existing bus and selects legacy options");
	}
	json_t* legacy = json_pack("{s:f}", "outputBusVoltage", 30.0);
	field.dataFromJson(legacy);
	json_decref(legacy);
	check(field.videoBus.id() == 30, "legacy patch voltage can reclaim a free preferred bus");
}

void pictures() {
	LineField field;
	VideoBusOwner source;
	const int external = videoExternalFrameAllocate();
	videoBusPublishExternalFrame(source.id(), external);
	patch(field.inputs[0], source.voltage());
	const auto set = [&](int id, float value) { field.params[id].setValue(value); };
	set(LineField::X_TILT_PARAM, 0.f);
	set(LineField::DEPTH_PARAM, 0.f);
	set(LineField::PERSPECTIVE_PARAM, 0.f);
	set(LineField::GAIN_PARAM, 1.f);
	VideoGraphRenderer renderer;
	auto render = [&](int w, int h, unsigned char fill, bool edge = false, bool precise = false) {
		std::vector<unsigned char> pixels(static_cast<size_t>(w) * h * 4, fill);
		for (size_t i = 0; i < pixels.size(); i += 4) {
			pixels[i + 3] = 255;
			if (edge && (i / 4) % w == static_cast<size_t>(w - 1))
				std::fill_n(pixels.data() + i, 3, 255);
		}
		videoExternalFramePublish(external, pixels.data(), w, h, 0.0);
		field.process(args);
		VideoFrame out;
		renderer.setFullPrecision(precise);
		renderer.beginPass();
		check(renderer.renderBusInPass(field.videoBus.id(), w, h, out, precise) == VideoGraphRenderer::Status::Ok,
			"Line Field renders on an active source");
		return out;
	};
	check(render(640, 240, 0, true)[(26 * 640 + 569) * 4] == 255, "rightmost source sample reaches end of the projected trace with its own shade");
	check(render(1, 24, 255)[3 * 4] > 0, "one-column raster still draws points");

	const auto first = render(320, 240, 0);
	set(LineField::INVERT_PARAM, 1.f);
	check(render(320, 240, 0) != first, "legacy invert affects shading at zero depth");
	field.invertHeightOnly = true;
	check(render(320, 240, 0) == first, "height-only invert leaves shading unchanged at zero depth");
	const auto shortTurn = [&](bool rigid) {
		field.rigidZRotation = rigid;
		set(LineField::Z_SPIN_PARAM, 0.5f);
		const auto frame = render(320, 240, 255);
		return std::any_of(frame.begin(), frame.begin() + 320 * 4, [](unsigned char v) { return v > 0 && v < 255; });
	};
	check(!shortTurn(false) && shortTurn(true), "rigid quarter turn can clip a wide field while default leaves margins");
	set(LineField::Z_SPIN_PARAM, 0.f);
	set(LineField::INVERT_PARAM, 0.f);

	const auto average = [](const VideoFrame& frame) {
		double sum = 0.0;
		for (size_t i = 0; i < frame.size(); i += 4) sum += frame[i];
		return sum / (frame.size() / 4);
	};
	field.scaledStrokes = true;
	set(LineField::LINES_PARAM, 0.65f);
	const double before = average(render(320, 240, 255));
	set(LineField::LINES_PARAM, 0.6501f);
	const double after = average(render(320, 240, 255));
	check(std::abs(before - after) < 1.0, "scaled stroke brightness varies smoothly across the legacy threshold");
	set(LineField::LINES_PARAM, 0.55f);
	const double small = average(render(320, 240, 255));
	const double large = average(render(1440, 1080, 255));
	check(std::abs(small - large) < 0.2 * small, "scaled strokes retain brightness between 240 and 1080 lines");

	field.scaledStrokes = false;
	set(LineField::GAIN_PARAM, 0.f);
	set(LineField::MIX_PARAM, 0.f);
	check(render(32, 24, 255)[0] == 255, "zero MIX is a byte-exact bypass");
	set(LineField::MIX_PARAM, 0.00005f);
	check(render(32, 24, 255)[0] == 254, "MIX above zero blends even in the old bypass range");
	check(render(32, 24, 255, false, true).precise[0] < 255.f, "full precision MIX starts blending above zero");
	set(LineField::MIX_PARAM, 0.9995f);
	const auto almost = render(32, 24, 255, false, true);
	set(LineField::MIX_PARAM, 1.f);
	const auto full = render(32, 24, 255, false, true);
	check(almost.precise[0] > 0.f && full.precise[0] == 0.f, "full precision MIX includes the source until exactly one");
	videoExternalFrameRelease(external);
}
}

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	Plugin plugin;
	plugin.slug = "VideoResearchUnit";
	plugin.addModel(modelLineField);
	rack::plugin::plugins.push_back(&plugin);
	routing();
	patchSettings();
	pictures();
	rack::plugin::plugins.pop_back();
	std::printf("line_field_module_test: %d failures\n", failures);
	return failures != 0;
}
