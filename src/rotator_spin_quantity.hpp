#pragma once

#include "plugin.hpp"
#include "rotator_math.hpp"

struct RotatorSpinQuantity : ParamQuantity {
	float getDisplayValue() override { return static_cast<float>(rotatorSpinRate(getValue())); }
	void setDisplayValue(float value) override {
		const float v = std::sqrt(std::fabs(value) * 0.5f);
		setValue(value < 0.f ? -v : v);
	}
};
