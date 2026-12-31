#pragma once

constexpr float kTextureGeneratorPanelWidth = 81.28f;  // 16 HP

#define TEXTURE_GENERATOR_LAYOUT(X) \
	X(KNOB, 11.5f, 28.f, "WIDTH", TextureGenerator::WIDTH_PARAM, 0) \
	X(KNOB, 30.9f, 28.f, "HEIGHT", TextureGenerator::HEIGHT_PARAM, 0) \
	X(KNOB, 50.4f, 28.f, "RATE", TextureGenerator::RATE_PARAM, 0) \
	X(KNOB, 69.8f, 28.f, "SOFT", TextureGenerator::SOFT_PARAM, 0) \
	X(JACK, 11.5f, 42.f, "CV", TextureGenerator::WIDTH_CV, 0) \
	X(JACK, 30.9f, 42.f, "CV", TextureGenerator::HEIGHT_CV, 0) \
	X(JACK, 50.4f, 42.f, "CV", TextureGenerator::RATE_CV, 0) \
	X(JACK, 69.8f, 42.f, "CV", TextureGenerator::SOFT_CV, 0) \
	X(KNOB, 11.5f, 60.f, "DRIFT X", TextureGenerator::DRIFT_X_PARAM, 0) \
	X(KNOB, 30.9f, 60.f, "DRIFT Y", TextureGenerator::DRIFT_Y_PARAM, 0) \
	X(KNOB, 50.4f, 60.f, "COLOR", TextureGenerator::COLOR_PARAM, 0) \
	X(KNOB, 69.8f, 60.f, "CONTRAST", TextureGenerator::CONTRAST_PARAM, 0) \
	X(JACK, 11.5f, 74.f, "CV", TextureGenerator::DRIFT_X_CV, 0) \
	X(JACK, 30.9f, 74.f, "CV", TextureGenerator::DRIFT_Y_CV, 0) \
	X(JACK, 50.4f, 74.f, "CV", TextureGenerator::COLOR_CV, 0) \
	X(JACK, 69.8f, 74.f, "CV", TextureGenerator::CONTRAST_CV, 0) \
	X(KNOB, 11.5f, 93.f, "OFFSET", TextureGenerator::OFFSET_PARAM, 0) \
	X(JACK, 30.9f, 93.f, "CV", TextureGenerator::OFFSET_CV, 0) \
	X(SNAP, 50.4f, 93.f, "SEED", TextureGenerator::SEED_PARAM, 0) \
	X(JACK, 69.8f, 93.f, "RESET", TextureGenerator::RESET_INPUT, 0) \
	X(OUT, 14.f, 117.f, "BUS", TextureGenerator::BUS_OUTPUT, 20.f) \
	X(OUT, 40.64f, 117.f, "A", TextureGenerator::A_OUTPUT, 20.f) \
	X(OUT, 67.28f, 117.f, "B", TextureGenerator::B_OUTPUT, 20.f)
