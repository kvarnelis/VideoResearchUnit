#include "plugin.hpp"
#include "chroma_keyer_layout.hpp"
#include "cv_param.hpp"
#include "panel_items.hpp"

struct ChromaKeyer : Module {
	struct ModeQuantity : SwitchQuantity {
		float getDisplayValue() override {
			return static_cast<float>(static_cast<ChromaKeyer*>(module)->shownMode.load(std::memory_order_relaxed));
		}
		std::string getDisplayValueString() override {
			return labels[static_cast<size_t>(getDisplayValue())];
		}
	};
	enum ParamId { KEY_PARAM, HUE_PARAM, TOLERANCE_PARAM, SOFT_PARAM, MIN_SAT_PARAM, INVERT_PARAM, PARAMS_LEN };
	enum InputId { FRONT_INPUT, BACK_INPUT, KEY_CV, HUE_CV, TOLERANCE_CV, SOFT_CV, MIN_SAT_CV, INPUTS_LEN };
	enum OutputId { BUS_OUTPUT, MATTE_OUTPUT, OUTPUTS_LEN };

	VideoBusOwner videoBus;
	VideoOutputTaps taps;
	std::atomic<int> shownMode{static_cast<int>(ChromaKeyMode::Green)};

	ChromaKeyer() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, 0);
		configSwitch<ModeQuantity>(KEY_PARAM, 0.f, 3.f, 1.f, "Key", {"RED", "GREEN", "BLUE", "HUE"});
		configParam(HUE_PARAM, 0.f, 1.f, 1.f / 3.f, "Target hue", "°", 0.f, 360.f)->description =
			"Selects the target colour in Hue mode.";
		configParam(TOLERANCE_PARAM, 0.f, 1.f, 0.25f, "Tolerance")->description = "Widens the range of fully selected colours.";
		configParam(SOFT_PARAM, 0.f, 1.f, 0.10f, "Softness")->description = "Adds a gradual falloff outside the selected range.";
		configParam(MIN_SAT_PARAM, 0.f, 1.f, 0.15f, "Minimum saturation")->description =
			"Increase to protect grey and weakly coloured areas.";
		configSwitch(INVERT_PARAM, 0.f, 1.f, 0.f, "Invert", {"Off", "On"});
		configInput(FRONT_INPUT, "Foreground");
		configInput(BACK_INPUT, "Replacement picture");
		configInput(KEY_CV, "Key CV (1 V moves one setting)");
		configInput(HUE_CV, "Target hue CV (10 V per turn, wraps)");
		configInput(TOLERANCE_CV, "Tolerance CV (10 V adds 1)");
		configInput(SOFT_CV, "Softness CV (10 V adds 1)");
		configInput(MIN_SAT_CV, "Minimum saturation CV (10 V adds 1)");
		configOutput(BUS_OUTPUT, "Composite")->description = "Signed RGB. Display limits it to black through white.";
		configOutput(MATTE_OUTPUT, "Matte")->description = "White shows the replacement. Black keeps the foreground.";
	}

	ChromaKeyMode effectiveMode() {
		const float volts = inputs[KEY_CV].isConnected() ? inputs[KEY_CV].getVoltage() : 0.f;
		return static_cast<ChromaKeyMode>(std::round(rasterlab_cv::modulated(
			params[KEY_PARAM].getValue(), std::isfinite(volts) ? volts : 0.f, 1.f, 1.f, 0.f, 3.f)));
	}

	void process(const ProcessArgs& args) override {
		if (videoBus.id() == 0 && args.frame % 256 == 0) videoBus.tryClaimIfMissing();
		const int owner = videoBus.id();
		auto readBus = [&](int input) {
			return inputs[input].isConnected() ? videoBusIdFromVoltage(inputs[input].getVoltage()) : 0;
		};
		auto voltage = [&](int input) {
			const float volts = inputs[input].isConnected() ? inputs[input].getVoltage() : 0.f;
			return std::isfinite(volts) ? volts : 0.f;
		};
		auto cv = [&](int knob, int jack) {
			return rasterlab_cv::modulated(params[knob].getValue(), voltage(jack), 1.f, 0.1f, 0.f, 1.f);
		};
		ChromaKeyerParams p;
		p.wantedOutputs = (outputs[BUS_OUTPUT].isConnected() ? 1u : 0u) |
			(outputs[MATTE_OUTPUT].isConnected() ? 2u : 0u);
		p.frontBus = readBus(FRONT_INPUT);
		p.backBus = readBus(BACK_INPUT);
		p.mode = effectiveMode();
		p.hue = rasterlab_cv::modulatedWrapped(params[HUE_PARAM].getValue(), voltage(HUE_CV), 1.f, 0.1f);
		p.tolerance = cv(TOLERANCE_PARAM, TOLERANCE_CV);
		p.softness = cv(SOFT_PARAM, SOFT_CV);
		p.minSaturation = cv(MIN_SAT_PARAM, MIN_SAT_CV);
		p.invert = params[INVERT_PARAM].getValue() >= 0.5f;
		videoBusPublishChromaKeyer(owner, p);
		shownMode.store(static_cast<int>(p.mode), std::memory_order_relaxed);
		outputs[BUS_OUTPUT].setVoltage(videoBus.voltage());
		outputs[MATTE_OUTPUT].setVoltage(taps.publish(1, owner, outputs[MATTE_OUTPUT].isConnected()));
	}

	void onBypass(const BypassEvent&) override {
		taps.clear();
		videoBusClear(videoBus.id());
	}
	void processBypass(const ProcessArgs&) override {
		shownMode.store(static_cast<int>(effectiveMode()), std::memory_order_relaxed);
		outputs[BUS_OUTPUT].setVoltage(videoThruVoltage(inputs[FRONT_INPUT].isConnected(), inputs[FRONT_INPUT].getVoltage()));
		outputs[MATTE_OUTPUT].setVoltage(0.f);
	}

	json_t* dataToJson() override {
		json_t* root = json_object();
		saveVideoBusId(root, videoBus);
		return root;
	}
	void dataFromJson(json_t* root) override {
		loadVideoBusId(root, videoBus, "outputBusVoltage", &taps);
	}
};

struct ChromaKeyerWidget : ModuleWidget {
	ChromaKeyerWidget(ChromaKeyer* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/ChromaKeyer.svg")));
		rasterlab_panel::addPanelHeader(this, kChromaKeyerPanelWidth, "34", "CHROMA KEYER");
		PANEL_PLACE_ALL(CHROMA_KEYER_LAYOUT)
	}
};

Model* modelChromaKeyer = createModel<ChromaKeyer, ChromaKeyerWidget>("ChromaKeyer");
