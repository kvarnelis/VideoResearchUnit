#include "plugin.hpp"
#include "panel_style.hpp"
#include "three_way_switch.hpp"
#include "frame_ring.hpp"

#include <atomic>
#include <cmath>

struct FeedbackZoomQuantity : ParamQuantity {
	float getDisplayValue() override { return std::exp2(getValue()); }
	void setDisplayValue(float value) override { setValue(std::log2(std::max(value, 0.5f))); }
};

struct Feedback : Module {
	enum ParamId { ZOOM_PARAM, ROTATE_PARAM, X_PARAM, Y_PARAM, HUE_PARAM, GAIN_PARAM, KEY_PARAM, CLEAR_PARAM, EDGE_PARAM, MODE_PARAM, PARAMS_LEN };
	enum InputId { VIDEO_BUS_INPUT, ZOOM_INPUT, ROTATE_INPUT, X_INPUT, Y_INPUT, HUE_INPUT, GAIN_INPUT, KEY_INPUT, CLEAR_INPUT, INPUTS_LEN };
	enum OutputId { VIDEO_BUS_OUTPUT, OUTPUTS_LEN };
	enum LightId { SIGNAL_LIGHT, CLEAR_LIGHT, LIGHTS_LEN };
	VideoBusOwner videoBus;
	int ringSlotId = 0;
	int frameCounter = 0;
	std::atomic<int> clearCounter {0};
	double tickTime = 0.0;
	float clearLightTime = 0.f;
	dsp::SchmittTrigger clearTrigger;
	dsp::SchmittTrigger clearButton;
	// "Fade trails fully to black": the renderer keeps this module's history as float32, so a trail runs down to
	// exact black instead of sticking at a grey. A module made new in a patch has it on. A module loaded from saved
	// data that has no such key (every patch saved before this option) has it off, and draws exactly as it did.
	// Initialize turns it on. Written on the UI thread, read in process().
	std::atomic<bool> fadeToBlack {true};

