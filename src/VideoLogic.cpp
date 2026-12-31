#include "plugin.hpp"
#include "cv_param.hpp"
#include "panel_items.hpp"
#include "video_logic_layout.hpp"

struct VideoLogic : Module {
	enum ParamId { OP_PARAM, THRESHOLD_PARAM, CLOCK_PARAM, DIVIDE_PARAM, CARRY_PARAM,
		PALETTE_PARAM, HUE_PARAM, SATURATION_PARAM, CYCLE_PARAM, PARAMS_LEN };
	enum InputId { A_INPUT, B_INPUT, C_INPUT, RESET_INPUT, OP_CV, THRESHOLD_CV, DIVIDE_CV,
		PALETTE_CV, HUE_CV, SATURATION_CV, CYCLE_CV, INPUTS_LEN };
	enum OutputId { BUS_OUTPUT, BIT_2_OUTPUT, BIT_1_OUTPUT, BIT_0_OUTPUT, OUTPUTS_LEN };

	struct LiveMode : SwitchQuantity {
		float getDisplayValue() override {
			const auto& logic = *static_cast<VideoLogic*>(module);
			const auto& shown = paramId == OP_PARAM ? logic.shownOp : logic.shownPalette;
			return static_cast<float>(shown.load(std::memory_order_relaxed));
		}
		std::string getDisplayValueString() override { return labels[static_cast<size_t>(getDisplayValue())]; }
	};

	VideoBusOwner videoBus;
	VideoOutputTaps taps;
	std::atomic<int> shownOp{0};
	std::atomic<int> shownPalette{1};
	std::array<std::atomic<uint32_t>, 8> custom{};
	vclock::Clock clock;
	int64_t lastField = -1;
	uint32_t field = 0;
	uint32_t clear = 0;
	uint32_t clearField = 0;
	uint8_t freeCode = 0;
	uint8_t freePhase = 0;
	LogicOp lastOp = LogicOp::Quant;
	LogicClock lastClock = LogicClock::Pixel;
	bool lastCarry = false;
	bool loadingPreset = false;
	dsp::SchmittTrigger reset;

