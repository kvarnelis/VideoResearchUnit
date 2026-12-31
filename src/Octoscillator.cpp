#include "plugin.hpp"
#include "panel_style.hpp"
#include "three_way_switch.hpp"
#include "octoscillator_math.hpp"
#include <mutex>

struct Octoscillator : Module {
	enum ParamId { SPEED_PARAM, SPREAD_PARAM, RELATE_PARAM, LEVEL_PARAM, RANGE_PARAM,
		RATE_PARAMS, DEPTH_PARAMS = RATE_PARAMS + 8, OFFSET_PARAMS = DEPTH_PARAMS + 8,
		PARAMS_LEN = OFFSET_PARAMS + 8 };
	enum InputId { SPEED_INPUT, RELATE_INPUT, RESET_INPUT, INPUTS_LEN };
	enum OutputId { CV_OUTPUTS, OUTPUTS_LEN = CV_OUTPUTS + 24 };
	enum LightId { MOTION_LIGHTS, LIGHTS_LEN = MOTION_LIGHTS + 16 };
	octoscillator::Engine engine;
	dsp::SchmittTrigger resetTrigger;
	dsp::ClockDivider controlDivider;
	dsp::ClockDivider lightDivider;
	std::array<float, 8> rates{}, depths{}, offsets{};
	float commonRate = 1.f, relationship = 0.f;
	int range = 0;
	bool controlsReady = false;

	struct Snapshot {
		std::array<LorenzState, 8> local;
		LorenzState shared;
		std::array<float, 8> rates, depths, offsets;
		float commonRate, relationship;
		int range;
		uint32_t clock;
		dsp::SchmittTrigger::State resetState;
		bool controlsReady;
	};
	std::mutex snapshotMutex;
	Snapshot snapshot;

	void updateSnapshot() {
		snapshot = {engine.local, engine.shared, rates, depths, offsets, commonRate, relationship,
			range, controlDivider.getClock(), resetTrigger.s, controlsReady};
	}
	void publishSnapshot() {
		std::lock_guard<std::mutex> lock(snapshotMutex);
		updateSnapshot();
	}

