#include "plugin.hpp"
#include "cv_param.hpp"
#include "matrix_mixer_layout.hpp"
#include "panel_items.hpp"

struct MatrixMixer : Module {
	enum ParamId { A1_PARAM, B1_PARAM, C1_PARAM, OFFSET1_PARAM, A2_PARAM, B2_PARAM, C2_PARAM, OFFSET2_PARAM,
		A3_PARAM, B3_PARAM, C3_PARAM, OFFSET3_PARAM, PARAMS_LEN };
	enum InputId { A_INPUT, B_INPUT, C_INPUT, A1_CV, B1_CV, C1_CV, OFFSET1_CV, A2_CV, B2_CV, C2_CV, OFFSET2_CV,
		A3_CV, B3_CV, C3_CV, OFFSET3_CV, INPUTS_LEN };
	enum OutputId { OUT1_OUTPUT, OUT2_OUTPUT, OUT3_OUTPUT, OUTPUTS_LEN };

	VideoBusOwner videoBus;
	VideoOutputTaps taps;

	MatrixMixer() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, 0);
		const char* sources[] = {"A", "B", "C"};
		for (int i = 0; i < 3; ++i)
			configInput(A_INPUT + i, sources[i])->description = "Open jack uses zero.";
		for (int row = 0; row < 3; ++row) {
			const auto number = std::to_string(row + 1);
			for (int col = 0; col < 3; ++col) {
				const int id = row * 4 + col;
				const auto name = std::string(sources[col]) + " into output " + number;
				configParam(id, -2.f, 2.f, row == col ? 1.f : 0.f, name, "×");
				configInput(A1_CV + id, name + " CV")->description = "5 V adds 1.";
			}
			const auto offset = "Output " + number + " offset";
			configParam(row * 4 + 3, -2.f, 2.f, 0.f, offset);
			configInput(OFFSET1_CV + row * 4, offset + " CV")->description = "5 V adds 1.";
			configOutput(OUT1_OUTPUT + row, "Output " + number)->description = "Signed sum with offset.";
		}
	}

	void process(const ProcessArgs& args) override {
		if (videoBus.id() == 0 && args.frame % 256 == 0) videoBus.tryClaimIfMissing();
		const int owner = videoBus.id();
		auto cv = [&](int id) {
			auto& input = inputs[A1_CV + id];
			const float volts = input.isConnected() ? input.getVoltage() : 0.f;
			return rasterlab_cv::modulated(params[id].getValue(), std::isfinite(volts) ? volts : 0.f, 1.f,
				0.2f, -2.f, 2.f);
		};
		MatrixMixerParams p;
		for (int row = 0; row < 3; ++row) {
			if (outputs[row].isConnected()) p.wantedOutputs |= 1u << row;
			auto& input = inputs[A_INPUT + row];
			p.inputBus[row] = input.isConnected() ? videoBusIdFromVoltage(input.getVoltage()) : 0;
			for (int col = 0; col < 3; ++col) p.weight[row][col] = cv(row * 4 + col);
			p.offset[row] = cv(row * 4 + 3);
		}
		videoBusPublishMatrixMixer(owner, p);
		outputs[OUT1_OUTPUT].setVoltage(videoBus.voltage());
		for (int i = 1; i < OUTPUTS_LEN; ++i)
			outputs[i].setVoltage(taps.publish(i, owner, outputs[i].isConnected()));
	}

	void onBypass(const BypassEvent&) override {
		taps.clear();
		videoBusClear(videoBus.id());
	}
	void processBypass(const ProcessArgs&) override {
		for (int i = 0; i < 3; ++i)
			outputs[i].setVoltage(videoThruVoltage(inputs[i].isConnected(), inputs[i].getVoltage()));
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

struct MatrixMixerWidget : ModuleWidget {
	MatrixMixerWidget(MatrixMixer* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/MatrixMixer.svg")));
		rasterlab_panel::addPanelHeader(this, kMatrixMixerPanelWidth, "33", "MATRIX MIXER");
		PANEL_PLACE_ALL(MATRIX_MIXER_LAYOUT)
	}
};

Model* modelMatrixMixer = createModel<MatrixMixer, MatrixMixerWidget>("MatrixMixer");
