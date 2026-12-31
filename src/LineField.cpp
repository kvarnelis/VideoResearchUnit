#include "plugin.hpp"
#include "panel_style.hpp"
#include "video_bus.hpp"

#include <atomic>
#include <cmath>

struct LineFieldCountQuantity : ParamQuantity {
	float getDisplayValue() override { return std::floor(ParamQuantity::getDisplayValue()); }
};

struct LineField : Module {
	enum ParamId {
		DEPTH_PARAM,
		X_TILT_PARAM,
		Y_TILT_PARAM,
		Z_SPIN_PARAM,
		PERSPECTIVE_PARAM,
		LINES_PARAM,
		GAIN_PARAM,
		MIX_PARAM,
		INVERT_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		VIDEO_BUS_INPUT,
		DEPTH_INPUT,
		X_TILT_INPUT,
		Y_TILT_INPUT,
		Z_SPIN_INPUT,
		LINES_INPUT,
		INPUTS_LEN
	};
	enum OutputId {
		VIDEO_BUS_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId {
		SIGNAL_LIGHT,
		LIGHTS_LEN
	};

	std::atomic<bool> rigidZRotation {false};
	std::atomic<bool> invertHeightOnly {false};
	std::atomic<bool> scaledStrokes {false};
	VideoBusOwner videoBus;

	LineField() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(DEPTH_PARAM, 0.f, 1.f, 0.55f, "Depth");
		configParam(X_TILT_PARAM, -1.f, 1.f, 0.28f, "X tilt");
		configParam(Y_TILT_PARAM, -1.f, 1.f, 0.f, "Y tilt");
		configParam(Z_SPIN_PARAM, -1.f, 1.f, 0.f, "Z rotation angle", "°", 0.f, 180.f)->description =
			"Sets the angle around the center of the picture. Modulate the Z SPIN jack for motion.";
		configParam(PERSPECTIVE_PARAM, 0.f, 1.f, 0.35f, "Perspective");
		configParam<LineFieldCountQuantity>(LINES_PARAM, 0.f, 1.f, 0.55f, "Line count", " lines", 0.f, 56.f, 8.f)->description =
			"Shows the knob setting before CV and the raster height limit.";
		configParam(GAIN_PARAM, 0.f, 2.f, 1.15f, "Line gain");
		configParam(MIX_PARAM, 0.f, 1.f, 1.f, "Original to line field mix", "%", 0.f, 100.f)->description =
			"0% passes the source through and 100% shows only the line field.";
		configSwitch(INVERT_PARAM, 0.f, 1.f, 0.f, "Invert Z (and shading in legacy mode)", {"Off", "On"})->description =
			"Reverses height and shading by default. Enable Invert height only from the module menu to preserve shading.";
		configInput(VIDEO_BUS_INPUT, "Video bus token");
		configInput(DEPTH_INPUT, "Depth CV (adds 0.1 per volt)");
		configInput(X_TILT_INPUT, "X tilt CV (adds 0.1 per volt)");
		configInput(Y_TILT_INPUT, "Y tilt CV (adds 0.1 per volt)");
		configInput(Z_SPIN_INPUT, "Z spin CV (adds 0.1 per volt)");
		configInput(LINES_INPUT, "Line density CV (adds 0.1 per volt)");
		configOutput(VIDEO_BUS_OUTPUT, "Video bus token");
		configLight(SIGNAL_LIGHT, "Source active and output bus allocated");
	}

	void process(const ProcessArgs& args) override {
		const bool hasCable = inputs[VIDEO_BUS_INPUT].isConnected();
		const int inputBusId = hasCable ? videoBusIdFromVoltage(inputs[VIDEO_BUS_INPUT].getVoltage()) : 1;
		const int outputBusId = videoBus.id();
		const bool active = outputBusId > 0 && inputBusId != outputBusId && videoBusIsActive(inputBusId);
		const bool selfPatch = hasCable && outputBusId > 0 && inputBusId == outputBusId;

		LineFieldParams lineField;
		lineField.depth = clamp(params[DEPTH_PARAM].getValue() + inputs[DEPTH_INPUT].getVoltage() * 0.1f, 0.f, 1.f);
		lineField.xTilt = clamp(params[X_TILT_PARAM].getValue() + inputs[X_TILT_INPUT].getVoltage() * 0.1f, -1.f, 1.f);
		lineField.yTilt = clamp(params[Y_TILT_PARAM].getValue() + inputs[Y_TILT_INPUT].getVoltage() * 0.1f, -1.f, 1.f);
		lineField.zSpin = clamp(params[Z_SPIN_PARAM].getValue() + inputs[Z_SPIN_INPUT].getVoltage() * 0.1f, -1.f, 1.f);
		lineField.perspective = clamp(params[PERSPECTIVE_PARAM].getValue(), 0.f, 1.f);
		lineField.lineDensity = clamp(params[LINES_PARAM].getValue() + inputs[LINES_INPUT].getVoltage() * 0.1f, 0.f, 1.f);
		lineField.gain = clamp(params[GAIN_PARAM].getValue(), 0.f, 2.f);
		lineField.mix = clamp(params[MIX_PARAM].getValue(), 0.f, 1.f);
		lineField.invert = params[INVERT_PARAM].getValue() > 0.5f;

		lineField.rigidZRotation = rigidZRotation.load(std::memory_order_relaxed);
		lineField.invertHeightOnly = invertHeightOnly.load(std::memory_order_relaxed);
		lineField.scaledStrokes = scaledStrokes.load(std::memory_order_relaxed);

		if (active || selfPatch) {
			videoBusPublishLineField(outputBusId, inputBusId, lineField);
		}
		else if (hasCable && inputBusId > 0) {
			videoBusPublishWaitingProcessor(outputBusId, inputBusId);
		}
		else {
			videoBusClear(outputBusId);
		}

		outputs[VIDEO_BUS_OUTPUT].setVoltage(videoBus.voltage());
		lights[SIGNAL_LIGHT].setBrightnessSmooth(active ? 1.f : 0.f, args.sampleTime);
	}

	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		saveVideoBusId(rootJ, videoBus);
		json_object_set_new(rootJ, "rigidZRotation", json_boolean(rigidZRotation.load(std::memory_order_relaxed)));
		json_object_set_new(rootJ, "invertHeightOnly", json_boolean(invertHeightOnly.load(std::memory_order_relaxed)));
		json_object_set_new(rootJ, "scaledStrokes", json_boolean(scaledStrokes.load(std::memory_order_relaxed)));
		return rootJ;
	}

	void dataFromJson(json_t* rootJ) override {
		loadVideoBusId(rootJ, videoBus, "outputBusVoltage");
		rigidZRotation.store(json_is_true(json_object_get(rootJ, "rigidZRotation")), std::memory_order_relaxed);
		invertHeightOnly.store(json_is_true(json_object_get(rootJ, "invertHeightOnly")), std::memory_order_relaxed);
		scaledStrokes.store(json_is_true(json_object_get(rootJ, "scaledStrokes")), std::memory_order_relaxed);
	}
};

