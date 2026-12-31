#pragma once

constexpr float kCoordinatePanelWidth = 81.28f;  // 16 HP

#define COORDINATE_LAYOUT(X) \
	X(JACK, 16.f, 28.f, "X IN", CoordinateProcessor::X_INPUT, 0) \
	X(JACK, 65.28f, 28.f, "Y IN", CoordinateProcessor::Y_INPUT, 0) \
	X(SW2, 18.f, 44.f, "MIRROR X|ON|OFF", CoordinateProcessor::MIRROR_X_PARAM, 0) \
	X(SW2, 56.f, 44.f, "MIRROR Y|ON|OFF", CoordinateProcessor::MIRROR_Y_PARAM, 0) \
	X(KNOB, 16.f, 61.f, "SCALE X", CoordinateProcessor::SCALE_X_PARAM, 0) \
	X(KNOB, 40.64f, 61.f, "ROTATE", CoordinateProcessor::ROTATE_PARAM, 0) \
	X(KNOB, 65.28f, 61.f, "SCALE Y", CoordinateProcessor::SCALE_Y_PARAM, 0) \
	X(JACK, 16.f, 76.f, "CV", CoordinateProcessor::SCALE_X_CV, 0) \
	X(JACK, 40.64f, 76.f, "CV", CoordinateProcessor::ROTATE_CV, 0) \
	X(JACK, 65.28f, 76.f, "CV", CoordinateProcessor::SCALE_Y_CV, 0) \
	X(KNOB, 16.f, 91.f, "OFFSET X", CoordinateProcessor::OFFSET_X_PARAM, 0) \
	X(KNOB, 65.28f, 91.f, "OFFSET Y", CoordinateProcessor::OFFSET_Y_PARAM, 0) \
	X(JACK, 16.f, 106.f, "CV", CoordinateProcessor::OFFSET_X_CV, 0) \
	X(JACK, 65.28f, 106.f, "CV", CoordinateProcessor::OFFSET_Y_CV, 0) \
	X(OUT, 21.f, 118.f, "X OUT", CoordinateProcessor::X_OUTPUT, 20.f) \
	X(OUT, 60.28f, 118.f, "Y OUT", CoordinateProcessor::Y_OUTPUT, 20.f)
