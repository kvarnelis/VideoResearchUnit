#pragma once

#include "panel_style.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace rasterlab_panel {

// Rack's CKSSThree points down at 0, horizontally at 1 and up at 2.
// Keep the words in parameter order, just like configSwitch(). The lever
// retains Rack's native interactions. Each word is also a direct target.
struct ThreeWayLabels : widget::OpaqueWidget {
	CKSSThree* lever = nullptr;
	std::array<std::string, 3> words;

	void onButton(const ButtonEvent& e) override {
		auto* q = lever->getParamQuantity();
		if (!q) return;  // Module browser
		OpaqueWidget::onButton(e);
		if (e.action != GLFW_PRESS) return;
		if (e.button == GLFW_MOUSE_BUTTON_RIGHT) {
			e.consume(this);
			lever->createContextMenu();
			return;
		}
		if (e.button != GLFW_MOUSE_BUTTON_LEFT) return;
		const int value = 2 - std::clamp(int(e.pos.y * 3.f / box.size.y), 0, 2);
		const float before = q->getValue();
		if (before == value) return;
		q->setValue(value);
		auto* change = new history::ParamChange;
		change->name = "set " + q->name;
		change->moduleId = lever->module->id;
		change->paramId = lever->paramId;
		change->oldValue = before;
		change->newValue = q->getValue();
		APP->history->push(change);
	}

	void draw(const DrawArgs& args) override {
		auto* q = lever->getParamQuantity();
		const int active = q ? int(std::round(q->getValue())) : -1;
		const float line = box.size.y / 3.f;
		auto* vg = args.vg;
		useLabelFont(vg);
		nvgFontSize(vg, mm2px(NOTE_MM));
		nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		for (int row = 0; row < 3; ++row) {
			const int value = 2 - row;
			nvgFillColor(vg, nvgRGB(27, 27, 27));
			if (active == value) {
				nvgBeginPath(vg);
				nvgRoundedRect(vg, 0.f, row * line, box.size.x, line, mm2px(0.55f));
				nvgFill(vg);
				nvgFillColor(vg, nvgRGB(250, 250, 248));
			}
			nvgText(vg, box.size.x * 0.5f, (row + 0.5f) * line, words[value].c_str(), nullptr);
		}
	}
};

// centreMm and widthMm describe the group including its clickable words.
inline void addThreeWaySwitch(ModuleWidget* w, Module* module, Vec centreMm, int id,
		const std::string& name, const std::array<std::string, 3>& words, float widthMm) {
	constexpr float leverWidthMm = 4.56f;
	constexpr float heightMm = 9.6f;
	constexpr float listStartMm = leverWidthMm + 0.6f;
	const float left = centreMm.x - widthMm / 2.f;
	addKnobLabel(w, centreMm, name, heightMm / 2.f);
	auto* lever = createParamCentered<CKSSThree>(mm2px(Vec(left + leverWidthMm / 2.f, centreMm.y)), module, id);
	w->addParam(lever);
	auto* labels = new ThreeWayLabels;
	labels->lever = lever;
	labels->words = words;
	labels->box.pos = mm2px(Vec(left + listStartMm, centreMm.y - heightMm / 2.f));
	labels->box.size = mm2px(Vec(widthMm - listStartMm, heightMm));
	w->addChild(labels);
}

}  // namespace rasterlab_panel
