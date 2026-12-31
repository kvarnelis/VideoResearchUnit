#pragma once

// The left coil block and the right-hand extension on VRU–01 (37 HP).
// Keeping all four left-block rows in this table lets scripts/check-panel.py check every
// label and jack clearance across the coil columns, SPIN, RESET and ANGLE.
// MODE labels follow the selected value.
constexpr float kYokePanelWidth = 187.96f;  // 37 HP

#define YOKE_LAYOUT(X) \
	X(TEXT, 7.8f, 18.4f, "H COIL", 0, 3.8f) \
	X(TEXT, 20.0f, 18.4f, "V COIL", 0, 3.8f) \
	X(TEXT, 32.2f, 18.4f, "S COIL", 0, 3.8f) \
	X(TEXT, 44.4f, 18.4f, "ALL", 0, 3.8f) \
	X(KNOB, 7.8f, 30.0f, "AMT", DeflectionYoke::X_BEND_PARAM, 0) \
	X(JACK, 7.8f, 40.6f, "", DeflectionYoke::X_AMOUNT_INPUT, 0) \
	X(KNOB, 20.0f, 30.0f, "AMT", DeflectionYoke::Y_BEND_PARAM, 0) \
	X(JACK, 20.0f, 40.6f, "", DeflectionYoke::Y_AMOUNT_INPUT, 0) \
	X(KNOB, 32.2f, 30.0f, "AMT", DeflectionYoke::S_BEND_PARAM, 0) \
	X(JACK, 32.2f, 40.6f, "", DeflectionYoke::S_AMOUNT_INPUT, 0) \
	X(KNOB, 44.4f, 30.0f, "DEPTH", DeflectionYoke::DEPTH_PARAM, 0) \
	X(JACK, 44.4f, 40.6f, "", DeflectionYoke::DEPTH_INPUT, 0) \
	X(KNOB, 7.8f, 55.17f, "RATE", DeflectionYoke::RATE_PARAM, 0) \
	X(JACK, 7.8f, 69.0f, "V/OCT", DeflectionYoke::RATE_INPUT, 0) \
	X(KNOB, 20.0f, 55.17f, "RATE", DeflectionYoke::Y_RATE_PARAM, 0) \
	X(JACK, 20.0f, 69.0f, "V/OCT", DeflectionYoke::Y_RATE_INPUT, 0) \
	X(KNOB, 32.2f, 55.17f, "RATE", DeflectionYoke::S_RATE_PARAM, 0) \
	X(JACK, 32.2f, 69.0f, "V/OCT", DeflectionYoke::S_RATE_INPUT, 0) \
	X(KNOB, 44.4f, 55.17f, "FINE", DeflectionYoke::FINE_PARAM, 0) \
	X(JACK, 44.4f, 69.0f, "", DeflectionYoke::FINE_INPUT, 0) \
	X(STEP, 7.8f, 82.4f, "WAVE", DeflectionYoke::X_WAVE_PARAM, 0) \
	X(JACK, 7.8f, 95.1f, "IN", DeflectionYoke::X_BEND_INPUT, 0) \
	X(STEP, 20.0f, 82.4f, "WAVE", DeflectionYoke::Y_WAVE_PARAM, 0) \
	X(JACK, 20.0f, 95.1f, "IN", DeflectionYoke::Y_BEND_INPUT, 0) \
	X(STEP, 32.2f, 82.4f, "WAVE", DeflectionYoke::S_WAVE_PARAM, 0) \
	X(JACK, 32.2f, 95.1f, "IN", DeflectionYoke::S_BEND_INPUT, 0) \
	X(SMALL, 44.4f, 82.4f, "PHASE", DeflectionYoke::PHASE_PARAM, 0) \
	X(JACK, 44.4f, 95.1f, "", DeflectionYoke::PHASE_INPUT, 0) \
	X(RULE, 3.0f, 100.6f, "", 0, 12.6f) \
	X(SMALL, 7.8f, 109.7f, "SPIN", DeflectionYoke::SPIN_PARAM, 0) \
	X(JACK, 7.8f, 120.6f, "", DeflectionYoke::SPIN_INPUT, 0) \
	X(SMALL, 20.0f, 107.9f, "PHASE", DeflectionYoke::Y_PHASE_PARAM, 0) \
	X(JACK, 20.0f, 117.54f, "", DeflectionYoke::Y_PHASE_INPUT, 0) \
	X(SMALL, 32.2f, 107.9f, "PHASE", DeflectionYoke::S_PHASE_PARAM, 0) \
	X(JACK, 32.2f, 117.54f, "", DeflectionYoke::S_PHASE_INPUT, 0) \
	X(JACK, 44.4f, 108.0f, "RESET", DeflectionYoke::RESET_INPUT, 0) \
	X(JACK, 44.4f, 120.6f, "ANGLE", DeflectionYoke::ANGLE_INPUT, 0) \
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
