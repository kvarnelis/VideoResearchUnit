#pragma once

constexpr float kArithmeticPanelWidth = 71.12f;  // 14 HP

#define VIDEO_ARITHMETIC_LAYOUT(X) \
	X(JACK, 13.f, 28.f, "A", VideoArithmetic::A_INPUT, 0) \
	X(JACK, 35.56f, 28.f, "B", VideoArithmetic::B_INPUT, 0) \
	X(JACK, 58.12f, 28.f, "GAIN IN", VideoArithmetic::GAIN_INPUT, 0) \
	X(MODE, 18.f, 48.f, "ADD", VideoArithmetic::MODE_PARAM, 0) \
	X(SW3, 51.f, 48.f, "RECTIFY|OFF|HALF|FULL", VideoArithmetic::RECTIFY_PARAM, 25.f) \
	X(JACK, 18.f, 64.f, "MODE CV", VideoArithmetic::MODE_CV, 0) \
	X(KNOB, 13.f, 82.f, "GAIN", VideoArithmetic::GAIN_PARAM, 0) \
	X(KNOB, 35.56f, 82.f, "OFFSET", VideoArithmetic::OFFSET_PARAM, 0) \
	X(KNOB, 58.12f, 82.f, "GAMMA", VideoArithmetic::GAMMA_PARAM, 0) \
	X(JACK, 13.f, 98.f, "CV", VideoArithmetic::GAIN_CV, 0) \
	X(JACK, 35.56f, 98.f, "CV", VideoArithmetic::OFFSET_CV, 0) \
	X(JACK, 58.12f, 98.f, "CV", VideoArithmetic::GAMMA_CV, 0) \
	X(OUT, 35.56f, 118.f, "OUT", VideoArithmetic::BUS_OUTPUT, 16.f)
