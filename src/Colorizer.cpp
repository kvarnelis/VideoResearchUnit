#include "plugin.hpp"
#include "panel_style.hpp"
#include "video_bus.hpp"
#include "signal_ring.hpp"

#include <cmath>

struct Colorizer : Module {
	enum ParamId { HUE1_PARAM, HUE2_PARAM, HUE3_PARAM, HUE4_PARAM,
		LEVEL1_PARAM, LEVEL2_PARAM, LEVEL3_PARAM, LEVEL4_PARAM,
		SAT_PARAM, BANDS_PARAM, OFFSET_PARAM, LAYERED_PARAM, LAYER_CONTRAST_PARAM, LAYER_BRIGHTNESS_PARAM,
		LAYER_FIRST_PARAM, PARAMS_LEN = LAYER_FIRST_PARAM + 4 * ColorizerLayerParams::Controls };
	enum InputId { VIDEO_BUS_INPUT, HUE1_INPUT, HUE2_INPUT, HUE3_INPUT, HUE4_INPUT,
		SAT_INPUT, BANDS_INPUT, OFFSET_INPUT, INPUTS_LEN };
	enum OutputId { VIDEO_BUS_OUTPUT, OUTPUTS_LEN };
	enum LightId { SIGNAL_LIGHT, LIGHTS_LEN };
	using Layer = ColorizerLayerParams;
	VideoBusOwner videoBus;
	int levelSignalSlot = 0;
	bool capturingLevel = false;

	static int layerParam(int channel, int control) {
		return LAYER_FIRST_PARAM + channel * Layer::Controls + control;
	}


