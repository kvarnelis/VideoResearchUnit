#pragma once

constexpr float kVideoLogicPanelWidth = 91.44f;

#define VIDEO_LOGIC_LAYOUT(X) \
	X(JACK, 12.5f, 27.f, "A", VideoLogic::A_INPUT, 0) \
	X(JACK, 34.6f, 27.f, "B", VideoLogic::B_INPUT, 0) \
	X(JACK, 56.8f, 27.f, "C", VideoLogic::C_INPUT, 0) \
	X(JACK, 78.9f, 27.f, "RESET", VideoLogic::RESET_INPUT, 0) \
	X(MODE, 12.5f, 46.f, "QUANT", VideoLogic::OP_PARAM, 0) \
	X(KNOB, 34.6f, 46.f, "THRESH", VideoLogic::THRESHOLD_PARAM, 0) \
	X(SNAP, 56.8f, 46.f, "DIVIDE", VideoLogic::DIVIDE_PARAM, 0) \
	X(SW3, 76.5f, 46.f, "CLOCK|PIXEL|LINE|FRAME", VideoLogic::CLOCK_PARAM, 23.f) \
	X(JACK, 12.5f, 63.f, "CV", VideoLogic::OP_CV, 0) \
	X(JACK, 34.6f, 63.f, "CV", VideoLogic::THRESHOLD_CV, 0) \
	X(JACK, 56.8f, 63.f, "CV", VideoLogic::DIVIDE_CV, 0) \
	X(SW2, 74.f, 63.f, "CARRY|ON|OFF", VideoLogic::CARRY_PARAM, 0) \
	X(RULE, 4.f, 72.f, "", 0, 87.44f) \
	X(MODE, 12.5f, 83.f, "RGB", VideoLogic::PALETTE_PARAM, 0) \
	X(KNOB, 34.6f, 83.f, "HUE", VideoLogic::HUE_PARAM, 0) \
	X(KNOB, 56.8f, 83.f, "SAT", VideoLogic::SATURATION_PARAM, 0) \
	X(SNAP, 78.9f, 83.f, "CYCLE", VideoLogic::CYCLE_PARAM, 0) \
	X(JACK, 12.5f, 98.f, "CV", VideoLogic::PALETTE_CV, 0) \
	X(JACK, 34.6f, 98.f, "CV", VideoLogic::HUE_CV, 0) \
	X(JACK, 56.8f, 98.f, "CV", VideoLogic::SATURATION_CV, 0) \
	X(JACK, 78.9f, 98.f, "CV", VideoLogic::CYCLE_CV, 0) \
	X(OUT, 12.5f, 117.f, "BUS", VideoLogic::BUS_OUTPUT, 18.f) \
	X(OUT, 34.6f, 117.f, "BIT 2", VideoLogic::BIT_2_OUTPUT, 18.f) \
	X(OUT, 56.8f, 117.f, "BIT 1", VideoLogic::BIT_1_OUTPUT, 18.f) \
	X(OUT, 78.9f, 117.f, "BIT 0", VideoLogic::BIT_0_OUTPUT, 18.f)
