#pragma once

#include <cstdint>

struct MatrixMixerParams {
	uint32_t wantedOutputs = 0;
	int inputBus[3] = {};
	float weight[3][3] = {
		{1.f, 0.f, 0.f},
		{0.f, 1.f, 0.f},
		{0.f, 0.f, 1.f}
	};
	float offset[3] = {};
};

inline float matrixMixerPoint(const float (&weight)[3], float offset, float a, float b, float c) {
#if defined(__clang__)
#pragma clang fp reassociate(off) contract(off)
#endif
	return ((weight[0] * a + weight[1] * b) + weight[2] * c) + offset;
}
