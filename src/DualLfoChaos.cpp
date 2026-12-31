#include "plugin.hpp"
#include "panel_style.hpp"
#include "hz_param.hpp"
#include "lorenz.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr float kLfoMinHz = 0.01f;
constexpr float kLfoMaxHz = 20.f;
constexpr float kModulatedMaxHz = 40.f;
constexpr double kClockSeconds = 0.001;

double readBounded(json_t* root, const char* key, double low, double high, double fallback) {
	json_t* entry = json_object_get(root, key);
	if (!json_is_number(entry))
		return fallback;
	const double value = json_number_value(entry);
	return std::isfinite(value) && value >= low && value <= high ? value : fallback;
}

bool validChaos(const LorenzState& s) {
	return std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.z)
		&& std::abs(s.x) < 50. && std::abs(s.y) < 60. && s.z > 0. && s.z < 80.;
}
// Lorenz time units per second at CHAOS = 0 and CHAOS = 1. CHAOS sets how fast the attractor moves.
constexpr double kSpeedMin = 0.5;
constexpr double kSpeedMax = 32.0;
// Typical extent of the attractor, used to scale the outputs to +/-1 before the 5 V range.
constexpr double kScaleX = 22.0;
constexpr double kScaleY = 28.0;
}

struct DualLfoChaos : Module {
	enum ParamId { RATE_A_PARAM, DEPTH_A_PARAM, RATE_B_PARAM, DEPTH_B_PARAM, CHAOS_PARAM, SLEW_PARAM, BIPOLAR_PARAM, PARAMS_LEN };
	enum InputId { RATE_A_INPUT, RATE_B_INPUT, RESET_INPUT, CHAOS_INPUT, INPUTS_LEN };
	enum OutputId { A_OUTPUT, B_OUTPUT, X_OUTPUT, Y_OUTPUT, SH_OUTPUT, CLOCK_OUTPUT, OUTPUTS_LEN };
	enum LightId { CLOCK_LIGHT, LIGHTS_LEN };

	double phaseA = 0.;
	double phaseB = 0.25;
	float sh = 0.f;
	float outX = 0.f;  // smoothed chaos outputs, -1..1
	float outY = 0.f;
	LorenzState chaos;
	dsp::SchmittTrigger reset;
	double clockRemaining = 0.;

