#pragma once

#include <algorithm>
#include <cmath>

namespace scan_dcu {

enum Mode { Off, Single, Split, Weave };
enum Control { Width, Height, Horizontal, Vertical, Zoom, Intensity, Controls };
constexpr int kGroups = 2;
constexpr int kCue = kGroups * Controls;

struct Group {
	float value[Controls] {1.f, 1.f, 0.f, 0.f, 1.f, 0.6f};
	float centerX = 0.f;
	float centerY = 0.f;
	float phase = 0.f;
};

struct Params {
	int mode = Off;
	float split = 0.5f;
	float compensation = 0.f;
	float pedestal = 0.f;
	bool rescan = false;
	bool invertBlank = false;
	bool capture = false;
	float cue = 0.f;
	Group group[kGroups];
	Group end[kGroups];

	int groupAt(int line, float down) const {
		if (mode == Split) return down >= split ? 1 : 0;
		return mode == Weave ? line % 2 : 0;
	}
};

} // namespace scan_dcu