	Feedback() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		ringSlotId = frameRingAllocateSlot();
		frameRingSetCapacity(ringSlotId, 1);
		configParam<FeedbackZoomQuantity>(ZOOM_PARAM, -1.f, 1.f, 0.f, "Zoom", "x");
		configParam(ROTATE_PARAM, -0.5f, 0.5f, 0.f, "Rotate", "°", 0.f, 360.f);
		configParam(X_PARAM, -0.5f, 0.5f, 0.f, "X offset (frame fraction)");
		configParam(Y_PARAM, -0.5f, 0.5f, 0.f, "Y offset (frame fraction)");
		configParam(HUE_PARAM, -0.5f, 0.5f, 0.f, "Hue per pass", "°", 0.f, 360.f);
		configParam(GAIN_PARAM, 0.f, 1.2f, 0.9f, "Gain")->description =
			"Scales the previous picture in ADD. In BLEND, the crossfade reaches the previous picture at gain 1.";
		configParam(KEY_PARAM, 0.f, 1.f, 0.f, "Key")->description =
			"Attenuates the transformed history below this brightness, with a soft transition. At zero the key is off.";
		configButton(CLEAR_PARAM, "Clear feedback")->description =
			"Clears the stored picture. The next render starts from the live input.";
		configSwitch(EDGE_PARAM, 0.f, 2.f, 0.f, "Edge", {"Clamp", "Wrap", "Black"});
		configSwitch(MODE_PARAM, 0.f, 1.f, 0.f, "Mode", {"Add", "Blend"});
		configInput(VIDEO_BUS_INPUT, "Video bus token")->description =
			"Listens on bus 1 when unpatched. If the source goes away, history waits for the source to return.";
		const char* names[] = {"Zoom CV", "Rotate CV", "X CV", "Y CV", "Hue CV", "Gain CV", "Key CV", "Clear trigger (rising edge at 2 V)"};
		for (int i = ZOOM_INPUT; i <= CLEAR_INPUT; ++i) configInput(i, names[i - ZOOM_INPUT]);
		for (int i = ZOOM_INPUT; i <= KEY_INPUT; ++i)
			getInputInfo(i)->description = "Adds 0.1 internal knob units per volt, clamped to the knob range.";
		getInputInfo(ZOOM_INPUT)->description = "Adds 0.1 to the zoom exponent per volt. +10 V doubles zoom before clamping.";
		getInputInfo(ROTATE_INPUT)->description = "Adds 36 degrees per volt, clamped to the knob range.";
		getInputInfo(HUE_INPUT)->description = "Adds 36 degrees per volt, clamped to the knob range.";
		configOutput(VIDEO_BUS_OUTPUT, "Video bus token")->description =
			"History advances on rendered ticks, at most once every 1/60 second of audio time.";
		configLight(SIGNAL_LIGHT, "Active video input");
		configLight(CLEAR_LIGHT, "Clear triggered");
	}
	~Feedback() { frameRingReleaseSlot(ringSlotId); }

	void requestClear() {
		int previous = clearCounter.load(std::memory_order_relaxed);
		while (!clearCounter.compare_exchange_strong(previous, previous >= (1 << 30) ? 1 : previous + 1,
			std::memory_order_relaxed)) {}
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		fadeToBlack.store(true);
		requestClear();
	}

	void process(const ProcessArgs& args) override {
		tickTime += args.sampleTime;
		while (tickTime >= 1.0 / 60.0) {
			tickTime -= 1.0 / 60.0;
			frameCounter = frameCounter >= (1 << 30) ? 1 : frameCounter + 1;
		}
		const bool trigger = clearTrigger.process(inputs[CLEAR_INPUT].getVoltage(), 0.1f, 2.f);
		const bool button = clearButton.process(params[CLEAR_PARAM].getValue(), 0.1f, 0.5f);
		if (trigger || button) {
			requestClear();
			clearLightTime = 0.2f;
		}
		clearLightTime = std::max(0.f, clearLightTime - args.sampleTime);
		const bool hasCable = inputs[VIDEO_BUS_INPUT].isConnected();
		const int inBus = hasCable ? videoBusIdFromVoltage(inputs[VIDEO_BUS_INPUT].getVoltage()) : 1;
		const int outBus = videoBus.id();
		const bool active = videoBusIsActive(inBus) && inBus != outBus;
		auto cv = [&](int param, int input, float lo, float hi) {
			return clamp(params[param].getValue() + inputs[input].getVoltage() * 0.1f, lo, hi);
		};
		FeedbackParams p;
		p.ringSlotId = ringSlotId;
		p.frameCounter = frameCounter;
		p.clearCounter = clearCounter.load(std::memory_order_relaxed);
		p.zoom = std::exp2(cv(ZOOM_PARAM, ZOOM_INPUT, -1.f, 1.f));
		p.rotate = cv(ROTATE_PARAM, ROTATE_INPUT, -0.5f, 0.5f);
		p.offsetX = cv(X_PARAM, X_INPUT, -0.5f, 0.5f);
		p.offsetY = cv(Y_PARAM, Y_INPUT, -0.5f, 0.5f);
		p.hue = cv(HUE_PARAM, HUE_INPUT, -0.5f, 0.5f);
		p.gain = cv(GAIN_PARAM, GAIN_INPUT, 0.f, 1.2f);
		p.key = cv(KEY_PARAM, KEY_INPUT, 0.f, 1.f);
		p.edge = static_cast<int>(std::round(params[EDGE_PARAM].getValue()));
		p.mode = static_cast<int>(std::round(params[MODE_PARAM].getValue()));
		p.fadeToBlack = fadeToBlack.load() ? 1 : 0;
		if (active) videoBusPublishFeedback(outBus, inBus, p);
		else if (hasCable && inBus > 0 && inBus != outBus) videoBusPublishWaitingFeedback(outBus, inBus);
		else videoBusClear(outBus);
		outputs[VIDEO_BUS_OUTPUT].setVoltage(videoBus.voltage());
		lights[SIGNAL_LIGHT].setBrightnessSmooth(active ? 1.f : 0.f, args.sampleTime);
		lights[CLEAR_LIGHT].setBrightness(clearLightTime > 0.f ? 1.f : 0.f);
	}
	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		saveVideoBusId(rootJ, videoBus);
		json_object_set_new(rootJ, "fadeTrailsToBlack", json_boolean(fadeToBlack.load()));
		return rootJ;
	}
	void dataFromJson(json_t* rootJ) override {
		loadVideoBusId(rootJ, videoBus, "outputBusVoltage");
		// No key means the data was saved before the option existed: keep the old picture.
		json_t* fadeJ = json_object_get(rootJ, "fadeTrailsToBlack");
		fadeToBlack.store(fadeJ && json_is_true(fadeJ));
	}
	// A saved module whose data object is missing altogether (a hand-made patch) also reaches the old behaviour.
	// Rack calls fromJson for every module it loads from a patch, preset or undo step, and never for a module
	// made new from the browser, which is why the default above can be on.
	void fromJson(json_t* rootJ) override {
		fadeToBlack.store(false);
		Module::fromJson(rootJ);
	}
};

