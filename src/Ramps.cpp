#include "plugin.hpp"
#include "panel_items.hpp"
#include "ramps_layout.hpp"
#include "render_service.hpp"
#include "video_bus.hpp"
#include "video_engine.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>

// FREQ knobs are 0..1 and map to 0.25..16 cycles; the tooltip shows the cycles.
struct RampsFrequencyQuantity : ParamQuantity {
	float getDisplayValue() override { return 0.25f * std::exp2(6.f * getValue()); }
	void setDisplayValue(float v) override { setValue(std::log2(clamp(v, 0.25f, 16.f) / 0.25f) / 6.f); }
};

struct Ramps : Module {
	enum ParamId { AXIS_A_PARAM, FREQ_A_PARAM, PHASE_A_PARAM, WAVE_A_PARAM,
		AXIS_B_PARAM, FREQ_B_PARAM, PHASE_B_PARAM, WAVE_B_PARAM, MIX_PARAM, MOD_AMOUNT_PARAM, PARAMS_LEN };
	enum InputId { FREQ_A_INPUT, PHASE_A_INPUT, WAVE_A_INPUT,
		FREQ_B_INPUT, PHASE_B_INPUT, WAVE_B_INPUT, MOD_INPUT, COORD_X_INPUT, COORD_Y_INPUT, INPUTS_LEN };
	enum OutputId { VIDEO_BUS_OUTPUT, A_OUTPUT, B_OUTPUT, SUM_OUTPUT, DIFF_OUTPUT, OUTPUTS_LEN };
	VideoBusOwner videoBus;
	VideoOutputTaps taps;

	Ramps() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, 0);
		for (int layer = 0; layer < 2; ++layer) {
			const int base = layer * 4;
			const std::string name = layer == 0 ? " A" : " B";
			configSwitch(base, 0.f, 3.f, static_cast<float>(layer), "Axis" + name, {"Horizontal", "Vertical", "Radial", "Angular"});
			configParam<RampsFrequencyQuantity>(base + 1, 0.f, 1.f, 1.f / 3.f, "Frequency" + name, " cycles");
			configParam(base + 2, 0.f, 1.f, 0.f, "Phase" + name);
			configParam(base + 3, 0.f, 1.f, 0.f, "Wave" + name);
			configInput(layer * 3, "Frequency" + name + " CV");
			configInput(layer * 3 + 1, "Phase" + name + " CV");
			configInput(layer * 3 + 2, "Wave" + name + " CV");
		}
		configSwitch(MIX_PARAM, 0.f, 3.f, 0.f, "Mix", {"A", "Average (A + B)", "Centered difference (A - B)", "A x B"});
		paramQuantities[MIX_PARAM]->description = "Average is (A + B) / 2. Centered difference is 0.5 + (A - B) / 2, so equal levels give mid grey.";
		configParam(MOD_AMOUNT_PARAM, -1.f, 1.f, 0.f, "Mod amount");
		paramQuantities[MOD_AMOUNT_PARAM]->description = "How far the MOD IN picture shifts layer A's phase. 0 is none. At full, a black pixel shifts A one cycle one way and a white pixel one cycle the other way; mid grey shifts nothing. The wave repeats every cycle, so pure black and pure white return to the original phase at full amount.";
		configInput(MOD_INPUT, "Mod In (video bus)");
		inputInfos[MOD_INPUT]->description = "A second picture. Its brightness, at each pixel, shifts the phase of layer A at that pixel, so one picture bends another's ramps. Unpatched, or with AMT at zero, nothing changes.";
		configInput(COORD_X_INPUT, "X picture coordinate")->description = "Luma sets position from left to right. Open jack uses the raster X position.";
		configInput(COORD_Y_INPUT, "Y picture coordinate")->description = "Luma sets position from top to bottom. Open jack uses the raster Y position.";
		configOutput(VIDEO_BUS_OUTPUT, "Video bus token");
		configOutput(A_OUTPUT, "Layer A signal")->description = "Layer A before MIX, including MOD IN.";
		configOutput(B_OUTPUT, "Layer B signal")->description = "Layer B before MIX.";
		configOutput(SUM_OUTPUT, "A + B signal")->description = "Unscaled sum, from 0 to 2. Ordinary picture readers clip above white.";
		configOutput(DIFF_OUTPUT, "A − B signal")->description = "Unscaled difference, from −1 to 1. Ordinary picture readers clip below black.";
	}

	void process(const ProcessArgs& args) override {
		if (videoBus.id() == 0 && args.frame % 256 == 0) videoBus.tryClaimIfMissing();
		auto isFinite = [](float v) {
			uint32_t bits;
			std::memcpy(&bits, &v, sizeof(bits));
			return (bits & 0x7f800000u) != 0x7f800000u;
		};
		RampsParams p;
		for (int layer = 0; layer < 2; ++layer) {
			const int base = layer * 4;
			const int cv = layer * 3;
			const int axis = static_cast<int>(clamp(std::round(params[base].getValue()), 0.f, 3.f));
			float freq = 0.25f * std::exp2(6.f * clamp(params[base + 1].getValue() + inputs[cv].getVoltage() * 0.1f, 0.f, 1.f));
			float phase = params[base + 2].getValue() + inputs[cv + 1].getVoltage() * 0.1f;
			phase -= std::floor(phase);
			float wave = clamp(params[base + 3].getValue() + inputs[cv + 2].getVoltage() * 0.1f, 0.f, 1.f);
			if (!isFinite(freq)) freq = 0.25f * std::exp2(6.f * clamp(params[base + 1].getValue(), 0.f, 1.f));
			if (!isFinite(phase)) {
				phase = params[base + 2].getValue();
				phase -= std::floor(phase);
			}
			if (!isFinite(wave)) wave = clamp(params[base + 3].getValue(), 0.f, 1.f);
			if (layer == 0) { p.axisA = axis; p.freqA = freq; p.phaseA = phase; p.waveA = wave; }
			else { p.axisB = axis; p.freqB = freq; p.phaseB = phase; p.waveB = wave; }
		}
		p.mix = static_cast<int>(clamp(std::round(params[MIX_PARAM].getValue()), 0.f, 3.f));
		// MOD IN: a picture offsets layer A's phase. Unpatched, a bus with no picture, or this module's own bus: none.
		if (inputs[MOD_INPUT].isConnected()) {
			const int modBus = videoBusIdFromVoltage(inputs[MOD_INPUT].getVoltage());
			if (modBus != videoBus.id() && videoBusIsActive(modBus)) {
				p.modBusId = modBus;
				p.modAmount = clamp(params[MOD_AMOUNT_PARAM].getValue(), -1.f, 1.f);
			}
		}
		p.coordXBus = inputs[COORD_X_INPUT].isConnected() ? videoBusIdFromVoltage(inputs[COORD_X_INPUT].getVoltage()) : 0;
		p.coordYBus = inputs[COORD_Y_INPUT].isConnected() ? videoBusIdFromVoltage(inputs[COORD_Y_INPUT].getVoltage()) : 0;
		for (int output = A_OUTPUT; output < OUTPUTS_LEN; ++output) {
			if (outputs[output].isConnected()) p.wantedOutputs |= 1u << output;
		}
		videoBusPublishRamps(videoBus.id(), p);
		for (int output = A_OUTPUT; output < OUTPUTS_LEN; ++output) {
			outputs[output].setVoltage(taps.publish(output, videoBus.id(), p.wantedOutputs & (1u << output)));
		}
		outputs[VIDEO_BUS_OUTPUT].setVoltage(videoBus.voltage());
	}

	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		saveVideoBusId(rootJ, videoBus);
		return rootJ;
	}
	void clearOutputs() {
		taps.clear();
		videoBusClear(videoBus.id());
		for (int output = VIDEO_BUS_OUTPUT; output < OUTPUTS_LEN; ++output) outputs[output].setVoltage(0.f);
	}
	void onBypass(const BypassEvent&) override {
		clearOutputs();
	}
	void processBypass(const ProcessArgs&) override {
		clearOutputs();
	}
	void dataFromJson(json_t* rootJ) override {
		loadVideoBusId(rootJ, videoBus, "outputBusVoltage", &taps);
	}
};

