#include "plugin.hpp"
#include "shapes_gpu.hpp"
#include "panel_items.hpp"
#include "shapes_layout.hpp"
#include "shapes_math.hpp"
#include "video_bus.hpp"

#include <cmath>

// SIZE is shown as the inscribed radius of the base polygon, in percent of the cell height.
struct ShapesSizeQuantity : ParamQuantity {
	float getDisplayValue() override { return 50.f * shapes_math::sizeFromKnob(getValue()); }
	void setDisplayValue(float value) override { setValue(shapes_math::knobFromSize(value / 50.f)); }
};

// SPREAD is stored as a knob position and shown as the half-width of the grey ramp, in percent of the picture height.
struct ShapesSpreadQuantity : ParamQuantity {
	float getDisplayValue() override { return 50.f * shapes_math::spreadFromKnob(getValue()); }
	void setDisplayValue(float value) override { setValue(shapes_math::knobFromSpread(value / 50.f)); }
};

// ASPECT is shown as the relative horizontal-to-vertical scale, 1/4 to 4.
struct ShapesAspectQuantity : ParamQuantity {
	float getDisplayValue() override { return shapes_math::aspectFromKnob(getValue()); }
	void setDisplayValue(float value) override { setValue(shapes_math::knobFromAspect(value)); }
};

// Shapes draws one closed shape on its own video bus: a grey picture whose brightness is the distance from the
// shape's edge at the raster positions or the supplied X and Y coordinates.
struct Shapes : Module {
	enum ParamId { SIDES_PARAM, ROUND_PARAM, POINT_PARAM, SIZE_PARAM, X_PARAM, Y_PARAM, ASPECT_PARAM, TURN_PARAM,
		REPEAT_PARAM, COPIES_PARAM, RING_PARAM, MELT_PARAM, SPREAD_PARAM, MATTE_PARAM, PARAMS_LEN };
	enum InputId { SIDES_INPUT, ROUND_INPUT, POINT_INPUT, SIZE_INPUT, X_INPUT, Y_INPUT, ASPECT_INPUT, TURN_INPUT,
		MELT_INPUT, SPREAD_INPUT, COORD_X_INPUT, COORD_Y_INPUT, INPUTS_LEN };
	enum OutputId { VIDEO_BUS_OUTPUT, OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };
	VideoBusOwner videoBus;

