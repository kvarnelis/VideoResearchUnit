#include "plugin.hpp"
#include "panel_style.hpp"
#include "video_bus.hpp"

#include "freeze_frame_store.hpp"

#include <cmath>
#include <limits>

struct FreezeFrame : Module {
	enum ParamId { HOLD_PARAM, BLEND_PARAM, STROBE_PARAM, CLEAR_PARAM, PARAMS_LEN };
	enum InputId { VIDEO_BUS_INPUT, HOLD_INPUT, TRIG_INPUT, BLEND_INPUT, STROBE_INPUT, INPUTS_LEN };
	enum OutputId { VIDEO_BUS_OUTPUT, OUTPUTS_LEN };
	enum LightId { SIGNAL_LIGHT, HOLD_LIGHT, LIGHTS_LEN };

	VideoBusOwner videoBus;
	int freezeSlotId = 0;
	uint64_t freezeGeneration = 0;
	uint64_t captureCounter = 0;
	double strobePhase = 0.0;
	bool clearHeld = false;
	dsp::SchmittTrigger captureTrigger;

	FreezeFrame() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		freezeSlotId = freezeFrameAllocateSlot(freezeGeneration);
		captureTrigger.process(0.f, 0.1f, 2.f);
		configParam(HOLD_PARAM, 0.f, 1.f, 0.f, "Hold")->description =
			"HOLD multiplied by BLEND sets the amount of the stored picture. The red lamp shows HOLD.";
		configParam(BLEND_PARAM, 0.f, 1.f, 1.f, "Blend")->description =
			"Scales the held picture's contribution. Until the first capture, the live picture passes through.";
		configParam(STROBE_PARAM, 0.f, 12.f, 0.f, "Strobe rate", " Hz")->description =
			"Requests a capture each period. Zero stops the strobe. Each capture uses the next rendered picture.";
		configButton(CLEAR_PARAM, "Clear frame")->description =
			"Drops the stored picture and blocks captures until released.";
		configInput(VIDEO_BUS_INPUT, "Video bus token")->description =
			"Uses bus 1 when unpatched. Output and capture require a live source.";
		configInput(HOLD_INPUT, "Hold CV")->description = "Adds 0.1 to HOLD per volt, clamped to 0–1.";
		configInput(TRIG_INPUT, "Capture trigger")->description =
			"A rising edge at 2 V captures on the next render. Below 0.1 V or unplugged re-arms the input.";
		configInput(BLEND_INPUT, "Blend CV")->description = "Adds 0.1 to BLEND per volt, clamped to 0–1.";
		configInput(STROBE_INPUT, "Strobe CV")->description =
			"Adds 0.25 Hz per volt to STROBE, clamped to 0–24 Hz.";
		configOutput(VIDEO_BUS_OUTPUT, "Video bus token");
		configLight(SIGNAL_LIGHT, "Source active and output bus allocated");
		configLight(HOLD_LIGHT, "Hold amount");
	}

	~FreezeFrame() override {
		freezeFrameReleaseSlot(freezeSlotId);
	}

	void clearCapture() {
		freezeGeneration = freezeFrameInvalidate(freezeSlotId, freezeGeneration);
		captureCounter = 0;
	}

	void resetCapture() {
		clearCapture();
		strobePhase = 0.0;
		clearHeld = false;
		captureTrigger.reset();
		captureTrigger.process(0.f, 0.1f, 2.f);
	}

	void process(const ProcessArgs& args) override {
		if (args.frame % 256 == 0) {
			if (videoBus.id() == 0) videoBus.tryClaimIfMissing();
			if (freezeSlotId == 0) freezeSlotId = freezeFrameAllocateSlot(freezeGeneration);
		}
		auto& input = inputs[VIDEO_BUS_INPUT];
		const bool hasCable = input.isConnected();
		const int in = hasCable ? videoBusIdFromVoltage(input.getVoltage()) : 1;
		const int out = videoBus.id();
		const bool active = out > 0 && in != out && videoBusIsActive(in);
		const bool selfPatch = hasCable && out > 0 && in == out;
		auto& triggerInput = inputs[TRIG_INPUT];
		const bool trig = captureTrigger.process(triggerInput.isConnected() ? triggerInput.getVoltage() : 0.f, 0.1f, 2.f);
		const bool clear = params[CLEAR_PARAM].getValue() > 0.5f;
		if (clear && !clearHeld) clearCapture();
		clearHeld = clear;

		const float strobe = clamp(params[STROBE_PARAM].getValue() + inputs[STROBE_INPUT].getVoltage() * 0.25f, 0.f, 24.f);
		bool strobed = false;
		if (strobe > 0.0001f) {
			strobePhase += static_cast<double>(strobe) * args.sampleTime;
			strobed = strobePhase >= 1.0;
			if (strobed) strobePhase -= std::floor(strobePhase);
		}
		else {
			strobePhase = 0.0;
		}
		if (active && freezeSlotId != 0 && !clear && (trig || strobed)) {
			if (captureCounter == std::numeric_limits<uint64_t>::max()) clearCapture();
			++captureCounter;
		}

		FreezeFrameParams p;
		p.freezeSlotId = freezeSlotId;
		p.freezeGeneration = freezeGeneration;
		p.captureCounter = captureCounter;
		p.hold = clamp(params[HOLD_PARAM].getValue() + inputs[HOLD_INPUT].getVoltage() * 0.1f, 0.f, 1.f);
		p.blend = clamp(params[BLEND_PARAM].getValue() + inputs[BLEND_INPUT].getVoltage() * 0.1f, 0.f, 1.f);
		if (active || selfPatch) {
			videoBusPublishFreezeFrame(out, in, p);
		}
		else if (hasCable && in > 0) {
			videoBusPublishWaitingProcessor(out, in);
		}
		else {
			videoBusClear(out);
		}
		outputs[VIDEO_BUS_OUTPUT].setVoltage(videoBus.voltage());
		lights[SIGNAL_LIGHT].setBrightnessSmooth(active ? 1.f : 0.f, args.sampleTime);
		lights[HOLD_LIGHT].setBrightnessSmooth(p.hold, args.sampleTime);
	}

	void onBypass(const BypassEvent&) override {
		videoBusClear(videoBus.id());
		lights[SIGNAL_LIGHT].setBrightness(0.f);
		lights[HOLD_LIGHT].setBrightness(0.f);
	}

	void processBypass(const ProcessArgs&) override {
		videoBusClear(videoBus.id());
		auto& input = inputs[VIDEO_BUS_INPUT];
		outputs[VIDEO_BUS_OUTPUT].setVoltage(input.isConnected() ? input.getVoltage() : 1.f);
		lights[SIGNAL_LIGHT].setBrightness(0.f);
		lights[HOLD_LIGHT].setBrightness(0.f);
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		resetCapture();
		auto& triggerInput = inputs[TRIG_INPUT];
		if (triggerInput.isConnected()) captureTrigger.process(triggerInput.getVoltage(), 0.1f, 2.f);
	}

	json_t* dataToJson() override {
		json_t* r = json_object();
		saveVideoBusId(r, videoBus);
		return r;
	}

	void fromJson(json_t* r) override {
		Module::fromJson(r);
		if (!json_object_get(r, "data")) resetCapture();
	}

	void dataFromJson(json_t* r) override {
		loadVideoBusId(r, videoBus, "outputBusVoltage");
		resetCapture();
	}
};

