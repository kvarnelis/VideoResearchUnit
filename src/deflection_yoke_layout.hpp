#pragma once

// The right-hand section of VRU–01. The first 20 HP keep their existing
// controls, positions and patch points. MODE labels follow the selected value.
constexpr float kYokePanelWidth = 187.96f;  // 37 HP

#define YOKE_LAYOUT(X) \
	X(SW3, 108.8f, 26.4f, "H REF|FREE|FIELD|LINE", DeflectionYoke::H_REF_PARAM, 13.3f) \
	X(SW3, 122.8f, 26.4f, "V REF|FREE|FIELD|LINE", DeflectionYoke::V_REF_PARAM, 13.3f) \
	X(SW3, 136.8f, 26.4f, "S REF|FREE|FIELD|LINE", DeflectionYoke::S_REF_PARAM, 13.3f) \
	X(SW3, 150.8f, 26.4f, "Z REF|FREE|FIELD|LINE", DeflectionYoke::Z_REF_PARAM, 13.3f) \
	X(MODE, 165.f, 26.4f, "AUTO", DeflectionYoke::DETAIL_PARAM, 0) \
	X(STEP, 179.f, 26.4f, "SLOW", DeflectionYoke::SLOW_PARAM, 0) \
	X(MODE, 109.f, 41.8f, "x1", DeflectionYoke::H_RATIO_PARAM, 0) \
	X(MODE, 123.f, 41.8f, "x1", DeflectionYoke::V_RATIO_PARAM, 0) \
	X(MODE, 137.f, 41.8f, "x1", DeflectionYoke::S_RATIO_PARAM, 0) \
	X(MODE, 151.f, 41.8f, "x1", DeflectionYoke::Z_RATIO_PARAM, 0) \
	X(SMALL, 165.f, 41.8f, "X AMT", DeflectionYoke::X_MOD_PARAM, 0) \
	X(SMALL, 179.f, 41.8f, "Y AMT", DeflectionYoke::Y_MOD_PARAM, 0) \
	X(SMALL, 109.f, 57.2f, "DRIFT", DeflectionYoke::H_DRIFT_PARAM, 0) \
	X(SMALL, 123.f, 57.2f, "DRIFT", DeflectionYoke::V_DRIFT_PARAM, 0) \
	X(SMALL, 137.f, 57.2f, "DRIFT", DeflectionYoke::S_DRIFT_PARAM, 0) \
	X(SMALL, 151.f, 57.2f, "DRIFT", DeflectionYoke::Z_DRIFT_PARAM, 0) \
	X(JACK, 165.f, 57.2f, "X MOD", DeflectionYoke::X_MOD_INPUT, 0) \
	X(JACK, 179.f, 57.2f, "Y MOD", DeflectionYoke::Y_MOD_INPUT, 0) \
	X(SMALL, 109.f, 73.4f, "FILTER", DeflectionYoke::RESPONSE_PARAM, 0) \
	X(SMALL, 123.f, 73.4f, "RING", DeflectionYoke::RESONANCE_PARAM, 0) \
	X(SMALL, 137.f, 73.4f, "SAT", DeflectionYoke::SATURATION_PARAM, 0) \
	X(SMALL, 151.f, 73.4f, "CROSS", DeflectionYoke::COUPLING_PARAM, 0) \
	X(SMALL, 165.f, 73.4f, "HYST", DeflectionYoke::HYSTERESIS_PARAM, 0) \
	X(SMALL, 179.f, 73.4f, "ASYM", DeflectionYoke::ASYMMETRY_PARAM, 0) \
	X(JACK, 109.f, 88.3f, "FILTER", DeflectionYoke::RESPONSE_INPUT, 0) \
	X(JACK, 123.f, 88.3f, "RING", DeflectionYoke::RESONANCE_INPUT, 0) \
	X(JACK, 137.f, 88.3f, "SAT", DeflectionYoke::SATURATION_INPUT, 0) \
	X(JACK, 151.f, 88.3f, "CROSS", DeflectionYoke::COUPLING_INPUT, 0) \
	X(JACK, 165.f, 88.3f, "Z IN", DeflectionYoke::Z_INPUT, 0) \
	X(JACK, 179.f, 88.3f, "BLANK", DeflectionYoke::BLANK_INPUT, 0) \
	X(SMALL, 109.f, 104.4f, "RETURN", DeflectionYoke::RETRACE_PARAM, 0) \
	X(SMALL, 123.f, 104.4f, "COMP", DeflectionYoke::COMPENSATE_PARAM, 0) \
	X(SMALL, 137.f, 104.4f, "SPOT X", DeflectionYoke::SPOT_X_PARAM, 0) \
	X(SMALL, 151.f, 104.4f, "R POS", DeflectionYoke::R_SHIFT_PARAM, 0) \
	X(SMALL, 165.f, 104.4f, "G POS", DeflectionYoke::G_SHIFT_PARAM, 0) \
	X(SMALL, 179.f, 104.4f, "B POS", DeflectionYoke::B_SHIFT_PARAM, 0) \
	X(JACK, 109.f, 119.8f, "RETURN", DeflectionYoke::RETRACE_INPUT, 0) \
	X(JACK, 123.f, 119.8f, "COMP", DeflectionYoke::COMPENSATE_INPUT, 0) \
	X(MODE, 137.f, 119.8f, "FRAME", DeflectionYoke::TIMED_PARAM, 0) \
	X(SMALL, 151.f, 119.8f, "R TIME", DeflectionYoke::R_TIME_PARAM, 0) \
	X(SMALL, 165.f, 119.8f, "G TIME", DeflectionYoke::G_TIME_PARAM, 0) \
	X(SMALL, 179.f, 119.8f, "B TIME", DeflectionYoke::B_TIME_PARAM, 0) \
	X(RULE, 104.f, 63.f, "", 0, 185.f) \
	X(RULE, 104.f, 94.5f, "", 0, 185.f)