struct LineFieldWidget : ModuleWidget {
	LineFieldWidget(LineField* module) {
		using namespace rasterlab_panel;
		const float W = 60.96f;	// 12 HP
		const float P = 15.24f;	// column pitch (3 HP): four columns of 3.8 mm labels, full words on the jacks
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/LineField.svg")));
		addPanelHeader(this, W, "04", "LINE FIELD");

		addKnobLabel(this, Vec(rowX(W, 2, 0, P), 30), "DEPTH");
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(rowX(W, 2, 0, P), 30)), module, LineField::DEPTH_PARAM));
		addKnobLabel(this, Vec(rowX(W, 2, 1, P), 30), "X TILT");
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(rowX(W, 2, 1, P), 30)), module, LineField::X_TILT_PARAM));

		addKnobLabel(this, Vec(rowX(W, 4, 0, P), 50), "Y TILT", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 4, 0, P), 50)), module, LineField::Y_TILT_PARAM));
		addKnobLabel(this, Vec(rowX(W, 4, 1, P), 50), "Z SPIN", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 4, 1, P), 50)), module, LineField::Z_SPIN_PARAM));
		addKnobLabel(this, Vec(rowX(W, 4, 2, P), 50), "PERSP", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 4, 2, P), 50)), module, LineField::PERSPECTIVE_PARAM));
		addKnobLabel(this, Vec(rowX(W, 4, 3, P), 50), "LINES", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 4, 3, P), 50)), module, LineField::LINES_PARAM));

		addKnobLabel(this, Vec(rowX(W, 4, 0, P), 70), "GAIN", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 4, 0, P), 70)), module, LineField::GAIN_PARAM));
		addKnobLabel(this, Vec(rowX(W, 4, 1, P), 70), "MIX", R_SMALL);
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 4, 1, P), 70)), module, LineField::MIX_PARAM));
		addKnobLabel(this, Vec(rowX(W, 4, 2, P), 70), "INV Z", R_SMALL);
		addParam(createParamCentered<CKSS>(mm2px(Vec(rowX(W, 4, 2, P), 70)), module, LineField::INVERT_PARAM));

		addJackLabel(this, Vec(rowX(W, 4, 0, P), 90), "BUS IN");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 4, 0, P), 90)), module, LineField::VIDEO_BUS_INPUT));
		addJackLabel(this, Vec(rowX(W, 4, 1, P), 90), "DEPTH");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 4, 1, P), 90)), module, LineField::DEPTH_INPUT));
		addJackLabel(this, Vec(rowX(W, 4, 2, P), 90), "X TILT");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 4, 2, P), 90)), module, LineField::X_TILT_INPUT));
		addJackLabel(this, Vec(rowX(W, 4, 3, P), 90), "Y TILT");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 4, 3, P), 90)), module, LineField::Y_TILT_INPUT));

		addJackLabel(this, Vec(rowX(W, 4, 0, P), 104), "Z SPIN");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 4, 0, P), 104)), module, LineField::Z_SPIN_INPUT));
		addJackLabel(this, Vec(rowX(W, 4, 1, P), 104), "LINES");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 4, 1, P), 104)), module, LineField::LINES_INPUT));

		addPlatedOutput<PJ301MPort>(this, Vec(W * 0.5f, 114), "BUS", module, LineField::VIDEO_BUS_OUTPUT);
		addJackLabel(this, Vec(W * 0.5f + GRID_MM, 114), "SIG");
		addChild(createLightCentered<MediumLight<GreenLight>>(mm2px(Vec(W * 0.5f + GRID_MM, 114)), module, LineField::SIGNAL_LIGHT));
	}

	void appendContextMenu(Menu* menu) override {
		auto* lineField = static_cast<LineField*>(module);
		if (!lineField) return;
		menu->addChild(new MenuSeparator);
		auto addOption = [menu](const char* label, std::atomic<bool>& flag) {
			auto* setting = &flag;
			menu->addChild(createBoolMenuItem(label, "",
				[setting] { return setting->load(std::memory_order_relaxed); },
				[setting](bool enabled) { setting->store(enabled, std::memory_order_relaxed); }));
		};
		addOption("Rigid Z rotation", lineField->rigidZRotation);
		addOption("Invert height only", lineField->invertHeightOnly);
		addOption("Resolution-scaled strokes", lineField->scaledStrokes);
	}
};

Model* modelLineField = createModel<LineField, LineFieldWidget>("LineField");
