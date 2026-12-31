#include "plugin.hpp"
#include "color_components_layout.hpp"
#include "panel_items.hpp"

struct ColorComponents : Module {
	enum ParamId { SOURCE_PARAM, CHROMA_PARAM, PARAMS_LEN };
	enum InputId { PICTURE_INPUT, RED_INPUT, GREEN_INPUT, BLUE_INPUT, LUMA_INPUT, BLUE_DIFF_INPUT, RED_DIFF_INPUT, INPUTS_LEN };
	enum OutputId { BUS_OUTPUT, RED_OUTPUT, GREEN_OUTPUT, BLUE_OUTPUT, LUMA_OUTPUT, BLUE_DIFF_OUTPUT, RED_DIFF_OUTPUT, OUTPUTS_LEN };

	VideoBusOwner videoBus;
	VideoOutputTaps taps;

	ColorComponents() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, 0);
		configSwitch(SOURCE_PARAM, 0.f, 2.f, 0.f, "Source", {"Picture", "RGB", "Luma"})->description =
			"Select a picture, separate red, green and blue inputs, or luma and two colour differences.";
		configSwitch(CHROMA_PARAM, 0.f, 1.f, 0.f, "Chroma", {"Signed", "Axes"})->description =
			"Signed uses zero for neutral colour and suits delay and arithmetic. Axes centres neutral at 0.5 for Coordinate Processor. An empty Frame Delay starts at zero, so use Signed with delay.";
		configInput(PICTURE_INPUT, "Picture");
		const char* components[] = {"Red", "Green", "Blue", "Luma", "Blue difference", "Red difference"};
		for (int i = 0; i < 6; ++i) {
			configInput(RED_INPUT + i, components[i])->description =
				i < 4 ? "Reads picture brightness. Open jack uses zero." : "Reads picture brightness. Open jack uses neutral colour.";
			configOutput(RED_OUTPUT + i, components[i])->description = "Signed mono signal.";
		}
		configOutput(BUS_OUTPUT, "Picture")->description = "Signed RGB. Display limits it to black through white.";
	}

	void process(const ProcessArgs& args) override {
		if (videoBus.id() == 0 && args.frame % 256 == 0) videoBus.tryClaimIfMissing();
		const int owner = videoBus.id();
		auto readBus = [&](int input) {
			return inputs[input].isConnected() ? videoBusIdFromVoltage(inputs[input].getVoltage()) : 0;
		};
		ColorComponentsParams p;
		for (int i = 0; i < OUTPUTS_LEN; ++i)
			if (outputs[i].isConnected()) p.wantedOutputs |= 1u << i;
		p.pictureBus = readBus(PICTURE_INPUT);
		for (int i = 0; i < 3; ++i) {
			p.rgbBus[i] = readBus(RED_INPUT + i);
			p.componentBus[i] = readBus(LUMA_INPUT + i);
		}
		p.source = static_cast<ComponentSource>(std::round(std::clamp(params[SOURCE_PARAM].getValue(), 0.f, 2.f)));
		p.chroma = params[CHROMA_PARAM].getValue() >= 0.5f ? ChromaFormat::Axes : ChromaFormat::Signed;
		videoBusPublishColorComponents(owner, p);
		outputs[BUS_OUTPUT].setVoltage(videoBus.voltage());
		for (int i = 1; i < OUTPUTS_LEN; ++i)
			outputs[i].setVoltage(taps.publish(i, owner, outputs[i].isConnected()));
	}

	void onBypass(const BypassEvent&) override {
		taps.clear();
		videoBusClear(videoBus.id());
	}
	void processBypass(const ProcessArgs&) override {
		outputs[BUS_OUTPUT].setVoltage(videoThruVoltage(inputs[PICTURE_INPUT].isConnected(), inputs[PICTURE_INPUT].getVoltage()));
		for (int i = 1; i < OUTPUTS_LEN; ++i) outputs[i].setVoltage(0.f);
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

struct ColorComponentsWidget : ModuleWidget {
	ColorComponentsWidget(ColorComponents* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/ColorComponents.svg")));
		rasterlab_panel::addPanelHeader(this, kColorComponentsPanelWidth, "31", "COLOR COMPONENTS");
		PANEL_PLACE_ALL(COLOR_COMPONENTS_LAYOUT)
	}
};

Model* modelColorComponents = createModel<ColorComponents, ColorComponentsWidget>("ColorComponents");