	Colorizer() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		const ColorizerParams defaults;
		for (int i = 0; i < 4; ++i) {
			const std::string number = std::to_string(i + 1);
			configParam(HUE1_PARAM + i, 0.f, 1.f, defaults.hue[i], "Hue " + number, "°", 0.f, 360.f)->description =
				"Gradient stop hue. CV adds 0.1 turn per volt and wraps.";
			configParam(LEVEL1_PARAM + i, 0.f, 1.f, defaults.level[i], "Level " + number);
			configInput(HUE1_INPUT + i, "Channel " + number + " CV")->description =
				"Gradient uses lane 1 for hue (0.1 turn/V). Four-source uses lanes 1–7 for level, red, green, blue, saturation, pedestal and clip (0.1/V). Level follows scan time.";
		}
		configParam(SAT_PARAM, 0.f, 1.f, 0.9f, "Saturation");
		configSwitch(BANDS_PARAM, 0.f, 7.f, 0.f, "Bands", {"Smooth", "2", "3", "4", "5", "6", "7", "8"});
		configParam(OFFSET_PARAM, 0.f, 1.f, 0.f, "Offset");
		paramQuantities[BANDS_PARAM]->description = "Samples the gradient at the centers of equal luma bands. CV adds 0.7 steps per volt before rounding.";
		paramQuantities[OFFSET_PARAM]->description = "Shifts luma before the gradient. CV adds 0.1 per volt. Luma above 1 wraps to the bottom.";
		configInput(VIDEO_BUS_INPUT, "Video bus token")->description =
			"Gradient uses the first channel. Four-source uses channels 1–4 from a poly cable, such as Rack Merge. An open jack reads bus 1.";
		configInput(SAT_INPUT, "Saturation / contrast CV")->description =
			"Gradient saturation or four-source master contrast. Adds 0.1 per volt.";
		configInput(BANDS_INPUT, "Bands CV")->description = "Gradient only. Adds 0.7 steps per volt before rounding.";
		configInput(OFFSET_INPUT, "Offset / brightness CV")->description =
			"Gradient luma offset or four-source master brightness. Adds 0.1 per volt.";
		configOutput(VIDEO_BUS_OUTPUT, "Video bus token");
		configLight(SIGNAL_LIGHT, "Source active and output bus allocated");
		configSwitch(LAYERED_PARAM, 0.f, 1.f, 0.f, "Mode", {"Gradient", "Four-source"})->randomizeEnabled = false;
		configParam(LAYER_CONTRAST_PARAM, 0.f, 2.f, 1.f, "Master contrast", "×");
		configParam(LAYER_BRIGHTNESS_PARAM, -1.f, 1.f, 0.f, "Master brightness");
		const char* names[] = {"Red", "Green", "Blue", "Saturation", "Video level", "Pedestal", "Luma clip"};
		for (int channel = 0; channel < 4; ++channel) {
			for (int control = 0; control < Layer::Controls; ++control) {
				configParam(layerParam(channel, control), control == Layer::Pedestal ? -1.f : 0.f,
					control == Layer::Level ? 2.f : 1.f, Layer{}.values[control], names[control]);
			}
		}
	}

	~Colorizer() override {
		signalRingRelease(levelSignalSlot);
	}

	void stopCapture() {
		if (capturingLevel) signalRingClear(levelSignalSlot);
		capturingLevel = false;
	}

	// Keep the standard single-input delayed-return hint for a layered patch with one
	// token. With several sources, each nonempty child is resolved in the graph.
	bool processLayers(const ProcessArgs& args, bool hasCable, int outBus) {
		LayeredColorizerParams p;
		auto& bus = inputs[VIDEO_BUS_INPUT];
		bool active = false;
		bool selfPatch = false;
		int singleSource = 0;
		int sourceCount = 0;
		bool capture = false;
		float levelCV[4] {};
		const int cvLane[Layer::Controls] = {1, 2, 3, 4, 0, 5, 6};
		for (int i = 0; i < 4; ++i) {
			auto& layer = p.layers[i];
			int source = hasCable && i < bus.getChannels() ? videoBusIdFromVoltage(bus.getVoltage(i)) : 0;
			if (!hasCable && i == 0 && outBus != 1) source = 1;
			layer.sourceBusId = source;
			if (source > 0) {
				singleSource = source;
				++sourceCount;
				selfPatch |= source == outBus;
				active |= outBus > 0 && source != outBus && videoBusIsActive(source);
			}
			auto& cv = inputs[HUE1_INPUT + i];
			if (source > 0 && cv.isConnected()) {
				capture = true;
				levelCV[i] = cv.getVoltage() * 0.1f;
			}
			for (int control = 0; control < Layer::Controls; ++control) {
				const float knob = params[layerParam(i, control)].getValue();
				const float mod = control != Layer::Level && cvLane[control] < cv.getChannels() ? cv.getVoltage(cvLane[control]) * 0.1f : 0.f;
				layer.values[control] = clamp(knob + mod, control == Layer::Pedestal ? -1.f : 0.f,
					control == Layer::Level ? 2.f : 1.f);
			}
		}
		if (capture) {
			if (levelSignalSlot == 0) levelSignalSlot = signalRingTryAllocate();
			signalRingSetSampleRate(levelSignalSlot, args.sampleRate);
			signalRingPushAt(levelSignalSlot, levelCV, args.frame);
			capturingLevel = levelSignalSlot > 0;
			p.levelSignalSlot = levelSignalSlot;
		}
		else stopCapture();
		p.contrast = clamp(params[LAYER_CONTRAST_PARAM].getValue() + inputs[SAT_INPUT].getVoltage() * 0.1f, 0.f, 2.f);
		p.brightness = clamp(params[LAYER_BRIGHTNESS_PARAM].getValue() + inputs[OFFSET_INPUT].getVoltage() * 0.1f, -1.f, 1.f);
		if (active || selfPatch) {
			videoBusPublishLayeredColorizer(outBus, sourceCount == 1 ? singleSource : 0, p);
		}
		else if (hasCable && sourceCount == 1) {
			videoBusPublishWaitingProcessor(outBus, singleSource);
		}
		else videoBusClear(outBus);
		return active;
	}

	bool processGradient(bool hasCable, int outBus) {
		stopCapture();
		const int inBus = hasCable ? videoBusIdFromVoltage(inputs[VIDEO_BUS_INPUT].getVoltage()) : 1;
		const bool active = outBus > 0 && inBus != outBus && videoBusIsActive(inBus);
		const bool selfPatch = hasCable && outBus > 0 && inBus == outBus;
		ColorizerParams p;
		for (int i = 0; i < 4; ++i) {
			const float hue = params[HUE1_PARAM + i].getValue() + inputs[HUE1_INPUT + i].getVoltage() * 0.1f;
			p.hue[i] = hue - std::floor(hue);
			p.level[i] = clamp(params[LEVEL1_PARAM + i].getValue(), 0.f, 1.f);
		}
		p.saturation = clamp(params[SAT_PARAM].getValue() + inputs[SAT_INPUT].getVoltage() * 0.1f, 0.f, 1.f);
		const int bands = static_cast<int>(clamp(std::round(params[BANDS_PARAM].getValue() + inputs[BANDS_INPUT].getVoltage() * 0.7f), 0.f, 7.f));
		p.bands = bands == 0 ? 0 : bands + 1;
		const float offset = params[OFFSET_PARAM].getValue() + inputs[OFFSET_INPUT].getVoltage() * 0.1f;
		p.offset = offset - std::floor(offset);
		if (active || selfPatch) videoBusPublishColorizer(outBus, inBus, p);
		else if (hasCable && inBus > 0) videoBusPublishWaitingProcessor(outBus, inBus);
		else videoBusClear(outBus);
		return active;
	}

	void process(const ProcessArgs& args) override {
		const bool hasCable = inputs[VIDEO_BUS_INPUT].isConnected();
		const int outBus = videoBus.id();
		const bool layered = params[LAYERED_PARAM].getValue() > 0.5f;
		const bool active = layered ? processLayers(args, hasCable, outBus) : processGradient(hasCable, outBus);
		outputs[VIDEO_BUS_OUTPUT].setVoltage(videoBus.voltage());
		lights[SIGNAL_LIGHT].setBrightnessSmooth(active ? 1.f : 0.f, args.sampleTime);
	}

	void onBypass(const BypassEvent&) override {
		videoBusClear(videoBus.id());
		stopCapture();
	}

	void processBypass(const ProcessArgs& args) override {
		videoBusClear(videoBus.id());
		auto& input = inputs[VIDEO_BUS_INPUT];
		outputs[VIDEO_BUS_OUTPUT].setVoltage(input.isConnected() ? input.getVoltage() : 1.f);
		lights[SIGNAL_LIGHT].setBrightnessSmooth(0.f, args.sampleTime);
	}

	void fromJson(json_t* rootJ) override {
		// Pre-layered saves can be opened onto an existing module through the preset menu.
		params[LAYERED_PARAM].setValue(0.f);
		Module::fromJson(rootJ);
	}

	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		saveVideoBusId(rootJ, videoBus);
		return rootJ;
	}
	void dataFromJson(json_t* rootJ) override { loadVideoBusId(rootJ, videoBus, "outputBusVoltage"); }
};