	Octoscillator() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(SPEED_PARAM, -8.f, 7.f, 1.f, "Motion speed", "x", 2.f);
		configParam(SPREAD_PARAM, 0.f, 1.f, .5f, "Rate spread", "%", 0.f, 100.f);
		configParam(RELATE_PARAM, 0.f, 1.f, .25f, "Shared movement", "%", 0.f, 100.f);
		configParam(LEVEL_PARAM, 0.f, 1.f, 1.f, "Master depth", "%", 0.f, 100.f);
		configSwitch(RANGE_PARAM, 0.f, 2.f, 0.f, "Base output range", {"+/-5 V", "0-5 V", "+/-1 V"});
		configInput(SPEED_INPUT, "Speed 1V/oct");
		configInput(RELATE_INPUT, "Shared movement (10 V = full)");
		configInput(RESET_INPUT, "Restart all trajectories");
		for (int i = 0; i < 8; ++i) {
			const std::string name = "Channel " + std::to_string(i + 1);
			configParam(RATE_PARAMS + i, -2.f, 2.f, 0.f, name + " rate", "x", 2.f);
			configParam(DEPTH_PARAMS + i, 0.f, 1.f, .5f, name + " depth", "%", 0.f, 100.f);
			configParam(OFFSET_PARAMS + i, -5.f, 5.f, 0.f, name + " offset", " V");
			for (int c = 0; c < 3; ++c) configOutput(CV_OUTPUTS + i * 3 + c, name + " " + std::string(1, "XYZ"[c]) + " CV");
		}
		controlDivider.setDivision(32);
		lightDivider.setDivision(256);
		updateSnapshot();
	}
	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		engine.reset();
		controlsReady = false;
		publishSnapshot();
	}
	void process(const ProcessArgs& args) override {
		if (resetTrigger.process(inputs[RESET_INPUT].getVoltage(), .1f, 2.f)) engine.reset();
		if (controlDivider.process() || !controlsReady) {
			const float speed = octoscillator::sane(params[SPEED_PARAM].getValue() + octoscillator::sane(inputs[SPEED_INPUT].getVoltage(), -10.f, 10.f), -8.f, 7.f);
			commonRate = octoscillator::speed(speed, 0.f, 0, 0.f);
			relationship = octoscillator::sane(params[RELATE_PARAM].getValue() + inputs[RELATE_INPUT].getVoltage() * .1f, 0.f, 1.f);
			range = static_cast<int>(octoscillator::sane(params[RANGE_PARAM].getValue(), 0.f, 2.f));
			for (int i = 0; i < 8; ++i) {
				rates[i] = octoscillator::speed(speed, params[SPREAD_PARAM].getValue(), i, params[RATE_PARAMS + i].getValue());
				depths[i] = octoscillator::sane(params[DEPTH_PARAMS + i].getValue() * params[LEVEL_PARAM].getValue(), 0.f, 1.f);
				offsets[i] = octoscillator::sane(params[OFFSET_PARAMS + i].getValue(), -5.f, 5.f);
			}
			controlsReady = true;
		}
		engine.process(args.sampleTime, commonRate, rates, relationship);
		for (int i = 0; i < 8; ++i)
			for (int c = 0; c < 3; ++c)
				outputs[CV_OUTPUTS + i * 3 + c].setVoltage(octoscillator::voltage(engine.values[i][c], depths[i], offsets[i], range));
		if (lightDivider.process()) {
			for (int i = 0; i < 8; ++i) {
				const float x = engine.values[i][0];
				lights[MOTION_LIGHTS + i * 2].setBrightness(std::max(x, 0.f));
				lights[MOTION_LIGHTS + i * 2 + 1].setBrightness(std::max(-x, 0.f));
			}
		}
		// Skip a publication if a save is copying the previous complete sample.
		std::unique_lock<std::mutex> lock(snapshotMutex, std::try_to_lock);
		if (lock.owns_lock()) updateSnapshot();
	}
	void processBypass(const ProcessArgs& args) override {
		Module::processBypass(args);
		for (auto& light : lights) light.setBrightness(0.f);
	}
	json_t* dataToJson() override {
		Snapshot saved;
		{
			std::lock_guard<std::mutex> lock(snapshotMutex);
			saved = snapshot;
		}
		json_t* root = json_object();
		json_t* states = json_array();
		for (int i = 0; i < 9; ++i) {
			const auto& s = i == 8 ? saved.shared : saved.local[i];
			json_t* state = json_pack("[f,f,f]", s.x, s.y, s.z);
			json_array_append_new(states, state);
		}
		json_object_set_new(root, "trajectories", states);
		json_object_set_new(root, "resetState", json_integer(saved.resetState));
		json_object_set_new(root, "controlClock", json_integer(saved.clock));
		if (saved.controlsReady) {
			json_t* heldChannels = json_array();
			for (int i = 0; i < 8; ++i)
				json_array_append_new(heldChannels, json_pack("[f,f,f]", saved.rates[i], saved.depths[i], saved.offsets[i]));
			json_object_set_new(root, "heldControls", json_pack("{s:f,s:f,s:i,s:o}", "commonRate", saved.commonRate,
				"relationship", saved.relationship, "range", saved.range, "channels", heldChannels));
		}
		return root;
	}
	void dataFromJson(json_t* root) override {
		json_t* states = json_object_get(root, "trajectories");
		for (int i = 0; i < 9; ++i) {
			json_t* state = json_array_get(states, i);
			if (!json_is_array(state) || json_array_size(state) != 3) continue;
			bool numeric = true;
			for (int c = 0; c < 3; ++c) numeric &= json_is_number(json_array_get(state, c));
			if (!numeric) continue;
			LorenzState s{json_number_value(json_array_get(state, 0)), json_number_value(json_array_get(state, 1)), json_number_value(json_array_get(state, 2))};
			if (octoscillator::validState(s)) (i == 8 ? engine.shared : engine.local[i]) = s;
		}
		resetTrigger.reset();
		json_t* resetState = json_object_get(root, "resetState");
		const auto state = json_integer_value(resetState);
		if (json_is_integer(resetState) && state >= dsp::SchmittTrigger::LOW && state <= dsp::SchmittTrigger::UNINITIALIZED)
			resetTrigger.s = static_cast<dsp::SchmittTrigger::State>(state);

		controlDivider.reset();
		controlsReady = false;
		json_t* clockValue = json_object_get(root, "controlClock");
		const auto clock = json_integer_value(clockValue);
		if (json_is_integer(clockValue) && clock >= 0 && clock < controlDivider.getDivision()) {
			controlDivider.clock = static_cast<uint32_t>(clock);
			loadHeldControls(json_object_get(root, "heldControls"));
		}
		publishSnapshot();
	}
	void loadHeldControls(json_t* held) {
		json_t* rangeValue = json_object_get(held, "range");
		const auto savedRange = json_integer_value(rangeValue);
		json_t* channels = json_object_get(held, "channels");
		if (!json_is_integer(rangeValue) || savedRange < 0 || savedRange > 2
			|| json_array_size(channels) != rates.size())
			return;

		float savedCommonRate, savedRelationship;
		if (!loadBounded(json_object_get(held, "commonRate"), 1.f / 256.f, 128.f, savedCommonRate)
			|| !loadBounded(json_object_get(held, "relationship"), 0.f, 1.f, savedRelationship))
			return;
		for (int i = 0; i < 8; ++i) {
			json_t* channel = json_array_get(channels, i);
			if (json_array_size(channel) != 3
				|| !loadBounded(json_array_get(channel, 0), 1.f / 1024.f, 128.f, rates[i])
				|| !loadBounded(json_array_get(channel, 1), 0.f, 1.f, depths[i])
				|| !loadBounded(json_array_get(channel, 2), -5.f, 5.f, offsets[i]))
				return;
		}
		commonRate = savedCommonRate;
		relationship = savedRelationship;
		range = static_cast<int>(savedRange);
		controlsReady = true;
	}
	static bool loadBounded(json_t* number, float lo, float hi, float& value) {
		if (!json_is_number(number)) return false;
		const double decoded = json_number_value(number);
		if (!std::isfinite(decoded) || decoded < lo || decoded > hi) return false;
		value = static_cast<float>(decoded);
		return true;
	}
};

