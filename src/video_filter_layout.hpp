#pragma once

constexpr float kVideoFilterPanelWidth = 71.12f;  // 14 HP

#define VIDEO_FILTER_LAYOUT(X) \
	X(JACK, 35.56f, 28.f, "BUS IN", VideoFilter::BUS_INPUT, 0) \
	X(KNOB, 12.5f, 48.f, "FINE", VideoFilter::FINE_PARAM, 0) \
	X(KNOB, 35.56f, 48.f, "BROAD", VideoFilter::BROAD_PARAM, 0) \
	X(KNOB, 58.62f, 48.f, "EDGE GAIN", VideoFilter::EDGE_GAIN_PARAM, 0) \
	X(JACK, 12.5f, 63.f, "CV", VideoFilter::FINE_CV, 0) \
	X(JACK, 35.56f, 63.f, "CV", VideoFilter::BROAD_CV, 0) \
	X(JACK, 58.62f, 63.f, "CV", VideoFilter::EDGE_GAIN_CV, 0) \
	X(SW3, 35.56f, 86.f, "DIRECTION|ACROSS|DOWN|BOTH", VideoFilter::DIRECTION_PARAM, 24.f) \
	X(OUT, 10.5f, 116.f, "LOW", VideoFilter::LOW_OUTPUT, 14.5f) \
	X(OUT, 27.2f, 116.f, "BAND", VideoFilter::BAND_OUTPUT, 14.5f) \
	X(OUT, 43.9f, 116.f, "HIGH", VideoFilter::HIGH_OUTPUT, 14.5f) \
	X(OUT, 60.6f, 116.f, "EDGE", VideoFilter::EDGE_OUTPUT, 14.5f)
