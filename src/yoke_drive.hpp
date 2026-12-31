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
constexpr int kEncoding = kZ + 2;
constexpr int kBlank = kZ + 1;
static_assert(kEncoding + 4 == kYokeSignalChannels);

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

	// Store a sample's interpretation beside its value. Zero is reserved for
	// uncaptured data, which has zero gain.
	int encoding() const {
		return external ? 1 : 2 + wave + 4 * (step + 15 + 31 * reference);
	}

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
	bool retainedDetail = false;
	bool beamInput = false;
	float cutoff = 3000.f;
	float response = 1.f;
	float resonance = 0.f;
	float saturation = 0.f;
	float coupling = 0.f;
	float hysteresis = 0.f;
	float asymmetry = 0.f;

	bool detailed() const {
		return highResolution || retainedDetail || resonance != 0.f || saturation != 0.f || coupling != 0.f ||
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

	float process(Winding& state, float x, bool prime = false) const {
		x *= 1.f + p.asymmetry * 0.65f * std::clamp(x, -1.f, 1.f);
		if (p.saturation > 0.f) x = std::tanh(drive * x) * norm;
		if (p.hysteresis > 0.f) {
			const float gap = p.hysteresis * 0.15f;
			state.held = std::clamp(state.held, x - gap, x + gap);
			x = state.held;
		}
		if (prime) {
			state.lag = state.low = x;
			state.band = 0.f;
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
inline float driveAt(const SignalWindow& field, const Oscillator& fallback, int axis, int i, float frac,
		double line, double totalLines) {
	const float* v = field.data.data() + (kPhase + axis) * field.length + i;
	const float* a = v + 4 * field.length;
	if (a[0] == 0.f && a[1] == 0.f) return 0.f;
	const float* mode = field.data.data() + (kEncoding + axis) * field.length + i;
	Oscillator o = fallback;
	const int encoding = static_cast<int>(mode[0]);
	if (encoding != 0) {
		o.external = encoding == 1;
		if (!o.external) {
			const int code = encoding - 2;
			o.wave = code % 4;
			o.step = (code / 4) % 31 - 15;
			o.reference = code / (4 * 31);
		}
	}
	const int64_t fieldNumber = field.fieldAt(i);
	// Hold the last compatible sample until the next sample's source or scan begins.
	if (mode[0] != mode[1] || fieldNumber != field.fieldAt(i + 1)) frac = 0.f;
	const float gain = a[0] + frac * (a[1] - a[0]);
	if (gain == 0.f) return 0.f;
	float delta = v[1] - v[0];
	if (o.external) return gain * std::clamp(v[0] + frac * delta, -2.f, 2.f);
	const float span = o.reference == Free ? 1.f : 256.f;
	delta -= span * std::round(delta / span);
	const double phase = o.carrier(fieldNumber, line, totalLines) + v[0] + frac * delta;
	return gain * deflection_yoke::wave(o.wave, phase - std::floor(phase));
}

constexpr int kSteps = 256;
using Tables = std::array<std::vector<float>, 4>;

// Check captured values so a DC cable settles without treating the flat top
// of an oscillating square wave as a stationary drive.
inline bool stationary(const SignalWindow& field, int axis) {
	const float* drive = field.data.data() + (kPhase + axis) * field.length;
	const float* gain = field.data.data() + (kGain + axis) * field.length;
	const float* modes = field.data.data() + (kEncoding + axis) * field.length;
	if (!std::all_of(gain, gain + field.length, [&](float x) { return x == gain[0]; })) return false;
	if (gain[0] == 0.f) return true;
	const int mode = static_cast<int>(modes[0]);
	if (!std::all_of(modes, modes + field.length, [&](float x) { return x == mode; })) return false;
	if (mode == 1)
		return std::all_of(drive, drive + field.length, [&](float x) { return x == drive[0]; });
	return mode >= 2 && (mode - 2) % 4 == deflection_yoke::kWaveDc;
}

// At x1 the reconstruction runs at 4.03 MHz. The preceding flyback primes
// the windings, with steady drives beginning at low-pass equilibrium.
inline void build(Tables& tables, const SignalWindow& field, int lines, int slow, const Params& p,
		const SignalWindow* previous = nullptr) {
	const vclock::Clock clock(field.sampleRate, lines, slow);
	const int length = lines * kSteps + 2;
	for (auto& t : tables) t.resize(length);
	const Response response(p, kSteps / clock.lineSeconds());
	Winding coils[4] {};
	const int settle = static_cast<int>(vclock::kBlankingLines * kSteps);
	auto sweep = [&](const SignalWindow& input, int begin, int end, bool draw) {
		bool dc[4] {};
		for (int ch : {0, 1, 3}) dc[ch] = stationary(input, ch);
		if (p.coupling != 0.f) dc[0] = dc[1] = dc[0] && dc[1];
		for (int j = begin; j < end; ++j) {
			const double line = static_cast<double>(j) / kSteps;
			const double pos = std::clamp(input.startFraction + line * clock.samplesPerLine(), 0.0, input.length - 1.0);
			const int i = std::min(static_cast<int>(pos), input.length - 2);
			const float frac = static_cast<float>(pos - i);
			float v[4] {};
			for (int ch = 0; ch < 4; ++ch)
				v[ch] = driveAt(input, p.osc[ch], ch, i, frac, line, clock.linesPerField());
			const float h = v[0];
			v[0] += p.coupling * v[1];
			v[1] -= p.coupling * h;
			for (int ch : {0, 1, 3}) {
				v[ch] = response.process(coils[ch], v[ch], !draw && dc[ch] && j == begin);
			}
			if (draw) for (int ch = 0; ch < 4; ++ch) tables[ch][j] = v[ch];
		}
	};
	// Replay one previous field for hysteresis when its capture is available.
	// This preserves actual reversals without advancing on repeated renders.
	const int previousEnd = lines * kSteps + settle;
	if (previous && p.hysteresis > 0.f) sweep(*previous, 0, previousEnd, false);
	else sweep(field, previousEnd - settle, previousEnd, false);
	sweep(field, 0, length, true);
}

}  // namespace yoke_drive
