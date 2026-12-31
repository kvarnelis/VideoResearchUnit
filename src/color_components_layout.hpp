#pragma once

constexpr float kColorComponentsPanelWidth = 81.28f;  // 16 HP

#define COLOR_COMPONENTS_LAYOUT(X) \
	X(SW3, 22.f, 28.f, "SOURCE|PICTURE|RGB|LUMA", ColorComponents::SOURCE_PARAM, 27.f) \
	X(SW2, 56.f, 28.f, "CHROMA|AXES|SIGNED", ColorComponents::CHROMA_PARAM, 4.8f) \
	X(JACK, 40.64f, 44.f, "PICTURE", ColorComponents::PICTURE_INPUT, 0) \
	X(JACK, 14.f, 59.f, "RED", ColorComponents::RED_INPUT, 0) \
	X(JACK, 40.64f, 59.f, "GREEN", ColorComponents::GREEN_INPUT, 0) \
	X(JACK, 67.28f, 59.f, "BLUE", ColorComponents::BLUE_INPUT, 0) \
	X(JACK, 14.f, 74.f, "LUMA", ColorComponents::LUMA_INPUT, 0) \
	X(JACK, 40.64f, 74.f, "BLUE DIFF", ColorComponents::BLUE_DIFF_INPUT, 0) \
	X(JACK, 67.28f, 74.f, "RED DIFF", ColorComponents::RED_DIFF_INPUT, 0) \
	X(RULE, 4.f, 81.f, "", 0, 77.28f) \
	X(OUT, 14.f, 88.f, "RED", ColorComponents::RED_OUTPUT, 23.f) \
	X(OUT, 40.64f, 88.f, "GREEN", ColorComponents::GREEN_OUTPUT, 23.f) \
	X(OUT, 67.28f, 88.f, "BLUE", ColorComponents::BLUE_OUTPUT, 23.f) \
	X(OUT, 14.f, 103.f, "LUMA", ColorComponents::LUMA_OUTPUT, 23.f) \
	X(OUT, 40.64f, 103.f, "BLUE DIFF", ColorComponents::BLUE_DIFF_OUTPUT, 23.f) \
	X(OUT, 67.28f, 103.f, "RED DIFF", ColorComponents::RED_DIFF_OUTPUT, 23.f) \
	X(OUT, 40.64f, 118.f, "BUS", ColorComponents::BUS_OUTPUT, 20.f)
