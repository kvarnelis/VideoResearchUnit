#pragma once

constexpr float kWaveformSamplerPanelWidth = 91.44f;  // 18 HP

#define WAVEFORM_SAMPLER_LAYOUT(X) \
	X(JACK, 10.5f, 27.f, "IN", WaveformSampler::SIGNAL_INPUT, 0) \
	X(JACK, 28.1f, 27.f, "TRIG", WaveformSampler::TRIG_INPUT, 0) \
	X(JACK, 45.72f, 27.f, "HOLD", WaveformSampler::HOLD_INPUT, 0) \
	X(JACK, 63.3f, 27.f, "X IN", WaveformSampler::X_INPUT, 0) \
	X(JACK, 80.9f, 27.f, "Y IN", WaveformSampler::Y_INPUT, 0) \
	X(KNOB, 12.5f, 46.f, "LENGTH", WaveformSampler::LENGTH_PARAM, 0) \
	X(SW3, 34.6f, 46.f, "CAPTURE|FREE|TRIG|HOLD", WaveformSampler::CAPTURE_PARAM, 22.f) \
	X(MODE, 56.8f, 46.f, "ACROSS", WaveformSampler::AXIS_PARAM, 0) \
	X(SW3, 76.5f, 46.f, "EDGE|WRAP|CLAMP|MIRROR", WaveformSampler::EDGE_PARAM, 25.f) \
	X(JACK, 12.5f, 63.f, "CV", WaveformSampler::LENGTH_CV, 0) \
	X(SW2, 30.f, 63.f, "INTERP|STEP|SMOOTH", WaveformSampler::INTERP_PARAM, 0) \
	X(JACK, 56.8f, 63.f, "CV", WaveformSampler::AXIS_CV, 0) \
	X(SW3, 76.5f, 63.f, "CONTOUR|FILL|LINE|SIGNED", WaveformSampler::CONTOUR_PARAM, 25.f) \
	X(RULE, 4.f, 72.f, "", 0, 87.44f) \
	X(KNOB, 12.5f, 83.f, "SCALE", WaveformSampler::SCALE_PARAM, 0) \
	X(KNOB, 34.6f, 83.f, "PHASE", WaveformSampler::PHASE_PARAM, 0) \
	X(KNOB, 56.8f, 83.f, "GAIN", WaveformSampler::GAIN_PARAM, 0) \
	X(KNOB, 78.9f, 83.f, "OFFSET", WaveformSampler::OFFSET_PARAM, 0) \
	X(JACK, 12.5f, 98.f, "CV", WaveformSampler::SCALE_CV, 0) \
	X(JACK, 34.6f, 98.f, "CV", WaveformSampler::PHASE_CV, 0) \
	X(JACK, 56.8f, 98.f, "CV", WaveformSampler::GAIN_CV, 0) \
	X(JACK, 78.9f, 98.f, "CV", WaveformSampler::OFFSET_CV, 0) \
	X(OUT, 27.5f, 117.f, "BUS", WaveformSampler::BUS_OUTPUT, 20.f) \
	X(OUT, 63.9f, 117.f, "CONTOUR", WaveformSampler::CONTOUR_OUTPUT, 22.f)
