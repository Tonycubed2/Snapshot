// Snapshot 18: GROUND AND OBJECTS NEAR YOU (see Ground.h).
//
// Snapshot 19, three things 18 got wrong:
// - The game (0x1402a8b00, id 18750) builds LoadedLandData::geom[0..3] again for every quarter and hangs only geom[q] in
//   the world, so three of the four stay behind as spare copies. The real pieces are the children of mesh[q].
// - Distant land inside the loaded area is pushed down 230 units by the game's own shader (HighDetailRange), so its
//   triangles in memory are not where it is drawn. The real ground has no readable triangles: its height comes from
//   TES::GetLandHeight (LoadedLandData::heights).
// - Texture sizes are asked from Direct3D (GetDesc); the size fields read by 18 are not filled in for loaded textures.
//
// Layouts checked in SkyrimSE.exe 1.6.1170: NiCamera's frustum and world rotation (WindowPointToRay, id 70630),
// LoadedLandData::geom at 0x4860 (id 18801), BSSubIndexTriShape's segments: 0x14 bytes each, triangle count at +4 and
// the "drawn" byte at +8 (ids 76788 and 76791).

#include "Ground.h"
#include "GroundMath.h"

#include <windows.h>

#include <d3d11.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace
{
	using namespace GroundMath;
	using Lines = std::vector<std::string>;

	constexpr float       kNear = 1000.0f;      // the object list: this far from the player
	constexpr float       kFar = 4000.0f;       // meshes kept for the screen rays
	constexpr std::size_t kMaxGeometry = 60000;
	constexpr std::size_t kMaxNodes = 600000;
	constexpr std::size_t kMaxList = 220;
	constexpr std::size_t kMaxDetail = 45;
	constexpr auto        kTimeLimit = std::chrono::milliseconds(2500);
	constexpr float       kLodLandDrop = 230.0f;  // how far the game's shader lowers distant land inside the loaded area

	Ground::View g_view;  // what the screen rays found, for the picture test

	std::string S(const char* a) { return a ? a : ""; }
	V3          V(const RE::NiPoint3& p) { return { p.x, p.y, p.z }; }

	std::string Lower(std::string s)
	{
		for (auto& c : s) c = c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		return s;
	}

	// ---------------------------------------------------------------- guarded reads
	// memcpy that reports unreadable memory instead of crashing (no C++ objects in here: __try)
	bool SafeCopy(void* a_to, const void* a_from, std::size_t a_size)
	{
		__try {
			std::memcpy(a_to, a_from, a_size);
			return true;
		} __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
			return false;
		}
	}

	// Runs one part of the section; an access violation inside it ends that part only.
	bool Guard(void (*a_fn)(void*), void* a_arg)
	{
		__try {
			a_fn(a_arg);
			return true;
		} __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
			return false;
		}
	}

	template <class F>
	bool Part(F&& a_fn)
	{
		return Guard([](void* p) { (*static_cast<std::remove_reference_t<F>*>(p))(); }, &a_fn);
	}

	// ---------------------------------------------------------------- forms
	std::string Plugins(const RE::TESForm* a_form)
	{
		if (!a_form) return "?";
		std::string first, last, all;
		int         n = 0;
		if (const auto arr = a_form->sourceFiles.array) {
			for (auto f : *arr) {
				if (!f) continue;
				last = std::string(f->GetFilename());
				if (first.empty()) first = last;
				all += (all.empty() ? "" : " > ") + last;
				++n;
			}
		}
		if (!n) return a_form->IsDynamicForm() ? "made while playing (by a script, DLL or the game)" : "plugin not known";
		if (n == 1) return "put here by " + first;
		return "put here by " + first + ", last changed by " + last + "  [" + all + "]";
	}

	std::string Short(const RE::TESForm* a_form)
	{
		std::string first, last;
		if (a_form) {
			if (const auto arr = a_form->sourceFiles.array) {
				for (auto f : *arr) {
					if (!f) continue;
					last = std::string(f->GetFilename());
					if (first.empty()) first = last;
				}
			}
			if (first.empty()) return a_form->IsDynamicForm() ? "made while playing" : "?";
		}
		return first == last ? first : first + " > " + last;
	}

	std::string ModelPath(RE::TESForm* a_base)
	{
		if (const auto m = a_base ? skyrim_cast<RE::TESModel*>(a_base) : nullptr) return S(m->GetModel());
		return "";
	}

	std::string EditorID(const RE::TESForm* a_form) { return a_form ? S(a_form->GetFormEditorID()) : ""; }

	// ---------------------------------------------------------------- files (which one is really used)
	struct FileInfo
	{
		bool          loose = false;
		bool          dds = false;
		Dds           d;
		std::uint64_t size = 0;
		std::string   where;  // the real path when Windows gives one that is not simply Data\...
		std::string   time;
	};

	const FileInfo& FileOf(const std::string& a_dataPath)
	{
		static std::unordered_map<std::string, FileInfo> cache;
		if (cache.size() > 5000) cache.clear();
		const auto [it, added] = cache.try_emplace(a_dataPath);
		auto& r = it->second;
		if (!added) return r;
		std::string path = a_dataPath;
		if (!path.starts_with("data\\")) path = "data\\" + path;
		const HANDLE h = ::CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (h == INVALID_HANDLE_VALUE) return r;
		r.loose = true;
		LARGE_INTEGER sz{};
		if (::GetFileSizeEx(h, &sz)) r.size = static_cast<std::uint64_t>(sz.QuadPart);
		FILETIME   ft{}, lt{};
		SYSTEMTIME st{};
		if (::GetFileTime(h, nullptr, nullptr, &ft) && ::FileTimeToLocalFileTime(&ft, &lt) && ::FileTimeToSystemTime(&lt, &st)) {
			r.time = std::format("{:04}-{:02}-{:02} {:02}:{:02}", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
		}
		char       real[1024]{};
		const auto n = ::GetFinalPathNameByHandleA(h, real, static_cast<DWORD>(sizeof(real) - 1), FILE_NAME_NORMALIZED);
		if (n > 0 && n < sizeof(real) - 1) r.where = std::string(real).starts_with("\\\\?\\") ? real + 4 : real;
		unsigned char head[148]{};
		DWORD         got = 0;
		if (::ReadFile(h, head, sizeof(head), &got, nullptr)) r.dds = ReadDds(head, got, r.d);
		::CloseHandle(h);
		return r;
	}

	std::string FileText(const std::string& a_dataPath)
	{
		const auto& f = FileOf(Lower(a_dataPath));
		if (!f.loose) return "no loose file: it comes from a BSA, or it is missing";
		return std::format("file: {}  ({} bytes, {})", f.where.empty() ? a_dataPath : f.where, f.size, f.time.empty() ? "no date" : f.time);
	}

	// ---------------------------------------------------------------- one mesh in the scene
	enum class Kind
	{
		kLand,      // the landscape of a loaded cell
		kObject,    // belongs to a placed object or an actor
		kLod,       // distant land / distant objects
		kLodWater,  // distant water
		kWater,     // under the game's water root, or drawn with the water shader
		kSky,
		kOther      // no owner: effects, decals, things a DLL adds
	};

	const char* KindName(Kind k)
	{
		switch (k) {
		case Kind::kLand: return "GROUND (landscape)";
		case Kind::kObject: return "object";
		case Kind::kLod: return "DISTANT LAND/OBJECTS (LOD)";
		case Kind::kLodWater: return "DISTANT WATER (LOD)";
		case Kind::kWater: return "WATER";
		case Kind::kSky: return "sky";
		default: return "no owner (made by the game or a DLL)";
		}
	}

	struct Geo
	{
		RE::BSGeometry*       g = nullptr;
		Kind                  kind = Kind::kOther;
		RE::TESObjectREFR*    ref = nullptr;
		RE::TESObjectCELL*    landCell = nullptr;
		int                   quad = -1;
		bool                  hidden = false;
		std::string           hiddenBy;
		V3                    c;
		float                 r = 0;
		bool                  skinned = false;
		bool                  clear = false;     // blended or cut out: you can see through (parts of) it
		bool                  twoSided = false;
		bool                  water = false;     // water shader
		bool                  lodLand = false;   // distant land: lowered by the shader inside the loaded area
		int                   casts = -1;        // the mesh's "casts a shadow" flag; -1: no shader
		bool                  decal = false;
		// the mesh, copied when a ray needs it
		bool                       tried = false, ok = false;
		std::string                why;
		std::vector<V3>            v;
		std::vector<std::uint16_t> idx;
		std::vector<std::uint32_t> segCounts;
		std::vector<std::uint8_t>  segShown;
		V3                         lo, hi;
	};

	struct Scene
	{
		RE::PlayerCharacter*                                           player = nullptr;
		V3                                                             P;
		std::vector<Geo>                                               geo;
		std::unordered_set<const void*>                                refs;  // references known to be real
		std::unordered_map<const void*, std::pair<RE::TESObjectCELL*, int>> land;
		std::size_t                                                    nodes = 0;
		bool                                                           cut = false;
		std::uint32_t                                                  newestFrame = 0;
	};

	std::string RttiName(RE::NiObject* a_obj)
	{
		const auto* r = a_obj ? a_obj->GetRTTI() : nullptr;
		return r ? S(r->GetName()) : "";
	}

	void AddGeometry(Scene& sc, RE::BSGeometry* g, Kind a_kind, RE::TESObjectREFR* a_ref, const std::string& a_hiddenBy)
	{
		if (sc.geo.size() >= kMaxGeometry) {
			sc.cut = true;
			return;
		}
		const V3    c = V(g->worldBound.center);
		const float r = g->worldBound.radius;
		if (!Finite(c) || !std::isfinite(r)) return;
		const float dx = c.x - sc.P.x, dy = c.y - sc.P.y;
		if (std::sqrt(dx * dx + dy * dy) - r > kFar) return;
		Geo o;
		o.g = g;
		o.kind = a_kind;
		o.ref = a_ref;
		o.c = c;
		o.r = r;
		o.hiddenBy = a_hiddenBy;
		if (g->GetAppCulled()) o.hiddenBy = "itself";
		o.hidden = !o.hiddenBy.empty();
		if (const auto it = sc.land.find(g); it != sc.land.end()) {
			o.kind = Kind::kLand;
			o.landCell = it->second.first;
			o.quad = it->second.second;
		}
		const auto& rt = g->GetGeometryRuntimeData();
		o.skinned = rt.skinInstance != nullptr;
		if (auto* a = rt.alphaProperty.get()) o.clear = (a->alphaFlags & 1) || (a->alphaFlags & (1 << 9));
		if (auto* p = rt.shaderProperty.get()) {
			o.twoSided = p->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kTwoSided);
			o.water = netimmerse_cast<RE::BSWaterShaderProperty*>(p) != nullptr;
			if (o.water && o.kind != Kind::kLodWater && !o.ref) o.kind = Kind::kWater;
			if (o.water) o.clear = true;
			o.lodLand = p->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kLODLandscape);
			o.casts = p->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kCastShadows) ? 1 : 0;
			o.decal = p->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kDecal, RE::BSShaderProperty::EShaderPropertyFlag::kDynamicDecal);
			sc.newestFrame = (std::max)(sc.newestFrame, p->lastAccumulatedFrameCount);
		}
		sc.geo.push_back(std::move(o));
	}

	void Walk(Scene& sc, RE::NiAVObject* a_obj, Kind a_kind, RE::TESObjectREFR* a_ref, const std::string& a_hiddenBy, int a_depth,
		const std::unordered_map<const void*, Kind>& a_roots)
	{
		if (!a_obj || a_depth > 120) return;
		if (++sc.nodes > kMaxNodes) {
			sc.cut = true;
			return;
		}
		if (const auto it = a_roots.find(a_obj); it != a_roots.end()) a_kind = it->second;
		// the owner is written on the object's own root node
		if (auto* u = REL::RelocateMember<RE::TESObjectREFR*>(a_obj, 0x0F8, 0x110); u && sc.refs.contains(u)) {
			a_ref = u;
			if (a_kind == Kind::kOther) a_kind = Kind::kObject;
		}
		if (auto* g = a_obj->AsGeometry()) {
			AddGeometry(sc, g, a_ref ? Kind::kObject : a_kind, a_ref, a_hiddenBy);
			return;
		}
		if (auto* n = a_obj->AsNode()) {
			std::string hiddenBy = a_hiddenBy;
			if (hiddenBy.empty() && n->GetAppCulled()) hiddenBy = n->name.empty() ? "a node above it" : "\"" + S(n->name.c_str()) + "\" above it";
			for (auto& ch : n->GetChildren()) {
				if (ch) Walk(sc, ch.get(), a_kind, a_ref, hiddenBy, a_depth + 1, a_roots);
			}
		}
	}

	// ---------------------------------------------------------------- mesh data
	void LoadMesh(Geo& o)
	{
		if (o.tried) return;
		o.tried = true;
		if (o.skinned) {
			o.why = "a moving body or cloth";
			return;
		}
		auto* tri = o.g->AsTriShape();
		if (!tri) {
			o.why = "particles or a special mesh";
			return;
		}
		if (o.g->AsDynamicTriShape()) {
			o.why = "its shape changes all the time";
			return;
		}
		auto* data = o.g->GetGeometryRuntimeData().rendererData;
		const auto count = tri->GetTrishapeRuntimeData();
		if (!data || !data->rawVertexData || !data->rawIndexData || !count.vertexCount || !count.triangleCount) {
			o.why = "the game keeps no readable copy of it";
			return;
		}
		std::uint64_t desc = 0;
		static_assert(sizeof(RE::BSGraphics::VertexDesc) == 8);
		if (!SafeCopy(&desc, &data->vertexDesc, 8)) {
			o.why = "unreadable";
			return;
		}
		const std::size_t stride = (desc & 0xF) * 4;
		if (!((desc >> 44) & RE::BSGraphics::Vertex::VF_VERTEX) || stride < 12) {
			o.why = "its points are stored in a form this report cannot read";
			return;
		}
		std::vector<std::uint8_t> raw(stride * count.vertexCount);
		o.idx.resize(static_cast<std::size_t>(count.triangleCount) * 3);
		if (!SafeCopy(raw.data(), data->rawVertexData, raw.size()) || !SafeCopy(o.idx.data(), data->rawIndexData, o.idx.size() * 2) ||
			!ReadPositions(raw, count.vertexCount, stride, o.v)) {
			o.why = "unreadable";
			o.v.clear();
			o.idx.clear();
			return;
		}
		for (auto i : o.idx) {
			if (i >= o.v.size()) {
				o.why = "its triangles do not fit its points";
				o.v.clear();
				o.idx.clear();
				return;
			}
		}
		const auto&  w = o.g->world;
		const auto&  m = w.rotate.entry;
		o.lo = { 1e30f, 1e30f, 1e30f };
		o.hi = { -1e30f, -1e30f, -1e30f };
		for (auto& p : o.v) {
			const V3 l = Mul(p, w.scale);
			p = { m[0][0] * l.x + m[0][1] * l.y + m[0][2] * l.z + w.translate.x, m[1][0] * l.x + m[1][1] * l.y + m[1][2] * l.z + w.translate.y,
				m[2][0] * l.x + m[2][1] * l.y + m[2][2] * l.z + w.translate.z };
			o.lo = { (std::min)(o.lo.x, p.x), (std::min)(o.lo.y, p.y), (std::min)(o.lo.z, p.z) };
			o.hi = { (std::max)(o.hi.x, p.x), (std::max)(o.hi.y, p.y), (std::max)(o.hi.z, p.z) };
		}
		// the game's own bound around the mesh must agree with what was read
		const V3 mid = Mul(Add(o.lo, o.hi), 0.5f);
		if (!Finite(mid) || Len(Sub(mid, o.c)) > o.r * 1.5f + 50.0f) {
			o.why = "what was read does not fit the game's own size for it";
			o.v.clear();
			o.idx.clear();
			return;
		}
		if (o.g->GetType().get() == RE::BSGeometry::Type::kSubIndexTriShape) {
			const auto& s = static_cast<RE::BSSubIndexTriShape*>(static_cast<RE::BSTriShape*>(tri))->GetSubIndexedTrishapeRuntimeData();
			if (s.segmentData && s.numSegments > 0 && s.numSegments <= 256) {
				std::vector<RE::SegmentData> seg(s.numSegments);
				if (SafeCopy(seg.data(), s.segmentData, seg.size() * sizeof(RE::SegmentData))) {
					for (auto& e : seg) {
						o.segCounts.push_back(e.unkTriCount);
						o.segShown.push_back(e.unkFlags);
					}
				}
			}
		}
		o.ok = true;
	}

	constexpr std::size_t kGround = static_cast<std::size_t>(-1);  // RayHit::geo: the real ground, from its height map

	bool InLoadedArea(const V3& p);

	// Where a ray meets the real ground (its height map): steps along the ray, then halves the last step.
	bool GroundHit(const V3& o, const V3& d, float a_max, float& a_t)
	{
		auto* tes = RE::TES::GetSingleton();
		if (!tes || tes->interiorCell) return false;
		auto above = [&](float t, float& a_diff) {
			RE::NiPoint3 p{ o.x + d.x * t, o.y + d.y * t, o.z + d.z * t };
			float        h = 0;
			if (!tes->GetLandHeight(p, h) || !std::isfinite(h)) return false;
			a_diff = p.z - h;
			return true;
		};
		constexpr float kStep = 48.0f;
		float           last = 0, diff = 0;
		bool            have = above(0, diff) && diff > 0;
		for (float t = kStep; t <= a_max; t += kStep) {
			float now = 0;
			if (!above(t, now)) {
				have = false;
				continue;
			}
			if (now <= 0 && have) {
				float lo = last, hi = t;
				for (int i = 0; i < 12; ++i) {
					const float mid = (lo + hi) * 0.5f;
					float       m = 0;
					if (!above(mid, m)) return false;
					(m > 0 ? lo : hi) = mid;
				}
				a_t = (lo + hi) * 0.5f;
				return true;
			}
			have = now > 0;
			last = t;
		}
		return false;
	}

	struct RayHit
	{
		std::size_t geo = 0;
		Hit         h;
		V3          at;
		bool        exact = true;     // false: only its size reaches this spot
		bool        shown = true;     // drawn: not hidden, not a switched-off LOD piece, not its back side
		bool        lowered = false;  // distant land inside the loaded area
		std::string note;
	};

	void Cast(Scene& sc, const V3& o, const V3& d, float a_max, std::vector<RayHit>& out)
	{
		for (std::size_t i = 0; i < sc.geo.size(); ++i) {
			auto& g = sc.geo[i];
			if (g.kind == Kind::kSky || !(g.r > 0) || !RaySphere(o, d, g.c, g.r * 1.05f + 1.0f)) continue;
			LoadMesh(g);
			if (!g.ok) continue;
			Hit  best;
			bool any = false;
			for (std::size_t t = 0; t + 2 < g.idx.size(); t += 3) {
				float ht;
				V3    n;
				if (!RayTriangle(o, d, g.v[g.idx[t]], g.v[g.idx[t + 1]], g.v[g.idx[t + 2]], ht, n) || ht > a_max || (any && ht >= best.t)) continue;
				any = true;
				best.t = ht;
				best.tri = static_cast<std::uint32_t>(t / 3);
				best.normal = n;
				best.front = Dot(n, d) < 0;
			}
			if (!any) continue;
			RayHit h;
			h.geo = i;
			h.h = best;
			h.at = Add(o, Mul(d, best.t));
			if (g.hidden) {
				h.shown = false;
				h.note = "HIDDEN by " + g.hiddenBy;
			}
			if (!g.segCounts.empty()) {
				const int s = SegmentOf(g.segCounts, best.tri);
				if (s >= 0 && !g.segShown[s]) {
					h.shown = false;
					h.note += (h.note.empty() ? "" : "; ") + std::string("this piece of it is switched off");
				}
			}
			if (g.lodLand && h.shown && InLoadedArea(h.at)) {
				h.lowered = true;
				h.shown = false;
				h.note += (h.note.empty() ? "" : "; ") + std::string("inside the loaded area the game's shader puts distant land 230 units lower than this");
			}
			if (!best.front && !g.twoSided) {
				h.shown = false;
				h.note += (h.note.empty() ? "" : "; ") + std::string("its back side");
			}
			out.push_back(std::move(h));
		}
		if (float t = 0; GroundHit(o, d, a_max, t)) {
			RayHit h;
			h.geo = kGround;
			h.h.t = t;
			h.h.front = true;
			h.at = Add(o, Mul(d, t));
			out.push_back(std::move(h));
		}
		std::ranges::sort(out, {}, [](const RayHit& h) { return h.h.t; });
	}

	// ---------------------------------------------------------------- textures
	const char* Placeholder(const RE::NiSourceTexture* a_tex)
	{
		auto* st = RE::BSGraphics::State::GetSingleton();
		if (!st || !a_tex) return nullptr;
		const auto& d = st->GetRuntimeData();
		if (a_tex == d.defaultTextureBlack.get()) return "the game's plain BLACK picture";
		if (a_tex == d.defaultTextureWhite.get()) return "the game's plain WHITE picture";
		if (a_tex == d.defaultTextureGrey.get()) return "the game's plain GREY picture";
		if (a_tex == d.defaultTextureNormalMap.get()) return "the game's flat surface map";
		if (a_tex == d.defaultReflectionCubeMap.get()) return "the game's plain reflection";
		if (a_tex == d.defaultHeightMap.get()) return "the game's flat height map";
		return nullptr;
	}

	// The size of a loaded picture, asked from Direct3D itself.
	bool TextureSize(void* a_resource, D3D11_TEXTURE2D_DESC& a_desc)
	{
		bool ok = false;
		Part([&] {
			ID3D11Texture2D* tex = nullptr;
			if (SUCCEEDED(static_cast<::IUnknown*>(a_resource)->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex) {
				tex->GetDesc(&a_desc);
				tex->Release();
				ok = a_desc.Width > 0 && a_desc.Height > 0;
			}
		});
		return ok;
	}

	std::string DataPath(std::string a_path)
	{
		a_path = Lower(a_path);
		if (const auto p = a_path.find("textures\\"); p != std::string::npos) return a_path.substr(p);
		return a_path.empty() ? "" : "textures\\" + a_path;
	}

	// One texture: loaded or not, its size in video memory against the file's. Sets a_bad to a plain sentence when it is wrong.
	std::string TextureLine(const std::string& a_label, RE::NiSourceTexture* a_tex, const std::string& a_wanted, bool a_mainPicture, std::string& a_bad)
	{
		auto bad = [&](std::string t) {
			if (a_bad.empty()) a_bad = std::move(t);
		};
		if (!a_tex) {
			if (a_mainPicture) bad("its " + a_label + " picture is not set");
			return std::format("{}: NOT SET{}", a_label, a_wanted.empty() ? "" : "  (it should be " + a_wanted + ")");
		}
		const std::string name = S(a_tex->name.c_str());
		std::string       line = std::format("{}: {}", a_label, name.empty() ? "(no name)" : name);
		if (const char* p = Placeholder(a_tex)) {
			line += std::string("  = ") + p;
			if (!a_wanted.empty()) line += "  (it should be " + a_wanted + ")";
			if (a_mainPicture) bad("its " + a_label + " picture is " + p + " instead of the real one");
			return line;
		}
		RE::BSGraphics::Texture rt{};
		if (!a_tex->rendererTexture || !SafeCopy(&rt, a_tex->rendererTexture, sizeof(rt)) || !rt.texture || !rt.resourceView) {
			line += "  NOT LOADED (nothing in video memory)";
			bad("its " + a_label + " picture (" + name + ") is NOT LOADED");
			return line;
		}
		std::uint32_t width = 0, height = 0;
		{
			D3D11_TEXTURE2D_DESC desc{};
			bool                 cube = false;
			if (TextureSize(rt.texture, desc)) {
				width = desc.Width;
				height = desc.Height;
				cube = (desc.MiscFlags & D3D11_RESOURCE_MISC_TEXTURECUBE) != 0;
				line += std::format("  loaded, {} x {}, {} mips, format {}{}", width, height, desc.MipLevels, static_cast<int>(desc.Format), cube ? ", cube map" : "");
			} else {
				line += "  loaded (its size could not be read)";
			}
		}
		if (!name.empty()) {
			const auto  path = DataPath(name);
			const auto& f = FileOf(path);
			if (f.loose) {
				line += "\n            " + FileText(path);
				if (f.dds) {
					line += std::format(", {} x {}, {} mips", f.d.width, f.d.height, f.d.mips);
					if (width && (f.d.width != width || f.d.height != height)) {
						line += "   <-- NOT THE SAME SIZE as what is in video memory";
						bad("its " + a_label + " picture in video memory does not have the size of its file (" + name + ")");
					}
				} else {
					line += "   <-- not a readable DDS file";
				}
			} else {
				line += "\n            " + FileText(path);
			}
			if (!a_wanted.empty() && DataPath(a_wanted) != path) line += "\n            (the mesh asks for " + a_wanted + ")";
		}
		return line;
	}

	const char* FeatureName(RE::BSShaderMaterial::Feature f)
	{
		using F = RE::BSShaderMaterial::Feature;
		switch (f) {
		case F::kDefault: return "normal";
		case F::kEnvironmentMap: return "reflective (environment map)";
		case F::kGlowMap: return "glow";
		case F::kParallax: return "parallax";
		case F::kParallaxOcc: return "parallax (occlusion)";
		case F::kMultiTexLand: return "landscape";
		case F::kMultiTexLandLODBlend: return "landscape with LOD blend";
		case F::kLODLand: return "distant land";
		case F::kLODLandNoise: return "distant land with noise";
		case F::kMultilayerParallax: return "multilayer parallax (ice)";
		case F::kTreeAnim: return "tree";
		case F::kMultiIndexTriShapeSnow: return "snow";
		case F::kLODObjectsHD: return "distant objects HD";
		default: return "other";
		}
	}

	template <std::size_t N>
	bool IsVtbl(const void* a_obj, const std::array<REL::VariantID, N>& a_id)
	{
		return *static_cast<const std::uintptr_t*>(a_obj) == REL::Relocation<std::uintptr_t>{ a_id[0] }.address();
	}

	// The shader, the material and every texture of a mesh. a_bad: what is wrong with its pictures, in words.
	Lines Material(const Geo& o, std::string& a_bad)
	{
		Lines out;
		auto* prop = o.g->GetGeometryRuntimeData().shaderProperty.get();
		if (!prop) {
			out.push_back("shader: NONE (a mesh without a shader is not drawn)");
			return out;
		}
		const std::uint64_t flags = prop->flags.underlying();
		std::string         fl;
		using F = RE::BSShaderProperty::EShaderPropertyFlag;
		for (const auto& [f, n] : std::initializer_list<std::pair<F, const char*>>{ { F::kEnvMap, "environment map" }, { F::kParallax, "parallax" }, { F::kMultiTextureLandscape, "landscape" }, { F::kLODLandscape, "distant land" },
				 { F::kLODObjects, "distant objects" }, { F::kDecal, "decal" }, { F::kDynamicDecal, "dynamic decal" }, { F::kProjectedUV, "projected (snow/moss) layer" }, { F::kRefraction, "refraction" },
				 { F::kTempRefraction, "temporary refraction" }, { F::kMultipleTextures, "multiple textures" }, { F::kSnow, "snow" }, { F::kTwoSided, "two-sided" }, { F::kVertexAlpha, "vertex alpha" },
				 { F::kWireframe, "wireframe" }, { F::kNoLODLandBlend, "no LOD blend" }, { F::kHideOnLocalMap, "hidden on local map" } }) {
			if (prop->flags.any(f)) fl += (fl.empty() ? "" : ", ") + std::string(n);
		}
		fl += (fl.empty() ? "" : ", ") + std::string(prop->flags.any(F::kCastShadows) ? "casts a shadow" : "CASTS NO SHADOW") + (prop->flags.any(F::kReceiveShadows) ? "" : ", receives no shadows") +
		      (prop->flags.any(F::kSpecular) ? ", shiny" : "");
		if (!prop->flags.any(F::kZBufferWrite)) fl += (fl.empty() ? "" : ", ") + std::string("does not write depth");
		if (!prop->flags.any(F::kZBufferTest)) fl += (fl.empty() ? "" : ", ") + std::string("ignores depth");
		out.push_back(std::format("shader: {}  alpha {:.2f}  flags {:016X}{}  last drawn in frame {}", RttiName(prop), prop->alpha, flags, fl.empty() ? "" : " (" + fl + ")", prop->lastAccumulatedFrameCount));
		if (auto* a = o.g->GetGeometryRuntimeData().alphaProperty.get()) {
			out.push_back(std::format("see-through: {}{}  (flags {:04X}, threshold {})", (a->alphaFlags & 1) ? "blended " : "", (a->alphaFlags & (1 << 9)) ? "cut out " : "", a->alphaFlags, a->alphaThreshold));
		}
		auto* mat = prop->material;
		if (!mat) {
			out.push_back("material: NONE");
			a_bad = "it has no material";
			return out;
		}
		if (netimmerse_cast<RE::BSLightingShaderProperty*>(prop)) {
			auto* m = static_cast<RE::BSLightingShaderMaterialBase*>(mat);
			out.push_back(std::format("material: {}  alpha {:.2f}  shine {:.0f} x {:.2f}  uv scale {:.2f} {:.2f}", FeatureName(m->GetFeature()), m->materialAlpha, m->specularPower, m->specularColorScale,
				m->texCoordScale[0].x, m->texCoordScale[0].y));
			using T = RE::BSTextureSet::Texture;
			auto want = [&](T t) { return m->textureSet ? S(m->textureSet->GetTexturePath(t)) : std::string(); };
			if (IsVtbl(mat, RE::VTABLE_BSLightingShaderMaterialLandscape)) {
				auto*               l = static_cast<RE::BSLightingShaderMaterialLandscape*>(m);
				const std::uint32_t n = (std::min)(l->numLandscapeTextures, 5u);
				out.push_back(TextureLine("ground layer 1", m->diffuseTexture.get(), "", true, a_bad));
				out.push_back(TextureLine("ground layer 1 surface", m->normalTexture.get(), "", false, a_bad));
				for (std::uint32_t i = 0; i < n; ++i) {
					if (!l->landscapeDiffuseTexture[i]) continue;
					out.push_back(TextureLine(std::format("ground layer {}", i + 2), l->landscapeDiffuseTexture[i].get(), "", true, a_bad));
					out.push_back(TextureLine(std::format("ground layer {} surface", i + 2), l->landscapeNormalTexture[i].get(), "", false, a_bad));
				}
				std::string ignore;
				if (l->terrainOverlayTexture) out.push_back(TextureLine("distant land picture", l->terrainOverlayTexture.get(), "", false, ignore));
				if (l->terrainNoiseTexture) out.push_back(TextureLine("distant land noise", l->terrainNoiseTexture.get(), "", false, ignore));
				return out;
			}
			out.push_back(TextureLine("colour", m->diffuseTexture.get(), want(T::kDiffuse), true, a_bad));
			out.push_back(TextureLine("surface (normal map)", m->normalTexture.get(), want(T::kNormal), false, a_bad));
			if (IsVtbl(mat, RE::VTABLE_BSLightingShaderMaterialEnvmap)) {
				auto* e = static_cast<RE::BSLightingShaderMaterialEnvmap*>(m);
				out.push_back(std::format("reflection strength: {:.2f}", e->envMapScale));
				out.push_back(TextureLine("reflection", e->envTexture.get(), want(T::kEnvironment), false, a_bad));
				out.push_back(TextureLine("reflection mask", e->envMaskTexture.get(), want(T::kMultilayer), false, a_bad));
			} else if (IsVtbl(mat, RE::VTABLE_BSLightingShaderMaterialParallax)) {
				auto* p = static_cast<RE::BSLightingShaderMaterialParallax*>(m);
				out.push_back(TextureLine("height map", p->heightTexture.get(), want(T::kHeight), false, a_bad));
			}
			for (const auto& [t, n] : std::initializer_list<std::pair<T, const char*>>{ { T::kGlowMap, "slot 3 (glow/detail)" }, { T::kHeight, "slot 4 (height)" }, { T::kEnvironment, "slot 5 (reflection)" }, { T::kMultilayer, "slot 6 (mask)" },
					 { T::kBacklightMask, "slot 8" } }) {
				if (const auto p = want(t); !p.empty()) out.push_back(std::format("the mesh's {}: {}", n, p));
			}
		} else if (netimmerse_cast<RE::BSEffectShaderProperty*>(prop)) {
			auto* m = static_cast<RE::BSEffectShaderMaterial*>(mat);
			const auto path = S(m->sourceTexturePath.c_str());
			if (path.empty() && !m->sourceTexture) out.push_back("colour: none (a plain coloured effect)");
			else out.push_back(TextureLine("colour", m->sourceTexture.get(), path, true, a_bad));
		} else if (auto* w = netimmerse_cast<RE::BSWaterShaderProperty*>(prop)) {
			(void)w;
			out.push_back("this is a water surface");
		}
		return out;
	}

	// ---------------------------------------------------------------- text for one mesh
	std::string NodePath(RE::NiAVObject* a_obj)
	{
		std::string out;
		int         n = 0;
		for (auto* p = static_cast<RE::NiAVObject*>(a_obj->parent); p && n < 7; p = p->parent, ++n) {
			out += (out.empty() ? "" : " < ") + (p->name.empty() ? RttiName(p) : "\"" + S(p->name.c_str()) + "\"");
		}
		return out;
	}

	std::string CellName(RE::TESObjectCELL* a_cell)
	{
		if (!a_cell) return "no cell";
		std::string at;
		if (a_cell->IsExteriorCell()) {
			if (auto* c = a_cell->GetCoordinates()) at = std::format(" ({}, {})", c->cellX, c->cellY);
		}
		const auto id = EditorID(a_cell);
		return std::format("{:08X}{}{}", a_cell->GetFormID(), id.empty() ? "" : " " + id, at);
	}

	std::string Name(const Geo& o)
	{
		std::string s = "\"" + S(o.g->name.c_str()) + "\"";
		if (o.kind == Kind::kLand) return std::format("the GROUND itself, cell {}, quarter {}", CellName(o.landCell), o.quad + 1);
		if (o.ref) {
			auto*      base = o.ref->GetBaseObject();
			auto       model = ModelPath(base);
			const auto slash = model.find_last_of("\\/");
			if (slash != std::string::npos) model = model.substr(slash + 1);
			const std::string nm = S(o.ref->GetName());
			return std::format("{}{} of {:08X}{}  <{}>", o.water ? "WATER " : "", s, o.ref->GetFormID(), !model.empty() ? " " + model : (nm.empty() ? "" : " " + nm), Short(o.ref));
		}
		return std::string(KindName(o.kind)) + " " + s;
	}

	void Owner(const Geo& o, Lines& out)
	{
		if (o.kind == Kind::kLand && o.landCell) {
			out.push_back(std::format("cell {}: {}", CellName(o.landCell), Plugins(o.landCell)));
			auto* land = o.landCell->GetRuntimeData().cellLand;
			if (land) out.push_back(std::format("landscape record {:08X}: {}", land->GetFormID(), Plugins(land)));
			return;
		}
		if (!o.ref) {
			out.push_back("no plugin placed this: " + std::string(KindName(o.kind)) + ".  Inside: " + NodePath(o.g));
			return;
		}
		auto* base = o.ref->GetBaseObject();
		out.push_back(std::format("object {:08X}: {}", o.ref->GetFormID(), Plugins(o.ref)));
		if (base) {
			const auto id = EditorID(base);
			const auto model = ModelPath(base);
			out.push_back(std::format("made from {:08X}{} \"{}\": {}", base->GetFormID(), id.empty() ? "" : " " + id, S(base->GetName()), Plugins(base)));
			if (!model.empty()) {
				auto m = Lower(model);
				if (!m.starts_with("meshes\\")) m = "meshes\\" + m;
				out.push_back("model " + model + "\n            " + FileText(m));
			}
		}
	}

	std::string Where(const Scene& sc, const Geo& o)
	{
		const float dx = o.c.x - sc.P.x, dy = o.c.y - sc.P.y;
		std::string t = std::format("middle {:.0f} units away, {:+.0f} from your feet, radius {:.0f}", std::sqrt(dx * dx + dy * dy), o.c.z - sc.P.z, o.r);
		if (o.ok) t += std::format("; its points run from {:+.0f} to {:+.0f}", o.lo.z - sc.P.z, o.hi.z - sc.P.z);
		else if (o.tried) t += "; mesh not read (" + o.why + ")";
		return t;
	}

	bool InLoadedArea(const V3& p)
	{
		auto* tes = RE::TES::GetSingleton();
		auto* grid = tes ? tes->gridCells : nullptr;
		if (!grid || !grid->cells || tes->interiorCell) return false;
		const auto cx = static_cast<std::int32_t>(std::floor(p.x / 4096.0f)), cy = static_cast<std::int32_t>(std::floor(p.y / 4096.0f));
		for (std::uint32_t x = 0; x < grid->length; ++x) {
			for (std::uint32_t y = 0; y < grid->length; ++y) {
				auto* c = grid->GetCell(x, y);
				if (!c || !c->IsAttached()) continue;
				const auto* e = c->GetCoordinates();
				if (e && e->cellX == cx && e->cellY == cy) return true;
			}
		}
		return false;
	}

	// ---------------------------------------------------------------- the parts of the section
	struct Ctx
	{
		Scene                                                 sc;
		Lines                                                 top, body, flags;
		std::unordered_set<std::string>                       flagged;
		std::map<std::size_t, int>                            seen;     // mesh -> screen points where it is what you see
		int                                                   ground = 0;  // screen points where the real ground is what you see
		std::vector<std::size_t>                              detail;   // meshes to describe in full
		std::chrono::steady_clock::time_point                 start;

		bool Late() const { return std::chrono::steady_clock::now() - start > kTimeLimit; }
		void Flag(std::string t)
		{
			if (flags.size() < 40 && flagged.insert(t).second) flags.push_back("    ! " + std::move(t));
		}
		void Detail(std::size_t i)
		{
			if (std::ranges::find(detail, i) == detail.end()) detail.push_back(i);
		}
	};

	// the ground meshes that really hang in the world for one quarter of a cell
	template <class F>
	void LandPieces(RE::NiAVObject* a_obj, F&& a_fn, int a_depth = 0)
	{
		if (!a_obj || a_depth > 8) return;
		if (auto* g = a_obj->AsGeometry()) {
			a_fn(g);
			return;
		}
		if (auto* n = a_obj->AsNode()) {
			for (auto& ch : n->GetChildren()) {
				if (ch) LandPieces(ch.get(), a_fn, a_depth + 1);
			}
		}
	}

	void Gather(Ctx& c)
	{
		auto& sc = c.sc;
		auto* tes = RE::TES::GetSingleton();
		auto* root = RE::Main::WorldRootNode();
		if (!tes || !root) {
			c.top.push_back("  the game's scene is not available");
			return;
		}
		sc.refs.insert(sc.player);
		tes->ForEachReferenceInRange(sc.player, 12000.0f, [&](RE::TESObjectREFR* r) {
			if (r && r->Get3D()) sc.refs.insert(r);
			return RE::BSContainer::ForEachResult::kContinue;
		});
		if (auto* grid = tes->gridCells; grid && grid->cells && !tes->interiorCell) {
			for (std::uint32_t x = 0; x < grid->length; ++x) {
				for (std::uint32_t y = 0; y < grid->length; ++y) {
					auto* cell = grid->GetCell(x, y);
					auto* land = cell ? cell->GetRuntimeData().cellLand : nullptr;
					if (!land || !land->loadedData) continue;
					for (int q = 0; q < 4; ++q) LandPieces(land->loadedData->mesh[q], [&](RE::BSGeometry* g) { sc.land[g] = { cell, q }; });
				}
			}
		}
		std::unordered_map<const void*, Kind> roots;
		if (tes->lodLandRoot) roots[static_cast<RE::NiAVObject*>(tes->lodLandRoot)] = Kind::kLod;
		if (tes->objLODWaterRoot) roots[static_cast<RE::NiAVObject*>(tes->objLODWaterRoot)] = Kind::kLodWater;
		if (auto* w = RE::TESWaterSystem::GetSingleton(); w && w->waterRoot) roots[static_cast<RE::NiAVObject*>(w->waterRoot.get())] = Kind::kWater;
		if (auto* sky = RE::Sky::GetSingleton(); sky && sky->root) roots[static_cast<RE::NiAVObject*>(sky->root.get())] = Kind::kSky;
		Walk(sc, root, Kind::kOther, nullptr, "", 0, roots);
		std::map<Kind, int> n;
		for (const auto& g : sc.geo) ++n[g.kind];
		std::string t;
		for (const auto& [k, v] : n) t += std::format("{}{} {}", t.empty() ? "" : ", ", v, KindName(k));
		c.top.push_back(std::format("  read from the running game: {} meshes within {:.0f} units ({}){}", sc.geo.size(), kFar, t, sc.cut ? "; STOPPED EARLY: too many" : ""));
	}

	void LandPart(Ctx& c)
	{
		auto&       out = c.body;
		auto*       tes = RE::TES::GetSingleton();
		const auto& P = c.sc.P;
		auto*       here = c.sc.player->GetParentCell();
		out.push_back("\n  THE LANDSCAPE UNDER YOU (is the ground of each cell loaded and shown)");
		if (!tes || !here) return;
		if (here->IsInteriorCell()) {
			out.push_back("    you are indoors: there is no landscape here");
			return;
		}
		RE::NiPoint3 pos{ P.x, P.y, P.z };
		float        h = 0;
		if (tes->GetLandHeight(pos, h)) {
			out.push_back(std::format("    the game's own ground height at your feet: {:.1f} ({:+.1f} from your feet)", h, h - P.z));
		} else {
			out.push_back("    the game gives no ground height at your feet");
		}
		auto* grid = tes->gridCells;
		if (!grid || !grid->cells) return;
		const auto cx = static_cast<std::int32_t>(std::floor(P.x / 4096.0f)), cy = static_cast<std::int32_t>(std::floor(P.y / 4096.0f));
		for (std::uint32_t x = 0; x < grid->length; ++x) {
			for (std::uint32_t y = 0; y < grid->length; ++y) {
				auto* cell = grid->GetCell(x, y);
				auto* e = cell ? cell->GetCoordinates() : nullptr;
				if (!e || std::abs(e->cellX - cx) > 1 || std::abs(e->cellY - cy) > 1) continue;
				const bool  mine = e->cellX == cx && e->cellY == cy;
				const auto& rt = cell->GetRuntimeData();
				static constexpr const char* kStates[] = { "not loaded", "unloading", "data loaded", "building 3D", "ready, not attached", "detaching", "attaching", "attached" };
				const auto  st = static_cast<unsigned>(cell->cellState.get());
				std::string water = "no water in this cell";
				if (cell->cellFlags.any(RE::TESObjectCELL::Flag::kHasWater)) {
					const float w = cell->GetExteriorWaterHeight();
					water = std::isfinite(w) ? std::format("water at height {:.0f} ({:+.0f} from your feet)", w, w - P.z) : "water without a height";
					if (mine && std::isfinite(w) && w > P.z + 5.0f) c.Flag(std::format("the water of your cell stands {:.0f} units ABOVE your feet", w - P.z));
				}
				out.push_back(std::format("    {}cell {}: {}; {}", mine ? "YOUR " : "", CellName(cell), st < 8 ? kStates[st] : "?", water));
				out.push_back("        cell record: " + Plugins(cell));
				auto* land = rt.cellLand;
				if (!land) {
					out.push_back("        NO LANDSCAPE in memory");
					if (cell->IsAttached()) c.Flag("cell " + CellName(cell) + " has no landscape in memory");
					continue;
				}
				out.push_back(std::format("        landscape record {:08X}: {}", land->GetFormID(), Plugins(land)));
				const auto hide = e->landHideFlags.underlying();
				if (hide) out.push_back(std::format("        the cell record hides these quarters of the ground: {}{}{}{}", hide & 1 ? "1 " : "", hide & 2 ? "2 " : "", hide & 4 ? "3 " : "", hide & 8 ? "4 " : ""));
				if (!land->loadedData) {
					out.push_back("        its 3D is NOT LOADED");
					if (cell->IsAttached()) c.Flag("the ground of cell " + CellName(cell) + " is not loaded");
					continue;
				}
				for (int q = 0; q < 4; ++q) {
					RE::BSGeometry* g = nullptr;
					LandPieces(land->loadedData->mesh[q], [&](RE::BSGeometry* p) {
						if (!g) g = p;
					});
					if (!g) {
						out.push_back(std::format("        quarter {}: NO MESH", q + 1));
						if (cell->IsAttached() && !(hide & (1 << q))) c.Flag(std::format("quarter {} of the ground of cell {} has no mesh", q + 1, CellName(cell)));
						continue;
					}
					std::string by;
					bool        inWorld = false;
					for (RE::NiAVObject* n = g; n; n = n->parent) {
						if (by.empty() && n->GetAppCulled()) by = n == g ? "itself" : "\"" + S(n->name.c_str()) + "\"";
						if (n == RE::Main::WorldRootNode()) inWorld = true;
					}
					std::string tex;
					if (auto* d = land->loadedData->defQuadTextures[q]) {
						tex = d->textureSet ? S(d->textureSet->textures[0].textureName.c_str()) : "no texture set";
						tex += " <" + Short(d) + ">";
					}
					int extra = 0;
					for (auto* t : land->loadedData->quadTextures[q]) {
						if (t && t->textureSet) {
							tex += (tex.empty() ? "" : ", ") + S(t->textureSet->textures[0].textureName.c_str()) + " <" + Short(t) + ">";
							++extra;
						}
					}
					out.push_back(std::format("        quarter {}: {}{}  ground textures: {}", q + 1, !inWorld ? "NOT IN THE WORLD" : (by.empty() ? "shown" : "HIDDEN by " + by), mine ? " " : "",
						tex.empty() ? "the default one" : tex));
					if (cell->IsAttached() && (!inWorld || !by.empty())) {
						c.Flag(std::format("quarter {} of the ground of cell {} is {}", q + 1, CellName(cell), inWorld ? "HIDDEN by " + by : "not attached to the world"));
					}
				}
			}
		}
	}

	std::string HitLine(const Scene& sc, const RayHit& h)
	{
		if (h.geo == kGround) return std::format("{:+6.0f} from your feet  THE REAL GROUND (from its height map)", h.at.z - sc.P.z);
		const auto& g = sc.geo[h.geo];
		return std::format("{:+6.0f} from your feet  {}{}{}", h.at.z - sc.P.z, Name(g), g.clear ? "  [see-through parts]" : "", h.note.empty() ? "" : "  [NOT DRAWN: " + h.note + "]");
	}

	void FeetPart(Ctx& c)
	{
		auto&       sc = c.sc;
		auto&       out = c.body;
		const auto& P = sc.P;
		out.push_back("\n  WHAT IS UNDER YOUR FEET, TOP TO BOTTOM (straight down through you, from +200 to -1500)");
		static constexpr struct
		{
			float       x, y;
			const char* name;
		} kSpots[] = { { 0, 0, "at your feet" }, { 0, 150, "150 units north" }, { 150, 0, "150 units east" }, { 0, -150, "150 units south" }, { -150, 0, "150 units west" } };
		for (const auto& s : kSpots) {
			if (c.Late()) {
				out.push_back("    (stopped: it was taking too long)");
				return;
			}
			std::vector<RayHit> hits;
			Cast(sc, { P.x + s.x, P.y + s.y, P.z + 200.0f }, { 0, 0, -1 }, 1700.0f, hits);
			out.push_back(std::format("    {}:", s.name));
			std::size_t n = 0;
			for (const auto& h : hits) {
				if (n++ >= 12) break;
				out.push_back("      " + HitLine(sc, h));
				if (s.x == 0 && s.y == 0 && n <= 5 && h.geo != kGround) c.Detail(h.geo);
			}
			if (hits.empty()) out.push_back("      nothing found");
		}
		std::string by;
		int         n = 0;
		for (const auto& g : sc.geo) {
			if (g.hidden || g.ok || g.kind == Kind::kSky || !(g.r > 60)) continue;
			const float dx = g.c.x - P.x, dy = g.c.y - P.y;
			if (std::sqrt(dx * dx + dy * dy) > 250 || std::fabs(g.c.z - P.z) > 40 || n >= 20) continue;
			++n;
			out.push_back(std::format("    also at foot height, by its size only (not measured): {}  ({}, radius {:.0f})", Name(g), g.tried ? g.why : "not on these lines", g.r));
		}
	}

	void ScreenPart(Ctx& c)
	{
		auto& sc = c.sc;
		auto& out = c.body;
		out.push_back("\n  WHAT YOU SEE ON THE SCREEN, SPOT BY SPOT (rays from the camera; 0% = left/top, 100% = right/bottom)");
		auto* cam = RE::Main::WorldRootNode() ? RE::Main::WorldRootCamera() : nullptr;
		if (!cam) {
			out.push_back("    no camera");
			return;
		}
		const auto& f = cam->GetRuntimeData2().viewFrustum;
		const auto& m = cam->world.rotate.entry;
		const V3    o = V(cam->world.translate);
		if (f.bOrtho || !Finite(o)) {
			out.push_back("    the camera cannot be used for this");
			return;
		}
		static constexpr float kX[] = { 0.06f, 0.20f, 0.35f, 0.50f, 0.65f, 0.80f, 0.94f };
		static constexpr float kY[] = { 0.40f, 0.50f, 0.60f, 0.70f, 0.80f, 0.90f };
		int                    empty = 0;
		for (float sy : kY) {
			for (float sx : kX) {
				if (c.Late()) {
					out.push_back("    (stopped: it was taking too long)");
					return;
				}
				const float lx = f.fLeft + sx * (f.fRight - f.fLeft);
				const float ly = f.fBottom + (1.0f - sy) * (f.fTop - f.fBottom);
				// the game's own formula: forward is the first column of the rotation, up the second, right the third
				V3          d{ m[0][0] + ly * m[0][1] + lx * m[0][2], m[1][0] + ly * m[1][1] + lx * m[1][2], m[2][0] + ly * m[2][1] + lx * m[2][2] };
				const float len = Len(d);
				if (!(len > 0)) continue;
				d = Mul(d, 1.0f / len);
				std::vector<RayHit> hits;
				Cast(sc, o, d, 6000.0f, hits);
				out.push_back(std::format("    screen {:.0f}% across, {:.0f}% down:", sx * 100, sy * 100));
				int         lines = 0;
				bool        solid = false;
				float       groundAt = -1;
				for (const auto& h : hits) {
					if (lines++ < 8) out.push_back(std::format("      {:5.0f} away, {}", h.h.t, HitLine(sc, h)));
					if (!h.shown || solid) continue;
					if (h.geo == kGround) {
						++c.ground;
						groundAt = h.h.t;
						continue;
					}
					// a mesh closer to the ground than this could be either: the height map is coarser than the meshes on it
					if (groundAt >= 0 && h.h.t - groundAt > 40.0f) {
						solid = true;
						g_view.spots.push_back({ sx, sy, "the real ground", -2 });
						continue;
					}
					const auto& g = sc.geo[h.geo];
					++c.seen[h.geo];
					if ((g.kind == Kind::kLod || g.kind == Kind::kLodWater) && !g.clear && InLoadedArea(h.at)) {
						c.Flag(std::format("{} is what you see inside the loaded area, where only real objects should be (screen {:.0f}% across, {:.0f}% down)", Name(g), sx * 100, sy * 100));
					}
					if (g.water) {
						for (const auto& u : hits) {
							const bool land = u.geo == kGround;
							if (u.shown && u.h.t > h.h.t && (land || !sc.geo[u.geo].clear) && u.h.t - h.h.t < 40.0f && std::fabs(h.at.z - sc.P.z) < 80.0f) {
								c.Flag(std::format("{} lies just ABOVE {} ({:.0f} units along your view)", Name(g), land ? "the real ground" : Name(sc.geo[u.geo]), u.h.t - h.h.t));
								break;
							}
						}
					}
					if (!g.clear) {
						solid = true;
						g_view.spots.push_back({ sx, sy, (groundAt >= 0 ? "the real ground or " : "") + Name(g), g.casts });
						if (g.kind == Kind::kObject && g.casts == 0 && !g.decal && !g.skinned && sy >= 0.5f && g_view.noShadow.size() < 12 &&
							std::ranges::none_of(g_view.noShadow, [&](const auto& e) { return e.first.get() == g.g; })) {
							g_view.noShadow.emplace_back(RE::NiPointer<RE::BSGeometry>(g.g), Name(g));
						}
					}
				}
				if (!solid && groundAt >= 0) {
					solid = true;
					g_view.spots.push_back({ sx, sy, "the real ground", -2 });
				}
				if (hits.empty()) out.push_back("      nothing within 6000 units");
				if (!solid && sy >= 0.6f && !sc.player->GetParentCell()->IsInteriorCell()) ++empty;
			}
		}
		if (empty > 0) c.Flag(std::format("at {} spots in the lower part of the screen no solid mesh was found at all (a hole, or something this report cannot measure)", empty));
		out.push_back("\n  MESHES YOU SEE, MOST OF THE SCREEN FIRST (in how many of the 42 spots; see-through ones count too)");
		std::vector<std::pair<std::size_t, int>> v(c.seen.begin(), c.seen.end());
		std::ranges::stable_sort(v, [](const auto& a, const auto& b) { return a.second > b.second; });
		if (c.ground) out.push_back(std::format("    {:>3}  the real ground", c.ground));
		for (const auto& [i, n] : v) {
			out.push_back(std::format("    {:>3}  {}{}", n, Name(sc.geo[i]), sc.geo[i].casts == 0 && !sc.geo[i].clear ? "   (casts no shadow)" : ""));
			c.Detail(i);
		}
	}

	void ListPart(Ctx& c)
	{
		auto&                    sc = c.sc;
		auto&                    out = c.body;
		std::vector<std::size_t> near_;
		for (std::size_t i = 0; i < sc.geo.size(); ++i) {
			const auto& g = sc.geo[i];
			if (g.kind == Kind::kSky || g.kind == Kind::kLand) continue;
			const float dx = g.c.x - sc.P.x, dy = g.c.y - sc.P.y;
			const float d = std::sqrt(dx * dx + dy * dy);
			if (d - g.r > kNear || g.c.z - g.r > sc.P.z + 60 || g.c.z + g.r < sc.P.z - 150) continue;
			if (g.ref && g.ref->Is(RE::FormType::ActorCharacter) && !(g.r > 60 && std::fabs(g.c.z - sc.P.z) < 40)) continue;  // bodies: only what lies at foot height
			near_.push_back(i);
		}
		std::ranges::sort(near_, {}, [&](std::size_t i) { return Len(Sub(sc.geo[i].c, sc.P)) - sc.geo[i].r; });
		out.push_back(std::format("\n  EVERYTHING DRAWN AT GROUND HEIGHT WITHIN {:.0f} UNITS ({} meshes{})", kNear, near_.size(), near_.size() > kMaxList ? std::format(", the first {} shown", kMaxList) : ""));
		std::size_t n = 0;
		for (auto i : near_) {
			if (n++ >= kMaxList) break;
			auto& g = sc.geo[i];
			if (!c.Late()) LoadMesh(g);
			std::string note;
			if (g.ok && !g.ref && !g.hidden && g.hi.z - g.lo.z < 8.0f && g.hi.x - g.lo.x > 150 && g.hi.y - g.lo.y > 150) {
				note = "   <-- a flat sheet that no plugin placed";
				if (std::fabs(g.lo.z - sc.P.z) < 80) c.Flag(std::format("a flat sheet no plugin placed, {:+.0f} from your feet: {}", g.lo.z - sc.P.z, Name(g)));
				c.Detail(i);
			}
			out.push_back(std::format("    {}{}  ({}){}", g.hidden ? "[HIDDEN by " + g.hiddenBy + "] " : "", Name(g), Where(sc, g), note));
			if ((g.kind != Kind::kObject || g.water) && !g.hidden) c.Detail(i);
		}
	}

	void DetailPart(Ctx& c)
	{
		auto& sc = c.sc;
		auto& out = c.body;
		out.push_back("\n  THESE MESHES IN FULL (who put them there, which files, are their pictures loaded)");
		std::size_t n = 0;
		for (auto i : c.detail) {
			if (n++ >= kMaxDetail) {
				out.push_back(std::format("    ({} more left out)", c.detail.size() - kMaxDetail));
				break;
			}
			const auto& g = sc.geo[i];
			Lines       l;
			std::string bad;
			if (!Part([&] {
					Owner(g, l);
					l.push_back(Where(sc, g));
					for (auto& t : Material(g, bad)) l.push_back(std::move(t));
				})) {
				l.push_back("(part of this mesh could not be read)");
			}
			out.push_back(std::format("    {}{}", Name(g), g.hidden ? "   HIDDEN by " + g.hiddenBy : ""));
			for (auto& t : l) out.push_back("        " + t);
			if (!bad.empty()) {
				out.push_back("        <-- WRONG: " + bad);
				c.Flag(Name(g) + ": " + bad);
			}
		}
		// every other mesh around you: only the ones whose pictures are wrong
		std::size_t badCount = 0, checked = 0;
		Lines       badLines;
		for (std::size_t i = 0; i < sc.geo.size(); ++i) {
			const auto& g = sc.geo[i];
			if (g.hidden || g.kind == Kind::kSky || std::ranges::find(c.detail, i) != c.detail.end()) continue;
			const float dx = g.c.x - sc.P.x, dy = g.c.y - sc.P.y;
			if (std::sqrt(dx * dx + dy * dy) - g.r > 2000.0f) continue;
			if (c.Late() && checked > 500) break;
			++checked;
			std::string bad;
			Part([&] { (void)Material(g, bad); });
			if (bad.empty()) continue;
			++badCount;
			if (badLines.size() < 60) badLines.push_back("    " + Name(g) + ": " + bad);
		}
		out.push_back(std::format("\n  OTHER MESHES WITHIN 2000 UNITS WHOSE PICTURES ARE WRONG ({} of {} checked)", badCount, checked));
		if (badLines.empty()) out.push_back("    none");
		for (auto& l : badLines) out.push_back(std::move(l));
		out.push_back(std::format("  (the newest \"last drawn in frame\" number of all meshes is {}; a mesh with an older number was not drawn in the last picture)", sc.newestFrame));
	}
}

