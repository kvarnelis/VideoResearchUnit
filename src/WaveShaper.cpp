#include "plugin.hpp"
#include "panel_style.hpp"
#include "video_bus.hpp"

#include <cmath>

struct WaveShaper : Module {
	enum ParamId { DRIVE_PARAM, BIAS_PARAM, FOLD_PARAM, QUANT_PARAM, MIRROR_PARAM, CONTRAST_PARAM, MODE_PARAM, MIX_PARAM, PARAMS_LEN };
	enum InputId { VIDEO_BUS_INPUT, DRIVE_INPUT, BIAS_INPUT, FOLD_INPUT, MIX_INPUT, INPUTS_LEN };
	enum OutputId { VIDEO_BUS_OUTPUT, OUTPUTS_LEN };
	enum LightId { SIGNAL_LIGHT, LIGHTS_LEN };

	VideoBusOwner videoBus;

	WaveShaper() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(DRIVE_PARAM, 0.f, 4.f, 1.f, "Drive", "×")->description =
			"Scales the input around mid-grey before Bias. CV adds 0.2 per volt.";
		configParam(BIAS_PARAM, -1.f, 1.f, 0.f, "Bias")->description =
			"Adds up to half the black-to-white range in either direction before Fold. CV adds 0.1 to Bias per volt.";
		configParam(FOLD_PARAM, 0.f, 1.f, 0.f, "Fold")->description =
			"Blends toward a repeating triangle that peaks at mid-grey in each unit interval. CV adds 0.1 per volt.";
		configParam(QUANT_PARAM, 0.f, 1.f, 0.f, "Quantize")->description =
			"Off near minimum. Turning clockwise increases the number of levels from 2 to 64 after Contrast.";
		configParam(MIRROR_PARAM, 0.f, 1.f, 0.f, "Mirror")->description =
			"After Fold, blends toward a single V with mid-grey mapped to black and black and white mapped to white.";
		configParam(CONTRAST_PARAM, 0.f, 2.f, 1.f, "Contrast", "×")->description =
			"Scales around mid-grey after Mirror, then clamps to black and white.";
		configSwitch(MODE_PARAM, 0.f, 1.f, 0.f, "Mode", {"RGB", "Luma"})->description =
			"Shapes each RGB channel or shapes the picture's luma into a greyscale image.";
		configParam(MIX_PARAM, 0.f, 1.f, 1.f, "Original to processed mix", "%", 0.f, 100.f)->description =
			"Blends the original RGB with the shaped result. CV adds 10 percentage points per volt.";
		configInput(VIDEO_BUS_INPUT, "Video bus token")->description = "Uses bus 1 when unpatched.";
		configInput(DRIVE_INPUT, "Drive CV")->description = "Adds 0.2 to Drive per volt.";
		configInput(BIAS_INPUT, "Bias CV")->description = "Adds 0.1 to Bias per volt.";
		configInput(FOLD_INPUT, "Fold CV")->description = "Adds 0.1 to Fold per volt.";
		configInput(MIX_INPUT, "Mix CV")->description = "Adds 10 percentage points to Mix per volt.";
		configOutput(VIDEO_BUS_OUTPUT, "Video bus token");
		configLight(SIGNAL_LIGHT, "Source active and output bus allocated");
	}

	void process(const ProcessArgs& args) override {
		// Avoid retrying the allocator on every sample while all bus slots are occupied.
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
			WaveShaperParams p;
			p.drive = clamp(params[DRIVE_PARAM].getValue() + inputs[DRIVE_INPUT].getVoltage() * 0.2f, 0.f, 4.f);
			p.bias = clamp(params[BIAS_PARAM].getValue() + inputs[BIAS_INPUT].getVoltage() * 0.1f, -1.f, 1.f);
			p.fold = clamp(params[FOLD_PARAM].getValue() + inputs[FOLD_INPUT].getVoltage() * 0.1f, 0.f, 1.f);
			p.quantize = clamp(params[QUANT_PARAM].getValue(), 0.f, 1.f);
			p.mirror = clamp(params[MIRROR_PARAM].getValue(), 0.f, 1.f);
			p.contrast = clamp(params[CONTRAST_PARAM].getValue(), 0.f, 2.f);
			p.mode = static_cast<int>(std::round(params[MODE_PARAM].getValue()));
			p.mix = clamp(params[MIX_PARAM].getValue() + inputs[MIX_INPUT].getVoltage() * 0.1f, 0.f, 1.f);
			videoBusPublishWaveShaper(outBus, inBus, p);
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

struct WaveShaperWidget : ModuleWidget {
	WaveShaperWidget(WaveShaper* module) {
		using namespace rasterlab_panel;
		const float W = 40.64f;	// 8 HP
		const float P = 13.0f;	// column pitch, so QUANT, MIRROR and CONTR clear each other
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/WaveShaper.svg")));
		addPanelHeader(this, W, "11", "WAVE SHAPER");

		addKnobLabel(this, Vec(rowX(W, 3, 0, P), 32), "DRIVE");
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(rowX(W, 3, 0, P), 32)), module, WaveShaper::DRIVE_PARAM));
		addKnobLabel(this, Vec(rowX(W, 3, 1, P), 32), "BIAS");
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 3, 1, P), 32)), module, WaveShaper::BIAS_PARAM));
		addKnobLabel(this, Vec(rowX(W, 3, 2, P), 32), "FOLD");
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(rowX(W, 3, 2, P), 32)), module, WaveShaper::FOLD_PARAM));

		addKnobLabel(this, Vec(rowX(W, 3, 0, P), 54), "QUANT", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 3, 0, P), 54)), module, WaveShaper::QUANT_PARAM));
		addKnobLabel(this, Vec(rowX(W, 3, 1, P), 54), "MIRROR", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 3, 1, P), 54)), module, WaveShaper::MIRROR_PARAM));
		addKnobLabel(this, Vec(rowX(W, 3, 2, P), 54), "CONTR", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 3, 2, P), 54)), module, WaveShaper::CONTRAST_PARAM));

		addKnobLabel(this, Vec(rowX(W, 3, 0, P), 74), "MODE", R_SMALL);
		addParam(createParamCentered<CKSS>(mm2px(Vec(rowX(W, 3, 0, P), 74)), module, WaveShaper::MODE_PARAM));
		addKnobLabel(this, Vec(rowX(W, 3, 1, P), 74), "MIX", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 3, 1, P), 74)), module, WaveShaper::MIX_PARAM));

		addJackLabel(this, Vec(rowX(W, 3, 0, P), 92), "BUS IN");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 3, 0, P), 92)), module, WaveShaper::VIDEO_BUS_INPUT));
		addJackLabel(this, Vec(rowX(W, 3, 1, P), 92), "DRIVE");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 3, 1, P), 92)), module, WaveShaper::DRIVE_INPUT));
		addJackLabel(this, Vec(rowX(W, 3, 2, P), 92), "BIAS");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 3, 2, P), 92)), module, WaveShaper::BIAS_INPUT));

		addJackLabel(this, Vec(rowX(W, 3, 0, P), 106), "FOLD");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 3, 0, P), 106)), module, WaveShaper::FOLD_INPUT));
		addJackLabel(this, Vec(rowX(W, 3, 1, P), 106), "MIX");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 3, 1, P), 106)), module, WaveShaper::MIX_INPUT));

		addPlatedOutput<PJ301MPort>(this, Vec(rowX(W, 3, 1, P), 116), "BUS", module, WaveShaper::VIDEO_BUS_OUTPUT);
		addJackLabel(this, Vec(rowX(W, 3, 2, P), 116), "SIG");
		addChild(createLightCentered<MediumLight<GreenLight>>(mm2px(Vec(rowX(W, 3, 2, P), 116)), module, WaveShaper::SIGNAL_LIGHT));
	}
};

Model* modelWaveShaper = createModel<WaveShaper, WaveShaperWidget>("WaveShaper");