struct RampsPreviewWidget : TransparentWidget {
	Ramps* module = nullptr;
	static constexpr int imageWidth = 128;
	static constexpr int imageHeight = 96;
	std::vector<unsigned char> defaults;
	std::shared_ptr<const VideoFrame> lastPicture;
	int nvgImage = 0;

	~RampsPreviewWidget() override {
		if (module) renderService().forget(this);
	}

	const unsigned char* picture() {
		if (module) {
			auto frame = renderService().frame(this, module->videoBus.id(), imageWidth, imageHeight);
			if (frame.signal) lastPicture = std::move(frame.hold);
			if (lastPicture) return lastPicture->data();
		}
		// Keep the defaults in the browser and while a live module waits for its first frame.
		if (defaults.empty()) renderRamps(defaults, imageWidth, imageHeight, RampsParams{});
		return defaults.data();
	}

	Rect imageBox() const {
		const float scale = std::min(box.size.x / imageWidth, box.size.y / imageHeight);
		const Vec size(imageWidth * scale, imageHeight * scale);
		return Rect((box.size - size) * 0.5f, size);
	}

	void draw(const DrawArgs& args) override {
		const auto* pixels = picture();
		if (!nvgImage) nvgImage = nvgCreateImageRGBA(args.vg, imageWidth, imageHeight, 0, pixels);
		else nvgUpdateImage(args.vg, nvgImage, pixels);

		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, 0.f, 0.f, box.size.x, box.size.y, 3.f);
		nvgFillColor(args.vg, nvgRGB(6, 8, 12));
		nvgFill(args.vg);

		const Rect image = imageBox();
		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, image.pos.x, image.pos.y, image.size.x, image.size.y, 3.f);
		nvgFillPaint(args.vg, nvgImagePattern(args.vg, image.pos.x, image.pos.y, image.size.x, image.size.y, 0.f, nvgImage, 1.f));
		nvgFill(args.vg);
	}
	void onRemove(const RemoveEvent& e) override {
		if (nvgImage && APP && APP->window) {
			nvgDeleteImage(APP->window->vg, nvgImage);
			nvgImage = 0;
		}
		TransparentWidget::onRemove(e);
	}
};

struct RampsWidget : ModuleWidget {
	RampsWidget(Ramps* module) {
		using namespace rasterlab_panel;
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Ramps.svg")));
		addPanelHeader(this, kRampsPanelWidth, "06", "RAMPS");
		auto* preview = new RampsPreviewWidget;
		preview->module = module;
		preview->box.pos = mm2px(Vec(kRampsPreview[0], kRampsPreview[1]));
		preview->box.size = mm2px(Vec(kRampsPreview[2], kRampsPreview[3]));
		addChild(preview);
		PANEL_PLACE_ALL(RAMPS_LAYOUT)
	}
};

Model* modelRamps = createModel<Ramps, RampsWidget>("Ramps");
