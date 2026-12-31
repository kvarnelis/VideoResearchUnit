#pragma once

constexpr float kBandSeparatorPanelWidth = 71.12f;  // 14 HP

#define BAND_SEPARATOR_LAYOUT(X) \
	X(JACK, 35.56f, 29.f, "BUS IN", BandSeparator::BUS_INPUT, 0) \
	X(KNOB, 12.5f, 49.f, "LOW", BandSeparator::LOW_PARAM, 0) \
	X(KNOB, 35.56f, 49.f, "HIGH", BandSeparator::HIGH_PARAM, 0) \
	X(KNOB, 58.62f, 49.f, "SOFT", BandSeparator::SOFT_PARAM, 0) \
	X(JACK, 12.5f, 65.f, "CV", BandSeparator::LOW_CV, 0) \
	X(JACK, 35.56f, 65.f, "CV", BandSeparator::HIGH_CV, 0) \
	X(JACK, 58.62f, 65.f, "CV", BandSeparator::SOFT_CV, 0) \
	X(SW2, 29.f, 86.f, "OUTPUT|MASK|PICTURE", BandSeparator::OUTPUT_PARAM, 0) \
	X(RULE, 4.f, 101.f, "", 0, 67.12f) \
	X(OUT, 12.5f, 116.f, "DARK", BandSeparator::DARK_OUTPUT, 20.f) \
	X(OUT, 35.56f, 116.f, "MIDDLE", BandSeparator::MIDDLE_OUTPUT, 20.f) \
	X(OUT, 58.62f, 116.f, "LIGHT", BandSeparator::LIGHT_OUTPUT, 20.f)
