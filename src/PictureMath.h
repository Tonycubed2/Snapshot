#pragma once

// Snapshot 19: comparing two pictures of the same view (no Windows or game headers, so it can be tested offline).

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace PictureMath
{
	struct Picture
	{
		std::uint32_t             width = 0, height = 0;
		std::vector<std::uint8_t> bgra;  // width * 4 bytes per row

		bool Ok() const { return width > 0 && height > 0 && bgra.size() == static_cast<std::size_t>(width) * height * 4; }
	};

	struct Box
	{
		std::uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // x1 and y1 are outside
	};

	// A box around a place on the screen (0..1), a_half of the picture's height to each side.
	inline Box Around(const Picture& a_p, float a_x, float a_y, float a_half)
	{
		const float h = a_half * static_cast<float>(a_p.height);
		const float cx = a_x * static_cast<float>(a_p.width), cy = a_y * static_cast<float>(a_p.height);
		auto        c = [](float v, std::uint32_t m) { return static_cast<std::uint32_t>(std::clamp(v, 0.0f, static_cast<float>(m))); };
		return { c(cx - h, a_p.width), c(cy - h, a_p.height), c(cx + h, a_p.width), c(cy + h, a_p.height) };
	}

	// The average difference of the colour channels in a box, 0 (same) to 255. -1 when the pictures cannot be compared.
	inline float Difference(const Picture& a, const Picture& b, const Box& r)
	{
		if (!a.Ok() || !b.Ok() || a.width != b.width || a.height != b.height || r.x1 <= r.x0 || r.y1 <= r.y0 || r.x1 > a.width || r.y1 > a.height) return -1.0f;
		std::uint64_t sum = 0, n = 0;
		for (std::uint32_t y = r.y0; y < r.y1; ++y) {
			const auto* p = a.bgra.data() + (static_cast<std::size_t>(y) * a.width + r.x0) * 4;
			const auto* q = b.bgra.data() + (static_cast<std::size_t>(y) * a.width + r.x0) * 4;
			for (std::uint32_t x = r.x0; x < r.x1; ++x, p += 4, q += 4) {
				sum += static_cast<std::uint64_t>(std::abs(p[0] - q[0]) + std::abs(p[1] - q[1]) + std::abs(p[2] - q[2]));
				n += 3;
			}
		}
		return n ? static_cast<float>(static_cast<double>(sum) / static_cast<double>(n)) : -1.0f;
	}

	// How bright a box is, 0 to 255, or -1.
	inline float Brightness(const Picture& a, const Box& r)
	{
		if (!a.Ok() || r.x1 <= r.x0 || r.y1 <= r.y0 || r.x1 > a.width || r.y1 > a.height) return -1.0f;
		std::uint64_t sum = 0, n = 0;
		for (std::uint32_t y = r.y0; y < r.y1; ++y) {
			const auto* p = a.bgra.data() + (static_cast<std::size_t>(y) * a.width + r.x0) * 4;
			for (std::uint32_t x = r.x0; x < r.x1; ++x, p += 4) {
				sum += static_cast<std::uint64_t>(p[0]) + p[1] + p[2];
				n += 3;
			}
		}
		return n ? static_cast<float>(static_cast<double>(sum) / static_cast<double>(n)) : -1.0f;
	}
}