	DualLfoChaos() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		auto* rateA = configParam<ExpHzParamQuantity>(RATE_A_PARAM, 0.f, 1.f, normalizedFromExpHz(0.25f, kLfoMinHz, kLfoMaxHz), "LFO A rate");
		rateA->minHz = kLfoMinHz;
		rateA->maxHz = kLfoMaxHz;
		rateA->description = "0.01–20 Hz before rate CV. A also sets the CLK and S&H rate.";
		configParam(DEPTH_A_PARAM, 0.f, 1.f, 1.f, "LFO A depth")->description = "Changes output A amplitude. B receives the full A waveform for phase modulation.";
		auto* rateB = configParam<ExpHzParamQuantity>(RATE_B_PARAM, 0.f, 1.f, normalizedFromExpHz(0.17f, kLfoMinHz, kLfoMaxHz), "LFO B rate");
		rateB->minHz = kLfoMinHz;
		rateB->maxHz = kLfoMaxHz;
		rateB->description = "0.01–20 Hz before rate CV. A phase-modulates B.";
		configParam(DEPTH_B_PARAM, 0.f, 1.f, 1.f, "LFO B depth");
		configParam(CHAOS_PARAM, 0.f, 1.f, 0.45f, "Chaos speed")->description = "Pace of the deterministic Lorenz trajectory.";
		configParam(SLEW_PARAM, 0.f, 1.f, 0.25f, "Chaos slew")->description = "Smooths X and Y before X is sampled by S&H. Up to a 0.2 s time constant.";
		configSwitch(BIPOLAR_PARAM, 0.f, 1.f, 1.f, "Output range", {"0-10V", "+/-5V"})->description = "Range for A, B, X, Y and S&H. Depth scales A and B around 0 V or 5 V.";
		configInput(RATE_A_INPUT, "Rate A (1 V/oct)")->description = "CV is limited to ±10 V. Effective rate is capped at 40 Hz.";
		configInput(RATE_B_INPUT, "Rate B (1 V/oct)")->description = "CV is limited to ±10 V. Effective rate is capped at 40 Hz.";
		configInput(RESET_INPUT, "Reset LFO phases")->description = "Rising through 2 V sets A to phase 0 and B to a quarter-cycle. Rearms at 0.1 V.";
		configInput(CHAOS_INPUT, "Chaos speed CV")->description = "10 V adds one full turn to the CHAOS knob position.";
		configOutput(A_OUTPUT, "LFO A CV");
		configOutput(B_OUTPUT, "LFO B CV");
		configOutput(X_OUTPUT, "Chaos X CV");
		configOutput(Y_OUTPUT, "Chaos Y CV");
		configOutput(SH_OUTPUT, "Sample and hold CV")->description = "Holds the smoothed X value sampled at each A cycle wrap.";
		configOutput(CLOCK_OUTPUT, "A cycle clock")->description = "A 10 V, 1 ms pulse at each A cycle wrap. Low is 0 V.";
	}

	void clearState() {
		phaseA = 0.;
		phaseB = 0.25;
		chaos = {};
		sh = outX = outY = 0.f;
		clockRemaining = 0.;
		reset.reset();
		lights[CLOCK_LIGHT].setBrightness(0.f);
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		clearState();
	}

	void onPortChange(const PortChangeEvent& e) override {
		if (e.type == Port::INPUT && e.portId == RESET_INPUT && !e.connecting)
			reset.process(0.f, 0.1f, 2.f);
	}

	float rate(ParamId param, InputId input) {
		const float cv = inputs[input].getVoltage();
		const float octaves = std::isfinite(cv) ? clamp(cv, -10.f, 10.f) : 0.f;
		return std::min(expHzFromNormalized(params[param].getValue(), kLfoMinHz, kLfoMaxHz)
			* std::pow(2.f, octaves), kModulatedMaxHz);
	}

	void process(const ProcessArgs& args) override {
		const float resetVoltage = inputs[RESET_INPUT].isConnected() ? inputs[RESET_INPUT].getVoltage() : 0.f;
		if (reset.process(resetVoltage, 0.1f, 2.f)) {
			phaseA = 0.;
			phaseB = 0.25;
		}

		const float chaosCv = inputs[CHAOS_INPUT].getVoltage();
		const float chaosAmount = clamp(params[CHAOS_PARAM].getValue() + (std::isfinite(chaosCv) ? chaosCv * 0.1f : 0.f), 0.f, 1.f);
		const float slew = clamp(params[SLEW_PARAM].getValue(), 0.f, 1.f);

		// Use the double-precision reciprocal of Rack's sample rate for the oscillator and clock.
		const double sampleTime = 1. / args.sampleRate;
		phaseA += static_cast<double>(rate(RATE_A_PARAM, RATE_A_INPUT)) * sampleTime;
		phaseB += static_cast<double>(rate(RATE_B_PARAM, RATE_B_INPUT)) * sampleTime;
		const bool clock = phaseA >= 1.;
		phaseA -= std::floor(phaseA);
		phaseB -= std::floor(phaseB);
		const double sineA = std::sin(2. * M_PI * phaseA);
		const float a = static_cast<float>(sineA);
		const float b = static_cast<float>(std::sin(2. * M_PI * phaseB + 1.7f * sineA));

		// Lorenz attractor, one RK4 step per audio sample. CHAOS sets the speed on a log scale.
		const double speed = kSpeedMin * std::pow(kSpeedMax / kSpeedMin, static_cast<double>(chaosAmount));
		const double h = std::min(speed * static_cast<double>(args.sampleTime), lorenz::kMaxStep);
		lorenz::step(chaos, h);
		if (!validChaos(chaos))
			chaos = {};
		const float targetX = static_cast<float>(std::clamp(chaos.x / kScaleX, -1.0, 1.0));
		const float targetY = static_cast<float>(std::clamp(chaos.y / kScaleY, -1.0, 1.0));
		// Slew is a one-pole smoother on the outputs: 0 is unsmoothed, 1 is about 0.2 s.
		const float coef = slew < 1e-4f ? 1.f : 1.f - std::exp(-args.sampleTime / (slew * 0.2f));
		outX += (targetX - outX) * coef;
		outY += (targetY - outY) * coef;

		if (clock) {
			sh = outX;
			clockRemaining = kClockSeconds;
		}
		const bool clockHigh = clockRemaining > 0.;
		// Ignore subtraction residue at sample rates where 1 ms is an integer number of samples.
		if (clockHigh)
			clockRemaining = clockRemaining <= sampleTime * (1. + 1e-9) ? 0. : clockRemaining - sampleTime;

		const bool bipolar = params[BIPOLAR_PARAM].getValue() > 0.5f;
		auto out = [&](float v, float depth) {
			v = clamp(v * depth, -1.f, 1.f);
			return bipolar ? v * 5.f : (v * 0.5f + 0.5f) * 10.f;
		};
		outputs[A_OUTPUT].setVoltage(out(a, params[DEPTH_A_PARAM].getValue()));
		outputs[B_OUTPUT].setVoltage(out(b, params[DEPTH_B_PARAM].getValue()));
		outputs[X_OUTPUT].setVoltage(out(outX, 1.f));
		outputs[Y_OUTPUT].setVoltage(out(outY, 1.f));
		outputs[SH_OUTPUT].setVoltage(out(sh, 1.f));
		outputs[CLOCK_OUTPUT].setVoltage(clockHigh ? 10.f : 0.f);
		lights[CLOCK_LIGHT].setBrightnessSmooth(clockHigh ? 1.f : 0.f, args.sampleTime);
	}

	json_t* dataToJson() override {
		json_t* r = json_object();
		json_object_set_new(r, "phaseA", json_real(phaseA));
		json_object_set_new(r, "phaseB", json_real(phaseB));
		json_object_set_new(r, "x", json_real(chaos.x));
		json_object_set_new(r, "y", json_real(chaos.y));
		json_object_set_new(r, "z", json_real(chaos.z));
		json_object_set_new(r, "sh", json_real(sh));
		json_object_set_new(r, "outX", json_real(outX));
		json_object_set_new(r, "outY", json_real(outY));
		json_object_set_new(r, "clockRemaining", json_real(clockRemaining));
		return r;
	}

	void dataFromJson(json_t* r) override {
		clearState();
		phaseA = readBounded(r, "phaseA", 0., 1., phaseA);
		phaseB = readBounded(r, "phaseB", 0., 1., phaseB);
		phaseA -= std::floor(phaseA);
		phaseB -= std::floor(phaseB);
		sh = static_cast<float>(readBounded(r, "sh", -1., 1., sh));
		// The older 2-D chaos state lacks z. Start those patches at the deterministic seed.
		const LorenzState saved{
			readBounded(r, "x", -50., 50., NAN),
			readBounded(r, "y", -60., 60., NAN),
			readBounded(r, "z", 0., 80., NAN)
		};
		if (validChaos(saved)) {
			chaos = saved;
			outX = static_cast<float>(readBounded(r, "outX", -1., 1., 0.));
			outY = static_cast<float>(readBounded(r, "outY", -1., 1., 0.));
		}
		clockRemaining = readBounded(r, "clockRemaining", 0., kClockSeconds, 0.);
	}

};