	VideoLogic() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, 0);
		configSwitch<LiveMode>(OP_PARAM, 0.f, 8.f, 0.f, "Operation",
			{"QUANT", "BITS", "AND", "OR", "XOR", "NOT", "A > B", "COUNT", "SHIFT"});
		configParam(THRESHOLD_PARAM, 0.f, 1.f, 0.5f, "Threshold", "%", 0.f, 100.f);
		configSwitch(CLOCK_PARAM, 0.f, 2.f, 0.f, "Clock", {"Pixel", "Line", "Frame"})->description =
			"Count and Shift use a 320 × 240 grid. Each render size samples its own input picture, so wired patterns can differ by size.";
		configParam(DIVIDE_PARAM, 1.f, 64.f, 8.f, "Divide")->snapEnabled = true;
		configSwitch(CARRY_PARAM, 0.f, 1.f, 0.f, "Carry", {"Off", "On"})->description =
			"Keep the register between scans. Frame clock always keeps its state.";
		configSwitch<LiveMode>(PALETTE_PARAM, 0.f, 3.f, 1.f, "Palette", {"GREY", "RGB", "SPECTRUM", "CUSTOM"});
		configParam(HUE_PARAM, 0.f, 1.f, 0.f, "Hue", "°", 0.f, 360.f);
		configParam(SATURATION_PARAM, 0.f, 1.f, 1.f, "Saturation", "%", 0.f, 100.f);
		configParam(CYCLE_PARAM, 0.f, 7.f, 0.f, "Cycle")->snapEnabled = true;
		configInput(A_INPUT, "A picture")->description = "Open: Count runs freely and Shift generates its own pattern.";
		configInput(B_INPUT, "B picture")->description = "In Count and Shift, high clears the register.";
		configInput(C_INPUT, "C picture")->description = "Low bit in Bits mode.";
		configInput(RESET_INPUT, "Reset")->description = "A rising trigger clears Count and Shift.";
		configInput(OP_CV, "Operation CV (1 V moves one setting)");
		configInput(THRESHOLD_CV, "Threshold CV (10 V adds 100%)");
		configInput(DIVIDE_CV, "Divide CV (10 V adds 63)");
		configInput(PALETTE_CV, "Palette CV (1 V moves one setting)");
		configInput(HUE_CV, "Hue CV (10 V turns once)");
		configInput(SATURATION_CV, "Saturation CV (10 V adds 100%)");
		configInput(CYCLE_CV, "Cycle CV (1 V moves one entry)");
		configOutput(BUS_OUTPUT, "Palette picture");
		configOutput(BIT_2_OUTPUT, "Bit 2")->description = "High bit before palette and cycle.";
		configOutput(BIT_1_OUTPUT, "Bit 1")->description = "Middle bit before palette and cycle.";
		configOutput(BIT_0_OUTPUT, "Bit 0")->description = "Low bit before palette and cycle.";
		restorePalette();
	}

	void restorePalette() {
		for (size_t i = 0; i < custom.size(); ++i)
			custom[i].store(video_logic::defaultPalette[i], std::memory_order_relaxed);
	}

	static float finiteVoltage(float v) {
		uint32_t bits;
		std::memcpy(&bits, &v, sizeof(v));
		return (bits & 0x7f800000u) == 0x7f800000u ? 0.f : v;
	}

	static int clampedSwitch(float v, int hi) {
		return std::clamp(static_cast<int>(std::lround(finiteVoltage(v))), 0, hi);
	}

	float cv(int input) {
		return inputs[input].isConnected() ? finiteVoltage(inputs[input].getVoltage()) : 0.f;
	}

	float control(int param, int input, float step, float lo, float hi) {
		return rasterlab_cv::modulated(finiteVoltage(params[param].getValue()), cv(input), 1.f, step, lo, hi);
	}

	void updateSelectors() {
		shownOp.store(clampedSwitch(control(OP_PARAM, OP_CV, 1.f, 0.f, 8.f), 8), std::memory_order_relaxed);
		shownPalette.store(clampedSwitch(control(PALETTE_PARAM, PALETTE_CV, 1.f, 0.f, 3.f), 3), std::memory_order_relaxed);
	}

	uint32_t updateField(const ProcessArgs& args, bool advance) {
		const float rate = finiteVoltage(args.sampleRate) > 0.f ? args.sampleRate : 48000.f;
		if (clock.sampleRate() != rate) {
			clock = vclock::Clock(rate, video_logic::gridHeight);
			lastField = clock.fieldOfFrame(args.frame);
		}
		const int64_t now = clock.fieldOfFrame(args.frame);
		uint32_t elapsed = 0;
		if (advance && lastField >= 0 && now > lastField) {
			elapsed = static_cast<uint32_t>(now - lastField);
			field += elapsed;
		}
		lastField = now;
		return elapsed;
	}

	void clearState(LogicOp op, LogicClock clk, bool car) {
		++clear;
		clearField = field;
		freeCode = video_logic::freeSeed(op, clk);
		freePhase = 0;
		lastOp = op;
		lastClock = clk;
		lastCarry = car;
	}

	void process(const ProcessArgs& args) override {
		if (videoBus.id() == 0 && args.frame % 256 == 0) videoBus.tryClaimIfMissing();
		const uint32_t elapsed = updateField(args, true);
		updateSelectors();
		VideoLogicParams p;
		p.op = static_cast<LogicOp>(shownOp.load(std::memory_order_relaxed));
		p.palette = static_cast<LogicPalette>(shownPalette.load(std::memory_order_relaxed));
		p.clock = static_cast<LogicClock>(clampedSwitch(params[CLOCK_PARAM].getValue(), 2));
		p.carry = p.clock != LogicClock::Frame && params[CARRY_PARAM].getValue() >= 0.5f;
		p.divide = std::clamp(static_cast<int>(std::lround(control(DIVIDE_PARAM, DIVIDE_CV, 6.3f, 1.f, 64.f))), 1, 64);
		const bool trigger = reset.process(cv(RESET_INPUT), 0.1f, 2.f);
		if (trigger || p.op != lastOp || p.clock != lastClock || p.carry != lastCarry) {
			clearState(p.op, p.clock, p.carry);
		}
		else if (elapsed) {
			video_logic::advanceFreeState(freeCode, freePhase, p.op, p.clock, p.carry, p.divide, elapsed);
		}
		p.fieldCounter = field;
		p.clearCounter = clear;
		p.clearField = clearField;
		p.freeCode = freeCode;
		p.freePhase = freePhase;
		p.threshold = control(THRESHOLD_PARAM, THRESHOLD_CV, 0.1f, 0.f, 1.f);
		p.hue = rasterlab_cv::modulatedWrapped(finiteVoltage(params[HUE_PARAM].getValue()), cv(HUE_CV), 1.f, 0.1f);
		p.saturation = control(SATURATION_PARAM, SATURATION_CV, 0.1f, 0.f, 1.f);
		const double cycle = std::round(static_cast<double>(finiteVoltage(params[CYCLE_PARAM].getValue())) + cv(CYCLE_CV));
		p.cycle = (static_cast<int>(std::fmod(cycle, 8.0)) + 8) % 8;
		for (int i = 0; i < 3; ++i)
			p.inputBus[i] = videoBusIdFromVoltage(cv(A_INPUT + i));
		for (size_t i = 0; i < custom.size(); ++i) {
			const uint32_t rgb = custom[i].load(std::memory_order_relaxed);
			for (int c = 0; c < 3; ++c) p.customRgb[i][c] = (rgb >> (16 - 8 * c)) & 255u;
		}
		for (int i = 0; i < OUTPUTS_LEN; ++i)
			if (outputs[i].isConnected()) p.wantedOutputs |= 1u << i;
		const int owner = videoBus.id();
		videoBusPublishVideoLogic(owner, p);
		outputs[BUS_OUTPUT].setVoltage(videoBus.voltage());
		for (int i = 1; i < OUTPUTS_LEN; ++i)
			outputs[i].setVoltage(taps.publish(i, owner, outputs[i].isConnected()));
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		restorePalette();
		updateSelectors();
		const auto op = static_cast<LogicOp>(shownOp.load(std::memory_order_relaxed));
		const auto clk = static_cast<LogicClock>(clampedSwitch(params[CLOCK_PARAM].getValue(), 2));
		const bool car = clk != LogicClock::Frame && params[CARRY_PARAM].getValue() >= 0.5f;
		clearState(op, clk, car);
		reset.reset();
	}

	void onBypass(const BypassEvent&) override {
		taps.clear();
		videoBusClear(videoBus.id());
	}

	void processBypass(const ProcessArgs& args) override {
		updateField(args, false);
		reset.process(cv(RESET_INPUT), 0.1f, 2.f);
		updateSelectors();
		outputs[BUS_OUTPUT].setVoltage(videoThruVoltage(inputs[A_INPUT].isConnected(), cv(A_INPUT)));
		for (int i = 1; i < OUTPUTS_LEN; ++i) outputs[i].setVoltage(0.f);
	}

	void fromJson(json_t* root) override {
		loadingPreset = !json_object_get(root, "id");
		Module::fromJson(root);
		loadingPreset = false;
		updateSelectors();
	}

	json_t* dataToJson() override {
		json_t* root = json_object();
		saveVideoBusId(root, videoBus);
		json_t* palette = json_array();
		for (auto& entry : custom) {
			const uint32_t rgb = entry.load(std::memory_order_relaxed);
			for (int c = 0; c < 3; ++c) json_array_append_new(palette, json_integer((rgb >> (16 - 8 * c)) & 255u));
		}
		json_object_set_new(root, "customPalette", palette);
		return root;
	}

	void dataFromJson(json_t* root) override {
		if (!loadingPreset) loadVideoBusId(root, videoBus, "outputBusVoltage", &taps);
		const bool hasBusKey = json_object_get(root, "busId") || json_object_get(root, "outputBusVoltage");
		if (!loadingPreset && hasBusKey) restorePalette();
		json_t* palette = json_object_get(root, "customPalette");
		if (json_is_array(palette) && json_array_size(palette) == 24) {
			for (size_t i = 0; i < custom.size(); ++i) {
				uint32_t rgb = 0;
				bool valid = true;
				for (int c = 0; c < 3; ++c) {
					json_t* value = json_array_get(palette, 3 * i + c);
					valid &= json_is_integer(value);
					if (valid)
						rgb = (rgb << 8) | static_cast<uint32_t>(std::clamp(json_integer_value(value), json_int_t{0}, json_int_t{255}));
				}
				if (valid) custom[i].store(rgb, std::memory_order_relaxed);
			}
		}
		updateSelectors();
		const auto op = static_cast<LogicOp>(shownOp.load(std::memory_order_relaxed));
		const auto clk = static_cast<LogicClock>(clampedSwitch(params[CLOCK_PARAM].getValue(), 2));
		const bool car = clk != LogicClock::Frame && params[CARRY_PARAM].getValue() >= 0.5f;
		clearState(op, clk, car);
		reset.reset();
	}
};

