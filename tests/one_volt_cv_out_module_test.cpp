#include "../src/OneVoltCvOut.cpp"

#include <cstdio>
#include <limits>

Plugin* pluginInstance = nullptr;

namespace {
int failures = 0;

void check(bool ok, const char* message) {
	if (!ok) {
		++failures;
		std::fprintf(stderr, "FAIL: %s\n", message);
	}
}

int laneParam(int lane, int control) {
	return OneVoltCvOut::LANE_PARAMS + 4 * lane + control;
}

void patch(OneVoltCvOut& module, int lane, float volts) {
	module.inputs[lane].channels = 2;
	module.inputs[lane].setVoltage(volts, 0);
	module.inputs[lane].setVoltage(100.f, 1);
	module.outputs[lane].channels = 1;
}

void checkOutputs(OneVoltCvOut& module, float even, float odd, const char* message) {
	for (int lane = 0; lane < OneVoltCvOut::kLaneCount; ++lane) {
		check(module.outputs[lane].getVoltage() == (lane % 2 == 0 ? even : odd), message);
	}
}

void routing(const Module::ProcessArgs& args) {
	OneVoltCvOut module;
	for (int lane = 0; lane < OneVoltCvOut::kLaneCount; ++lane) {
		patch(module, lane, 5.f);
		module.params[laneParam(lane, 1)].setValue(0.75f);
		module.params[laneParam(lane, 3)].setValue(lane % 2);
	}
	module.process(args);
	checkOutputs(module, 1.f, 0.25f, "scale channel zero, invert before offset and clamp");
	for (int lane = 0; lane < OneVoltCvOut::kLaneCount; ++lane) {
		check(module.outputs[lane].isMonophonic(), "polyphonic CV produces one output channel");
		check(module.lights[OneVoltCvOut::CLIP_LIGHTS + lane].getBrightness() == (lane % 2 == 0 ? 1.f : 0.f),
			"red shows clipping");
		module.inputs[lane].channels = 0;
	}
	module.params[OneVoltCvOut::RANGE_PARAM].setValue(3.f);
	module.process(args);
	checkOutputs(module, 0.75f, 0.75f, "open inputs contribute 0 V while offset remains active");
	OneVoltCvOut zero;
	zero.params[OneVoltCvOut::RANGE_PARAM].setValue(3.f);
	zero.process(args);
	check(zero.lights[OneVoltCvOut::OUTPUT_LIGHTS].getBrightness() == 0.5f, "bipolar 0 V is the green midpoint");
}

void rangeAndSlew(const Module::ProcessArgs& args) {
	OneVoltCvOut module;
	module.params[OneVoltCvOut::RANGE_PARAM].setValue(3.f);
	for (int lane = 0; lane < OneVoltCvOut::kLaneCount; ++lane) {
		patch(module, lane, lane % 2 == 0 ? 10.f : -10.f);
		module.params[laneParam(lane, 0)].setValue(1.f);
	}
	module.process(args);
	checkOutputs(module, 5.f, -5.f, "bipolar five-volt range");
	for (int lane = 0; lane < OneVoltCvOut::kLaneCount; ++lane) {
		module.params[laneParam(lane, 2)].setValue(1.f);
	}
	module.params[OneVoltCvOut::RANGE_PARAM].setValue(0.f);
	module.process(args);
	checkOutputs(module, 1.f, 0.f, "narrowing range clamps existing slew state before the first output sample");

	module.params[OneVoltCvOut::SAFE_PARAM].setValue(1.f);
	module.process(args);
	module.params[OneVoltCvOut::SAFE_PARAM].setValue(0.f);
	module.params[OneVoltCvOut::RANGE_PARAM].setValue(3.f);
	const int quarterSecond = static_cast<int>(args.sampleRate / 4.f);
	for (int sample = 0; sample < quarterSecond; ++sample) {
		module.process(args);
	}
	const float expected = 5.f * (1.f - std::exp(-1.f));
	for (int lane = 0; lane < OneVoltCvOut::kLaneCount; ++lane) {
		const float signedExpected = lane % 2 == 0 ? expected : -expected;
		check(std::abs(module.outputs[lane].getVoltage() - signedExpected) < 0.00001f,
			"maximum slew follows the same step response at every sample rate");
	}
	for (int sample = quarterSecond; sample < 10 * static_cast<int>(args.sampleRate); ++sample) {
		module.process(args);
	}
	checkOutputs(module, 5.f, -5.f, "held target converges to the full output voltage");

	module.params[OneVoltCvOut::RANGE_PARAM].setValue(2.f);
	module.process(args);
	checkOutputs(module, 5.f, 0.f, "switch to unipolar clamps negative slew history");
	module.params[OneVoltCvOut::RANGE_PARAM].setValue(1.f);
	module.process(args);
	check(module.outputs[0].getVoltage() == 1.f && module.outputs[1].getVoltage() < 0.f,
		"one-volt bipolar range limits positive history and slews negative output");
}

void faultsAndReferences(const Module::ProcessArgs& args) {
	using Limits = std::numeric_limits<float>;
	const float badVoltages[] = {Limits::quiet_NaN(), Limits::infinity(), -Limits::infinity()};
	const float paramsInUse[] = {1.f, 0.25f, 1.f, 0.f};
	OneVoltCvOut module;
	module.params[OneVoltCvOut::RANGE_PARAM].setValue(3.f);
	for (int lane = 0; lane < OneVoltCvOut::kLaneCount; ++lane) {
		patch(module, lane, 2.f);
		for (int control = 0; control < 4; ++control) {
			module.params[laneParam(lane, control)].setValue(paramsInUse[control]);
		}
	}
	for (int lane = 0; lane < OneVoltCvOut::kLaneCount; ++lane) {
		for (float bad : badVoltages) {
			module.params[OneVoltCvOut::CAL_PARAM].setValue(3.f);
			module.process(args);
			checkOutputs(module, 1.f, 1.f, "CAL seeds the slew state immediately");
			module.params[OneVoltCvOut::CAL_PARAM].setValue(0.f);
			module.inputs[lane].setVoltage(bad);
			module.process(args);
			check(module.outputs[lane].getVoltage() == 0.f, "invalid CV immediately zeroes the affected lane");
			check(module.lights[OneVoltCvOut::CLIP_LIGHTS + lane].getBrightness() == 1.f, "invalid CV lights red");
			check(module.outputs[(lane + 1) % OneVoltCvOut::kLaneCount].getVoltage() > 1.f, "invalid CV is isolated to its lane");
			module.inputs[lane].setVoltage(2.f);
			module.process(args);
			check(module.outputs[lane].getVoltage() > 0.f && module.outputs[lane].getVoltage() < 0.01f,
				"restored CV slews from zero after the fault");
		}
		for (int control = 0; control < 4; ++control) {
			module.params[laneParam(lane, control)].setValue(Limits::quiet_NaN());
			module.process(args);
			check(module.outputs[lane].getVoltage() == 0.f, "invalid lane parameter immediately zeroes that lane");
			module.params[laneParam(lane, control)].setValue(paramsInUse[control]);
		}
	}
	for (int lane = 0; lane < OneVoltCvOut::kLaneCount; ++lane) {
		module.inputs[lane].setVoltage(Limits::quiet_NaN());
	}
	for (int cal = 1; cal <= 3; ++cal) {
		module.params[OneVoltCvOut::CAL_PARAM].setValue(cal);
		module.process(args);
		checkOutputs(module, (cal - 1) * 0.5f, (cal - 1) * 0.5f, "all three references bypass lane controls and invalid CV");
	}
	module.params[OneVoltCvOut::SAFE_PARAM].setValue(1.f);
	module.process(args);
	checkOutputs(module, 0.f, 0.f, "SAFE overrides CAL on all lanes");
	for (int id = 0; id < OneVoltCvOut::PARAMS_LEN; ++id) {
		check(module.paramQuantities[id]->randomizeEnabled == (id >= OneVoltCvOut::LANE_PARAMS),
			"randomize excludes the three global controls only");
	}
	module.onReset({});
	check(module.params[OneVoltCvOut::RANGE_PARAM].getValue() == 0.f
		&& module.params[OneVoltCvOut::CAL_PARAM].getValue() == 0.f
		&& module.params[OneVoltCvOut::SAFE_PARAM].getValue() == 0.f, "Initialize restores the original Run defaults");
}
}

int main() {
	Context context;
	context.engine = new engine::Engine;
	contextSet(&context);
	routing({48000.f, 1.f / 48000.f, 0});
	for (float rate : {44100.f, 48000.f, 96000.f, 192000.f}) {
		const Module::ProcessArgs args {rate, 1.f / rate, 0};
		rangeAndSlew(args);
		faultsAndReferences(args);
	}
	contextSet(nullptr);
	std::printf("1V CV Out module: %d failures\n", failures);
	return failures != 0;
}
