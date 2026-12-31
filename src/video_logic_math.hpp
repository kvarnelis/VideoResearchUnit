#pragma once

#include <array>
#include <cstdint>

enum class LogicOp : int { Quant, Bits, And, Or, Xor, Not, Compare, Count, Shift };
enum class LogicClock : int { Pixel, Line, Frame };
enum class LogicPalette : int { Grey, Rgb, Spectrum, Custom };

struct VideoLogicParams {
	uint32_t wantedOutputs = 0;
	int inputBus[3] = {};
	uint32_t fieldCounter = 0;
	uint32_t clearCounter = 0;
	uint32_t clearField = 0;
	LogicOp op = LogicOp::Quant;
	LogicClock clock = LogicClock::Pixel;
	LogicPalette palette = LogicPalette::Rgb;
	int divide = 8;
	int cycle = 0;
	float threshold = 0.5f;
	float hue = 0.f;
	float saturation = 1.f;
	bool carry = false;
	uint8_t freeCode = 0;
	uint8_t freePhase = 0;
	uint8_t customRgb[8][3] = {};
};

namespace video_logic {
constexpr int gridWidth = 320;
constexpr int gridHeight = 240;
constexpr std::array<uint32_t, 8> defaultPalette{
	0x000000, 0x1b2a6b, 0x008080, 0x2e9e47, 0xe8a825, 0xd93829, 0xb5359d, 0xf5f5f0
};

struct Lane {
	uint8_t code = 0;
	uint8_t phase = 0;
};

inline uint8_t freeSeed(LogicOp op, LogicClock clock) {
	return op == LogicOp::Shift && clock != LogicClock::Frame ? 1 : 0;
}

inline uint8_t lfsrStep(uint8_t code) {
	return code ? ((code << 1) | (((code >> 2) ^ (code >> 1)) & 1)) & 7 : 1;
}

inline uint8_t shiftIn(uint8_t code, bool bit) {
	return ((code << 1) | bit) & 7;
}

inline uint64_t advancePhase(uint8_t& phase, uint64_t ticks, int divide) {
	if (!ticks) return 0;
	if (phase >= divide) {
		const uint64_t remaining = ticks - 1;
		phase = static_cast<uint8_t>(remaining % divide);
		return 1 + remaining / divide;
	}
	const uint64_t total = uint64_t{phase} + ticks;
	phase = static_cast<uint8_t>(total % divide);
	return total / divide;
}

inline uint8_t advanceOpenCode(uint8_t code, bool count, uint64_t steps) {
	if (!steps) return code;
	if (count) return static_cast<uint8_t>((code + steps) & 7u);
	if (!code) {
		code = 1;
		--steps;
	}
	for (unsigned n = static_cast<unsigned>(steps % 7u); n > 0; --n) code = lfsrStep(code);
	return code;
}

inline void advanceFreeState(uint8_t& code, uint8_t& phase, LogicOp op, LogicClock clock, bool carry,
	int divide, uint32_t elapsedFields) {
	if (!elapsedFields || (op != LogicOp::Count && op != LogicOp::Shift)) return;
	uint64_t ticksPerField = 0;
	if (clock == LogicClock::Frame) ticksPerField = 1;
	else if (carry) ticksPerField = clock == LogicClock::Pixel
		? static_cast<uint64_t>(gridWidth) * gridHeight
		: static_cast<uint64_t>(gridHeight);
	if (!ticksPerField) {
		code = freeSeed(op, clock);
		phase = 0;
		return;
	}
	const uint64_t steps = advancePhase(phase, static_cast<uint64_t>(elapsedFields) * ticksPerField, divide);
	code = advanceOpenCode(code, op == LogicOp::Count, steps);
}

inline uint8_t scanCell(Lane& lane, bool count, bool hasA, bool a, bool b, int divide) {
	if (b) {
		lane = {};
		return 0;
	}
	if (!count && hasA && lane.phase == 0) lane.code = shiftIn(lane.code, a);
	const uint8_t code = lane.code;
	if ((!count || !hasA || a) && ++lane.phase >= divide) {
		lane.phase = 0;
		if (count) lane.code = (code + 1) & 7;
		else if (!hasA) lane.code = lfsrStep(code);
	}
	return code;
}

inline uint8_t frameCell(uint8_t code, bool count, bool hasA, bool a, bool b, uint64_t steps) {
	if (b) return 0;
	if (count) return (!hasA || a) ? (code + steps) & 7 : code;
	if (hasA) {
		const unsigned n = steps >= 3 ? 3 : static_cast<unsigned>(steps);
		return ((code << n) | (a ? (1u << n) - 1u : 0u)) & 7u;
	}
	if (!steps) return code;
	if (!code) {
		code = 1;
		--steps;
	}
	for (unsigned n = steps % 7; n > 0; --n) code = lfsrStep(code);
	return code;
}
}