struct VideoLogicWidget : ModuleWidget {
	struct ChannelQuantity : Quantity {
		std::atomic<uint32_t>* color = nullptr;
		int shift = 0;
		std::string name;
		float getValue() override { return (color->load(std::memory_order_relaxed) >> shift) & 255u; }
		float getMaxValue() override { return 255.f; }
		float getDefaultValue() override { return initial; }
		int getDisplayPrecision() override { return 3; }
		std::string getLabel() override { return name; }
		void setValue(float value) override {
			const uint32_t byte = static_cast<uint32_t>(std::round(std::clamp(value, 0.f, 255.f)));
			const uint32_t old = color->load(std::memory_order_relaxed);
			color->store((old & ~(255u << shift)) | (byte << shift), std::memory_order_relaxed);
		}
		float initial = 0.f;
	};

	struct ChannelSlider : ui::Slider {
		ChannelQuantity channel;
		ChannelSlider(std::atomic<uint32_t>& color, size_t entry, int c) {
			channel.color = &color;
			channel.name = std::array<const char*, 3>{"Red", "Green", "Blue"}[c];
			channel.shift = 16 - 8 * c;
			channel.initial = (video_logic::defaultPalette[entry] >> channel.shift) & 255u;
			quantity = &channel;
			box.size.x = 180.f;
		}
	};

