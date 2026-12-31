#pragma once

#include <algorithm>
#include <array>
#include <cmath>

#include "vector_osc_letters.hpp"

// Vector Osc (VRU-25): a pair of oscillators, X and Y, each made of up to eight slightly detuned
// voices that are averaged, with a wave shape that runs continuously from sine to triangle to saw to
// square. It feeds the X IN and Y IN jacks of Scope Trace. Everything here is plain and allocation free.
//
// Y runs at X's frequency times RATIO. PHASE turns Y against X. With one voice, no detune, a sine
// wave, RATIO 1 and PHASE a quarter turn, X is sin and Y is cos, so the pair draws a circle.
// DETUNE spreads the voice frequencies evenly above and below the base (and nudges each voice's
// starting phase), so the figure thickens into a bundle of traces that slowly drifts and breathes.
// At DETUNE 0 every voice is the same, so the figure is one clean line.
//
// WAVE 0 to 1 is sine, triangle, saw, square. Past 1, up to kWaveMax, the square gives way to the letters
// V R U (vector_osc_letters.hpp), which are drawn from X's own phase for both X and Y, so the letters
// ignore RATIO, FINE and PHASE. Every WAVE value up to 1 behaves exactly as it did before the letters.
namespace vector_osc {

constexpr float kWaveMax = 4.f / 3.f;   // WAVE 1 to 4/3 cross-fades from the square to the letters

constexpr int kMaxVoices = 8;
constexpr float kTwoPi = 6.2831853f;

template <typename T>
inline T sane(T v, T lo, T hi, T fallback = T{}) {
	return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}

// Whole and simple ratios for the RATIO knob. Y frequency = X frequency x table value.
constexpr int kRatioCount = 19;
constexpr double kRatios[kRatioCount] = {
	0.25, 1.0 / 3.0, 0.5, 2.0 / 3.0, 0.75, 1.0, 5.0 / 4.0, 4.0 / 3.0, 3.0 / 2.0, 5.0 / 3.0,
	2.0, 5.0 / 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0};
constexpr const char* kRatioNames[kRatioCount] = {
	"1:4", "1:3", "1:2", "2:3", "3:4", "1:1", "5:4", "4:3", "3:2", "5:3",
	"2:1", "5:2", "3:1", "4:1", "5:1", "6:1", "7:1", "8:1", "9:1"};
constexpr int kRatioUnity = 5;

inline int ratioIndex(float v) {
	return std::clamp(static_cast<int>(std::lround(sane(v, 0.f, kRatioCount - 1.f, static_cast<float>(kRatioUnity)))), 0, kRatioCount - 1);
}

// FINE moves Y off the chosen ratio: up to one semitone either way, finer near the middle.
inline float fineSemitones(float fine) {
	const float f = sane(fine, -1.f, 1.f);
	return f * std::abs(f);
}

inline double fineFactor(float fine) {
	return std::exp2(fineSemitones(fine) / 12.0);
}

// A knob with its CV jack and attenuverter: the knob's value plus volts x amount x scale. amount is the
// trimmer, -1 to 1 (1 is what the jack did before the trimmers existed, so old patches play the same); scale is
// knob units per volt. An open jack reads 0 V and leaves the knob's value exactly as it is.
inline float withCv(float knob, float volts, float amount, float scale) {
	return knob + sane(volts, -20.f, 20.f) * sane(amount, -1.f, 1.f, 1.f) * scale;
}

// RATIO: whole steps along the list, 1 V a step at amount 1.
inline int ratioStepWithCv(float knob, float volts, float amount) {
	return ratioIndex(knob + std::round(sane(volts, -20.f, 20.f) * sane(amount, -1.f, 1.f, 1.f)));
}
// FINE and Y WAVE run -1 to 1: 5 V is the whole way from the middle. PHASE is in turns: 10 V is one turn.
// DETUNE and LEVEL run 0 to 1: 10 V is the whole range. VOICES: 10 V sweeps 1 to 8.
inline float fineWithCv(float knob, float volts, float amount) { return sane(withCv(knob, volts, amount, .2f), -1.f, 1.f); }
inline float waveYWithCv(float knob, float volts, float amount) { return sane(withCv(knob, volts, amount, .2f), -1.f, 1.f); }
inline float phaseWithCv(float knob, float volts, float amount) { return withCv(knob, volts, amount, .1f); }
inline float detuneWithCv(float knob, float volts, float amount) { return sane(withCv(knob, volts, amount, .1f), 0.f, 1.f); }
inline float levelWithCv(float knob, float volts, float amount) { return sane(withCv(knob, volts, amount, .1f), 0.f, 1.f); }
inline int voicesWithCv(float knob, float volts, float amount) {
	return static_cast<int>(std::lround(sane(withCv(knob, volts, amount, .7f), 1.f, static_cast<float>(kMaxVoices), 1.f)));
}
// WAVE: a knob up to 1 (every patch saved before the letters) is limited to 1, CV included; only a knob turned
// past 1, towards the letters, has the extra range.
inline float waveWithCv(float knob, float volts, float amount) {
	return sane(withCv(knob, volts, amount, .1f), 0.f, knob > 1.f ? kWaveMax : 1.f);
}

// Voice spread in -1 to +1, evenly spaced; a single voice sits at 0.
inline float voiceSpread(int k, int n) {
	return n <= 1 ? 0.f : (2.f * k - (n - 1.f)) / (n - 1.f);
}

// The outer voices sit this many octaves above and below the base. The knob is squared, so the
// first part of its travel is slow, gentle beating and DETUNE 1 is a full octave each way.
inline float detuneOctaves(float detune) {
	const float d = sane(detune, 0.f, 1.f);
	return d * d;
}

// Fixed per-voice starting-phase offsets (in turns, -1 to 1), scaled by DETUNE, so a bundle opens
// out as DETUNE rises. They are constants, so a saved patch redraws the same figure.
constexpr float kSkewX[kMaxVoices] = {0.f, .31f, -.47f, .83f, -.19f, .59f, -.71f, .13f};
constexpr float kSkewY[kMaxVoices] = {0.f, -.53f, .29f, -.17f, .67f, -.89f, .41f, -.37f};

// Polynomial step correction for a jump at phase 0, with dt the phase step per sample.
inline float blep(float t, float dt) {
	if (t < dt) { t /= dt; return t + t - t * t - 1.f; }
	if (t > 1.f - dt) { t = (t - 1.f) / dt; return t * t + t + t + 1.f; }
	return 0.f;
}

inline float triangle(float p) {
	return p < .25f ? 4.f * p : (p < .75f ? 2.f - 4.f * p : 4.f * p - 4.f);
}

// One cycle of the wave at phase p. wave runs 0 to 1 through sine, triangle, saw and square, with a
// smooth cross-fade between neighbours. All four start at zero and rise (the square at +1), so at
// any wave setting X and Y keep their quarter-turn relation. dt is the phase step per sample, used
// to round the jumps of the saw and square, which keeps audio-rate figures clean.
inline float waveform(float p, float dt, float wave) {
	p -= std::floor(p);
	dt = std::clamp(dt, 1e-7f, .45f);
	const float pos = sane(wave, 0.f, 1.f) * 3.f;
	const int seg = std::min(static_cast<int>(pos), 2);
	const float f = pos - static_cast<float>(seg);
	const float w = f * f * (3.f - 2.f * f);
	float q = p + .5f;
	q -= std::floor(q);
	float a, b;
	if (seg == 0) {
		a = std::sin(kTwoPi * p);
		b = triangle(p);
	} else if (seg == 1) {
		a = triangle(p);
		b = 2.f * q - 1.f - blep(q, dt);
	} else {
		a = 2.f * q - 1.f - blep(q, dt);
		b = (p < .5f ? 1.f : -1.f) + blep(p, dt) - blep(q, dt);
	}
	return std::clamp(a + (b - a) * w, -1.f, 1.f);
}

// The cross-fade amount from the square to the letters for a WAVE value (0 up to 1, 1 at kWaveMax).
inline float letterMix(float wave) {
	const float f = std::clamp((wave - 1.f) * 3.f, 0.f, 1.f);
	return f * f * (3.f - 2.f * f);
}

// A voice's X and Y at phases px and py. At WAVE up to 1 this is exactly the two waveforms.
inline void voicePoint(float px, float py, float stepX, float stepY, float waveX, float waveY, float& outX, float& outY) {
	if (waveX <= 1.f && waveY <= 1.f) {
		outX = waveform(px, stepX, waveX);
		outY = waveform(py, stepY, waveY);
		return;
	}
	const float sqX = waveform(px, stepX, std::min(waveX, 1.f));
	const float sqY = waveform(py, stepY, std::min(waveY, 1.f));
	float lx, ly;
	letterPoint(px, lx, ly);
	const float mx = letterMix(waveX), my = letterMix(waveY);
	outX = sqX + (lx - sqX) * mx;
	outY = sqY + (ly - sqY) * my;
}

struct Settings {
	float freq = 261.6256f;   // X base frequency in Hz
	int voices = 1;           // 1 to 8
	float detune = 0.f;       // 0 to 1
	float wave = 0.f;         // 0 to 1, X
	float waveOffsetY = 0.f;  // -1 to 1, added to wave for Y
	double ratio = 1.0;       // Y frequency over X frequency (already includes FINE)
	float phase = 0.f;        // Y phase against X, in turns
	float level = 1.f;        // 0 to 1
};

struct Output {
	float x = 0.f, y = 0.f, z = 0.f;   // volts: X and Y are +/-5 x level, Z is 0 to 10
};

struct Engine {
	std::array<double, kMaxVoices> phaseX{}, phaseY{};
	float lastX = 0.f, lastY = 0.f, zState = 10.f;
	bool primed = false;