namespace Ground
{
	View TakeView() { return std::exchange(g_view, View{}); }

	std::vector<std::string> Check(RE::PlayerCharacter* a_player)
	{
		Lines out;
		g_view = View{};
		if (!a_player || !a_player->GetParentCell()) {
			out.push_back("  the player is not in a loaded cell");
			return out;
		}
		Ctx c;
		c.start = std::chrono::steady_clock::now();
		c.sc.player = a_player;
		c.sc.P = V(a_player->GetPosition());
		c.top.push_back(std::format("  you stand at x {:.1f}  y {:.1f}  z {:.1f} in cell {}", c.sc.P.x, c.sc.P.y, c.sc.P.z, CellName(a_player->GetParentCell())));
		const std::pair<const char*, void (*)(Ctx&)> parts[] = { { "reading the scene", Gather }, { "the landscape", LandPart }, { "under your feet", FeetPart }, { "the screen", ScreenPart },
			{ "the list", ListPart }, { "the details", DetailPart } };
		for (const auto& [name, fn] : parts) {
			try {
				if (!Part([&] { fn(c); })) c.body.push_back(std::string("    (") + name + ": stopped at something the game had already freed)");
			} catch (const std::exception& e) {
				c.body.push_back(std::string("    (") + name + ": " + e.what() + ")");
			}
		}
		const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - c.start).count();
		out = std::move(c.top);
		out.push_back(std::format("  took {} ms", ms));
		out.push_back("\n  WHAT LOOKS WRONG");
		if (c.flags.empty()) out.push_back("    nothing found by these checks");
		for (auto& f : c.flags) out.push_back(std::move(f));
		for (auto& l : c.body) out.push_back(std::move(l));
		return out;
	}
}