	VideoLogicWidget(VideoLogic* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/VideoLogic.svg")));
		rasterlab_panel::addPanelHeader(this, kVideoLogicPanelWidth, "37", "VIDEO LOGIC");
		PANEL_PLACE_ALL(VIDEO_LOGIC_LAYOUT)
	}

	void appendContextMenu(ui::Menu* menu) override {
		auto* logic = static_cast<VideoLogic*>(module);
		if (!logic) return;
		menu->addChild(createSubmenuItem("Custom palette", "", [logic](ui::Menu* colors) {
			for (size_t i = 0; i < logic->custom.size(); ++i) {
				char label[16];
				std::snprintf(label, sizeof(label), "%zu (%u%u%u)", i, unsigned((i >> 2) & 1),
					unsigned((i >> 1) & 1), unsigned(i & 1));
				char hex[8];
				std::snprintf(hex, sizeof(hex), "#%06X", unsigned(logic->custom[i].load(std::memory_order_relaxed)));
				colors->addChild(createSubmenuItem(label, hex, [logic, i](ui::Menu* entry) {
					for (int c = 0; c < 3; ++c) entry->addChild(new ChannelSlider(logic->custom[i], i, c));
					entry->addChild(createSubmenuItem("Swatches", "", [logic, i](ui::Menu* swatches) {
						constexpr std::array<const char*, 8> names{
							"Black", "Navy", "Teal", "Green", "Gold", "Red", "Magenta", "White"
						};
						for (size_t s = 0; s < names.size(); ++s) {
							swatches->addChild(createMenuItem(names[s], "", [logic, i, s] {
								logic->custom[i].store(video_logic::defaultPalette[s], std::memory_order_relaxed);
							}));
						}
					}));
				}));
			}
			colors->addChild(createMenuItem("Reset custom palette", "", [logic] { logic->restorePalette(); }));
			colors->addChild(createMenuItem("Randomise custom palette", "", [logic] {
				for (auto& entry : logic->custom)
					entry.store(random::u32() & 0xffffffu, std::memory_order_relaxed);
			}));
		}));
	}
};

Model* modelVideoLogic = createModel<VideoLogic, VideoLogicWidget>("VideoLogic");
