#pragma once

constexpr float kRampsPanelWidth = 71.12f;  // 14 HP
constexpr float kRampsPreview[4] = {8.56f, 18.f, 54.f, 28.f};

#define RAMPS_LAYOUT(X) \
	X(SNAP, 9.56f, 59.f, "AXIS A", Ramps::AXIS_A_PARAM, 0) \
	X(KNOB, 22.56f, 59.f, "FREQ", Ramps::FREQ_A_PARAM, 0) \
	X(KNOB, 35.56f, 59.f, "PHASE", Ramps::PHASE_A_PARAM, 0) \
	X(KNOB, 48.56f, 59.f, "WAVE", Ramps::WAVE_A_PARAM, 0) \
	X(SNAP, 61.56f, 59.f, "MIX", Ramps::MIX_PARAM, 0) \
	X(SNAP, 9.56f, 74.f, "AXIS B", Ramps::AXIS_B_PARAM, 0) \
	X(KNOB, 22.56f, 74.f, "FREQ", Ramps::FREQ_B_PARAM, 0) \
	X(KNOB, 35.56f, 74.f, "PHASE", Ramps::PHASE_B_PARAM, 0) \
	X(KNOB, 48.56f, 74.f, "WAVE", Ramps::WAVE_B_PARAM, 0) \
	X(JACK, 9.56f, 88.f, "MOD IN", Ramps::MOD_INPUT, 0) \
	X(JACK, 22.56f, 88.f, "FREQ A", Ramps::FREQ_A_INPUT, 0) \
	X(JACK, 35.56f, 88.f, "PHS A", Ramps::PHASE_A_INPUT, 0) \
	X(JACK, 48.56f, 88.f, "WAVE A", Ramps::WAVE_A_INPUT, 0) \
	X(JACK, 61.56f, 88.f, "X IN", Ramps::COORD_X_INPUT, 0) \
	X(SMALL, 9.56f, 102.f, "AMT", Ramps::MOD_AMOUNT_PARAM, 0) \
	X(JACK, 22.56f, 102.f, "FREQ B", Ramps::FREQ_B_INPUT, 0) \
	X(JACK, 35.56f, 102.f, "PHS B", Ramps::PHASE_B_INPUT, 0) \
	X(JACK, 48.56f, 102.f, "WAVE B", Ramps::WAVE_B_INPUT, 0) \
	X(JACK, 61.56f, 102.f, "Y IN", Ramps::COORD_Y_INPUT, 0) \
	X(OUT, 9.56f, 118.f, "BUS", Ramps::VIDEO_BUS_OUTPUT, 12.f) \
	X(OUT, 22.56f, 118.f, "A OUT", Ramps::A_OUTPUT, 12.f) \
	X(OUT, 35.56f, 118.f, "B OUT", Ramps::B_OUTPUT, 12.f) \
	X(OUT, 48.56f, 118.f, "SUM", Ramps::SUM_OUTPUT, 12.f) \
	X(OUT, 61.56f, 118.f, "DIFF", Ramps::DIFF_OUTPUT, 12.f)