	Engine() { (void)letterTable(); }

	void reset() {
		phaseX.fill(0.0);
		phaseY.fill(0.0);
		primed = false;
	}

	// Z is brightness that follows beam speed: slow parts of the figure are bright, fast parts dim.
	// Speed is measured against a circle drawn at X's frequency, so a plain circle gives 6.7 V, a
	// resting point 10 V and a fast sweep close to 0 V. It is smoothed over about 2 ms so the jumps
	// of the saw and square shapes do not make Z flicker.
	Output process(const Settings& s, float sampleTime) {
		const float fx = sane(s.freq, 1e-3f, 20000.f, 261.6256f);
		const int n = std::clamp(s.voices, 1, kMaxVoices);
		const double ratio = sane(s.ratio, .01, 64.0, 1.0);
		const float octaves = detuneOctaves(s.detune);
		const float skew = sane(s.detune, 0.f, 1.f);
		const float waveX = sane(s.wave, 0.f, kWaveMax);
		const float waveY = std::clamp(waveX + sane(s.waveOffsetY, -1.f, 1.f), 0.f, waveX > 1.f ? kWaveMax : 1.f);
		const float turn = sane(s.phase, -4.f, 4.f);
		// At zero detune render only the lead voice, then align every phase to it.
		// This includes inactive voices so they can begin together when detuned again.
		const int active = skew == 0.f ? 1 : n;
		float sumX = 0.f, sumY = 0.f;
		for (int k = 0; k < active; ++k) {
			const float mult = std::exp2(octaves * voiceSpread(k, n));
			const double baseStep = static_cast<double>(fx) * mult * sampleTime;
			const double stepX = std::min(baseStep, .45);
			const double stepY = std::min(baseStep * ratio, .45);
			const float px = static_cast<float>(phaseX[k]) + skew * kSkewX[k];
			const float py = static_cast<float>(phaseY[k]) + turn + skew * kSkewY[k];
			float vx, vy;
			voicePoint(px, py, stepX, stepY, waveX, waveY, vx, vy);
			sumX += vx;
			sumY += vy;
			phaseX[k] += stepX;
			phaseY[k] += stepY;
			phaseX[k] -= std::floor(phaseX[k]);
			phaseY[k] -= std::floor(phaseY[k]);
		}
		if (skew == 0.f) {
			phaseX.fill(phaseX[0]);
			phaseY.fill(phaseY[0]);
		}
		const float inv = 1.f / static_cast<float>(active);
		const float ux = std::clamp(sumX * inv, -1.f, 1.f);
		const float uy = std::clamp(sumY * inv, -1.f, 1.f);
		if (!primed) { lastX = ux; lastY = uy; primed = true; zState = 10.f; }
		const float step = std::hypot(ux - lastX, uy - lastY);
		const float circle = kTwoPi * fx * sampleTime;   // one step round a unit circle
		const float speed = circle > 0.f ? step / circle : 0.f;
		const float target = 10.f / (1.f + .5f * speed * speed);
		const float a = 1.f - std::exp(-sampleTime / .002f);
		zState += (target - zState) * a;
		lastX = ux;
		lastY = uy;
		const float lvl = sane(s.level, 0.f, 1.f);
		Output o;
		o.x = 5.f * lvl * ux;
		o.y = 5.f * lvl * uy;
		o.z = std::clamp(zState, 0.f, 10.f);
		return o;
	}
};

} // namespace vector_osc
