#pragma once
#include "plugin.hpp"
#include "panel_style.hpp"
#include "three_way_switch.hpp"

#include <algorithm>
#include <string>

// Places the items of a panel layout table (Video Probe's src/video_probe_layout.hpp, Raster's src/raster_layout.hpp).
// scripts/check-panel.py reads the same table to draw the panel to scale and to fail on any overlap, so the code and the
// check cannot disagree about where a control is. X(kind, x, y, "label", id, extra), mm from the panel's top left:
//   KNOB, SNAP, SMALL, TRIM   black knob, stepped black knob, small knob, trimmer; label above
//   MODE     small stepped knob with a live label. Click advances it (extra: optional label radius in mm)
//   STEP     small stepped knob with a fixed label
//   SW2      two-position switch: "NAME|UP|DOWN", the name above, the word for lever up and for lever down beside it (extra: optional label radius in mm; 0 uses R_SWITCH)
//   SW3      three-position switch: "NAME|0|1|2" in saved value order, extra is the full width including the words
//   BUTTON   momentary button, label above
//   JACK     input jack, label above
//   OUT      output jack on its dark plate, extra is the plate width; label in the plate
//   LIGHT    green light, label above
//   TEXT     text centred at x, y (extra is the size in mm); LEFT is the same with its left edge at x
//   RULE     hairline from x to extra at y
namespace panel_items {

// Plate label size: 3.4 mm at most, and no more than 26% of the plate's width, the same rule for every plate of a panel so the
// words match (scripts/check-panel.py uses the same rule and fails if a word is not inside its plate with 0.5 mm to spare).
inline float plateTextMm(float plateWidthMm) { return std::min(rasterlab_panel::PLATE_TEXT_MM, 0.26f * plateWidthMm); }

enum class Kind { KNOB, SNAP, SMALL, MODE, STEP, TRIM, SW2, SW3, BUTTON, JACK, OUT, LIGHT, TEXT, LEFT, RULE };

struct StepKnob : RoundSmallBlackKnob {
	StepKnob() { snap = true; forceLinear = true; }
};

// Short switches need an easy way to advance one step. As with PATTERN, do
// not count a mouse release twice if the drag already crossed a detent.
struct ModeKnob : StepKnob {
	float start = 0.f;
	void initParamQuantity() override {
		StepKnob::initParamQuantity();
		if (auto* q = getParamQuantity()) start = q->getValue();
	}
	void onDragStart(const DragStartEvent& e) override {
		if (auto* q = getParamQuantity()) start = q->getValue();
		StepKnob::onDragStart(e);
	}
	void onAction(const ActionEvent&) override {
		auto* q = getParamQuantity();
		if (!q || q->getValue() != start) return;
		q->setValue(start >= q->getMaxValue() ? q->getMinValue() : std::round(start) + 1.f);
		auto* change = new history::ParamChange;
		change->name = "advance " + q->name;
		change->moduleId = module->id;
		change->paramId = paramId;
		change->oldValue = start;
		change->newValue = q->getValue();
		APP->history->push(change);
	}
};

struct ModeLabel : rasterlab_panel::PanelText {
	ParamQuantity* quantity = nullptr;
	float shown = -1e10f;
	void step() override {
		if (quantity && quantity->getDisplayValue() != shown) {
			shown = quantity->getDisplayValue();
			text = quantity->getDisplayValueString();
		}
		PanelText::step();
	}
};

template <class TKnob>
inline void knob(ModuleWidget* w, Module* m, float x, float y, const char* label, int id, float radiusMm) {
	if (label[0]) rasterlab_panel::addKnobLabel(w, Vec(x, y), label, radiusMm);
	w->addParam(createParamCentered<TKnob>(mm2px(Vec(x, y)), m, id));
}

inline void place(ModuleWidget* w, Module* m, Kind kind, float x, float y, const char* label, int id, float extra) {
	using namespace rasterlab_panel;
	switch (kind) {
	case Kind::KNOB: knob<RoundBlackKnob>(w, m, x, y, label, id, R_KNOB); break;
	case Kind::SNAP: knob<RoundBlackSnapKnob>(w, m, x, y, label, id, R_KNOB); break;
	case Kind::SMALL: knob<RoundSmallBlackKnob>(w, m, x, y, label, id, R_SMALL); break;
	case Kind::STEP: knob<StepKnob>(w, m, x, y, label, id, R_SMALL); break;
	case Kind::MODE: {
		auto* display = new ModeLabel;
		display->text = label;
		display->quantity = m ? m->getParamQuantity(id) : nullptr;
		display->sizeMm = LABEL_MM;
		display->box.size = mm2px(Vec(20.f, LABEL_MM * 2.f));
		const float labelRadius = extra > 0.f ? extra : R_SMALL;
		display->box.pos = mm2px(Vec(x, y - labelRadius - 1.4f - 0.561f * LABEL_MM / 2.f)) - display->box.size * 0.5f;
		w->addChild(display);
		auto* control = createParamCentered<ModeKnob>(mm2px(Vec(x, y)), m, id);
		if (display->quantity)
			control->speed = std::clamp(30.f / std::max(1.f, display->quantity->getMaxValue() - display->quantity->getMinValue()), 1.f, 10.f);
		w->addParam(control);
		break;
	}
	case Kind::TRIM: knob<Trimpot>(w, m, x, y, label, id, R_TRIM); break;
	case Kind::SW2: {
		const std::string text = label;
		const size_t a = text.find('|'), b = text.find('|', a + 1);
		addToggleLabels(w, Vec(x, y), text.substr(0, a), text.substr(a + 1, b - a - 1), text.substr(b + 1), 1, extra > 0.f ? extra : R_SWITCH);
		w->addParam(createParamCentered<CKSS>(mm2px(Vec(x, y)), m, id));
		break;
	}
	case Kind::SW3: {
		const std::string text = label;
		const auto a = text.find('|'), b = text.find('|', a + 1), c = text.find('|', b + 1);
		addThreeWaySwitch(w, m, Vec(x, y), id, text.substr(0, a),
			{text.substr(a + 1, b - a - 1), text.substr(b + 1, c - b - 1), text.substr(c + 1)}, extra);
		break;
	}
	case Kind::BUTTON:
		if (label[0]) addKnobLabel(w, Vec(x, y), label, R_BUTTON);
		w->addParam(createParamCentered<LEDButton>(mm2px(Vec(x, y)), m, id));
		break;
	case Kind::JACK:
		if (label[0]) addJackLabel(w, Vec(x, y), label);
		w->addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x, y)), m, id));
		break;
	case Kind::OUT: {
		w->addChild(createOutputPlate(Vec(x, y), label, plateTextMm(extra), extra));
		w->addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(x, y)), m, id));
		break;
	}
	case Kind::LIGHT:
		addJackLabel(w, Vec(x, y), label);
		w->addChild(createLightCentered<MediumLight<GreenLight>>(mm2px(Vec(x, y)), m, id));
		break;
	case Kind::TEXT: w->addChild(createPanelText(Vec(x, y), label, extra)); break;
	case Kind::LEFT: w->addChild(createPanelTextAt(Vec(x, y), label, extra, NVG_ALIGN_LEFT)); break;
	case Kind::RULE: w->addChild(createPanelRule(x, extra, y)); break;
	}
}

}  // namespace panel_items

// Use inside a ModuleWidget constructor that has a `module` pointer: PANEL_PLACE_ALL(MY_LAYOUT)
#define PANEL_PLACE_ITEM(kind, x, y, label, id, extra) panel_items::place(this, module, panel_items::Kind::kind, x, y, label, id, extra);
#define PANEL_PLACE_ALL(LAYOUT) LAYOUT(PANEL_PLACE_ITEM)