struct OctoscillatorWidget : ModuleWidget {
	OctoscillatorWidget(Octoscillator* module) {
		using namespace rasterlab_panel;
		constexpr float W = 182.88f; // 36 HP, eight clear channel strips.
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Octoscillator.svg")));
		addPanelHeader(this, W, "23", "OCTOSCILLATOR");
		const char* top[] = {"SPEED", "SPREAD", "RELATE", "LEVEL", "RANGE", "SPEED", "RELATE", "RESET"};
		for (int i = 0; i < 8; ++i) {
			const float x = rowX(W, 8, i, 20.32f);
			if (i != 4) addKnobLabel(this, Vec(x, 27.f), top[i], i < 4 ? R_KNOB : R_JACK);
			if (i < 4) addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x, 27.f)), module, i));
			else if (i == 4) addThreeWaySwitch(this, module, Vec(x, 27.f), Octoscillator::RANGE_PARAM,
				top[i], {"±5 V", "0–5 V", "±1 V"}, 13.2f);
			else addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x, 27.f)), module, i - 5));
			addChild(createPanelText(Vec(x - 3.f, 37.f), std::to_string(i + 1), NUMBER_MM));
			addChild(createLightCentered<SmallLight<GreenRedLight>>(mm2px(Vec(x + 3.f, 37.f)), module, Octoscillator::MOTION_LIGHTS + i * 2));
			const char* labels[] = {"RATE", "DEPTH", "OFFSET"};
			const int ids[] = {Octoscillator::RATE_PARAMS, Octoscillator::DEPTH_PARAMS, Octoscillator::OFFSET_PARAMS};
			for (int row = 0; row < 3; ++row) {
				const Vec p(x, 49.f + row * 15.f);
				addKnobLabel(this, p, labels[row], R_SMALL);
				addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(p), module, ids[row] + i));
			}
			for (int c = 0; c < 3; ++c)
				addPlatedOutput<PJ301MPort>(this, Vec(x, 94.f + c * 13.f), std::string(1, "XYZ"[c]), module, Octoscillator::CV_OUTPUTS + i * 3 + c);
		}
	}
};
Model* modelOctoscillator = createModel<Octoscillator, OctoscillatorWidget>("Octoscillator");
