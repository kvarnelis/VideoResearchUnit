#include "plugin.hpp"
#include "coordinate_processor_layout.hpp"
#include "cv_param.hpp"
#include "panel_items.hpp"
#include "rotator_math.hpp"

struct CoordinateProcessor : Module {
	enum ParamId { MIRROR_X_PARAM, MIRROR_Y_PARAM, SCALE_X_PARAM, SCALE_Y_PARAM, ROTATE_PARAM,
		OFFSET_X_PARAM, OFFSET_Y_PARAM, PARAMS_LEN };
	enum InputId { X_INPUT, Y_INPUT, SCALE_X_CV, SCALE_Y_CV, ROTATE_CV, OFFSET_X_CV, OFFSET_Y_CV, INPUTS_LEN };
	enum OutputId { X_OUTPUT, Y_OUTPUT, OUTPUTS_LEN };

	VideoBusOwner videoBus;
	VideoOutputTaps taps;

	CoordinateProcessor() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, 0);
		configSwitch(MIRROR_X_PARAM, 0.f, 1.f, 0.f, "Mirror X", {"Off", "On"})->description =
			"Copies the right half onto the left half.";
		configSwitch(MIRROR_Y_PARAM, 0.f, 1.f, 0.f, "Mirror Y", {"Off", "On"})->description =
			"Copies the bottom half onto the top half.";
		configParam(SCALE_X_PARAM, -2.f, 2.f, 1.f, "Scale X", "×")->description =
			"At 2 the picture is twice as wide. Negative values flip it left to right.";
		configParam(SCALE_Y_PARAM, -2.f, 2.f, 1.f, "Scale Y", "×")->description =
			"At 2 the picture is twice as tall. Negative values flip it top to bottom.";
		configParam(ROTATE_PARAM, -1.f, 1.f, 0.f, "Rotate", " turns")->description =
			"Positive turns rotate the picture counter-clockwise.";
		configParam(OFFSET_X_PARAM, -1.f, 1.f, 0.f, "Offset X", " picture widths")->description =
			"Positive values move the picture right.";
		configParam(OFFSET_Y_PARAM, -1.f, 1.f, 0.f, "Offset Y", " picture heights")->description =
			"Positive values move the picture down.";
		configInput(X_INPUT, "X picture")->description = "Open jack uses the position across the picture.";
		configInput(Y_INPUT, "Y picture")->description = "Open jack uses the position down the picture.";
		configInput(SCALE_X_CV, "Scale X CV (5 V adds 1)");
		configInput(SCALE_Y_CV, "Scale Y CV (5 V adds 1)");
		configInput(ROTATE_CV, "Rotate CV (10 V per turn, wraps)");
		configInput(OFFSET_X_CV, "Offset X CV (5 V adds one picture width)");
		configInput(OFFSET_Y_CV, "Offset Y CV (5 V adds one picture height)");
		configOutput(X_OUTPUT, "X")->description = "Signed signal. Ordinary modules and the Display limit it to black through white.";
		configOutput(Y_OUTPUT, "Y")->description = "Signed signal. Ordinary modules and the Display limit it to black through white.";
	}

	void process(const ProcessArgs& args) override {
		if (videoBus.id() == 0 && args.frame % 256 == 0) videoBus.tryClaimIfMissing();
		const int owner = videoBus.id();
		auto readBus = [&](int input) {
			return inputs[input].isConnected() ? videoBusIdFromVoltage(inputs[input].getVoltage()) : 0;
		};
		auto voltage = [&](int input) {
			return inputs[input].isConnected() ? rotatorFiniteVoltage(inputs[input].getVoltage()) : 0.f;
		};
		auto cv = [&](int knob, int input, float bound) {
			return rasterlab_cv::modulated(params[knob].getValue(), voltage(input), 1.f, 0.2f, -bound, bound);
		};
		CoordinateParams p;
		p.wantedOutputs = (outputs[X_OUTPUT].isConnected() ? 1u : 0u) | (outputs[Y_OUTPUT].isConnected() ? 2u : 0u);
		p.xBus = readBus(X_INPUT);
		p.yBus = readBus(Y_INPUT);
		p.mirrorX = params[MIRROR_X_PARAM].getValue() >= 0.5f;
		p.mirrorY = params[MIRROR_Y_PARAM].getValue() >= 0.5f;
		p.scaleX = cv(SCALE_X_PARAM, SCALE_X_CV, 2.f);
		p.scaleY = cv(SCALE_Y_PARAM, SCALE_Y_CV, 2.f);
		const float rotateCv = voltage(ROTATE_CV);
		const float rotateKnob = params[ROTATE_PARAM].getValue();
		p.rotate = rotateCv == 0.f ? rotateKnob : rotatorAngle(rotateKnob, rotateCv, 0.0, 0.0);
		p.offsetX = cv(OFFSET_X_PARAM, OFFSET_X_CV, 1.f);
		p.offsetY = cv(OFFSET_Y_PARAM, OFFSET_Y_CV, 1.f);
		videoBusPublishCoordinate(owner, p);
		outputs[X_OUTPUT].setVoltage(videoBus.voltage());
		outputs[Y_OUTPUT].setVoltage(taps.publish(1, owner, outputs[Y_OUTPUT].isConnected()));
	}

	void onBypass(const BypassEvent&) override {
		taps.clear();
		videoBusClear(videoBus.id());
	}
	void processBypass(const ProcessArgs&) override {
		outputs[X_OUTPUT].setVoltage(videoThruVoltage(inputs[X_INPUT].isConnected(), inputs[X_INPUT].getVoltage()));
		outputs[Y_OUTPUT].setVoltage(videoThruVoltage(inputs[Y_INPUT].isConnected(), inputs[Y_INPUT].getVoltage()));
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

struct CoordinateProcessorWidget : ModuleWidget {
	CoordinateProcessorWidget(CoordinateProcessor* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/CoordinateProcessor.svg")));
		rasterlab_panel::addPanelHeader(this, kCoordinatePanelWidth, "30", "COORDINATE PROCESSOR");
		PANEL_PLACE_ALL(COORDINATE_LAYOUT)
	}
};

Model* modelCoordinateProcessor = createModel<CoordinateProcessor, CoordinateProcessorWidget>("CoordinateProcessor");
