// Exercise the Rack parameter display, preset loading and SYNC without the Rack GUI.
#include "../src/VectorOsc.cpp"

#include <cstdio>
#include <cstdlib>
#include <new>

Plugin* pluginInstance = nullptr;

namespace {
int allocations = 0;
bool countAllocations = false;
}

void* operator new(std::size_t size) {
	if (countAllocations) ++allocations;
	if (void* memory = std::malloc(size ? size : 1)) return memory;
	throw std::bad_alloc();
}

void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

namespace {
using Osc = VectorOsc;
const Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};

void check(bool result, const char* message) {
	if (!result) {
		std::fprintf(stderr, "FAIL: %s\n", message);
		std::exit(1);
	}
}

bool sameOutputs(Osc& a, Osc& b) {
	for (int id = 0; id < Osc::OUTPUTS_LEN; ++id) {
		if (a.outputs[id].getVoltage() != b.outputs[id].getVoltage()) return false;
	}
	return true;
}
}

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);

	Osc module;
	module.params[Osc::WAVE_PARAM].setValue(1.3f);
	countAllocations = true;
	module.process(args);
	countAllocations = false;
	check(allocations == 0, "the first sample of the extended wave allocates nothing");

	auto* fine = module.paramQuantities[Osc::FINE_PARAM];
	fine->setValue(.5f);
	check(fine->getDisplayValue() == .25f, "FINE displays the squared semitone value");
	fine->setDisplayValue(-.25f);
	check(fine->getValue() == -.5f, "FINE entry inverts the signed square");
	fine->setDisplayValueString("0.25");
	check(fine->getValue() == .5f, "Rack text entry accepts FINE in semitones");

	for (int id = Osc::RATIO_CV_PARAM; id < Osc::PARAMS_LEN; ++id)
		module.params[id].setValue(-.75f);
	json_t* preset = json_pack("[{s:i,s:f},{s:i,s:f},{s:i,s:f}]", "id", Osc::FINE_PARAM, "value", 0.0,
		"id", Osc::WAVE_PARAM, "value", 0.0, "id", Osc::LEVEL_CV_PARAM, "value", -.25);
	module.paramsFromJson(preset);
	for (int id = Osc::RATIO_CV_PARAM; id < Osc::LEVEL_CV_PARAM; ++id)
		check(module.params[id].getValue() == 1.f, "omitted AMT restores its default");
	check(module.params[Osc::LEVEL_CV_PARAM].getValue() == -.25f, "saved AMT overrides its default");

	Osc fresh;
	fresh.paramsFromJson(preset);
	for (int n = 0; n < 512; ++n) {
		module.process(args);
		fresh.process(args);
		check(sameOutputs(module, fresh), "loading a preset restarts the figure and Z");
	}
	module.inputs[Osc::SYNC_INPUT].channels = 1;
	module.inputs[Osc::SYNC_INPUT].setVoltage(0.f);
	module.process(args);
	module.inputs[Osc::SYNC_INPUT].setVoltage(10.f);
	fresh.paramsFromJson(preset);
	for (int n = 0; n < 512; ++n) {
		module.process(args);
		fresh.process(args);
		check(sameOutputs(module, fresh), "SYNC restarts once per edge, including Z");
	}
	json_decref(preset);

	std::puts("vector_osc_module_test passed");
}