struct ColorizerWidget : ModuleWidget {
	std::vector<widget::Widget*> gradientWidgets, layerWidgets;

	void step() override {
		auto* colorizer = static_cast<Colorizer*>(module);
		const bool layered = colorizer && colorizer->params[Colorizer::LAYERED_PARAM].getValue() > 0.5f;
		for (auto* widget : gradientWidgets) widget->setVisible(!layered);
		for (auto* widget : layerWidgets) widget->setVisible(layered);
		ModuleWidget::step();
	}

	ColorizerWidget(Colorizer* module) {
		using namespace rasterlab_panel;
		const float W = 60.96f;
		const float P = 13.f;
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Colorizer.svg")));
		addPanelHeader(this, W, "10", "COLORIZER");
		auto label = [this](auto& widgets, Vec centre, const std::string& text, float radius) {
			auto* item = createPanelText(Vec(centre.x, centre.y - labelOffset(radius)), text, LABEL_MM);
			widgets.push_back(item);
			addChild(item);
		};
		auto knob = [this, module, &label](auto& widgets, Vec centre, const std::string& text, int id, float radius) {
			label(widgets, centre, text, radius);
			ParamWidget* item;
			if (radius == R_SMALL) item = createParamCentered<RoundSmallBlackKnob>(mm2px(centre), module, id);
			else if (id == Colorizer::BANDS_PARAM) item = createParamCentered<RoundBlackSnapKnob>(mm2px(centre), module, id);
			else item = createParamCentered<RoundBlackKnob>(mm2px(centre), module, id);
			widgets.push_back(item);
			addParam(item);
		};
		for (int i = 0; i < 4; ++i) {
			const float x = rowX(W, 4, i, P);
			const std::string number = std::to_string(i + 1);
			knob(gradientWidgets, Vec(x, 30), "HUE " + number, Colorizer::HUE1_PARAM + i, R_KNOB);
			knob(gradientWidgets, Vec(x, 50), "LVL " + number, Colorizer::LEVEL1_PARAM + i, R_SMALL);
			knob(layerWidgets, Vec(x, 30), "LVL " + number, Colorizer::layerParam(i, Colorizer::Layer::Level), R_KNOB);
			knob(layerWidgets, Vec(x, 50), "CLIP " + number, Colorizer::layerParam(i, Colorizer::Layer::Clip), R_SMALL);
			addJackLabel(this, Vec(x, 68), "CV " + number);
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x, 68)), module, Colorizer::HUE1_INPUT + i));
		}
		const char* labels[] = {"SAT", "BANDS", "OFFSET"};
		for (int i = 0; i < 3; ++i) {
			const float x = rowX(W, 3, i, 19.f);
			knob(gradientWidgets, Vec(x, 86), labels[i], Colorizer::SAT_PARAM + i, R_KNOB);
			label(gradientWidgets, Vec(x, 102), labels[i], R_JACK);
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x, 102)), module, Colorizer::SAT_INPUT + i));
		}
		const float left = rowX(W, 3, 0, 19.f), right = rowX(W, 3, 2, 19.f);
		knob(layerWidgets, Vec(left, 86), "CONTRAST", Colorizer::LAYER_CONTRAST_PARAM, R_KNOB);
		knob(layerWidgets, Vec(right, 86), "BRIGHT", Colorizer::LAYER_BRIGHTNESS_PARAM, R_KNOB);
		label(layerWidgets, Vec(left, 102), "CONTRAST", R_JACK);
		label(layerWidgets, Vec(W * 0.5f, 102), "BANDS", R_JACK);
		label(layerWidgets, Vec(right, 102), "BRIGHT", R_JACK);
		auto* modeLabel = createPanelText(Vec(W * 0.5f, 86), "4 SOURCE", LABEL_MM);
		addChild(modeLabel);
		layerWidgets.push_back(modeLabel);
		for (auto* widget : layerWidgets) widget->hide();
		addJackLabel(this, Vec(rowX(W, 3, 0, 19.f), 116), "BUS IN");
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(rowX(W, 3, 0, 19.f), 116)), module, Colorizer::VIDEO_BUS_INPUT));
		addJackLabel(this, Vec(W * 0.5f, 116), "SIG");
		addChild(createLightCentered<MediumLight<GreenLight>>(mm2px(Vec(W * 0.5f, 116)), module, Colorizer::SIGNAL_LIGHT));
		addPlatedOutput<PJ301MPort>(this, Vec(rowX(W, 3, 2, 19.f), 116), "BUS", module, Colorizer::VIDEO_BUS_OUTPUT);
	}
	void appendContextMenu(ui::Menu* menu) override {
		auto* colorizer = static_cast<Colorizer*>(module);
		if (!colorizer) return;
		menu->addChild(new MenuSeparator);
		auto* mode = colorizer->getParamQuantity(Colorizer::LAYERED_PARAM);
		menu->addChild(createBoolMenuItem("Four-source mode", "", [mode] { return mode->getValue() > 0.5f; },
			[mode](bool enabled) { mode->setValue(enabled ? 1.f : 0.f); }));
		menu->addChild(createSubmenuItem("Four-source controls", "", [colorizer](ui::Menu* controls) {
			auto addSlider = [colorizer](ui::Menu* target, int id) {
				auto* slider = new ui::Slider;
				slider->quantity = colorizer->getParamQuantity(id);
				slider->box.size.x = 230.f;
				target->addChild(slider);
			};
			addSlider(controls, Colorizer::LAYER_CONTRAST_PARAM);
			addSlider(controls, Colorizer::LAYER_BRIGHTNESS_PARAM);
			for (int i = 0; i < 4; ++i) {
				controls->addChild(createSubmenuItem("Source " + std::to_string(i + 1), "", [=](ui::Menu* source) {
					for (int c = 0; c < ColorizerLayerParams::Controls; ++c) {
						addSlider(source, Colorizer::layerParam(i, c));
					}
				}));
			}
		}));
	}

};

Model* modelColorizer = createModel<Colorizer, ColorizerWidget>("Colorizer");
