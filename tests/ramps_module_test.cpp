// Headless panel preview checks using Rack's real module and ports.
#include "../src/Ramps.cpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

Plugin* pluginInstance = nullptr;

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	context.event = new rack::widget::EventState;
	rack::contextSet(&context);
	int fails = 0;
	int checks = 0;
	auto check = [&](bool condition, const char* message) {
		++checks;
		if (!condition) {
			++fails;
			std::fprintf(stderr, "FAIL: %s\n", message);
		}
	};
	using Preview = RampsPreviewWidget;
	constexpr int w = Preview::imageWidth;
	constexpr int h = Preview::imageHeight;
	auto pixels = [](Preview& preview) {
		const auto* data = preview.picture();
		return std::vector<unsigned char>(data, data + w * h * 4);
	};

	Preview browser;
	browser.box.size = mm2px(Vec(kRampsPreview[2], kRampsPreview[3]));
	const Rect fit = browser.imageBox();
	const Vec expectedSize = mm2px(Vec(kRampsPreview[3] * w / h, kRampsPreview[3]));
	check(w * 3 == h * 4 && (fit.size - expectedSize).norm() < 0.001f
		&& (fit.pos - mm2px(Vec((kRampsPreview[2] - kRampsPreview[3] * w / h) * 0.5f, 0.f))).norm() < 0.001f, "the preview fits a centered 4:3 picture in the existing opening");
	std::vector<unsigned char> defaults;
	renderRamps(defaults, w, h, RampsParams {});
	check(pixels(browser) == defaults && renderService().sizeCount() == 0, "the browser draws the defaults without a video bus");

	Module::ProcessArgs args {};
	for (bool threaded : {false, true}) {
		auto& service = renderService();
		service.clear();
		service.setThreadAutoStart(false);
		service.setThreadMode(threaded);
		{
			Ramps module;
			module.model = modelRamps;
			Preview preview;
			preview.module = &module;
			check(pixels(preview) == defaults, "the live preview starts with the defaults");

			VideoBusOwner source;
			RampsParams modulator;
			modulator.axisA = 1;
			videoBusPublishRamps(source.id(), modulator);
			module.inputs[Ramps::MOD_INPUT].channels = 1;
			module.inputs[Ramps::MOD_INPUT].setVoltage(source.voltage());
			module.params[Ramps::PHASE_A_PARAM].setValue(0.125f);
			module.process(args);
			if (threaded) service.runTickForTest();
			const auto dry = pixels(preview);
			check(dry != defaults, "the preview shows the live module's controls");

			module.params[Ramps::MOD_AMOUNT_PARAM].setValue(0.375f);
			module.process(args);
			if (threaded) {
				check(pixels(preview) == dry, "the preview holds the last frame until a threaded render finishes");
				service.runTickForTest();
			}
			const auto wet = pixels(preview);
			VideoGraphRenderer reference;
			const auto& expected = reference.renderBus(module.videoBus.id(), w, h);
			check(wet != dry, "MOD IN changes the panel picture");
			check(wet == expected, "the preview matches the rendered output bus at panel resolution");

			videoBusClear(module.videoBus.id());
			if (threaded) service.runTickForTest();
			check(pixels(preview) == wet, "the preview keeps the last good picture when the output bus disappears");

			module.params[Ramps::MOD_AMOUNT_PARAM].setValue(0.f);
			module.process(args);
			if (threaded) service.runTickForTest();
			check(pixels(preview) == dry, "the preview updates when the output bus returns");
		}
		check(service.registrationCount() == 0, "destroying the preview clears its registration");
		service.setThreadMode(false);
	}
	renderService().clear();

	Ramps module;
	module.process(args);
	VideoBusNode node;
	check(videoBusReadNode(module.videoBus.id(), node) && node.ramps.coordXBus == 0 &&
		node.ramps.coordYBus == 0 && node.ramps.wantedOutputs == 0, "open coordinates and taps publish as absent");
	VideoBusOwner axis;
	module.inputs[Ramps::COORD_Y_INPUT].channels = 1;
	module.inputs[Ramps::COORD_Y_INPUT].setVoltage(axis.voltage());
	module.outputs[Ramps::DIFF_OUTPUT].channels = 1;
	module.process(args);
	const int tap = videoBusIdFromVoltage(module.outputs[Ramps::DIFF_OUTPUT].getVoltage());
	check(videoBusReadNode(module.videoBus.id(), node) && node.ramps.coordXBus == 0 &&
		node.ramps.coordYBus == axis.id() && node.ramps.wantedOutputs == (1u << Ramps::DIFF_OUTPUT),
		"only the connected coordinate and tap are published");
	check(tap > 1 && videoBusReadNode(tap, node) && node.sourceBusId == module.videoBus.id() &&
		node.outputTap.index == 4, "DIFF claims tap 4 on its first cable");
	module.outputs[Ramps::DIFF_OUTPUT].channels = 0;
	module.process(args);
	check(!videoBusIsActive(tap), "unplug clears the DIFF bus");
	module.outputs[Ramps::DIFF_OUTPUT].channels = 1;
	module.process(args);
	check(module.outputs[Ramps::DIFF_OUTPUT].getVoltage() == tap && videoBusIsActive(tap),
		"reconnecting uses the reserved DIFF id");

	// All four tap ids, bypass and un-bypass for all five outputs.
	for (int out = Ramps::A_OUTPUT; out < Ramps::OUTPUTS_LEN; ++out) module.outputs[out].channels = 1;
	module.process(args);
	std::array<int, 4> tapIds {};
	bool allTapsValid = true;
	for (int i = 0; i < 4; ++i) {
		tapIds[i] = videoBusIdFromVoltage(module.outputs[Ramps::A_OUTPUT + i].getVoltage());
		allTapsValid &= tapIds[i] > 1 && videoBusReadNode(tapIds[i], node) &&
			node.type == VideoBusNodeType::OutputTap && node.sourceBusId == module.videoBus.id() &&
			node.outputTap.index == i + 1;
	}
	check(allTapsValid, "all four taps claim valid tap ids pointing to Ramps");

	const int primaryId = module.videoBus.id();
	module.onBypass({});
	bool clearedOnBypass = !videoBusIsActive(primaryId) && module.outputs[Ramps::VIDEO_BUS_OUTPUT].getVoltage() == 0.f;
	for (int i = 0; i < 4; ++i) {
		clearedOnBypass &= !videoBusIsActive(tapIds[i]) && module.outputs[Ramps::A_OUTPUT + i].getVoltage() == 0.f;
	}
	check(clearedOnBypass, "onBypass clears primary bus, all taps and all five outputs");

	module.process(args);
	module.processBypass(args);
	bool clearedInBypass = !videoBusIsActive(primaryId) && module.outputs[Ramps::VIDEO_BUS_OUTPUT].getVoltage() == 0.f;
	for (int i = 0; i < 4; ++i) {
		clearedInBypass &= !videoBusIsActive(tapIds[i]) && module.outputs[Ramps::A_OUTPUT + i].getVoltage() == 0.f;
	}
	check(clearedInBypass, "processBypass clears primary bus, all taps and all five outputs");

	module.process(args);
	bool restored = videoBusIsActive(primaryId) && module.outputs[Ramps::VIDEO_BUS_OUTPUT].getVoltage() == static_cast<float>(primaryId);
	for (int i = 0; i < 4; ++i) {
		restored &= videoBusIsActive(tapIds[i]) && module.outputs[Ramps::A_OUTPUT + i].getVoltage() == static_cast<float>(tapIds[i]);
	}
	check(restored, "un-bypassing restores BUS and all four taps with their reserved ids");

	// NaN and +-infinity on PHASE, FREQ and WAVE CV keep every tap plane finite within +-1024.
	{
		const float nan = std::numeric_limits<float>::quiet_NaN();
		const float inf = std::numeric_limits<float>::infinity();
		VideoGraphRenderer r;
		bool allFinite = true;
		for (float bad : {nan, inf, -inf}) {
			for (int cv = Ramps::FREQ_A_INPUT; cv <= Ramps::WAVE_B_INPUT; ++cv) {
				module.inputs[cv].channels = 1;
				module.inputs[cv].setVoltage(bad);
			}
			module.process(args);
			r.beginPass();
			for (int i = 0; i < 4; ++i) {
				SignalView v;
				allFinite &= r.renderSignalInPass(tapIds[i], SignalRead::Native, 8, 8, v) == VideoGraphRenderer::Status::Ok;
				for (size_t k = 0; allFinite && k < 64; ++k) {
					allFinite &= std::isfinite(v.c[0][k]) && std::abs(v.c[0][k]) <= kSignalLimit;
				}
			}
		}
		check(allFinite, "NaN and +-infinity on FREQ, PHASE and WAVE CV keep every tap plane finite within +-1024");
		for (int cv = Ramps::FREQ_A_INPUT; cv <= Ramps::WAVE_B_INPUT; ++cv) {
			module.inputs[cv].channels = 0;
			module.inputs[cv].setVoltage(0.f);
		}
	}

	// Save and restore (including moving primary bus while taps are active).
	{
		json_t* savedParams = nullptr;
		json_t* savedData = nullptr;
		{
			Ramps a;
			a.videoBus.claimPreferred(21);
			a.outputs[Ramps::A_OUTPUT].channels = 1;
			a.params[Ramps::AXIS_A_PARAM].setValue(2.f);
			a.params[Ramps::FREQ_B_PARAM].setValue(0.75f);
			a.params[Ramps::MIX_PARAM].setValue(3.f);
			a.process(args);
			const int oldTap = videoBusIdFromVoltage(a.outputs[Ramps::A_OUTPUT].getVoltage());
			json_t* move = json_pack("{s:i}", "busId", 22);
			a.dataFromJson(move);
			json_decref(move);
			check(a.videoBus.id() == 22 && !videoBusIsActive(oldTap),
				"dataFromJson clears active taps before moving primary bus id");
			a.process(args);
			check(videoBusReadNode(oldTap, node) && node.sourceBusId == 22,
				"after primary move, the tap repoints to the new primary bus");
			savedParams = a.paramsToJson();
			savedData = a.dataToJson();
			check(json_object_size(savedData) == 1 && json_integer_value(json_object_get(savedData, "busId")) == 22,
				"Ramps saves only its primary bus id");
		}
		Ramps b;
		b.paramsFromJson(savedParams);
		b.dataFromJson(savedData);
		b.outputs[Ramps::A_OUTPUT].channels = 1;
		b.process(args);
		const int restoredTap = videoBusIdFromVoltage(b.outputs[Ramps::A_OUTPUT].getVoltage());
		check(b.videoBus.id() == 22 && videoBusReadNode(22, node) && node.ramps.axisA == 2 && node.ramps.mix == 3 &&
			videoBusReadNode(restoredTap, node) && node.sourceBusId == 22 && node.outputTap.index == 1,
			"Ramps controls, primary bus id and tap restore after save/load");
		json_decref(savedParams);
		json_decref(savedData);
	}

	// Primary exhaustion and recovery; tap with no free id gives 0 V.
	{
		std::vector<int> claimed;
		while (const int id = videoBusAllocate()) claimed.push_back(id);
		Ramps exhausted;
		for (int out = Ramps::VIDEO_BUS_OUTPUT; out < Ramps::OUTPUTS_LEN; ++out) exhausted.outputs[out].channels = 1;
		Module::ProcessArgs pArgs {48000.f, 1.f / 48000.f, 0};
		exhausted.process(pArgs);
		bool allZero = exhausted.videoBus.id() == 0;
		for (int out = Ramps::VIDEO_BUS_OUTPUT; out < Ramps::OUTPUTS_LEN; ++out) {
			allZero &= exhausted.outputs[out].getVoltage() == 0.f;
		}
		check(allZero, "exhausted Ramps publishes 0 V on all five outputs");
		const int releasedPrimary = claimed.back();
		claimed.pop_back();
		videoBusRelease(releasedPrimary);
		pArgs.frame = 256;
		exhausted.process(pArgs);
		check(exhausted.videoBus.id() == releasedPrimary &&
			exhausted.outputs[Ramps::VIDEO_BUS_OUTPUT].getVoltage() == static_cast<float>(releasedPrimary) &&
			videoBusIsActive(releasedPrimary),
			"exhausted Ramps retries and recovers primary bus at frame 256");
		bool tapsZero = true;
		for (int out = Ramps::A_OUTPUT; out < Ramps::OUTPUTS_LEN; ++out) {
			tapsZero &= exhausted.outputs[out].getVoltage() == 0.f;
		}
		check(tapsZero, "with no free id left for taps, Ramps taps emit 0 V while BUS stays active");
		for (int id : claimed) videoBusRelease(id);
	}

	std::printf("ramps module: %d checks, %d failures\n", checks, fails);
	return fails ? 1 : 0;
}
