#include "plugin.hpp"
#include "cv_param.hpp"
#include "panel_items.hpp"
#include "texture_generator_layout.hpp"

struct TextureGenerator : Module {
	enum ParamId { WIDTH_PARAM, HEIGHT_PARAM, RATE_PARAM, SOFT_PARAM, DRIFT_X_PARAM, DRIFT_Y_PARAM,
		COLOR_PARAM, CONTRAST_PARAM, OFFSET_PARAM, SEED_PARAM, PARAMS_LEN };
	enum InputId { WIDTH_CV, HEIGHT_CV, RATE_CV, SOFT_CV, DRIFT_X_CV, DRIFT_Y_CV,
		COLOR_CV, CONTRAST_CV, OFFSET_CV, RESET_INPUT, INPUTS_LEN };
	enum OutputId { BUS_OUTPUT, A_OUTPUT, B_OUTPUT, OUTPUTS_LEN };

	VideoBusOwner videoBus;
	VideoOutputTaps taps;
	vclock::Clock clock;
	texture_math::FieldPosition position;
	dsp::SchmittTrigger resetTrigger;

	TextureGenerator() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, 0);
		configParam(WIDTH_PARAM, 0.f, 1.f, 0.5f, "Grain width")->description =
			"Sets the width of the grain within the picture.";
		configParam(HEIGHT_PARAM, 0.f, 1.f, 0.5f, "Grain height")->description =
			"Sets the height of the grain within the picture.";
		configParam(RATE_PARAM, 0.f, 1.f, 0.5f, "Rate")->description =
			"Zero holds the texture. Full rate draws fresh noise every video field.";
		configParam(SOFT_PARAM, 0.f, 1.f, 1.f, "Softness")->description =
			"Blends neighbouring grains, from hard blocks to smooth clouds.";
		configParam(DRIFT_X_PARAM, -1.f, 1.f, 0.f, "Drift X")->description = "Positive values move the texture right.";
		configParam(DRIFT_Y_PARAM, -1.f, 1.f, 0.f, "Drift Y")->description = "Positive values move the texture down.";
		configParam(COLOR_PARAM, 0.f, 1.f, 0.f, "Color")->description =
			"Zero gives grey. Full color uses three independent textures.";
		configParam(CONTRAST_PARAM, 0.f, 2.f, 1.f, "Contrast");
		configParam(OFFSET_PARAM, -1.f, 1.f, 0.5f, "Offset")->description =
			"Sets the level the texture is centred on. Zero gives a signed signal for moving coordinates.";
		auto* seed = configParam(SEED_PARAM, 0.f, 999.f, 1.f, "Seed");
		seed->snapEnabled = true;
		seed->description = "New Texture Generators match until their seeds differ. Randomize picks a seed.";
		configInput(WIDTH_CV, "Grain width CV (10 V adds 1)");
		configInput(HEIGHT_CV, "Grain height CV (10 V adds 1)");
		configInput(RATE_CV, "Rate CV (10 V adds 1)");
		configInput(SOFT_CV, "Softness CV (10 V adds 1)");
		configInput(DRIFT_X_CV, "Drift X CV (5 V adds 1)");
		configInput(DRIFT_Y_CV, "Drift Y CV (5 V adds 1)");
		configInput(COLOR_CV, "Color CV (10 V adds 1)");
		configInput(CONTRAST_CV, "Contrast CV (5 V adds 1)");
		configInput(OFFSET_CV, "Offset CV (5 V adds 1)");
		configInput(RESET_INPUT, "Reset")->description = "A rising trigger returns time and drift to their starting positions.";
		configOutput(BUS_OUTPUT, "Texture");
		configOutput(A_OUTPUT, "Texture A")->description = "The first texture. Matches the red plane on BUS.";
		configOutput(B_OUTPUT, "Texture B")->description = "A second, independent texture. Matches BUS green at full color.";
	}

	void process(const ProcessArgs& args) override {
		if (videoBus.id() == 0 && args.frame % 256 == 0) videoBus.tryClaimIfMissing();
		const int owner = videoBus.id();
		auto cv = [&](int knob, float perVolt, float lo, float hi) {
			const float volts = inputs[knob].isConnected() ? inputs[knob].getVoltage() : 0.f;
			return rasterlab_cv::modulated(params[knob].getValue(), std::isfinite(volts) ? volts : 0.f,
				1.f, perVolt, lo, hi);
		};

		TextureParams p;
		for (int i = 0; i < OUTPUTS_LEN; ++i)
			if (outputs[i].isConnected()) p.wantedOutputs |= 1u << i;
		p.seed = static_cast<uint32_t>(std::lround(std::clamp(params[SEED_PARAM].getValue(), 0.f, 999.f)));
		p.width = cv(WIDTH_PARAM, 0.1f, 0.f, 1.f);
		p.height = cv(HEIGHT_PARAM, 0.1f, 0.f, 1.f);
		p.soft = cv(SOFT_PARAM, 0.1f, 0.f, 1.f);
		p.color = cv(COLOR_PARAM, 0.1f, 0.f, 1.f);
		p.contrast = cv(CONTRAST_PARAM, 0.2f, 0.f, 2.f);
		p.offset = cv(OFFSET_PARAM, 0.2f, -1.f, 1.f);

		const double effectiveRate = args.sampleRate > 0.f ? args.sampleRate : 48000.f;
		if (clock.sampleRate() != effectiveRate) {
			clock = vclock::Clock(effectiveRate, 240);
			if (position.lastField >= 0) position.lastField = clock.fieldOfFrame(args.frame);
		}
		const float resetVolts = inputs[RESET_INPUT].isConnected() ? inputs[RESET_INPUT].getVoltage() : 0.f;
		const bool reset = resetTrigger.process(std::isfinite(resetVolts) ? resetVolts : 0.f, 0.1f, 1.f);
		const auto field = clock.fieldOfFrame(args.frame);
		if (reset || field != position.lastField) {
			position.advance(field, reset, cv(RATE_PARAM, 0.1f, 0.f, 1.f),
				cv(DRIFT_X_PARAM, 0.2f, -1.f, 1.f), cv(DRIFT_Y_PARAM, 0.2f, -1.f, 1.f), p.width, p.height);
		}
		position.publish(p);
		videoBusPublishTexture(owner, p);
		outputs[BUS_OUTPUT].setVoltage(videoBus.voltage());
		for (int i = 1; i < OUTPUTS_LEN; ++i)
			outputs[i].setVoltage(taps.publish(i, owner, outputs[i].isConnected()));
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		position = {};
		resetTrigger.reset();
	}
	void onBypass(const BypassEvent&) override {
		taps.clear();
		videoBusClear(videoBus.id());
	}
	void processBypass(const ProcessArgs&) override {
		for (auto& output : outputs) output.setVoltage(0.f);
	}

	json_t* dataToJson() override {
		json_t* root = json_object();
		saveVideoBusId(root, videoBus);
		return root;
	}
	void dataFromJson(json_t* root) override {
		loadVideoBusId(root, videoBus, "outputBusVoltage", &taps);
		position = {};
		resetTrigger.reset();
	}
};

struct TextureGeneratorWidget : ModuleWidget {
	TextureGeneratorWidget(TextureGenerator* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/TextureGenerator.svg")));
		rasterlab_panel::addPanelHeader(this, kTextureGeneratorPanelWidth, "39", "TEXTURE GENERATOR");
		PANEL_PLACE_ALL(TEXTURE_GENERATOR_LAYOUT)
	}
};

Model* modelTextureGenerator = createModel<TextureGenerator, TextureGeneratorWidget>("TextureGenerator");
