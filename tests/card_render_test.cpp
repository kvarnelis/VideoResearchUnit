// Fixed patterns rendered by 2.5.0 on Apple silicon with the plugin's math flags.
// Include exact bar boundaries, the three Display sizes, and the colour pass.
#include "video_engine.hpp"

#include <cstdint>
#include <cstdio>

int main() {
	struct Case {
		VideoPattern pattern;
		int width, height;
		bool adjust;
		uint64_t hash;
	};
	const Case cases[] = {
		{VideoPattern::Smpte75, 720, 540, false, 0x3ab7487da211475aull},
		{VideoPattern::Smpte75, 960, 720, false, 0xdc683e6359cc5592ull},
		{VideoPattern::Smpte75, 1440, 1080, false, 0xb483ec8ec445e96eull},
		{VideoPattern::Smpte75, 1440, 1080, true, 0x2151090e0727daf7ull},
		{VideoPattern::Smpte75, 49, 8, false, 0x7f2c30b5eb3e6169ull},
		{VideoPattern::Ebu75, 189, 8, false, 0xe256b1a996e9b665ull},
		{VideoPattern::Ebu100, 82, 8, false, 0x4af1fa9b56320145ull},
		{VideoPattern::Grayscale, 84, 63, false, 0x283df7d0fb823433ull},
		{VideoPattern::Grayscale, 160, 120, true, 0x657e2b9201d113d5ull},
		{VideoPattern::Grid, 960, 720, true, 0x1cddf3f489d92ff6ull},
	};
	int checks = 0, failures = 0;
	PreviewVideoEngine engine;
	for (const auto& c : cases) {
		VideoParams p;
		p.pattern = static_cast<int>(c.pattern);
		if (c.adjust) {
			p.saturation = 0.85f;
			p.brightness = 0.71f;
			p.contrast = 1.2f;
		}
		// The second call reuses the first picture even across a precision switch.
		for (bool precision : {false, true}) {
			const auto& bytes = engine.render(c.width, c.height, p, precision);
			uint64_t hash = 14695981039346656037ull;
			for (auto v : bytes) hash = (hash ^ v) * 1099511628211ull;
			++checks;
			if (hash != c.hash) {
				std::fprintf(stderr, "Pattern %d at %dx%d changed (precision %d)\n",
					p.pattern, c.width, c.height, precision);
				++failures;
			}
		}
	}
	std::printf("card_render_test: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
