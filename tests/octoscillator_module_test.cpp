// Headless Rack-SDK integration check. No GUI or running Rack needed.
#include "../src/Octoscillator.cpp"
#include <cstdio>
Plugin* pluginInstance = nullptr;
int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	int fails = 0, checks = 0;
	auto check = [&](bool v, const char* msg) { ++checks; if (!v) { ++fails; std::fprintf(stderr, "%s\n", msg); } };
	Octoscillator module;
	check(module.outputs.size() == 24, "24 physical mono outputs");
	check(module.inputs.size() == 3, "three CV inputs");
	rack::engine::Module::ProcessArgs args{};
	args.sampleRate = 48000; args.sampleTime = 1.f / 48000;
	for (int i = 0; i < 100; ++i) module.process(args);
	for (auto& output : module.outputs) check(std::isfinite(output.getVoltage()) && std::abs(output.getVoltage()) <= 10.f, "valid voltage");
	json_t* saved = module.dataToJson();
	Octoscillator restored;
	restored.dataFromJson(saved);
	for (int i = 0; i < 8; ++i) {
		check(restored.engine.local[i].x == module.engine.local[i].x, "local JSON restoration");
		check(restored.engine.local[i].y == module.engine.local[i].y, "local Y restoration");
		check(restored.engine.local[i].z == module.engine.local[i].z, "local Z restoration");
	}
	check(restored.engine.shared.x == module.engine.shared.x, "shared JSON restoration");
	json_t* resaved = restored.dataToJson();
	check(json_equal(saved, resaved), "immediate save after restore preserves snapshot");
	json_decref(resaved);

	bool sameOutputs = true;
	for (int n = 0; n < 65; ++n) {
		if (n == 1) {
			module.inputs[Octoscillator::SPEED_INPUT].setVoltage(4.f);
			restored.inputs[Octoscillator::SPEED_INPUT].setVoltage(4.f);
		}
		module.process(args);
		restored.process(args);
		for (int i = 0; i < 24; ++i)
			sameOutputs &= module.outputs[i].getVoltage() == restored.outputs[i].getVoltage();
	}
	check(sameOutputs, "restored divider and held coefficients continue across a SPEED CV change");

	Octoscillator resetOnEdge;
	resetOnEdge.dataFromJson(saved);
	resetOnEdge.inputs[Octoscillator::RESET_INPUT].setVoltage(10.f);
	resetOnEdge.process(args);
	Octoscillator resetReference;
	resetReference.process(args);
	check(resetOnEdge.engine.local[0].x == resetReference.engine.local[0].x,
		"restored low RESET state recognizes the first rising edge");
	json_t* high = resetOnEdge.dataToJson();
	Octoscillator heldHigh;
	heldHigh.dataFromJson(high);
	heldHigh.inputs[Octoscillator::RESET_INPUT].setVoltage(10.f);
	heldHigh.process(args);
	resetOnEdge.process(args);
	check(heldHigh.engine.local[0].x == resetOnEdge.engine.local[0].x,
		"restored high RESET state does not restart again");
	json_decref(high);

	module.onReset({});
	json_t* initialized = module.dataToJson();
	check(!json_object_get(initialized, "heldControls"), "immediate save after initialize requests fresh controls");
	check(json_number_value(json_array_get(json_array_get(json_object_get(initialized, "trajectories"), 0), 0))
		== octoscillator::initialState(0).x, "immediate save after initialize contains seed");
	json_decref(initialized);

	json_t* held = json_object_get(saved, "heldControls");
	json_array_set_new(json_array_get(json_object_get(held, "channels"), 7), 2, json_real(1e200));
	json_object_set_new(saved, "resetState", json_integer(3));
	restored.dataFromJson(saved);
	check(!restored.controlsReady && restored.resetTrigger.s == dsp::SchmittTrigger::UNINITIALIZED,
		"malformed held coefficients and reset state are discarded");
	restored.process(args);
	check(restored.offsets[7] == 0.f, "malformed held coefficients are refreshed");
	json_object_set_new(saved, "controlClock", json_integer(32));
	restored.dataFromJson(saved);
	check(restored.controlDivider.getClock() == 0, "out-of-range clock rejected");
	json_object_del(saved, "controlClock");
	json_object_del(saved, "heldControls");
	json_object_del(saved, "resetState");
	restored.dataFromJson(saved);
	check(!restored.controlsReady && restored.engine.local[0].x == json_number_value(
		json_array_get(json_array_get(json_object_get(saved, "trajectories"), 0), 0)),
		"legacy trajectory-only JSON still restores motion");
	json_decref(saved);
	json_t* broken = json_pack("{s:[[s,i,i],[i,i,i]]}", "trajectories", "bad", 1, 20, 0, 0, 0);
	const auto prior = restored.engine.local;
	restored.dataFromJson(broken);
	check(restored.engine.local[0].x == prior[0].x && restored.engine.local[1].x == prior[1].x, "malformed JSON ignored");
	json_decref(broken);
	module.params[Octoscillator::RELATE_PARAM].setValue(1);
	for (int n = 0; n < 32; ++n) module.process(args);
	const auto beforeSharedBlend = module.engine.local;
	bool exactRelationship = true;
	for (int n = 0; n < 512; ++n) {
		module.process(args);
		for (int i = 1; i < 8; ++i) for (int c = 0; c < 3; ++c)
			exactRelationship &= module.outputs[i*3+c].getVoltage() == module.outputs[c].getVoltage();
	}
	check(exactRelationship, "full relationship yields exactly equal corresponding voltages");
	check(module.engine.local[0].x != beforeSharedBlend[0].x, "local motion keeps advancing at full relationship");
	bool lit = false;
	for (auto& light : module.lights) lit |= light.getBrightness() > 0.f;
	check(lit, "motion lights indicate activity");
	module.processBypass(args);
	for (auto& light : module.lights) check(light.getBrightness() == 0.f, "bypass extinguishes activity lights");
	module.inputs[Octoscillator::RESET_INPUT].setVoltage(10);
	module.process(args);
	check(std::abs(module.engine.local[0].x-octoscillator::initialState(0).x)<.1, "reset cable restarts");
	json_error_t presetError{};
	json_t* preset = json_load_file("presets/Octoscillator/03 Staggered Doubling.vcvm", 0, &presetError);
	check(preset != nullptr, "Staggered Doubling preset can be read");
	if (preset) {
		Octoscillator staggered;
		staggered.paramsFromJson(json_object_get(preset, "params"));
		staggered.dataFromJson(json_object_get(preset, "data"));
		staggered.process(args);
		for (int i = 1; i < 8; ++i)
			check(std::abs(staggered.rates[i] / staggered.rates[i - 1] - 2.f) < 1e-6f,
				"successive preset local speeds double");
		json_decref(preset);
	}
	std::printf("Octoscillator module: %d checks, %d failures\n", checks, fails);
	rack::contextSet(nullptr);
	return fails ? 1 : 0;
}
