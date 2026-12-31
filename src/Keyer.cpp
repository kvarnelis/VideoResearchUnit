#include "plugin.hpp"
#include "panel_style.hpp"
#include "three_way_switch.hpp"
#include "video_bus.hpp"

#include <cmath>

struct Keyer : Module {
	enum ParamId { THRESH_PARAM, SOFT_PARAM, GAIN_PARAM, MODE_PARAM, INVERT_PARAM, HUE_PARAM, MIX_PARAM, MOD_AMOUNT_PARAM, PARAMS_LEN };
	enum InputId { VIDEO_BUS_INPUT, THRESH_INPUT, SOFT_INPUT, GAIN_INPUT, MIX_INPUT, MOD_INPUT, INPUTS_LEN };
	enum OutputId { VIDEO_BUS_OUTPUT, OUTPUTS_LEN };
	enum LightId { SIGNAL_LIGHT, LIGHTS_LEN };

	VideoBusOwner videoBus;
	Keyer() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(THRESH_PARAM, 0.f, 1.f, 0.5f, "Threshold")->description =
			"Source luma at the centre of the soft transition. The matte is half open there before Gain and Invert.";
		configParam(SOFT_PARAM, 0.001f, 1.f, 0.12f, "Softness")->description =
			"Width of the linear transition centred on Threshold.";
		configParam(GAIN_PARAM, 0.f, 2.f, 1.f, "Matte gain")->description =
			"Scales the matte. The result is clamped to 0–1 before Invert.";
		configSwitch(MODE_PARAM, 0.f, 2.f, 0.f, "Output mode", {"Matte", "Color", "Fill"})->description =
			"MATTE gives greyscale, COLOR paints the matte with Hue, and FILL multiplies the input RGB by the matte.";
		configSwitch(INVERT_PARAM, 0.f, 1.f, 0.f, "Invert matte", {"Off", "On"});
		configParam(HUE_PARAM, 0.f, 1.f, 0.33f, "Key color hue")->description =
			"Sets the paint hue in COLOR mode.";
		configParam(MIX_PARAM, 0.f, 1.f, 1.f, "Mix")->description =
			"Blends the original RGB into the selected mode. Output alpha always carries the processed matte.";
		configInput(VIDEO_BUS_INPUT, "Video bus token")->description = "Uses bus 1 when unpatched.";
		configInput(THRESH_INPUT, "Threshold CV")->description = "Adds 0.1 to Threshold per volt, clamped to 0–1.";
		configInput(SOFT_INPUT, "Softness CV")->description = "Adds 0.1 to Softness per volt, clamped to 0.001–1.";
		configInput(GAIN_INPUT, "Gain CV")->description = "Adds 0.1 to Gain per volt, clamped to 0–2.";
		configInput(MIX_INPUT, "Mix CV")->description = "Adds 0.1 to Mix per volt, clamped to 0–1.";
		configParam(MOD_AMOUNT_PARAM, -1.f, 1.f, 0.f, "Mod amount")->description =
			"At +1, black lowers Threshold by 1 and white raises it by 1. Negative amounts reverse the direction. "
			"Mid-grey leaves Threshold where it is. The threshold stays between 0 and 1.";
		configInput(MOD_INPUT, "Mod In (video bus)")->description =
			"A second picture whose luma shifts Threshold at each pixel. AMT sets the depth and direction.";
		configOutput(VIDEO_BUS_OUTPUT, "Video bus token");
		configLight(SIGNAL_LIGHT, "Source active and output bus allocated");
	}

	void process(const ProcessArgs& args) override {
		// Retry periodically while all the bus slots are occupied.
		if (videoBus.id() == 0 && args.frame % 256 == 0) {
			videoBus.tryClaimIfMissing();
		}
		auto& input = inputs[VIDEO_BUS_INPUT];
		const bool hasCable = input.isConnected();
		const int inBus = hasCable ? videoBusIdFromVoltage(input.getVoltage()) : 1;
		const int outBus = videoBus.id();
		const bool active = outBus > 0 && inBus != outBus && videoBusIsActive(inBus);
		const bool selfPatch = hasCable && outBus > 0 && inBus == outBus;

		if (active || selfPatch) {
			KeyerParams p;
			p.threshold = clamp(params[THRESH_PARAM].getValue() + inputs[THRESH_INPUT].getVoltage() * 0.1f, 0.f, 1.f);
			p.softness = clamp(params[SOFT_PARAM].getValue() + inputs[SOFT_INPUT].getVoltage() * 0.1f, 0.001f, 1.f);
			p.gain = clamp(params[GAIN_PARAM].getValue() + inputs[GAIN_INPUT].getVoltage() * 0.1f, 0.f, 2.f);
			p.mode = static_cast<int>(std::round(params[MODE_PARAM].getValue()));
			p.invert = params[INVERT_PARAM].getValue() > 0.5f;
			p.hue = clamp(params[HUE_PARAM].getValue(), 0.f, 1.f);
			p.mix = clamp(params[MIX_PARAM].getValue() + inputs[MIX_INPUT].getVoltage() * 0.1f, 0.f, 1.f);
			if (inputs[MOD_INPUT].isConnected()) {
				const int modBus = videoBusIdFromVoltage(inputs[MOD_INPUT].getVoltage());
				if (modBus != outBus && videoBusIsActive(modBus)) {
					p.modBusId = modBus;
					p.modAmount = clamp(params[MOD_AMOUNT_PARAM].getValue(), -1.f, 1.f);
				}
			}
			videoBusPublishKeyer(outBus, inBus, p);
		}
		else if (hasCable && inBus > 0) {
			videoBusPublishWaitingProcessor(outBus, inBus);
		}
		else {
			videoBusClear(outBus);
		}
		outputs[VIDEO_BUS_OUTPUT].setVoltage(videoBus.voltage());
		lights[SIGNAL_LIGHT].setBrightnessSmooth(active ? 1.f : 0.f, args.sampleTime);
	}

	void onBypass(const BypassEvent&) override {
		videoBusClear(videoBus.id());
		lights[SIGNAL_LIGHT].setBrightness(0.f);
	}
	void processBypass(const ProcessArgs&) override {
		videoBusClear(videoBus.id());
		auto& input = inputs[VIDEO_BUS_INPUT];
		outputs[VIDEO_BUS_OUTPUT].setVoltage(input.isConnected() ? input.getVoltage() : 1.f);
		lights[SIGNAL_LIGHT].setBrightness(0.f);
	}

	json_t* dataToJson() override {
		json_t* result = json_object();
		saveVideoBusId(result, videoBus);
		return result;
	}
	void dataFromJson(json_t* root) override {
		loadVideoBusId(root, videoBus, "outputBusVoltage");
	}
};
struct KeyerWidget : ModuleWidget {
	KeyerWidget(Keyer* module) {
		using namespace rasterlab_panel;
		const float W = 50.8f;	// 10 HP
		const float P = 12.2f;	// column pitch, so four 3.8 mm labels fit side by side
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Keyer.svg")));
		addPanelHeader(this, W, "12", "KEYER");

		addKnobLabel(this, Vec(rowX(W, 4, 0, P), 32), "INV");
		addParam(createParamCentered<CKSS>(mm2px(Vec(rowX(W, 4, 0, P), 32)), module, Keyer::INVERT_PARAM));
		addKnobLabel(this, Vec(rowX(W, 4, 1, P), 32), "THRESH");
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(rowX(W, 4, 1, P), 32)), module, Keyer::THRESH_PARAM));
		addKnobLabel(this, Vec(rowX(W, 4, 2, P), 32), "GAIN");
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(rowX(W, 4, 2, P), 32)), module, Keyer::GAIN_PARAM));

		addThreeWaySwitch(this, module, Vec(9.3f, 54.96f), Keyer::MODE_PARAM,
			"MODE", {"MATTE", "COLOR", "FILL"}, 15.2f);
		// Leave the jack row in place and space the knobs beside the switch.
		const Vec soft(21.7f, 54.f), hue(32.7f, 54.f);
		addKnobLabel(this, soft, "SOFT", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(soft), module, Keyer::SOFT_PARAM));
		addKnobLabel(this, hue, "HUE", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(hue), module, Keyer::HUE_PARAM));
		addKnobLabel(this, Vec(rowX(W, 4, 3, P), 54), "MIX", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 4, 3, P), 54)), module, Keyer::MIX_PARAM));

		addJackLabel(this, Vec(rowX(W, 4, 0, P), 74), "BUS IN");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 4, 0, P), 74)), module, Keyer::VIDEO_BUS_INPUT));
		addJackLabel(this, Vec(rowX(W, 4, 1, P), 74), "THR");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 4, 1, P), 74)), module, Keyer::THRESH_INPUT));
		addJackLabel(this, Vec(rowX(W, 4, 2, P), 74), "SOFT");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 4, 2, P), 74)), module, Keyer::SOFT_INPUT));
		addJackLabel(this, Vec(rowX(W, 4, 3, P), 74), "GAIN");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 4, 3, P), 74)), module, Keyer::GAIN_INPUT));

		addJackLabel(this, Vec(rowX(W, 4, 0, P), 92), "MIX");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 4, 0, P), 92)), module, Keyer::MIX_INPUT));

		// MOD IN and its amount beside MIX: a picture that moves the threshold.
		addJackLabel(this, Vec(rowX(W, 4, 1, P), 92), "MOD IN");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 4, 1, P), 92)), module, Keyer::MOD_INPUT));
		addKnobLabel(this, Vec(rowX(W, 4, 2, P), 92), "AMT", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 4, 2, P), 92)), module, Keyer::MOD_AMOUNT_PARAM));

		addPlatedOutput<PJ301MPort>(this, Vec(rowX(W, 4, 1, P), 114), "BUS", module, Keyer::VIDEO_BUS_OUTPUT);
		addJackLabel(this, Vec(rowX(W, 4, 2, P), 114), "SIG");
		addChild(createLightCentered<MediumLight<GreenLight>>(mm2px(Vec(rowX(W, 4, 2, P), 114)), module, Keyer::SIGNAL_LIGHT));
	}
};

Model* modelKeyer=createModel<Keyer,KeyerWidget>("Keyer");
