#pragma once

#include "deflection_yoke_math.hpp"
#include "signal_ring.hpp"
#include "video_clock.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

// Signal order follows the original four Yoke channels, including Zoom before S.
namespace yoke_drive {

enum Reference { Free, Field, Line };
constexpr int kPhase = kSignalRingChannels;
constexpr int kGain = kPhase + 4;
constexpr int kZ = kGain + 4;
constexpr int kBlank = kZ + 1;
static_assert(kBlank + 1 == kYokeSignalChannels);

inline double ratio(int step) {
	return step < 0 ? 1.0 / (1.0 - step) : 1.0 + step;
}

struct Oscillator {
	int reference = Free;
	int step = 0;  // -15..15 = /16 through unity to x16
	int wave = 0;
	bool external = false;
	float drift = 0.f;
	double hz = 0.0;  // nominal reference times ratio, recalculated with LINES and SLOW

	double carrier(int64_t field, double line, double totalLines) const {
		if (reference == Free) return 0.0;
		// LINE starts on the left of the first active line every field. A half-line
		// of flyback must not reverse its phase in alternate pictures.
		if (reference == Line) return line * ratio(step);
		const int divisor = step < 0 ? 1 - step : 1;
		return ((field % divisor) + line / totalLines) * ratio(step);
	}
};

struct Params {
	std::array<Oscillator, 4> osc {};
	bool highResolution = false;
	bool beamInput = false;
	float cutoff = 3000.f;
	float response = 1.f;
	float resonance = 0.f;
	float saturation = 0.f;
	float coupling = 0.f;
	float hysteresis = 0.f;
	float asymmetry = 0.f;

	bool detailed() const {
		return highResolution || resonance != 0.f || saturation != 0.f || coupling != 0.f ||
			hysteresis != 0.f || asymmetry != 0.f || response != 1.f ||
			std::any_of(osc.begin(), osc.end(), [](const Oscillator& o) { return o.reference != Free; });
	}
};

// Store only the deviation from the perfect scan clock. The renderer adds the
// carrier at beam resolution. At unity pitch the deviation is exactly stationary.
struct Motion {
	double offset = 0.0;
	int reference = Free;

	float push(const Oscillator& o, double freePhase, double phase, double pitch, bool reset,
			int64_t frame, const vclock::Clock& clock) {
		if (reference != o.reference) {
			reference = o.reference;
			offset = 0.0;
		}
		if (reference == Free) return static_cast<float>(freePhase + phase);
		if (reset) {
			const vclock::VideoTime t = clock.fromFrame(frame);
			offset = -o.carrier(t.field, t.line + t.linePhase, clock.linesPerField());
		}
		else {
			// Keep the modulated rate inside the resolution of the drive table.
			const double maxHz = std::min(96.0 / clock.lineSeconds(), 100.0 * clock.sampleRate());
			const double hz = std::clamp(o.hz * pitch + o.drift, -maxHz, maxHz);
			offset += (hz - o.hz) / clock.sampleRate();
		}
		offset -= 256.0 * std::floor(offset / 256.0);
		return static_cast<float>(offset + phase);
	}
};

// A first-order coil blends towards a resonant two-pole low-pass. The latter
// uses a trapezoidal state-variable filter, with positive damping even at full Q.
struct Winding {
	float lag = 0.f, band = 0.f, low = 0.f, held = 0.f;
};

struct Response {
	float alpha, g, a, drive, norm;
	const Params& p;
	Response(const Params& parameters, double rate) : p(parameters) {
		const float w = deflection_yoke::kPi * std::clamp(static_cast<float>(p.cutoff / rate), 0.f, 0.45f);
		alpha = -std::expm1(-2.f * w);
		g = std::tan(w);
		a = 1.f / (1.f + g * (g + 2.f - 1.92f * p.resonance));
		drive = 5.f * p.saturation;
		norm = drive > 0.f ? 1.f / std::tanh(drive) : 1.f;
	}

	float process(Winding& state, float x) const {
		x *= 1.f + p.asymmetry * 0.65f * std::clamp(x, -1.f, 1.f);
		if (p.saturation > 0.f) x = std::tanh(drive * x) * norm;
		if (p.hysteresis > 0.f) {
			const float gap = p.hysteresis * 0.15f;
			state.held = std::clamp(state.held, x - gap, x + gap);
			x = state.held;
		}
		if (p.response == 0.f) return x;
		state.lag += alpha * (x - state.lag);
		float filtered = state.lag;
		if (p.resonance > 0.f) {
			const float b = a * (state.band + g * (x - state.low));
			const float l = state.low + g * b;
			state.band = 2.f * b - state.band;
			state.low = 2.f * l - state.low;
			filtered += (l - filtered) * p.resonance;
		}
		return std::clamp(x + (filtered - x) * p.response, -4.f, 4.f);
	}
};

// An external source remains at Rack's sample rate. Internal sources interpolate
// phase, never the voltage of an aliased high-frequency oscillator.
inline float driveAt(const SignalWindow& field, const Oscillator& o, int axis, int i, float frac,
		double line, double totalLines) {
	const float* v = field.data.data() + (kPhase + axis) * field.length + i;
	const float* a = v + 4 * field.length;
	const float gain = a[0] + frac * (a[1] - a[0]);
	if (gain == 0.f) return 0.f;
	float delta = v[1] - v[0];
	// A cable can arrive mid-field after phase data was stored here.
	if (o.external) return gain * std::clamp(v[0] + frac * delta, -2.f, 2.f);
	const float span = o.reference == Free ? 1.f : 256.f;
	delta -= span * std::round(delta / span);
	const double phase = o.carrier(field.field, line, totalLines) + v[0] + frac * delta;
	return gain * deflection_yoke::wave(o.wave, phase - std::floor(phase));
}

constexpr int kSteps = 256;
using Tables = std::array<std::vector<float>, 4>;

// At x1 the reconstruction runs at 4.03 MHz. The last part of flyback
// primes the coils so no zero-state transient appears at the top of the picture.
inline void build(Tables& tables, const SignalWindow& field, int lines, int slow, const Params& p) {
	const vclock::Clock clock(field.sampleRate, lines, slow);
	const int length = lines * kSteps + 2;
	for (auto& t : tables) t.resize(length);
	const Response response(p, kSteps / clock.lineSeconds());
	Winding coils[4] {};
	const int settle = static_cast<int>(vclock::kBlankingLines * kSteps);
	for (int j = -settle; j < length; ++j) {
		const double line = static_cast<double>(j) / kSteps + (j < 0 ? clock.linesPerField() : 0.0);
		const double pos = std::clamp(field.startFraction + line * clock.samplesPerLine(), 0.0, field.length - 1.0);
		const int i = std::min(static_cast<int>(pos), field.length - 2);
		const float frac = static_cast<float>(pos - i);
		float v[4] {};
		for (int ch = 0; ch < 4; ++ch)
			v[ch] = driveAt(field, p.osc[ch], ch, i, frac, line, clock.linesPerField());
		const float h = v[0];
		v[0] += p.coupling * v[1];
		v[1] -= p.coupling * h;
		for (int ch : {0, 1, 3}) v[ch] = response.process(coils[ch], v[ch]);
		if (j >= 0) for (int ch = 0; ch < 4; ++ch) tables[ch][j] = v[ch];
	}
}

}  // namespace yoke_drive
