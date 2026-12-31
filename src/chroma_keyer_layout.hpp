#pragma once

constexpr float kChromaKeyerPanelWidth = 81.28f;  // 16 HP

#define CHROMA_KEYER_LAYOUT(X) \
	X(JACK, 21.f, 28.f, "FRONT", ChromaKeyer::FRONT_INPUT, 0) \
	X(JACK, 60.28f, 28.f, "BACK", ChromaKeyer::BACK_INPUT, 0) \
	X(MODE, 14.f, 46.f, "GREEN", ChromaKeyer::KEY_PARAM, 4.8f) \
	X(KNOB, 40.64f, 46.f, "HUE", ChromaKeyer::HUE_PARAM, 0) \
	X(SW2, 63.f, 46.f, "INVERT|ON|OFF", ChromaKeyer::INVERT_PARAM, 4.8f) \
	X(JACK, 14.f, 61.f, "KEY CV", ChromaKeyer::KEY_CV, 0) \
	X(JACK, 40.64f, 61.f, "HUE CV", ChromaKeyer::HUE_CV, 0) \
	X(KNOB, 14.f, 81.f, "TOLERANCE", ChromaKeyer::TOLERANCE_PARAM, 0) \
	X(KNOB, 40.64f, 81.f, "SOFT", ChromaKeyer::SOFT_PARAM, 0) \
	X(KNOB, 67.28f, 81.f, "MIN SAT", ChromaKeyer::MIN_SAT_PARAM, 0) \
	X(JACK, 14.f, 97.f, "CV", ChromaKeyer::TOLERANCE_CV, 0) \
	X(JACK, 40.64f, 97.f, "CV", ChromaKeyer::SOFT_CV, 0) \
	X(JACK, 67.28f, 97.f, "CV", ChromaKeyer::MIN_SAT_CV, 0) \
	X(OUT, 21.f, 118.f, "BUS", ChromaKeyer::BUS_OUTPUT, 20.f) \
	X(OUT, 60.28f, 118.f, "MATTE", ChromaKeyer::MATTE_OUTPUT, 20.f)
