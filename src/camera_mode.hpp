#pragma once

#include "camera_client.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace camera {

constexpr uint32_t fourcc(char a, char b, char c, char d) {
	return (static_cast<uint32_t>(static_cast<unsigned char>(a)) << 24) |
		   (static_cast<uint32_t>(static_cast<unsigned char>(b)) << 16) |
		   (static_cast<uint32_t>(static_cast<unsigned char>(c)) << 8) |
		   static_cast<uint32_t>(static_cast<unsigned char>(d));
}

// Lower tier is preferred at equal size/rate score:
// 0 = 8-bit standard-range uncompressed, 1 = 10-bit/HDR/high-bit-depth uncompressed, 2 = compressed/unknown.
inline int pixelFormatTier(uint32_t subType) {
	switch (subType) {
	case fourcc('B', 'G', 'R', 'A'): // kCVPixelFormatType_32BGRA
	case fourcc('4', '2', '0', 'v'): // kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
	case fourcc('4', '2', '0', 'f'): // kCVPixelFormatType_420YpCbCr8BiPlanarFullRange
	case fourcc('2', 'v', 'u', 'y'): // kCVPixelFormatType_422YpCbCr8
	case fourcc('y', 'u', 'v', 's'): // kCVPixelFormatType_422YpCbCr8_yuvs
	case fourcc('y', '4', '2', '0'): // kCVPixelFormatType_420YpCbCr8Planar
	case fourcc('f', '4', '2', '0'): // kCVPixelFormatType_420YpCbCr8PlanarFullRange
	case fourcc('R', 'G', 'B', 'A'): // kCVPixelFormatType_32RGBA
	case fourcc('v', '3', '0', '8'): // kCVPixelFormatType_444YpCbCr8
	case 32u:                        // kCVPixelFormatType_32ARGB
	case 24u:                        // kCVPixelFormatType_24RGB
		return 0;
	case fourcc('x', '4', '2', '0'): // kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange
	case fourcc('x', 'f', '2', '0'): // kCVPixelFormatType_420YpCbCr10BiPlanarFullRange
	case fourcc('x', '4', '2', '2'): // kCVPixelFormatType_422YpCbCr10BiPlanarVideoRange
	case fourcc('x', 'f', '2', '2'): // kCVPixelFormatType_422YpCbCr10BiPlanarFullRange
	case fourcc('x', '4', '4', '4'): // kCVPixelFormatType_444YpCbCr10BiPlanarVideoRange
	case fourcc('x', 'f', '4', '4'): // kCVPixelFormatType_444YpCbCr10BiPlanarFullRange
	case fourcc('v', '2', '1', '0'): // kCVPixelFormatType_422YpCbCr10
	case fourcc('v', '2', '1', '6'): // kCVPixelFormatType_422YpCbCr16
	case fourcc('v', '4', '1', '0'): // kCVPixelFormatType_444YpCbCr10
	case fourcc('r', '2', '1', '0'):
	case fourcc('R', '1', '0', 'k'):
	case fourcc('L', '0', '1', '0'):
	case fourcc('b', '6', '4', 'a'):
	case fourcc('b', '4', '8', 'r'):
	case fourcc('R', 'G', 'h', 'A'):
	case fourcc('R', 'G', 'f', 'A'):
	case fourcc('p', '4', '2', '0'):
	case fourcc('p', '4', '2', '2'):
		return 1;
	default:
		return 2;
	}
}

struct ModeCandidate {
	int width = 0;
	int height = 0;
	double minRate = 0.0;
	double maxRate = 0.0;
	uint32_t pixelSubType = 0;
	bool progressive = true;
	bool videoMedia = true;
	int formatIndex = 0;
	int rangeIndex = 0;
};

struct RankedMode {
	ModeCandidate candidate;
	double clampedRate = 0.0;
	double score = std::numeric_limits<double>::infinity();
	double rawRateDiff = std::numeric_limits<double>::infinity();
	int formatTier = 2;
};

