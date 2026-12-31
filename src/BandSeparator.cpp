#include "plugin.hpp"
#include "band_separator_layout.hpp"
#include "cv_param.hpp"
#include "panel_items.hpp"

struct BandSeparator : Module {
	enum ParamId { LOW_PARAM, HIGH_PARAM, SOFT_PARAM, OUTPUT_PARAM, PARAMS_LEN };
	enum InputId { BUS_INPUT, LOW_CV, HIGH_CV, SOFT_CV, INPUTS_LEN };
	enum OutputId { MIDDLE_OUTPUT, DARK_OUTPUT, LIGHT_OUTPUT, OUTPUTS_LEN };

	VideoBusOwner videoBus;
	VideoOutputTaps taps;

	BandSeparator() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, 0);
		configParam(LOW_PARAM, 0.f, 1.f, 1.f / 3.f, "Low threshold")->description =
			"Sets the boundary between dark and middle. Low and high exchange roles when they cross.";
		configParam(HIGH_PARAM, 0.f, 1.f, 2.f / 3.f, "High threshold")->description =
			"Sets the boundary between middle and light. Low and high exchange roles when they cross.";
		configParam(SOFT_PARAM, 0.f, 1.f, 0.08f, "Softness")->description = "Sets the transition width at both boundaries.";
		configSwitch(OUTPUT_PARAM, 0.f, 1.f, 0.f, "Output", {"Picture", "Mask"})->description =
			"Picture carries each range's share of the source. Mask carries the weight alone.";
		configInput(BUS_INPUT, "Picture")->description = "Open jack gives zero on all outputs.";
		configInput(LOW_CV, "Low threshold CV (10 V adds 1)");
		configInput(HIGH_CV, "High threshold CV (10 V adds 1)");
		configInput(SOFT_CV, "Softness CV (10 V adds 1)");
		configOutput(MIDDLE_OUTPUT, "Middle");
		configOutput(DARK_OUTPUT, "Dark");
		configOutput(LIGHT_OUTPUT, "Light");
	}

	void process(const ProcessArgs& args) override {
		if (videoBus.id() == 0 && args.frame % 256 == 0) videoBus.tryClaimIfMissing();
		const int owner = videoBus.id();
		auto cv = [&](int knob, int jack) {
			const float volts = inputs[jack].isConnected() ? inputs[jack].getVoltage() : 0.f;
			return rasterlab_cv::modulated(params[knob].getValue(), std::isfinite(volts) ? volts : 0.f, 1.f, 0.1f, 0.f, 1.f);
		};
		BandSeparatorParams p;
		for (int i = 0; i < OUTPUTS_LEN; ++i)
			if (outputs[i].isConnected()) p.wantedOutputs |= 1u << i;
		p.inputBus = inputs[BUS_INPUT].isConnected() ? videoBusIdFromVoltage(inputs[BUS_INPUT].getVoltage()) : 0;
		p.low = cv(LOW_PARAM, LOW_CV);
		p.high = cv(HIGH_PARAM, HIGH_CV);
		p.softness = cv(SOFT_PARAM, SOFT_CV);
		p.output = params[OUTPUT_PARAM].getValue() >= 0.5f ? BandOutput::Mask : BandOutput::Picture;
		videoBusPublishBandSeparator(owner, p);
		outputs[MIDDLE_OUTPUT].setVoltage(videoBus.voltage());
		for (int i = 1; i < OUTPUTS_LEN; ++i)
			outputs[i].setVoltage(taps.publish(i, owner, outputs[i].isConnected()));
	}

	void onBypass(const BypassEvent&) override {
		taps.clear();
		videoBusClear(videoBus.id());
	}
	void processBypass(const ProcessArgs&) override {
		outputs[MIDDLE_OUTPUT].setVoltage(videoThruVoltage(inputs[BUS_INPUT].isConnected(), inputs[BUS_INPUT].getVoltage()));
		outputs[DARK_OUTPUT].setVoltage(0.f);
		outputs[LIGHT_OUTPUT].setVoltage(0.f);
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

struct BandSeparatorWidget : ModuleWidget {
	BandSeparatorWidget(BandSeparator* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/BandSeparator.svg")));
		rasterlab_panel::addPanelHeader(this, kBandSeparatorPanelWidth, "36", "BAND SEPARATOR");
		PANEL_PLACE_ALL(BAND_SEPARATOR_LAYOUT)
	}
};

Model* modelBandSeparator = createModel<BandSeparator, BandSeparatorWidget>("BandSeparator");