	Shapes() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(SIDES_PARAM, 3.f, 12.f, 4.f, "Sides", " sides");
		configParam(ROUND_PARAM, 0.f, 1.f, 0.f, "Round (sharp corners to circle)", "%", 0.f, 100.f);
		configParam(POINT_PARAM, 0.f, 1.f, 0.f, "Point (polygon to star)", "%", 0.f, 100.f);
		configParam<ShapesSizeQuantity>(SIZE_PARAM, 0.f, 1.f, 0.45f, "Size (base polygon's inscribed radius)", "% of cell height")->description =
			"With REPEAT off, the cell is the whole picture.";
		configParam(X_PARAM, -0.5f, 0.5f, 0.f, "X (rightward, fraction of picture width)");
		configParam(Y_PARAM, -0.5f, 0.5f, 0.f, "Y (upward, fraction of picture height)");
		configParam<ShapesAspectQuantity>(ASPECT_PARAM, -1.f, 1.f, 0.f, "Aspect (horizontal to vertical stretch)", "x")->description =
			"Stretches each shape along its own axes before rotation, preserving its area.";
		configParam(TURN_PARAM, -0.5f, 0.5f, 0.f, "Turn", "°", 0.f, 360.f);
		configSwitch(REPEAT_PARAM, 1.f, 8.f, 1.f, "Repeat (tiles per picture height)", {"Off", "2", "3", "4", "5", "6", "7", "8"});
		configSwitch(COPIES_PARAM, 1.f, 8.f, 1.f, "Copies (in a ring)", {"Off", "2", "3", "4", "5", "6", "7", "8"});
		configParam(RING_PARAM, 0.f, 1.f, 0.4f, "Ring radius", "% of cell height", 0.f, 100.f * shapes_math::kRingMax * 0.5f)->description =
			"With REPEAT off, the cell is the whole picture. Used when COPIES is on.";
		configParam(MELT_PARAM, 0.f, 1.f, 0.f, "Melt (neighbours fuse)", "%", 0.f, 100.f);
		configParam<ShapesSpreadQuantity>(SPREAD_PARAM, 0.f, 1.f, 0.55f, "Spread (grey ramp half-width)", "% of picture height");
		configSwitch(MATTE_PARAM, 0.f, 1.f, 0.f, "Matte", {"Off (grey picture)", "On (white on black)"});
		configInput(SIDES_INPUT, "Sides CV (10 V sweeps 3 to 12)");
		configInput(ROUND_INPUT, "Round CV (10 V is the whole range)");
		configInput(POINT_INPUT, "Point CV (10 V is the whole range)");
		configInput(SIZE_INPUT, "Size CV (10 V is the whole range)");
		configInput(X_INPUT, "X CV (10 V moves a picture width)");
		configInput(Y_INPUT, "Y CV (10 V moves a picture height)");
		configInput(ASPECT_INPUT, "Aspect CV (±5 V sweeps 1/4x to 4x from center)");
		configInput(TURN_INPUT, "Turn CV (10 V is one full turn)");
		configInput(MELT_INPUT, "Melt CV (10 V is the whole range)");
		configInput(SPREAD_INPUT, "Spread CV (10 V is the whole range)");
		configInput(COORD_X_INPUT, "X picture coordinate")->description = "Luma sets position from left to right. Open jack uses the raster X position.";
		configInput(COORD_Y_INPUT, "Y picture coordinate")->description = "Luma sets position from top to bottom. Open jack uses the raster Y position.";
		configOutput(VIDEO_BUS_OUTPUT, "Video bus token");
	}

	void process(const ProcessArgs& args) override {
		if (videoBus.id() == 0 && args.frame % 256 == 0) {
			videoBus.tryClaimIfMissing();
		}
		shapes_math::ShapesControls c;
		c.sides = params[SIDES_PARAM].getValue();
		c.round = params[ROUND_PARAM].getValue();
		c.point = params[POINT_PARAM].getValue();
		c.size = params[SIZE_PARAM].getValue();
		c.x = params[X_PARAM].getValue();
		c.y = params[Y_PARAM].getValue();
		c.aspect = params[ASPECT_PARAM].getValue();
		c.turn = params[TURN_PARAM].getValue();
		c.repeat = params[REPEAT_PARAM].getValue();
		c.copies = params[COPIES_PARAM].getValue();
		c.ring = params[RING_PARAM].getValue();
		c.melt = params[MELT_PARAM].getValue();
		c.spread = params[SPREAD_PARAM].getValue();
		c.matte = params[MATTE_PARAM].getValue();
		c.sidesCv = inputs[SIDES_INPUT].getVoltage();
		c.roundCv = inputs[ROUND_INPUT].getVoltage();
		c.pointCv = inputs[POINT_INPUT].getVoltage();
		c.sizeCv = inputs[SIZE_INPUT].getVoltage();
		c.xCv = inputs[X_INPUT].getVoltage();
		c.yCv = inputs[Y_INPUT].getVoltage();
		c.aspectCv = inputs[ASPECT_INPUT].getVoltage();
		c.turnCv = inputs[TURN_INPUT].getVoltage();
		c.meltCv = inputs[MELT_INPUT].getVoltage();
		c.spreadCv = inputs[SPREAD_INPUT].getVoltage();
		auto p = shapes_math::shapesParams(c);
		p.coordXBus = inputs[COORD_X_INPUT].isConnected() ? videoBusIdFromVoltage(inputs[COORD_X_INPUT].getVoltage()) : 0;
		p.coordYBus = inputs[COORD_Y_INPUT].isConnected() ? videoBusIdFromVoltage(inputs[COORD_Y_INPUT].getVoltage()) : 0;
		videoBusPublishShapes(videoBus.id(), p);
		outputs[VIDEO_BUS_OUTPUT].setVoltage(videoBus.voltage());
	}
	void onBypass(const BypassEvent&) override {
		videoBusClear(videoBus.id());
		outputs[VIDEO_BUS_OUTPUT].setVoltage(0.f);
	}
	void processBypass(const ProcessArgs&) override {
		videoBusClear(videoBus.id());
		outputs[VIDEO_BUS_OUTPUT].setVoltage(0.f);
	}
	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		saveVideoBusId(rootJ, videoBus);
		return rootJ;
	}
	void dataFromJson(json_t* rootJ) override { loadVideoBusId(rootJ, videoBus, "outputBusVoltage"); }
};

// The setting of a stepped knob, written under it so the panel needs no printed scale: OFF at 1, else the count.
struct ShapesReadout : TransparentWidget {
	Shapes* module = nullptr;
	int paramId = 0;

	std::string text() const {
		const float v = module ? module->params[paramId].getValue() : 1.f;
		const int i = static_cast<int>(std::round(v));
		return i <= 1 ? "OFF" : std::to_string(clamp(i, 2, 8));
	}
	void draw(const DrawArgs& args) override {
		rasterlab_panel::useLabelFont(args.vg);
		nvgFontSize(args.vg, mm2px(rasterlab_panel::LABEL_MM));
		nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		nvgFillColor(args.vg, nvgRGB(27, 27, 27));
		nvgText(args.vg, box.size.x * 0.5f, box.size.y * 0.5f, text().c_str(), nullptr);
	}
};

struct ShapesWidget : ModuleWidget {
	void step() override {
		ModuleWidget::step();
		shapes_gpu::uiStep();
	}

	void addReadout(Shapes* module, Vec centreMm, int paramId) {
		auto* r = new ShapesReadout;
		r->module = module;
		r->paramId = paramId;
		const Vec size = mm2px(Vec(12.f, 4.f));
		r->box.size = size;
		r->box.pos = mm2px(centreMm).minus(size.mult(0.5f));
		addChild(r);
	}

	ShapesWidget(Shapes* module) {
		using namespace rasterlab_panel;
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Shapes.svg")));
		addPanelHeader(this, kShapesPanelWidth, "21", "SHAPES");
		PANEL_PLACE_ALL(SHAPES_LAYOUT)
#define PLACE_SHAPES_READOUT(kind, x, y, label, id, extra) addReadout(module, Vec(x, y), id);
		SHAPES_READOUTS(PLACE_SHAPES_READOUT)
#undef PLACE_SHAPES_READOUT
	}
};

Model* modelShapes = createModel<Shapes, ShapesWidget>("Shapes");