struct FeedbackWidget : ModuleWidget {
	FeedbackWidget(Feedback* module) {
		using namespace rasterlab_panel;
		const float W = 60.96f;
		const float P = 14.f;
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Feedback.svg")));
		addPanelHeader(this, W, "14", "FEEDBACK");
		const char* knobs[] = {"ZOOM", "ROTATE", "X", "Y", "HUE", "GAIN", "KEY"};
		for (int i = 0; i < 7; ++i) {
			const Vec pos(rowX(W, 4, i % 4, P), i < 4 ? 30.f : 50.f);
			addKnobLabel(this, pos, knobs[i]);
			addParam(createParamCentered<RoundBlackKnob>(mm2px(pos), module, Feedback::ZOOM_PARAM + i));
		}
		const Vec clearPos(rowX(W, 4, 3, P), 50.f);
		// R_KNOB keeps CLEAR on the same label line as HUE, GAIN and KEY.
		addKnobLabel(this, clearPos, "CLEAR", R_KNOB);
		addParam(createParamCentered<LEDButton>(mm2px(clearPos), module, Feedback::CLEAR_PARAM));
		addChild(createLightCentered<MediumLight<RedLight>>(mm2px(clearPos), module, Feedback::CLEAR_LIGHT));
		const char* jacks[] = {"ZOOM", "ROT", "X", "Y", "HUE", "GAIN", "KEY", "CLEAR"};
		for (int i = 0; i < 8; ++i) {
			const Vec pos(rowX(W, 4, i % 4, P), i < 4 ? 68.f : 84.f);
			addJackLabel(this, pos, jacks[i]);
			addInput(createInputCentered<PJ301MPort>(mm2px(pos), module, Feedback::ZOOM_INPUT + i));
		}
		// Keep both headings above the taller three-position lever.
		addThreeWaySwitch(this, module, Vec(14.8f, 102.f), Feedback::EDGE_PARAM,
			"EDGE", {"CLAMP", "WRAP", "BLACK"}, 15.2f);
		const Vec modePos(rowX(W, 4, 2, P), 102.f);
		addToggleLabels(this, modePos, "MODE", "BLEND", "ADD", 1, R_KNOB);
		addParam(createParamCentered<CKSS>(mm2px(modePos), module, Feedback::MODE_PARAM));
		const Vec busIn(rowX(W, 4, 0, P), 116.f);
		addJackLabel(this, busIn, "BUS IN");
		addInput(createInputCentered<PJ301MPort>(mm2px(busIn), module, Feedback::VIDEO_BUS_INPUT));
		const Vec sig(rowX(W, 4, 2, P), 116.f);
		addJackLabel(this, sig, "SIG");
		addChild(createLightCentered<MediumLight<GreenLight>>(mm2px(sig), module, Feedback::SIGNAL_LIGHT));
		addPlatedOutput<PJ301MPort>(this, Vec(rowX(W, 4, 3, P), 116.f), "BUS", module, Feedback::VIDEO_BUS_OUTPUT);
	}

	void appendContextMenu(ui::Menu* menu) override {
		Feedback* feedback = dynamic_cast<Feedback*>(module);
		if (!feedback) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createCheckMenuItem("Fade trails fully to black", "", [=]() {
			return feedback->fadeToBlack.load();
		}, [=]() {
			feedback->fadeToBlack.store(!feedback->fadeToBlack.load());
		}));
	}
};

Model* modelFeedback = createModel<Feedback, FeedbackWidget>("Feedback");