// Pure mode ranking over a plain list of candidates. Weighs size and rate together
// (1080p60 on 1080p30 + 640x480@60 picks 1080p30), filters to video media type only,
// and breaks equal-score ties by progressive over interlaced, then 8-bit standard-range
// over 10-bit and compressed formats.
inline std::vector<RankedMode> rankModes(const std::vector<ModeCandidate>& candidates, Format requested) {
	std::vector<RankedMode> ranked;
	if (requested.width <= 0 || requested.height <= 0 || requested.rate <= 0) return ranked;
	ranked.reserve(candidates.size());
	for (const auto& c : candidates) {
		if (!c.videoMedia || c.width <= 0 || c.height <= 0) continue;
		if (!std::isfinite(c.minRate) || !std::isfinite(c.maxRate) || c.maxRate <= 0.0 || c.minRate > c.maxRate) continue;
		const double widthErr = std::log(static_cast<double>(c.width) / static_cast<double>(requested.width));
		const double heightErr = std::log(static_cast<double>(c.height) / static_cast<double>(requested.height));
		const double sizeErr = std::hypot(widthErr, heightErr);
		const double clamped = std::clamp(static_cast<double>(requested.rate), c.minRate, c.maxRate);
		const double rawDiff = std::abs(clamped - static_cast<double>(requested.rate));
		// Treat broadcast fractional rates (29.97 vs 30, 59.94 vs 60) as exact matches.
		const double rateErr = rawDiff < 0.1 ? 0.0 : std::abs(std::log(clamped / static_cast<double>(requested.rate)));
		const double score = sizeErr + 0.5 * rateErr;
		ranked.push_back({c, clamped, score, rawDiff, pixelFormatTier(c.pixelSubType)});
	}
	std::stable_sort(ranked.begin(), ranked.end(), [](const RankedMode& a, const RankedMode& b) {
		if (std::abs(a.score - b.score) > 1e-6) return a.score < b.score;
		if (a.candidate.progressive != b.candidate.progressive) return a.candidate.progressive;
		if (a.formatTier != b.formatTier) return a.formatTier < b.formatTier;
		if (std::abs(a.rawRateDiff - b.rawRateDiff) > 1e-6) return a.rawRateDiff < b.rawRateDiff;
		if (a.candidate.formatIndex != b.candidate.formatIndex) return a.candidate.formatIndex < b.candidate.formatIndex;
		return a.candidate.rangeIndex < b.candidate.rangeIndex;
	});
	return ranked;
}

inline bool nearestMode(const std::vector<ModeCandidate>& candidates, Format requested, RankedMode& out) {
	const auto ranked = rankModes(candidates, requested);
	if (ranked.empty()) return false;
	out = ranked.front();
	return true;
}

enum class HelperMode { TestPattern, Catalog, Capture };

struct ParsedHelperArgs {
	HelperMode mode = HelperMode::TestPattern;
	int parent = 0;
	std::string directory;
	std::string device;
};

// Scans launch arguments by flag name and ignores unknown arguments that macOS
// LaunchServices may inject (for example -psn_0_...).
inline bool parseHelperArgs(const std::vector<std::string>& args, ParsedHelperArgs& out) {
	bool hasMode = false;
	bool hasParent = false;
	bool hasDirectory = false;
	bool hasDevice = false;
	ParsedHelperArgs parsed {};

	for (size_t i = 1; i < args.size(); ++i) {
		const std::string& flag = args[i];
		if (flag == "--test-pattern") {
			if (hasMode) return false;
			parsed.mode = HelperMode::TestPattern;
			hasMode = true;
		}
		else if (flag == "--catalog") {
			if (hasMode) return false;
			parsed.mode = HelperMode::Catalog;
			hasMode = true;
		}
		else if (flag == "--capture") {
			if (hasMode) return false;
			parsed.mode = HelperMode::Capture;
			hasMode = true;
		}
		else if (flag == "--parent") {
			if (hasParent || i + 1 >= args.size()) return false;
			const std::string& val = args[++i];
			if (val.empty()) return false;
			char* end = nullptr;
			const long v = std::strtol(val.c_str(), &end, 10);
			if (!end || *end != '\0' || v <= 1 || v > std::numeric_limits<int>::max()) return false;
			parsed.parent = static_cast<int>(v);
			hasParent = true;
		}
		else if (flag == "--directory") {
			if (hasDirectory || i + 1 >= args.size()) return false;
			parsed.directory = args[++i];
			hasDirectory = true;
		}
		else if (flag == "--device") {
			if (hasDevice || i + 1 >= args.size()) return false;
			parsed.device = args[++i];
			hasDevice = true;
		}
		// Any other argument (system-injected flags or values) is ignored.
	}

	if (!hasMode || !hasParent || !hasDirectory || !hasDevice) return false;
	if (parsed.directory.empty()) return false;
	if (parsed.mode == HelperMode::Catalog && !parsed.device.empty()) return false;
	if (parsed.mode == HelperMode::Capture && parsed.device.empty()) return false;
	out = std::move(parsed);
	return true;
}

} // namespace camera
