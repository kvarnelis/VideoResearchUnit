#include "plugin.hpp"
#include "cv_param.hpp"
#include "panel_items.hpp"
#include "video_router_layout.hpp"

struct VideoRouter : Module {
	enum ParamId { MODE1_PARAM, FROM1_PARAM, SOFT1_PARAM, KEY1_PARAM,
		MODE2_PARAM, FROM2_PARAM, SOFT2_PARAM, KEY2_PARAM, PARAMS_LEN };
	enum InputId { A_INPUT, B_INPUT, C_INPUT, D_INPUT, CONTROL1_INPUT, CONTROL2_INPUT,
		FROM1_CV, SOFT1_CV, KEY1_CV, FROM2_CV, SOFT2_CV, KEY2_CV, INPUTS_LEN };
	enum OutputId { OUT1_OUTPUT, OUT2_OUTPUT, OUTPUTS_LEN };

	struct FromQuantity : SwitchQuantity {
		float getDisplayValue() override {
			return static_cast<float>(static_cast<VideoRouter*>(module)->shownFrom[paramId / 4].load(std::memory_order_relaxed));
		}
		std::string getDisplayValueString() override { return labels[static_cast<size_t>(getDisplayValue())]; }
	};

	VideoBusOwner videoBus;
	VideoOutputTaps taps;
	std::atomic<int> shownFrom[2] {{0}, {1}};

	VideoRouter() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, 0);
		const char* sources[] = {"A", "B", "C", "D"};
		for (int i = 0; i < 4; ++i) configInput(A_INPUT + i, sources[i]);
		for (int out = 0; out < 2; ++out) {
			const auto number = std::to_string(out + 1);
			const int param = out * 4;
			const int input = FROM1_CV + out * 3;
			configSwitch(MODE1_PARAM + param, 0.f, 1.f, 0.f, "Mode " + number, {"Switch", "Stack"})->description =
				"Switch picks pictures by knob or by the control picture. Stack layers the sources by their brightness.";
			configSwitch<FromQuantity>(FROM1_PARAM + param, 0.f, 3.f, static_cast<float>(out), "From " + number,
				{"FROM A", "FROM B", "FROM C", "FROM D"})->description =
				"Selects one source or sets the first source in the arrangement. The order wraps from D back to A.";
			configParam(SOFT1_PARAM + param, 0.f, 1.f, 0.1f, "Softness " + number)->description =
				"Sets how gradually neighbouring pictures blend or how gently a layer covers the one beneath.";
			configParam(KEY1_PARAM + param, 0.f, 1.f, 0.1f, "Key " + number)->description =
				"In Stack, a layer starts to cover the background above this level.";
			configInput(CONTROL1_INPUT + out, "Control " + number)->description =
				"In Switch, darker and lighter areas select different sources. Open uses this output's From knob and CV.";
			configInput(input, "From " + number + " CV (1 V moves one source, wraps)");
			configInput(input + 1, "Softness " + number + " CV (10 V adds 1)");
			configInput(input + 2, "Key " + number + " CV (10 V adds 1)");
			configOutput(out, "Output " + number);
		}
	}

	void process(const ProcessArgs& args) override {
		if (videoBus.id() == 0 && args.frame % 256 == 0) videoBus.tryClaimIfMissing();
		const int owner = videoBus.id();
		auto readBus = [&](int jack) {
			return inputs[jack].isConnected() ? videoBusIdFromVoltage(inputs[jack].getVoltage()) : 0;
		};
		auto volts = [&](int jack) {
			const float v = inputs[jack].isConnected() ? inputs[jack].getVoltage() : 0.f;
			return std::isfinite(v) ? v : 0.f;
		};
		auto cv = [&](int knob, int jack) {
			return rasterlab_cv::modulated(params[knob].getValue(), volts(jack), 1.f, 0.1f, 0.f, 1.f);
		};
		VideoRouterParams p;
		for (int i = 0; i < 4; ++i) p.sourceBus[i] = readBus(A_INPUT + i);
		for (int i = 0; i < 2; ++i) {
			if (outputs[i].isConnected()) p.wantedOutputs |= 1u << i;
			auto& out = p.output[i];
			const int param = i * 4;
			const int input = FROM1_CV + i * 3;
			out.controlBus = readBus(CONTROL1_INPUT + i);
			out.mode = params[MODE1_PARAM + param].getValue() >= 0.5f ? RouterMode::Stack : RouterMode::Switch;
			out.from = video_router::fromWithCv(params[FROM1_PARAM + param].getValue(), volts(input));
			out.softness = cv(SOFT1_PARAM + param, input + 1);
			out.key = cv(KEY1_PARAM + param, input + 2);
			shownFrom[i].store(out.from, std::memory_order_relaxed);
		}
		videoBusPublishRouter(owner, p);
		outputs[OUT1_OUTPUT].setVoltage(videoBus.voltage());
		outputs[OUT2_OUTPUT].setVoltage(taps.publish(1, owner, outputs[OUT2_OUTPUT].isConnected()));
	}

	void onBypass(const BypassEvent&) override {
		taps.clear();
		videoBusClear(videoBus.id());
	}
	void processBypass(const ProcessArgs&) override {
		for (int i = 0; i < 2; ++i) {
			const int from = video_router::fromWithCv(params[FROM1_PARAM + 4 * i].getValue(), 0.f);
			shownFrom[i].store(from, std::memory_order_relaxed);
			auto& input = inputs[A_INPUT + from];
			outputs[i].setVoltage(videoThruVoltage(input.isConnected(), input.getVoltage()));
		}
	}

	json_t* dataToJson() override {
		json_t* root = json_object();
		saveVideoBusId(root, videoBus);
		return root;
	}
	void dataFromJson(json_t* root) override { loadVideoBusId(root, videoBus, "outputBusVoltage", &taps); }
};

struct VideoRouterWidget : ModuleWidget {
	VideoRouterWidget(VideoRouter* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/VideoRouter.svg")));
		rasterlab_panel::addPanelHeader(this, kVideoRouterPanelWidth, "40", "VIDEO ROUTER");
		PANEL_PLACE_ALL(VIDEO_ROUTER_LAYOUT)
	}
};

Model* modelVideoRouter = createModel<VideoRouter, VideoRouterWidget>("VideoRouter");
