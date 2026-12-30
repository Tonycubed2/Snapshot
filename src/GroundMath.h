#pragma once

// Snapshot 18: the plain math of Ground.cpp (no game types, so it can be tested outside the game).
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace GroundMath
{
	struct V3
	{
		float x = 0, y = 0, z = 0;
	};
	inline V3    Sub(const V3& a, const V3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	inline V3    Add(const V3& a, const V3& b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
	inline V3    Mul(const V3& a, float s) { return { a.x * s, a.y * s, a.z * s }; }
	inline float Dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	inline V3    Cross(const V3& a, const V3& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
	inline float Len(const V3& a) { return std::sqrt(Dot(a, a)); }
	inline bool  Finite(const V3& a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }

	struct Hit
	{
		float         t = 0;
		std::uint32_t tri = 0;
		V3            normal;        // unit length, by the triangle's winding
		bool          front = true;  // the triangle's front is towards the ray's start
	};

	// Two-sided triangle test; a_dir does not need unit length (t is in units of a_dir).
	inline bool RayTriangle(const V3& o, const V3& d, const V3& a, const V3& b, const V3& c, float& t, V3& n)
	{
		const V3    e1 = Sub(b, a), e2 = Sub(c, a);
		const V3    p = Cross(d, e2);
		const float det = Dot(e1, p);
		n = Cross(e1, e2);
		const float area = Len(n), dl = Len(d);
		if (!(area > 1e-6f) || std::fabs(det) < 1e-6f * area * dl) return false;
		const float inv = 1.0f / det;
		const V3    s = Sub(o, a);
		const float u = Dot(s, p) * inv;
		if (u < -1e-5f || u > 1.00001f) return false;
		const V3    q = Cross(s, e1);
		const float v = Dot(d, q) * inv;
		if (v < -1e-5f || u + v > 1.00001f) return false;
		t = Dot(e2, q) * inv;
		n = Mul(n, 1.0f / area);
		return t > 0.0f;
	}

	inline bool RaySphere(const V3& o, const V3& d, const V3& c, float r)
	{
		const V3    oc = Sub(c, o);
		const float dd = Dot(d, d);
		if (!(dd > 0)) return false;
		float t = Dot(oc, d) / dd;
		if (t < 0) t = 0;
		const V3 near_ = Sub(Add(o, Mul(d, t)), c);
		return Dot(near_, near_) <= r * r;
	}

	// Positions are three floats at the start of every vertex (Skyrim SE keeps them in full precision).
	inline bool ReadPositions(const std::vector<std::uint8_t>& raw, std::size_t count, std::size_t stride, std::vector<V3>& out)
	{
		if (stride < 12 || raw.size() < count * stride) return false;
		out.resize(count);
		for (std::size_t i = 0; i < count; ++i) {
			std::memcpy(&out[i], raw.data() + i * stride, 12);
			if (!Finite(out[i])) return false;
		}
		return true;
	}

	// A DDS file's header: size and mip count. False when it is not a DDS file.
	struct Dds
	{
		std::uint32_t width = 0, height = 0, mips = 0;
	};
	inline bool ReadDds(const unsigned char* h, std::size_t n, Dds& out)
	{
		if (n < 128 || std::memcmp(h, "DDS ", 4) != 0) return false;
		std::memcpy(&out.height, h + 12, 4);
		std::memcpy(&out.width, h + 16, 4);
		std::memcpy(&out.mips, h + 28, 4);
		return true;
	}

	// Which segment of a distant-land / distant-object mesh a triangle belongs to (segments follow each other), -1 = none.
	inline int SegmentOf(const std::vector<std::uint32_t>& counts, std::uint32_t tri)
	{
		std::uint32_t from = 0;
		for (std::size_t i = 0; i < counts.size(); ++i) {
			if (tri >= from && tri < from + counts[i]) return static_cast<int>(i);
			from += counts[i];
		}
		return -1;
	}
}
