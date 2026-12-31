#include "../src/Raster.cpp"
#include "../src/VideoProbe.cpp"
#include "video_graph_renderer.hpp"

Plugin* pluginInstance = nullptr;

namespace {
constexpr int kWidth = 64;
constexpr int kHeight = 48;
using Picture = VideoGraphRenderer::Frame;
int failures = 0;
int checks = 0;

void check(bool passed, const char* message) {
	++checks;
	if (!passed) {
		++failures;
		std::fprintf(stderr, "FAIL: %s\n", message);
	}
}

void patch(Raster& module, Raster::InputId input, float voltage) {
	module.inputs[input].channels = 1;
	module.inputs[input].setVoltage(voltage);
}

void feed(Raster& module, int64_t first, int64_t end, float rate = 48000.f) {
	for (int64_t frame = first; frame < end; ++frame) module.process({rate, 1.f / rate, frame});
}

const Picture& draw(Raster& module, VideoGraphRenderer& renderer) {
	return renderer.renderBus(module.videoBus.id(), kWidth, kHeight);
}

int red(const Picture& picture, int x, int y) {
	return picture[(y * kWidth + x) * 4];
}

bool solid(const Picture& picture, unsigned char shade) {
	if (picture.size() != kWidth * kHeight * 4) return false;
	for (size_t i = 0; i < picture.size(); i += 4) {
		if (picture[i] != shade || picture[i + 1] != shade || picture[i + 2] != shade || picture[i + 3] != 255) return false;
	}
	return true;
}

void testCaptureChanges(int slowStep) {
	VideoGraphRenderer renderer;
	int bus;
	int slot;
	{
		Raster module;
		bus = module.videoBus.id();
		slot = module.signalSlotId;
		module.params[Raster::SLOW_PARAM].setValue(slowStep);
		patch(module, Raster::BRIGHT_INPUT, 10.f);
		feed(module, 0, 3500);
		check(solid(draw(module, renderer), 255), "capture paints a white picture");
	}
	Raster module;
	module.params[Raster::SLOW_PARAM].setValue(slowStep);
	check(module.videoBus.id() == bus && module.signalSlotId == slot, "replacement reuses both numeric IDs");
	patch(module, Raster::BRIGHT_INPUT, 0.f);
	feed(module, 3500, 3501);
	check(solid(draw(module, renderer), 0), "replacement starts with black despite reusing both IDs");

	auto reset = [&](int64_t frame, auto change, const char* message, float rate = 48000.f) {
		patch(module, Raster::BRIGHT_INPUT, 10.f);
		feed(module, frame - 3500, frame);
		check(solid(draw(module, renderer), 255), "independent capture produced white before reset");
		patch(module, Raster::BRIGHT_INPUT, 0.f);
		change();
		feed(module, frame, frame + 1, rate);
		check(solid(draw(module, renderer), 0), message);
	};
	reset(7001, [&] { patch(module, Raster::X_INPUT, 0.f); }, "patching X discards RGB history");
	module.inputs[Raster::X_INPUT].channels = 0;
	reset(10502, [&] { module.params[Raster::LINES_PARAM].setValue(120); }, "changing lines clears capture");
	reset(14003, [&] { module.params[Raster::FILL_PARAM].setValue(1); }, "changing fill clears capture");
	reset(17504, [&] { module.params[Raster::SLOW_PARAM].setValue(1 - slowStep); }, "changing slow clears capture");
	reset(21005, [] {}, "changing sample rate clears capture", 96000.f);

	patch(module, Raster::BRIGHT_INPUT, 10.f);
	feed(module, 22000, 26000);
	check(solid(draw(module, renderer), 255), "white picture before restarting engine frames");
	patch(module, Raster::BRIGHT_INPUT, 0.f);
	feed(module, 0, 1);
	check(solid(draw(module, renderer), 0), "engine restart clears capture");
	patch(module, Raster::BRIGHT_INPUT, 10.f);
	feed(module, 1, 3500);
	check(solid(draw(module, renderer), 255), "white picture before bypass");
	module.onBypass({});
	module.processBypass({48000.f, 1.f / 48000.f, 3500});
	check(!videoBusIsActive(bus) && module.outputs[Raster::BUS_OUTPUT].getVoltage() == 0.f, "bypass clears bus and output");
	patch(module, Raster::BRIGHT_INPUT, 0.f);
	feed(module, 3501, 3502);
	check(solid(draw(module, renderer), 0), "resume does not recover the bypassed picture");

	module.params[Raster::SLOW_PARAM].setValue(2);
	check(module.getParamQuantity(Raster::LINES_PARAM)->getDisplayValueString().find("1739 samples") != std::string::npos,
		"120 lines at x4 show 1739 samples per picture");
	json_t* legacy = json_pack("[{s:i,s:f}]", "id", Raster::LINES_PARAM, "value", 240.);
	module.paramsFromJson(legacy);
	json_decref(legacy);
	check(module.params[Raster::SLOW_PARAM].getValue() == 0.f, "legacy parameters restore SLOW x1");
}

void testEdgesAndGrey() {
	VideoGraphRenderer renderer;
	for (float x : {-5.f, 5.f}) {
		for (float y : {-5.f, 5.f}) {
			Raster module;
			patch(module, Raster::BRIGHT_INPUT, 10.f);
			patch(module, Raster::R_INPUT, -10.f);
			patch(module, Raster::X_INPUT, x);
			patch(module, Raster::Y_INPUT, y);
			feed(module, 0, 2000);
			const auto& picture = draw(module, renderer);
			check(red(picture, x < 0 ? 0 : kWidth - 1, y > 0 ? 0 : kHeight - 1) == 201,
				"±5 V reaches each corner and channels clip before conversion to grey");
		}
	}
}

void testJoinAndTrails() {
	for (bool placed : {false, true}) {
		auto join = [&](bool split) -> Picture {
			Raster module;
			VideoGraphRenderer renderer;
			module.params[Raster::LINES_PARAM].setValue(24);
			module.params[Raster::SLOW_PARAM].setValue(3);
			module.params[Raster::FILL_PARAM].setValue(1);
			patch(module, Raster::BRIGHT_INPUT, placed ? 10.f : 0.f);
			if (placed) {
				patch(module, Raster::X_INPUT, -4.f);
				patch(module, Raster::Y_INPUT, 0.f);
			}
			feed(module, 0, 200);
			if (split) draw(module, renderer);
			if (placed) patch(module, Raster::X_INPUT, 4.f);
			else patch(module, Raster::BRIGHT_INPUT, 10.f);
			feed(module, 200, 400);
			return draw(module, renderer);
		};
		const auto contiguous = join(false);
		check(contiguous == join(true), placed ? "XY join spans render batches" : "RGB interpolation spans render batches");
		if (placed) check(red(contiguous, kWidth / 2, kHeight / 2) == 255, "XY join fills the gap between dots");
		else {
			bool interpolated = false;
			for (size_t i = 0; i < contiguous.size(); i += 4) interpolated |= contiguous[i] > 0 && contiguous[i] < 255;
			check(interpolated, "plain JOIN blends RGB sample centres");
		}
	}

	Raster module;
	VideoGraphRenderer renderer;
	module.params[Raster::SLOW_PARAM].setValue(3);
	module.params[Raster::FILL_PARAM].setValue(1);
	patch(module, Raster::Y_INPUT, 4.f);
	patch(module, Raster::BRIGHT_INPUT, 10.f);
	feed(module, 0, 3);
	patch(module, Raster::Y_INPUT, -4.f);
	feed(module, 3, 6);
	check(red(draw(module, renderer), 6, kHeight / 2) == 255, "Y-only JOIN slopes between sample coordinates");

	Raster stroke;
	stroke.params[Raster::SLOW_PARAM].setValue(3);
	patch(stroke, Raster::BRIGHT_INPUT, 10.f);
	patch(stroke, Raster::X_INPUT, -3.f);
	const vclock::Clock clock(48000.0, 240, 8);
	const int64_t boundary = static_cast<int64_t>(std::ceil(clock.fieldStartFrame(1)));
	feed(stroke, 0, boundary);
	check(red(draw(stroke, renderer), 12, 24) == 255, "first slow picture draws the left stroke");
	patch(stroke, Raster::X_INPUT, 3.f);
	feed(stroke, boundary, boundary + 4000);
	const auto& next = draw(stroke, renderer);
	check(red(next, 12, 24) == 0 && red(next, 51, 24) == 255, "X-only placement clears previous picture on the next field");
}

void testCableCompensation() {
	VideoProbe probe;
	probe.params[VideoProbe::SCAN_PARAM].setValue(1.f);
	std::vector<unsigned char> split(video_probe::kW * video_probe::kH * 4, 255);
	for (int y = 0; y < video_probe::kH; ++y) {
		for (int x = 0; x < video_probe::kW / 2; ++x) {
			auto* pixel = &split[(y * video_probe::kW + x) * 4];
			pixel[0] = pixel[1] = pixel[2] = 0;
		}
	}
	video_probe::Analyzer analyzer;
	auto& source = probe.frames[probe.handOff.writeIndex()];
	analyzer.analyze(split.data(), source);
	source.request = probe.currentRequest;
	probe.handOff.publish();
	probe.drawFrame.store(0);

	Raster direct, legacy, compensated;
	legacy.model = modelRaster;
	compensated.model = modelRaster;
	check(!compensated.compensateOneRackCable.load(), "new Raster defaults to uncompensated");
	compensated.compensateOneRackCable.store(true);
	float cable = 0.f;
	for (int64_t frame = 0; frame < 4000; ++frame) {
		const Module::ProcessArgs args {48000.f, 1.f / 48000.f, frame};
		probe.process(args);
		const float now = probe.outputs[VideoProbe::LUMA_OUTPUT].getVoltage();
		patch(direct, Raster::BRIGHT_INPUT, now);
		patch(legacy, Raster::BRIGHT_INPUT, cable);
		patch(compensated, Raster::BRIGHT_INPUT, cable);
		direct.process(args);
		legacy.process(args);
		compensated.process(args);
		cable = now;
	}
	VideoGraphRenderer renderer;
	const Picture reference = draw(direct, renderer);
	check(red(reference, 0, 0) == 0 && red(reference, kWidth - 1, 0) == 255, "Probe scan has distinguishable left and right");
	check(draw(legacy, renderer) != reference, "one uncompensated cable shifts the scanned picture");
	check(draw(compensated, renderer) == reference, "compensated cable gives the same scan as zero delay");

	json_t* saved = compensated.toJson();
	legacy.fromJson(saved);
	check(json_is_true(json_object_get(json_object_get(saved, "data"), "compensateOneRackCable")) &&
		legacy.compensateOneRackCable.load(), "cable setting is saved and restored");
	json_decref(saved);
	saved = compensated.toJson();
	json_object_del(saved, "data");
	legacy.fromJson(saved);
	check(!legacy.compensateOneRackCable.load(), "patch without saved data restores uncompensated timing");
	json_decref(saved);
	compensated.onReset({});
	check(!compensated.compensateOneRackCable.load(), "Initialize restores uncompensated timing");
}

void testCaptureExhaustion() {
	std::array<int, kSignalRingSlotCount> slots {};
	for (int& slot : slots) slot = rasterCaptureAllocate();
	Raster waiting;
	feed(waiting, 0, 1);
	check(waiting.signalSlotId == 0 && waiting.videoBus.id() > 0 &&
		!videoBusIsActive(waiting.videoBus.id()) && waiting.outputs[Raster::BUS_OUTPUT].getVoltage() == 0.f,
		"capture exhaustion leaves the reserved bus inactive and emits no token");
	rasterCaptureRelease(slots.back());
	feed(waiting, 1, 65);
	check(waiting.signalSlotId == slots.back() && videoBusIsActive(waiting.videoBus.id()) &&
		waiting.outputs[Raster::BUS_OUTPUT].getVoltage() > 0.f, "capture resumes when a slot is released");
	for (size_t i = 0; i + 1 < slots.size(); ++i) rasterCaptureRelease(slots[i]);
}

void testRatesAndExhaustion() {
	std::vector<std::unique_ptr<VideoBusOwner>> buses;
	for (int i = 0; i < kVideoBusCount; ++i) buses.emplace_back(std::make_unique<VideoBusOwner>());
	Raster waiting;
	feed(waiting, 0, 1);
	check(waiting.videoBus.id() == 0 && waiting.outputs[Raster::BUS_OUTPUT].getVoltage() == 0.f, "bus exhaustion emits no token");
	buses.pop_back();
	feed(waiting, 1, 65);
	check(videoBusIsActive(waiting.videoBus.id()) && waiting.outputs[Raster::BUS_OUTPUT].getVoltage() > 0.f, "module claims a bus released after construction");
	buses.clear();

	for (const auto& [rate, step] : {std::pair{192000.f, 2}, std::pair{768000.f, 0}}) {
		Raster module;
		VideoGraphRenderer renderer;
		module.params[Raster::LINES_PARAM].setValue(600);
		module.params[Raster::SLOW_PARAM].setValue(step);
		patch(module, Raster::BRIGHT_INPUT, 10.f);
		for (int64_t frame = 0; frame < rate / 4; frame += 9600) {
			feed(module, frame, frame + 9600, rate);
			draw(module, renderer);
		}
		check(solid(draw(module, renderer), 255), "large render batches and large complete fields retain every row");
	}
}
}

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	Plugin plugin;
	plugin.slug = "VideoResearchUnit";
	modelRaster->plugin = &plugin;
	plugin.models.push_back(modelRaster);
	rack::plugin::plugins.push_back(&plugin);
	testCaptureChanges(0);
	testCaptureChanges(1);
	testEdgesAndGrey();
	testJoinAndTrails();
	testRatesAndExhaustion();
	testCaptureExhaustion();
	testCableCompensation();
	rack::plugin::plugins.pop_back();
	rack::contextSet(nullptr);
	std::printf("raster_module_test: %d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
