#pragma once

constexpr float kVideoRouterPanelWidth = 81.28f;  // 16 HP

#define VIDEO_ROUTER_LAYOUT(X) \
	X(JACK, 11.5f, 28.f, "A", VideoRouter::A_INPUT, 0) \
	X(JACK, 30.9f, 28.f, "B", VideoRouter::B_INPUT, 0) \
	X(JACK, 50.4f, 28.f, "C", VideoRouter::C_INPUT, 0) \
	X(JACK, 69.8f, 28.f, "D", VideoRouter::D_INPUT, 0) \
	X(RULE, 4.f, 37.f, "", 0, 77.28f) \
	X(JACK, 11.5f, 49.f, "CONTROL 1", VideoRouter::CONTROL1_INPUT, 0) \
	X(SW2, 26.2f, 49.f, "MODE|STACK|SWITCH", VideoRouter::MODE1_PARAM, 4.f) \
	X(JACK, 50.4f, 49.f, "CONTROL 2", VideoRouter::CONTROL2_INPUT, 0) \
	X(SW2, 65.1f, 49.f, "MODE|STACK|SWITCH", VideoRouter::MODE2_PARAM, 4.f) \
	X(MODE, 8.5f, 69.f, "FROM A", VideoRouter::FROM1_PARAM, 4.8f) \
	X(KNOB, 21.2f, 69.f, "SOFT", VideoRouter::SOFT1_PARAM, 0) \
	X(KNOB, 33.9f, 69.f, "KEY", VideoRouter::KEY1_PARAM, 0) \
	X(MODE, 47.4f, 69.f, "FROM B", VideoRouter::FROM2_PARAM, 4.8f) \
	X(KNOB, 60.1f, 69.f, "SOFT", VideoRouter::SOFT2_PARAM, 0) \
	X(KNOB, 72.8f, 69.f, "KEY", VideoRouter::KEY2_PARAM, 0) \
	X(JACK, 8.5f, 84.f, "CV", VideoRouter::FROM1_CV, 0) \
	X(JACK, 21.2f, 84.f, "CV", VideoRouter::SOFT1_CV, 0) \
	X(JACK, 33.9f, 84.f, "CV", VideoRouter::KEY1_CV, 0) \
	X(JACK, 47.4f, 84.f, "CV", VideoRouter::FROM2_CV, 0) \
	X(JACK, 60.1f, 84.f, "CV", VideoRouter::SOFT2_CV, 0) \
	X(JACK, 72.8f, 84.f, "CV", VideoRouter::KEY2_CV, 0) \
	X(OUT, 21.2f, 116.f, "OUT 1", VideoRouter::OUT1_OUTPUT, 20.f) \
	X(OUT, 60.1f, 116.f, "OUT 2", VideoRouter::OUT2_OUTPUT, 20.f)
