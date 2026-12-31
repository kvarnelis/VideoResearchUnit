#pragma once

#include <cstddef>
#include <vector>

namespace display_upload {

// Display presents the resolved RGB, as SHOT and REC do. Bus alpha can carry
// an independent matte and must not multiply the picture during the upload.
inline const unsigned char* opaquePixels(const std::vector<unsigned char>& rgba, std::vector<unsigned char>& scratch) {
	for (std::size_t alpha = 3; alpha < rgba.size(); alpha += 4u) {
		if (rgba[alpha] == 255) continue;
		scratch = rgba;
		for (; alpha < scratch.size(); alpha += 4u) scratch[alpha] = 255;
		return scratch.data();
	}
	return rgba.data();
}

} // namespace display_upload
