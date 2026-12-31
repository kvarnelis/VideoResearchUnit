#include "plugin.hpp"
#include "cv_param.hpp"
#include "panel_items.hpp"
#include "video_filter_layout.hpp"

struct VideoFilter : Module {
	enum ParamId { FINE_PARAM, BROAD_PARAM, EDGE_GAIN_PARAM, DIRECTION_PARAM, PARAMS_LEN };
	enum InputId { BUS_INPUT, FINE_CV, BROAD_CV, EDGE_GAIN_CV, INPUTS_LEN };
	enum OutputId { LOW_OUTPUT, BAND_OUTPUT, HIGH_OUTPUT, EDGE_OUTPUT, OUTPUTS_LEN };

	struct ReachQuantity : ParamQuantity {
		float getDisplayValue() override { return video_filter::radius(getValue(), 100); }
		void setDisplayValue(float value) override { setValue(std::sqrt(std::max(0.f, value) / 12.f)); }
	};

	VideoBusOwner videoBus;
	VideoOutputTaps taps;

	VideoFilter() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, 0);
		configParam<ReachQuantity>(FINE_PARAM, 0.f, 1.f, 0.15f, "Fine reach", "% of picture width")->description =
			"Sets the size of fine detail and the width of outlines. Fine and Broad exchange roles when they cross.";
		configParam<ReachQuantity>(BROAD_PARAM, 0.f, 1.f, 0.5f, "Broad reach", "% of picture width")->description =
			"Sets how far LOW softens the picture. Fine and Broad exchange roles when they cross.";
		configParam(EDGE_GAIN_PARAM, 0.f, 8.f, 2.f, "Edge gain", "×");
		configSwitch(DIRECTION_PARAM, 0.f, 2.f, 2.f, "Direction", {"Across", "Down", "Both"})->description =
			"Filters along the lines, down the picture or both ways.";
		configInput(BUS_INPUT, "Picture")->description = "Open jack gives zero on every output.";
		configInput(FINE_CV, "Fine reach CV (10 V adds 1 knob unit)");
		configInput(BROAD_CV, "Broad reach CV (10 V adds 1 knob unit)");
		configInput(EDGE_GAIN_CV, "Edge gain CV (1 V adds 1)");
		configOutput(LOW_OUTPUT, "Low")->description =
			"The soft picture. LOW + BAND + HIGH add back exactly for a byte picture; float or signal sources match within float error (occasionally one byte level at Display), unless a layer hits the ±1024 safety limit.";
		configOutput(BAND_OUTPUT, "Band")->description =
			"Signed middle detail. Ordinary colour modules cut off levels below black.";
		configOutput(HIGH_OUTPUT, "High")->description =
			"Signed fine detail. Ordinary colour modules cut off levels below black.";
		configOutput(EDGE_OUTPUT, "Edge")->description = "A mono outline from the strongest colour edge.";
	}

	void process(const ProcessArgs& args) override {
		if (videoBus.id() == 0 && args.frame % 256 == 0) videoBus.tryClaimIfMissing();
		const int owner = videoBus.id();
		auto cv = [&](int knob, int jack, float perVolt, float max) {
			const float volts = inputs[jack].isConnected() ? inputs[jack].getVoltage() : 0.f;
			return rasterlab_cv::modulated(params[knob].getValue(), std::isfinite(volts) ? volts : 0.f,
				1.f, perVolt, 0.f, max);
		};
		VideoFilterParams p;
		for (int i = 0; i < OUTPUTS_LEN; ++i)
			if (outputs[i].isConnected()) p.wantedOutputs |= 1u << i;
		p.inputBus = inputs[BUS_INPUT].isConnected() ? videoBusIdFromVoltage(inputs[BUS_INPUT].getVoltage()) : 0;
		p.fine = cv(FINE_PARAM, FINE_CV, 0.1f, 1.f);
		p.broad = cv(BROAD_PARAM, BROAD_CV, 0.1f, 1.f);
		p.edgeGain = cv(EDGE_GAIN_PARAM, EDGE_GAIN_CV, 1.f, 8.f);
		p.direction = static_cast<FilterDirection>(std::lround(std::clamp(params[DIRECTION_PARAM].getValue(), 0.f, 2.f)));
		videoBusPublishFilter(owner, p);
		outputs[LOW_OUTPUT].setVoltage(videoBus.voltage());
		for (int i = 1; i < OUTPUTS_LEN; ++i)
			outputs[i].setVoltage(taps.publish(i, owner, outputs[i].isConnected()));
	}

	void onBypass(const BypassEvent&) override {
		taps.clear();
		videoBusClear(videoBus.id());
	}
	void processBypass(const ProcessArgs&) override {
		outputs[LOW_OUTPUT].setVoltage(videoThruVoltage(inputs[BUS_INPUT].isConnected(), inputs[BUS_INPUT].getVoltage()));
		for (int i = 1; i < OUTPUTS_LEN; ++i) outputs[i].setVoltage(0.f);
	}

	json_t* dataToJson() override {
		json_t* root = json_object();
		saveVideoBusId(root, videoBus);
		return root;
	}
	void dataFromJson(json_t* root) override { loadVideoBusId(root, videoBus, "outputBusVoltage", &taps); }
};

struct VideoFilterWidget : ModuleWidget {
	VideoFilterWidget(VideoFilter* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/VideoFilter.svg")));
		rasterlab_panel::addPanelHeader(this, kVideoFilterPanelWidth, "35", "VIDEO FILTER");
		PANEL_PLACE_ALL(VIDEO_FILTER_LAYOUT)
	}
};

Model* modelVideoFilter = createModel<VideoFilter, VideoFilterWidget>("VideoFilter");