struct DualLfoChaosWidget : ModuleWidget {
	DualLfoChaosWidget(DualLfoChaos* module) {
		using namespace rasterlab_panel;
		const float W = 40.64f;	// 8 HP
		const float P = 13.0f;	// column pitch: RATE A / CHAOS / RANGE need more than the 10.16 mm grid at the label size
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/DualLfoChaos.svg")));
		// The module name is the longest title; 4.5 mm keeps it inside the hairline rule.
		addPanelHeader(this, W, "18", "DUAL LFO CHAOS", 4.5f);

		// Row 1: main rates (large knobs) with the clock LED between them.
		addKnobLabel(this, Vec(rowX(W, 3, 0, P), 29.f), "RATE A");
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(rowX(W, 3, 0, P), 29.f)), module, DualLfoChaos::RATE_A_PARAM));
		addChild(createLightCentered<SmallLight<GreenLight>>(mm2px(Vec(rowX(W, 3, 1, P), 29.f)), module, DualLfoChaos::CLOCK_LIGHT));
		addKnobLabel(this, Vec(rowX(W, 3, 2, P), 29.f), "RATE B");
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(rowX(W, 3, 2, P), 29.f)), module, DualLfoChaos::RATE_B_PARAM));

		// Row 2: depths and chaos speed (small knobs).
		addKnobLabel(this, Vec(rowX(W, 3, 0, P), 46.5f), "DEP A", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 3, 0, P), 46.5f)), module, DualLfoChaos::DEPTH_A_PARAM));
		addKnobLabel(this, Vec(rowX(W, 3, 1, P), 46.5f), "CHAOS", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 3, 1, P), 46.5f)), module, DualLfoChaos::CHAOS_PARAM));
		addKnobLabel(this, Vec(rowX(W, 3, 2, P), 46.5f), "DEP B", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 3, 2, P), 46.5f)), module, DualLfoChaos::DEPTH_B_PARAM));

		// Row 3: chaos speed CV jack, chaos slew and the output range switch. A jack is the tallest
		// control here, so all three labels use its offset and share a baseline.
		addKnobLabel(this, Vec(rowX(W, 3, 0, P), 64.f), "CHAOS", R_JACK);
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 3, 0, P), 64.f)), module, DualLfoChaos::CHAOS_INPUT));
		addKnobLabel(this, Vec(rowX(W, 3, 1, P), 64.f), "SLEW", R_JACK);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 3, 1, P), 64.f)), module, DualLfoChaos::SLEW_PARAM));
		addKnobLabel(this, Vec(rowX(W, 3, 2, P), 64.f), "RANGE", R_JACK);
		addParam(createParamCentered<CKSS>(mm2px(Vec(rowX(W, 3, 2, P), 64.f)), module, DualLfoChaos::BIPOLAR_PARAM));

		// Inputs: plain jacks, label above.
		addJackLabel(this, Vec(rowX(W, 3, 0, P), 81.5f), "RATE A");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 3, 0, P), 81.5f)), module, DualLfoChaos::RATE_A_INPUT));
		addJackLabel(this, Vec(rowX(W, 3, 1, P), 81.5f), "RATE B");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 3, 1, P), 81.5f)), module, DualLfoChaos::RATE_B_INPUT));
		addJackLabel(this, Vec(rowX(W, 3, 2, P), 81.5f), "RESET");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 3, 2, P), 81.5f)), module, DualLfoChaos::RESET_INPUT));

		// Outputs: jack on a black plate with reversed label.
		addPlatedOutput<PJ301MPort>(this, Vec(rowX(W, 3, 0, P), 101.f), "A", module, DualLfoChaos::A_OUTPUT);
		addPlatedOutput<PJ301MPort>(this, Vec(rowX(W, 3, 1, P), 101.f), "B", module, DualLfoChaos::B_OUTPUT);
		addPlatedOutput<PJ301MPort>(this, Vec(rowX(W, 3, 2, P), 101.f), "X", module, DualLfoChaos::X_OUTPUT);
		addPlatedOutput<PJ301MPort>(this, Vec(rowX(W, 3, 0, P), 117.f), "Y", module, DualLfoChaos::Y_OUTPUT);
		addPlatedOutput<PJ301MPort>(this, Vec(rowX(W, 3, 1, P), 117.f), "S&H", module, DualLfoChaos::SH_OUTPUT);
		addPlatedOutput<PJ301MPort>(this, Vec(rowX(W, 3, 2, P), 117.f), "CLK", module, DualLfoChaos::CLOCK_OUTPUT);
	}
};

Model* modelDualLfoChaos = createModel<DualLfoChaos, DualLfoChaosWidget>("DualLfoChaos");
