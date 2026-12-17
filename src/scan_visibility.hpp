#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

// A filled surface for visibility only. Nothing from this buffer appears as
// colour. Triangles between neighbouring scanlines determine which strokes
// can be seen from the camera. Each worker owns disjoint screen rows.
namespace scan_surface {

constexpr float clipped = -1e10f;

class Visibility {
	struct Cell {
		float z = clipped;
		int strip = -1;
	};
	struct Vertex {
		float x, y, z;
	};

	int w = 0, h = 0;
	std::vector<Cell> cells;

	static Vertex intersect(Vertex a, Vertex b, float y) {
		const float t = (y - a.y) / (b.y - a.y);
		return {a.x + t * (b.x - a.x), y, a.z + t * (b.z - a.z)};
	}

	void triangle(Vertex a, Vertex b, Vertex c, int strip, int top, int bottom) {
		if (a.z == clipped || b.z == clipped || c.z == clipped) return;
		if (a.y > b.y) std::swap(a, b);
		if (b.y > c.y) std::swap(b, c);
		if (a.y > b.y) std::swap(a, b);
		const int y0 = std::max(top, static_cast<int>(std::ceil(a.y - 0.5f)));
		const int y1 = std::min(bottom, static_cast<int>(std::ceil(c.y - 0.5f)));
		for (int y = y0; y < y1; ++y) {
			const float py = y + 0.5f;
			Vertex l = intersect(a, c, py);
			Vertex r = py < b.y ? intersect(a, b, py) : intersect(b, c, py);
			if (r.x < l.x) std::swap(l, r);
			const int x0 = std::max(0, static_cast<int>(std::ceil(l.x - 0.5f)));
			const int x1 = std::min(w, static_cast<int>(std::ceil(r.x - 0.5f)));
			if (x0 >= x1) continue;
			const float dz = (r.z - l.z) / (r.x - l.x);
			float z = l.z + (x0 + 0.5f - l.x) * dz;
			Cell* dst = cells.data() + static_cast<size_t>(y) * w;
			for (int x = x0; x < x1; ++x, z += dz) {
				if (z > dst[x].z) dst[x] = {z, strip};
			}
		}
	}

public:
	void resize(int width, int height) {
		w = width;
		h = height;
		cells.resize(static_cast<size_t>(w) * h);
	}

	void clearRows(int lo, int hi) {
		std::fill(cells.begin() + static_cast<size_t>(lo) * w,
			cells.begin() + static_cast<size_t>(hi) * w, Cell {});
	}

	template <typename Point>
	void strip(const Point* first, const Point* second, const float* zFirst, const float* zSecond,
			int line, int begin, int end, int top, int bottom) {
		Vertex a {first[begin].x, first[begin].y, zFirst[begin]};
		Vertex b {second[begin].x, second[begin].y, zSecond[begin]};
		for (int i = begin + 1; i <= end; ++i) {
			const Vertex c {first[i].x, first[i].y, zFirst[i]};
			const Vertex d {second[i].x, second[i].y, zSecond[i]};
			triangle(a, b, c, line, top, bottom);
			triangle(c, b, d, line, top, bottom);
			a = c;
			b = d;
		}
	}

	// Reject a stroke only behind a different strip. Either adjacent strip
	// contains the stroke itself, with depth evaluated at a nearby pixel centre.
	bool occluded(float x, float y, float z, int line, int lines, bool wrap) const {
		if (x < 0.f || x >= w || y < 0.f || y >= h) return false;
		const Cell& front = cells[static_cast<size_t>(y) * w + static_cast<size_t>(x)];
		if (front.strip == line || front.strip == line - 1 || (wrap && !line && front.strip == lines - 1))
			return false;
		return front.z > z + 0.75f / h;
	}
};

} // namespace scan_surface
