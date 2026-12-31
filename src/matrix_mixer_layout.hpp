#pragma once

constexpr float kMatrixMixerPanelWidth = 91.44f;  // 18 HP

#define MATRIX_MIXER_LAYOUT(X) \
	X(JACK, 10.5f, 28.f, "A", MatrixMixer::A_INPUT, 0) \
	X(JACK, 27.5f, 28.f, "B", MatrixMixer::B_INPUT, 0) \
	X(JACK, 44.5f, 28.f, "C", MatrixMixer::C_INPUT, 0) \
	X(SMALL, 10.5f, 43.f, "A 1", MatrixMixer::A1_PARAM, 0) \
	X(SMALL, 27.5f, 43.f, "B 1", MatrixMixer::B1_PARAM, 0) \
	X(SMALL, 44.5f, 43.f, "C 1", MatrixMixer::C1_PARAM, 0) \
	X(SMALL, 61.5f, 43.f, "OFFSET 1", MatrixMixer::OFFSET1_PARAM, 0) \
	X(OUT, 81.f, 49.f, "OUT 1", MatrixMixer::OUT1_OUTPUT, 16.f) \
	X(JACK, 10.5f, 57.f, "CV", MatrixMixer::A1_CV, 0) \
	X(JACK, 27.5f, 57.f, "CV", MatrixMixer::B1_CV, 0) \
	X(JACK, 44.5f, 57.f, "CV", MatrixMixer::C1_CV, 0) \
	X(JACK, 61.5f, 57.f, "CV", MatrixMixer::OFFSET1_CV, 0) \
	X(RULE, 4.f, 64.f, "", 0, 87.44f) \
	X(SMALL, 10.5f, 73.f, "A 2", MatrixMixer::A2_PARAM, 0) \
	X(SMALL, 27.5f, 73.f, "B 2", MatrixMixer::B2_PARAM, 0) \
	X(SMALL, 44.5f, 73.f, "C 2", MatrixMixer::C2_PARAM, 0) \
	X(SMALL, 61.5f, 73.f, "OFFSET 2", MatrixMixer::OFFSET2_PARAM, 0) \
	X(OUT, 81.f, 79.f, "OUT 2", MatrixMixer::OUT2_OUTPUT, 16.f) \
	X(JACK, 10.5f, 87.f, "CV", MatrixMixer::A2_CV, 0) \
	X(JACK, 27.5f, 87.f, "CV", MatrixMixer::B2_CV, 0) \
	X(JACK, 44.5f, 87.f, "CV", MatrixMixer::C2_CV, 0) \
	X(JACK, 61.5f, 87.f, "CV", MatrixMixer::OFFSET2_CV, 0) \
	X(RULE, 4.f, 94.f, "", 0, 87.44f) \
	X(SMALL, 10.5f, 103.f, "A 3", MatrixMixer::A3_PARAM, 0) \
	X(SMALL, 27.5f, 103.f, "B 3", MatrixMixer::B3_PARAM, 0) \
	X(SMALL, 44.5f, 103.f, "C 3", MatrixMixer::C3_PARAM, 0) \
	X(SMALL, 61.5f, 103.f, "OFFSET 3", MatrixMixer::OFFSET3_PARAM, 0) \
	X(OUT, 81.f, 109.f, "OUT 3", MatrixMixer::OUT3_OUTPUT, 16.f) \
	X(JACK, 10.5f, 117.f, "CV", MatrixMixer::A3_CV, 0) \
	X(JACK, 27.5f, 117.f, "CV", MatrixMixer::B3_CV, 0) \
	X(JACK, 44.5f, 117.f, "CV", MatrixMixer::C3_CV, 0) \
	X(JACK, 61.5f, 117.f, "CV", MatrixMixer::OFFSET3_CV, 0)