struct FreezeFrameWidget : ModuleWidget {
	FreezeFrameWidget(FreezeFrame* module) {
		using namespace rasterlab_panel;
		const float W = 40.64f;	// 8 HP
		const float P = 13.0f;	// column pitch, so three 3.8 mm labels fit side by side
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/FreezeFrame.svg")));
		addPanelHeader(this, W, "15", "FREEZE FRAME");

		addKnobLabel(this, Vec(rowX(W, 3, 0, P), 32), "HOLD");
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(rowX(W, 3, 0, P), 32)), module, FreezeFrame::HOLD_PARAM));
		addKnobLabel(this, Vec(rowX(W, 3, 1, P), 32), "STROBE");
		addParam(createParamCentered<RoundSmallBlackKnob>(mm2px(Vec(rowX(W, 3, 1, P), 32)), module, FreezeFrame::STROBE_PARAM));
		addKnobLabel(this, Vec(rowX(W, 3, 2, P), 32), "BLEND");
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(rowX(W, 3, 2, P), 32)), module, FreezeFrame::BLEND_PARAM));

		addKnobLabel(this, Vec(rowX(W, 3, 1, P), 54), "CLEAR", R_BUTTON);
		addParam(createParamCentered<LEDButton>(mm2px(Vec(rowX(W, 3, 1, P), 54)), module, FreezeFrame::CLEAR_PARAM));
		addChild(createLightCentered<MediumLight<RedLight>>(mm2px(Vec(rowX(W, 3, 1, P), 54)), module, FreezeFrame::HOLD_LIGHT));

		addJackLabel(this, Vec(rowX(W, 3, 0, P), 74), "BUS IN");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 3, 0, P), 74)), module, FreezeFrame::VIDEO_BUS_INPUT));
		addJackLabel(this, Vec(rowX(W, 3, 1, P), 74), "HOLD");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 3, 1, P), 74)), module, FreezeFrame::HOLD_INPUT));
		addJackLabel(this, Vec(rowX(W, 3, 2, P), 74), "TRIG");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 3, 2, P), 74)), module, FreezeFrame::TRIG_INPUT));

		addJackLabel(this, Vec(rowX(W, 3, 0, P), 92), "BLEND");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 3, 0, P), 92)), module, FreezeFrame::BLEND_INPUT));
		addJackLabel(this, Vec(rowX(W, 3, 1, P), 92), "STROBE");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 3, 1, P), 92)), module, FreezeFrame::STROBE_INPUT));

		addPlatedOutput<PJ301MPort>(this, Vec(rowX(W, 3, 1, P), 116), "BUS", module, FreezeFrame::VIDEO_BUS_OUTPUT);
		addJackLabel(this, Vec(rowX(W, 3, 2, P), 116), "SIG");
		addChild(createLightCentered<MediumLight<GreenLight>>(mm2px(Vec(rowX(W, 3, 2, P), 116)), module, FreezeFrame::SIGNAL_LIGHT));
	}
};

Model* modelFreezeFrame=createModel<FreezeFrame,FreezeFrameWidget>("FreezeFrame");
