#pragma once

constexpr float kShapesPanelWidth = 71.12f;  // 14 HP

#define SHAPES_LAYOUT(X) \
	X(KNOB, 9.56f, 28.f, "SIDES", Shapes::SIDES_PARAM, 0) \
	X(KNOB, 22.56f, 28.f, "ROUND", Shapes::ROUND_PARAM, 0) \
	X(KNOB, 35.56f, 28.f, "POINT", Shapes::POINT_PARAM, 0) \
	X(KNOB, 48.56f, 28.f, "MELT", Shapes::MELT_PARAM, 0) \
	X(KNOB, 61.56f, 28.f, "SPREAD", Shapes::SPREAD_PARAM, 0) \
	X(JACK, 9.56f, 42.f, "CV", Shapes::SIDES_INPUT, 0) \
	X(JACK, 22.56f, 42.f, "CV", Shapes::ROUND_INPUT, 0) \
	X(JACK, 35.56f, 42.f, "CV", Shapes::POINT_INPUT, 0) \
	X(JACK, 48.56f, 42.f, "CV", Shapes::MELT_INPUT, 0) \
	X(JACK, 61.56f, 42.f, "CV", Shapes::SPREAD_INPUT, 0) \
	X(RULE, 4.f, 49.f, "", 0, 67.12f) \
	X(KNOB, 9.56f, 61.f, "SIZE", Shapes::SIZE_PARAM, 0) \
	X(KNOB, 22.56f, 61.f, "X", Shapes::X_PARAM, 0) \
	X(KNOB, 35.56f, 61.f, "Y", Shapes::Y_PARAM, 0) \
	X(KNOB, 48.56f, 61.f, "ASPECT", Shapes::ASPECT_PARAM, 0) \
	X(KNOB, 61.56f, 61.f, "TURN", Shapes::TURN_PARAM, 0) \
	X(JACK, 9.56f, 75.f, "CV", Shapes::SIZE_INPUT, 0) \
	X(JACK, 22.56f, 75.f, "CV", Shapes::X_INPUT, 0) \
	X(JACK, 35.56f, 75.f, "CV", Shapes::Y_INPUT, 0) \
	X(JACK, 48.56f, 75.f, "CV", Shapes::ASPECT_INPUT, 0) \
	X(JACK, 61.56f, 75.f, "CV", Shapes::TURN_INPUT, 0) \
	X(RULE, 4.f, 82.f, "", 0, 67.12f) \
	X(SNAP, 9.56f, 95.f, "REPEAT", Shapes::REPEAT_PARAM, 0) \
	X(SNAP, 22.56f, 95.f, "COPIES", Shapes::COPIES_PARAM, 0) \
	X(KNOB, 35.56f, 95.f, "RING", Shapes::RING_PARAM, 0) \
	X(SW2, 48.56f, 95.f, "MATTE|WHITE|GREY", Shapes::MATTE_PARAM, 4.8f) \
	X(JACK, 35.56f, 118.f, "X IN", Shapes::COORD_X_INPUT, 0) \
	X(JACK, 48.56f, 118.f, "Y IN", Shapes::COORD_Y_INPUT, 0) \
	X(OUT, 61.56f, 118.f, "BUS", Shapes::VIDEO_BUS_OUTPUT, 13.f)

// OFF is the widest value of either live count readout.
#define SHAPES_READOUTS(X) \
	X(TEXT, 9.56f, 103.4f, "OFF", Shapes::REPEAT_PARAM, 3.8f) \
	X(TEXT, 22.56f, 103.4f, "OFF", Shapes::COPIES_PARAM, 3.8f)
