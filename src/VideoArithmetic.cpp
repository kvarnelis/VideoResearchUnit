#include "plugin.hpp"
#include "video_arithmetic_layout.hpp"
#include "cv_param.hpp"
#include "panel_items.hpp"

struct VideoArithmetic : Module {
	struct ModeQuantity : SwitchQuantity {
		float getDisplayValue() override {
			return static_cast<float>(static_cast<VideoArithmetic*>(module)->shownMode.load(std::memory_order_relaxed));
		}
		std::string getDisplayValueString() override {
			return labels[static_cast<size_t>(getDisplayValue())];
		}
	};
	enum ParamId { MODE_PARAM, GAIN_PARAM, OFFSET_PARAM, RECTIFY_PARAM, GAMMA_PARAM, PARAMS_LEN };
	enum InputId { A_INPUT, B_INPUT, GAIN_INPUT, MODE_CV, GAIN_CV, OFFSET_CV, GAMMA_CV, INPUTS_LEN };
	enum OutputId { BUS_OUTPUT, OUTPUTS_LEN };

	VideoBusOwner videoBus;
	std::atomic<int> shownMode{0};

	VideoArithmetic() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, 0);
		configSwitch<ModeQuantity>(MODE_PARAM, 0.f, 5.f, 0.f, "Mode",
			{"ADD", "SUBTRACT", "MULTIPLY", "DIFFERENCE", "MINIMUM", "MAXIMUM"});
		configParam(GAIN_PARAM, -2.f, 2.f, 1.f, "Gain", "×");
		configParam(OFFSET_PARAM, -2.f, 2.f, 0.f, "Offset");
		configSwitch(RECTIFY_PARAM, 0.f, 2.f, 0.f, "Rectify", {"Off", "Half", "Full"});
		configParam(GAMMA_PARAM, 0.1f, 4.f, 1.f, "Gamma");
		configInput(A_INPUT, "A picture")->description = "Open jack uses zero.";
		configInput(B_INPUT, "B picture")->description = "Open jack uses one in Multiply and zero in the other modes.";
		configInput(GAIN_INPUT, "Gain picture")->description = "Multiplies the gain knob by this picture. Open jack uses one.";
		configInput(MODE_CV, "Mode CV (1 V moves one setting)");
		configInput(GAIN_CV, "Gain CV (5 V adds 1)");
		configInput(OFFSET_CV, "Offset CV (5 V adds 1)");
		configInput(GAMMA_CV, "Gamma CV (5 V adds 1)");
		configOutput(BUS_OUTPUT, "Picture")->description = "Signed signal. Ordinary modules and the Display limit it to black through white.";
	}

	VideoArithmeticMode effectiveMode() {
		const float volts = inputs[MODE_CV].isConnected() ? inputs[MODE_CV].getVoltage() : 0.f;
		return static_cast<VideoArithmeticMode>(std::round(rasterlab_cv::modulated(
			params[MODE_PARAM].getValue(), std::isfinite(volts) ? volts : 0.f, 1.f, 1.f, 0.f, 5.f)));
	}

	void process(const ProcessArgs& args) override {
		if (videoBus.id() == 0 && args.frame % 256 == 0) videoBus.tryClaimIfMissing();
		auto readBus = [&](int input) {
			return inputs[input].isConnected() ? videoBusIdFromVoltage(inputs[input].getVoltage()) : 0;
		};
		auto cv = [&](int knob, int input, float perVolt, float lo, float hi) {
			const float volts = inputs[input].isConnected() ? inputs[input].getVoltage() : 0.f;
			return rasterlab_cv::modulated(params[knob].getValue(), std::isfinite(volts) ? volts : 0.f, 1.f, perVolt, lo, hi);
		};
		VideoArithmeticParams p;
		p.wantedOutputs = outputs[BUS_OUTPUT].isConnected() ? 1u : 0u;
		p.aBus = readBus(A_INPUT);
		p.bBus = readBus(B_INPUT);
		p.gainBus = readBus(GAIN_INPUT);
		p.mode = effectiveMode();
		p.gain = cv(GAIN_PARAM, GAIN_CV, 0.2f, -2.f, 2.f);
		p.offset = cv(OFFSET_PARAM, OFFSET_CV, 0.2f, -2.f, 2.f);
		p.rectify = static_cast<VideoRectify>(std::round(std::clamp(params[RECTIFY_PARAM].getValue(), 0.f, 2.f)));
		p.gamma = cv(GAMMA_PARAM, GAMMA_CV, 0.2f, 0.1f, 4.f);
		videoBusPublishArithmetic(videoBus.id(), p);
		shownMode.store(static_cast<int>(p.mode), std::memory_order_relaxed);
		outputs[BUS_OUTPUT].setVoltage(videoBus.voltage());
	}

	void onBypass(const BypassEvent&) override { videoBusClear(videoBus.id()); }
	void processBypass(const ProcessArgs&) override {
		shownMode.store(static_cast<int>(effectiveMode()), std::memory_order_relaxed);
		outputs[BUS_OUTPUT].setVoltage(videoThruVoltage(inputs[A_INPUT].isConnected(), inputs[A_INPUT].getVoltage()));
	}

	json_t* dataToJson() override {
		json_t* root = json_object();
		saveVideoBusId(root, videoBus);
		return root;
	}
	void dataFromJson(json_t* root) override { loadVideoBusId(root, videoBus, "outputBusVoltage"); }
};

struct VideoArithmeticWidget : ModuleWidget {
	VideoArithmeticWidget(VideoArithmetic* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/VideoArithmetic.svg")));
		rasterlab_panel::addPanelHeader(this, kArithmeticPanelWidth, "32", "VIDEO ARITHMETIC");
		PANEL_PLACE_ALL(VIDEO_ARITHMETIC_LAYOUT)
	}
};

Model* modelVideoArithmetic = createModel<VideoArithmetic, VideoArithmeticWidget>("VideoArithmetic");
