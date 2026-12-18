#include "PCH.h"
#include "Undone.h"

#include <filesystem>
#include <map>
#include <set>

// Snapshot 8: undone mod changes. Our own plugin-file reader (headers, groups, subrecords, zlib-compressed records),
// written for this check. Only the player's current cell and its child references are read, from each plugin that
// edits the cell. Files are opened read-only through the game's Data folder (so MO2's virtual folder works).
namespace Undone
{
	namespace
	{
		namespace fs = std::filesystem;

		// ---------------------------------------------------------------- inflate (RFC 1950/1951), for compressed records
		class Inflater
		{
		public:
			static bool Run(const std::uint8_t* a_in, std::size_t a_n, std::vector<std::uint8_t>& a_out, std::size_t a_expect)
			{
				if (a_n < 2) return false;
				Inflater z(a_in + 2, a_n - 2, a_out);  // skip the zlib header
				a_out.clear();
				a_out.reserve(a_expect);
				return z.Go() && a_out.size() == a_expect;
			}

		private:
			struct Huff
			{
				std::uint16_t count[16]{}, symbol[320]{};
			};
			Inflater(const std::uint8_t* a_in, std::size_t a_n, std::vector<std::uint8_t>& a_out) : in_(a_in), n_(a_n), out_(a_out) {}

			int Bit()
			{
				if (bitcnt_ == 0) {
					if (pos_ >= n_) { err_ = true; return 0; }
					bitbuf_ = in_[pos_++];
					bitcnt_ = 8;
				}
				const int b = bitbuf_ & 1;
				bitbuf_ >>= 1;
				--bitcnt_;
				return b;
			}
			int Bits(int a_need)
			{
				int v = 0;
				for (int i = 0; i < a_need; ++i) v |= Bit() << i;
				return v;
			}
			static void Build(Huff& h, const std::uint8_t* a_len, int a_n)
			{
				std::memset(h.count, 0, sizeof(h.count));
				for (int i = 0; i < a_n; ++i) h.count[a_len[i]]++;
				h.count[0] = 0;
				std::uint16_t offs[16]{};
				for (int i = 1; i < 16; ++i) offs[i] = offs[i - 1] + h.count[i - 1];
				for (int i = 0; i < a_n; ++i)
					if (a_len[i]) h.symbol[offs[a_len[i]]++] = static_cast<std::uint16_t>(i);
			}
			int Decode(const Huff& h)
			{
				int code = 0, first = 0, index = 0;
				for (int len = 1; len < 16; ++len) {
					code |= Bit();
					const int count = h.count[len];
					if (code - count < first) return h.symbol[index + (code - first)];
					index += count;
					first += count;
					first <<= 1;
					code <<= 1;
					if (err_) return -1;
				}
				err_ = true;
				return -1;
			}
			bool Codes(const Huff& lencode, const Huff& distcode)
			{
				static const std::uint16_t lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
				static const std::uint16_t lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
				static const std::uint16_t dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
				static const std::uint16_t dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
				for (;;) {
					int sym = Decode(lencode);
					if (sym < 0 || err_) return false;
					if (sym < 256) { out_.push_back(static_cast<std::uint8_t>(sym)); continue; }
					if (sym == 256) return true;
					sym -= 257;
					if (sym >= 29) return false;
					const int len = lbase[sym] + Bits(lext[sym]);
					const int ds = Decode(distcode);
					if (ds < 0 || ds >= 30) return false;
					const std::size_t dist = dbase[ds] + static_cast<std::size_t>(Bits(dext[ds]));
					if (dist > out_.size()) return false;
					for (int i = 0; i < len; ++i) out_.push_back(out_[out_.size() - dist]);
				}
			}
			bool Go()
			{
				int last = 0;
				do {
					last = Bit();
					const int type = Bits(2);
					if (err_) return false;
					if (type == 0) {
						bitcnt_ = 0;  // byte align
						if (pos_ + 4 > n_) return false;
						const std::size_t len = in_[pos_] | (in_[pos_ + 1] << 8);
						pos_ += 4;
						if (pos_ + len > n_) return false;
						out_.insert(out_.end(), in_ + pos_, in_ + pos_ + len);
						pos_ += len;
					} else if (type == 1) {
						static Huff lfix, dfix;
						static bool built = false;
						if (!built) {
							std::uint8_t l[288];
							for (int i = 0; i < 144; ++i) l[i] = 8;
							for (int i = 144; i < 256; ++i) l[i] = 9;
							for (int i = 256; i < 280; ++i) l[i] = 7;
							for (int i = 280; i < 288; ++i) l[i] = 8;
							Build(lfix, l, 288);
							std::uint8_t d[30];
							for (auto& x : d) x = 5;
							Build(dfix, d, 30);
							built = true;
						}
						if (!Codes(lfix, dfix)) return false;
					} else if (type == 2) {
						static const std::uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
						const int nlen = Bits(5) + 257, ndist = Bits(5) + 1, ncode = Bits(4) + 4;
						if (nlen > 286 || ndist > 30) return false;
						std::uint8_t lengths[320]{};
						for (int i = 0; i < ncode; ++i) lengths[order[i]] = static_cast<std::uint8_t>(Bits(3));
						Huff lencode, distcode;
						Build(lencode, lengths, 19);
						int index = 0;
						while (index < nlen + ndist) {
							int sym = Decode(lencode);
							if (sym < 0) return false;
							if (sym < 16) { lengths[index++] = static_cast<std::uint8_t>(sym); continue; }
							int len = 0, rep = 0;
							if (sym == 16) {
								if (index == 0) return false;
								len = lengths[index - 1];
								rep = 3 + Bits(2);
							} else if (sym == 17) rep = 3 + Bits(3);
							else rep = 11 + Bits(7);
							if (index + rep > nlen + ndist) return false;
							while (rep--) lengths[index++] = static_cast<std::uint8_t>(len);
						}
						Build(lencode, lengths, nlen);
						Build(distcode, lengths + nlen, ndist);
						if (!Codes(lencode, distcode)) return false;
					} else return false;
				} while (!last && !err_);
				return !err_;
			}

			const std::uint8_t*        in_;
			std::size_t                n_, pos_ = 0;
			std::vector<std::uint8_t>& out_;
			int                        bitbuf_ = 0, bitcnt_ = 0;
			bool                       err_ = false;
		};

		// ---------------------------------------------------------------- plugin records
		struct Record
		{
			char                         type[5]{};
			std::uint32_t                flags = 0;
			std::uint32_t                localID = 0;
			std::vector<std::uint8_t>    data;  // decompressed subrecord data
		};

		struct Sub
		{
			std::string                 type;
			const std::uint8_t*         p = nullptr;
			std::size_t                 n = 0;
		};

		std::vector<Sub> Subs(const Record& a_r)
		{
			std::vector<Sub> out;
			std::size_t      i = 0, extra = 0;
			const auto&      d = a_r.data;
			while (i + 6 <= d.size()) {
				std::string t(reinterpret_cast<const char*>(&d[i]), 4);
				std::size_t n = d[i + 4] | (d[i + 5] << 8);
				i += 6;
				if (t == "XXXX" && n == 4 && i + 4 <= d.size()) {
					std::memcpy(&extra, &d[i], 4);
					i += 4;
					continue;
				}
				if (extra) { n = extra; extra = 0; }
				if (i + n > d.size()) break;
				out.push_back({ t, &d[i], n });
				i += n;
			}
			return out;
		}

		struct Plugin
		{
			std::string              name;
			std::vector<std::string> masters;
			std::ifstream            f;
			std::uint64_t            size = 0;
		};

		bool ReadAt(std::ifstream& f, std::uint64_t a_at, void* a_out, std::size_t a_n)
		{
			f.clear();
			f.seekg(static_cast<std::streamoff>(a_at));
			f.read(static_cast<char*>(a_out), static_cast<std::streamsize>(a_n));
			return static_cast<std::size_t>(f.gcount()) == a_n;
		}

		bool OpenPlugin(Plugin& p)
		{
			p.f.open(fs::path("Data") / p.name, std::ios::binary);
			if (!p.f) return false;
			p.f.seekg(0, std::ios::end);
			p.size = static_cast<std::uint64_t>(p.f.tellg());
			std::uint8_t h[24]{};
			if (!ReadAt(p.f, 0, h, 24) || std::memcmp(h, "TES4", 4) != 0) return false;
			std::uint32_t len = 0;
			std::memcpy(&len, h + 4, 4);
			Record tes4;
			tes4.data.resize(len);
			if (!ReadAt(p.f, 24, tes4.data.data(), len)) return false;
			for (const auto& s : Subs(tes4))
				if (s.type == "MAST") p.masters.emplace_back(reinterpret_cast<const char*>(s.p), strnlen(reinterpret_cast<const char*>(s.p), s.n));
			return true;
		}

		bool LoadRecord(Plugin& p, std::uint64_t a_at, Record& r)
		{
			std::uint8_t h[24]{};
			if (!ReadAt(p.f, a_at, h, 24)) return false;
			std::memcpy(r.type, h, 4);
			std::uint32_t size = 0;
			std::memcpy(&size, h + 4, 4);
			std::memcpy(&r.flags, h + 8, 4);
			std::memcpy(&r.localID, h + 12, 4);
			std::vector<std::uint8_t> raw(size);
			if (size && !ReadAt(p.f, a_at + 24, raw.data(), size)) return false;
			if (r.flags & 0x00040000) {
				if (size < 4) return false;
				std::uint32_t full = 0;
				std::memcpy(&full, raw.data(), 4);
				if (full > 64u * 1024 * 1024 || !Inflater::Run(raw.data() + 4, raw.size() - 4, r.data, full)) return false;
			} else {
				r.data = std::move(raw);
			}
			return true;
		}

		// Finds the CELL record with a_local inside [a_from, a_to) and returns its offset and the offset of its
		// children group (type 6, label = cell id). Groups of other cells' children are skipped whole.
		bool FindCell(Plugin& p, std::uint64_t a_from, std::uint64_t a_to, std::uint32_t a_local, std::uint64_t& a_cellAt, std::uint64_t& a_childrenAt, std::uint64_t& a_childrenEnd, int a_depth = 0)
		{
			std::uint64_t at = a_from;
			while (at + 24 <= a_to) {
				std::uint8_t h[24]{};
				if (!ReadAt(p.f, at, h, 24)) return false;
				std::uint32_t size = 0, label = 0, gtype = 0;
				std::memcpy(&size, h + 4, 4);
				if (std::memcmp(h, "GRUP", 4) == 0) {
					std::memcpy(&label, h + 8, 4);
					std::memcpy(&gtype, h + 12, 4);
					if (size < 24) return false;
					if (gtype == 6) {
						if (label == a_local && a_cellAt) {
							a_childrenAt = at + 24;
							a_childrenEnd = at + size;
							return true;
						}
					} else if (gtype != 7 && gtype != 8 && gtype != 9 && gtype != 10 && a_depth < 6) {
						if (FindCell(p, at + 24, at + size, a_local, a_cellAt, a_childrenAt, a_childrenEnd, a_depth + 1)) return true;
						if (a_cellAt && a_childrenAt) return true;
					}
					at += size;
				} else {
					std::uint32_t id = 0;
					std::memcpy(&id, h + 12, 4);
					if (std::memcmp(h, "CELL", 4) == 0 && id == a_local) a_cellAt = at;
					else if (a_cellAt && !a_childrenAt && std::memcmp(h, "CELL", 4) == 0) return true;  // cell with no children group
					at += 24 + size;
				}
			}
			return false;
		}

		void ChildRecords(Plugin& p, std::uint64_t a_from, std::uint64_t a_to, std::vector<std::uint64_t>& a_out, int a_depth = 0)
		{
			std::uint64_t at = a_from;
			while (at + 24 <= a_to) {
				std::uint8_t h[24]{};
				if (!ReadAt(p.f, at, h, 24)) return;
				std::uint32_t size = 0;
				std::memcpy(&size, h + 4, 4);
				if (std::memcmp(h, "GRUP", 4) == 0) {
					if (size < 24) return;
					if (a_depth < 3) ChildRecords(p, at + 24, at + size, a_out, a_depth + 1);
					at += size;
				} else {
					if (std::memcmp(h, "REFR", 4) == 0 || std::memcmp(h, "ACHR", 4) == 0 || std::memcmp(h, "PGRE", 4) == 0 || std::memcmp(h, "PHZD", 4) == 0)
						a_out.push_back(at);
					at += 24 + size;
				}
			}
		}

		// top-level group of a type ("CELL", "WRLD"): [start, end)
		bool TopGroup(Plugin& p, const char* a_type, std::uint64_t& a_start, std::uint64_t& a_end)
		{
			std::uint8_t h[24]{};
			if (!ReadAt(p.f, 0, h, 24)) return false;
			std::uint32_t size = 0;
			std::memcpy(&size, h + 4, 4);
			std::uint64_t at = 24 + size;
			while (at + 24 <= p.size) {
				if (!ReadAt(p.f, at, h, 24)) return false;
				std::memcpy(&size, h + 4, 4);
				if (size < 24) return false;
				if (std::memcmp(h, "GRUP", 4) == 0 && std::memcmp(h + 8, a_type, 4) == 0) {
					a_start = at + 24;
					a_end = at + size;
					return true;
				}
				at += size;
			}
			return false;
		}

		// ---------------------------------------------------------------- form ids: file-local <-> runtime
		const RE::TESFile* FileByName(const std::string& a_name)
		{
			const auto dh = RE::TESDataHandler::GetSingleton();
			if (const auto f = dh->LookupLoadedModByName(a_name)) return f;
			return dh->LookupLoadedLightModByName(a_name);
		}

		std::uint32_t Runtime(const Plugin& p, const RE::TESFile* a_self, std::uint32_t a_local)
		{
			if (!a_local) return 0;
			const auto           mi = a_local >> 24;
			const RE::TESFile*   owner = mi < p.masters.size() ? FileByName(p.masters[mi]) : a_self;
			if (!owner) return 0x80000000u | a_local;  // master not loaded: keep it distinct
			if (owner->IsLight()) return 0xFE000000u | (static_cast<std::uint32_t>(owner->GetSmallFileCompileIndex()) << 12) | (a_local & 0xFFF);
			return (static_cast<std::uint32_t>(owner->GetCompileIndex()) << 24) | (a_local & 0xFFFFFF);
		}

		std::uint32_t Local(const Plugin& p, const RE::TESFile* a_self, const RE::TESFile* a_owner, std::uint32_t a_runtime)
		{
			const auto low = a_owner->IsLight() ? (a_runtime & 0xFFF) : (a_runtime & 0xFFFFFF);
			if (a_owner == a_self) return (static_cast<std::uint32_t>(p.masters.size()) << 24) | low;
			const std::string on(a_owner->GetFilename());
			for (std::size_t i = 0; i < p.masters.size(); ++i)
				if (_stricmp(p.masters[i].c_str(), on.c_str()) == 0) return (static_cast<std::uint32_t>(i) << 24) | low;
			return 0;
		}

		std::string Hex(std::uint32_t v) { return std::format("{:08X}", v); }

		std::string FormText(std::uint32_t a_id)
		{
			if (!a_id) return "none";
			if (a_id & 0x80000000u && (a_id >> 24) != 0xFE) return std::format("{:08X} (master not loaded)", a_id & 0x7FFFFFFF);
			std::string s = Hex(a_id);
			if (const auto form = RE::TESForm::LookupByID(a_id)) {
				const char* name = form->GetName();
				const char* edid = form->GetFormEditorID();
				if (name && *name) s += std::format(" '{}'", name);
				else if (edid && *edid) s += std::format(" [{}]", edid);
			}
			return s;
		}

		// ---------------------------------------------------------------- fields
		struct Field
		{
			std::string value;    // comparable text (form ids already runtime)
			float       x = 0, y = 0, z = 0;
			bool        hasPos = false;
		};
		using Fields = std::map<std::string, Field>;

		std::uint32_t U32(const Sub& s, std::size_t at = 0)
		{
			std::uint32_t v = 0;
			if (s.n >= at + 4) std::memcpy(&v, s.p + at, 4);
			return v;
		}
		float F32(const Sub& s, std::size_t at)
		{
			float v = 0;
			if (s.n >= at + 4) std::memcpy(&v, s.p + at, 4);
			return v;
		}
		std::string Raw(const Sub& s)
		{
			std::string h;
			for (std::size_t i = 0; i < s.n && i < 96; ++i) h += std::format("{:02X}", s.p[i]);
			return h;
		}

		Fields CellFields(const Record& r, const Plugin& p, const RE::TESFile* self)
		{
			Fields f;
			auto form = [&](const char* name, const Sub& s) { f[name].value = FormText(Runtime(p, self, U32(s))); };
			for (const auto& s : Subs(r)) {
				if (s.type == "DATA") f["cell flags"].value = s.n >= 2 ? std::format("{:04X}", s.p[0] | (s.p[1] << 8)) : std::format("{:02X}", s.n ? s.p[0] : 0);
				else if (s.type == "XCLL") f["lighting values"].value = Raw(s);
				else if (s.type == "LTMP") form("lighting template", s);
				else if (s.type == "XCLW") f["water height"].value = std::format("{:g}", F32(s, 0));
				else if (s.type == "XCWT") form("water type", s);
				else if (s.type == "XCIM") form("image space", s);
				else if (s.type == "XCMO") form("music", s);
				else if (s.type == "XCAS") form("acoustic space", s);
				else if (s.type == "XLCN") form("location", s);
				else if (s.type == "XEZN") form("encounter zone", s);
				else if (s.type == "XOWN") form("owner", s);
				else if (s.type == "XCLR") f["regions"].value = Raw(s);
			}
			return f;
		}

		Fields RefFields(const Record& r, const Plugin& p, const RE::TESFile* self)
		{
			Fields f;
			auto form = [&](const char* name, const Sub& s) { f[name].value = FormText(Runtime(p, self, U32(s))); };
			f["disabled flag"].value = (r.flags & 0x800) ? "initially disabled" : "enabled";
			f["deleted flag"].value = (r.flags & 0x20) ? "DELETED" : "not deleted";
			for (const auto& s : Subs(r)) {
				if (s.type == "NAME") form("base object", s);
				else if (s.type == "DATA" && s.n >= 24) {
					auto& pos = f["position"];
					pos.x = F32(s, 0); pos.y = F32(s, 4); pos.z = F32(s, 8);
					pos.hasPos = true;
					pos.value = std::format("{:.0f}, {:.0f}, {:.0f}", pos.x, pos.y, pos.z);
					f["rotation"].value = std::format("{:.3f}, {:.3f}, {:.3f}", F32(s, 12), F32(s, 16), F32(s, 20));
				} else if (s.type == "XTEL" && s.n >= 28) {
					f["door destination"].value = FormText(Runtime(p, self, U32(s))) + std::format(" at {:.0f}, {:.0f}, {:.0f}", F32(s, 4), F32(s, 8), F32(s, 12));
				} else if (s.type == "XESP" && s.n >= 5) {
					f["enable parent"].value = FormText(Runtime(p, self, U32(s))) + ((s.p[4] & 1) ? " (opposite)" : "");
				} else if (s.type == "XSCL") f["scale"].value = std::format("{:g}", F32(s, 0));
				else if (s.type == "XLOC") f["lock"].value = s.n ? std::format("level {}", s.p[0]) + (s.n >= 8 ? " key " + FormText(Runtime(p, self, U32(s, 4))) : "") : "";
				else if (s.type == "XOWN") form("owner", s);
				else if (s.type == "XEZN") form("encounter zone", s);
				else if (s.type == "XLKR" && s.n >= 8) f["linked reference"].value += FormText(Runtime(p, self, U32(s, 4))) + "; ";
				else if (s.type == "XNDP" && s.n >= 4) form("navmesh door link", s);
			}
			return f;
		}

		bool Major(const std::string& a_field, const std::string& a_a, const std::string& a_b, const Field* fa, const Field* fb)
		{
			if (a_field == "position" && fa && fb && fa->hasPos && fb->hasPos) {
				const float dx = fa->x - fb->x, dy = fa->y - fb->y, dz = fa->z - fb->z;
				return dx * dx + dy * dy + dz * dz >= 64.0f * 64.0f;
			}
			(void)a_a;
			(void)a_b;
			static const std::set<std::string> major = { "base object", "door destination", "enable parent", "disabled flag", "deleted flag", "lighting template",
				"water type", "location", "navmesh door link", "cell flags" };
			return major.count(a_field) > 0;
		}

		bool ToolMade(const std::string& a_name)
		{
			std::string n = a_name;
			std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return n == "occlusion.esp" || n.rfind("dyndolod", 0) == 0 || n == "synthesis.esp";
		}

		bool Regenerated(const std::string& a_name)
		{
			std::string n = a_name;
			std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return n.find("bashed patch") != std::string::npos || n.find("smashed patch") != std::string::npos || n.find("merged patch") != std::string::npos ||
			       n.rfind("zmerge", 0) == 0;
		}

		struct Version
		{
			std::string plugin;
			Fields      fields;
		};

		// One object (the cell or a reference) across the plugins that edit it, oldest first.
		void Analyze(const std::string& a_title, const std::vector<Version>& a_v, std::vector<Line>& a_out, int& a_major, int& a_minor)
		{
			if (a_v.size() < 2) return;
			std::set<std::string> names;
			for (const auto& v : a_v)
				for (const auto& [k, _] : v.fields) names.insert(k);
			std::vector<std::string> found;
			const auto& win = a_v.back();
			const auto& orig = a_v.front();
			auto val = [](const Version& v, const std::string& k) -> const Field* {
				const auto it = v.fields.find(k);
				return it == v.fields.end() ? nullptr : &it->second;
			};
			auto text = [](const Field* f) { return f ? f->value : std::string("(not set)"); };
			for (const auto& k : names) {
				const Field* w = val(win, k);
				const Field* o = val(orig, k);
				const auto   wv = text(w), ov = text(o);
				if (wv == ov) {
					// REVERTED: an earlier mod changed it, the winner puts the original back
					std::string undone;
					std::string modValue;
					const Field* modField = nullptr;
					for (std::size_t i = 1; i + 1 < a_v.size(); ++i) {
						const auto* m = val(a_v[i], k);
						if (text(m) != ov) { undone = a_v[i].plugin; modValue = text(m); modField = m; }
					}
					if (undone.empty()) continue;
					const bool major = Major(k, wv, modValue, w, modField);
					(major ? a_major : a_minor)++;
					found.push_back(std::format("  REVERTED ({}) {}: {} puts back {}'s value ({}), undoing {} ({}){}", major ? "major" : "minor", k, win.plugin, orig.plugin, wv,
						undone, modValue, major ? "   <--" : ""));
					found.push_back(Regenerated(win.plugin) ? std::format("    what to do: rerun the tool that made {} (it was built before {} was added or changed)", win.plugin, undone) :
					                                          std::format("    what to do: move {} above {} in the load order, or use a patch made for both (unless {} undoes it on purpose)",
					                                              win.plugin, undone, win.plugin));
				} else {
					// OUTDATED: the winner carries an older mod's value over a newer mod's change
					std::size_t from = 0;
					bool        haveFrom = false;
					for (std::size_t i = 0; i + 1 < a_v.size(); ++i)
						if (text(val(a_v[i], k)) == wv) { from = i; haveFrom = true; }
					if (!haveFrom || from == 0) continue;  // the winner's own value, or the original
					std::string newer, newerValue;
					const Field* newerField = nullptr;
					for (std::size_t i = from + 1; i + 1 < a_v.size(); ++i) {
						const auto* m = val(a_v[i], k);
						if (text(m) != wv) { newer = a_v[i].plugin; newerValue = text(m); newerField = m; }
					}
					if (newer.empty()) continue;
					const bool major = Major(k, wv, newerValue, w, newerField);
					(major ? a_major : a_minor)++;
					found.push_back(std::format("  OUTDATED ({}) {}: {} carries {}'s older value ({}), undoing {} ({}){}", major ? "major" : "minor", k, win.plugin, a_v[from].plugin, wv,
						newer, newerValue, major ? "   <--" : ""));
					found.push_back(Regenerated(win.plugin) ? std::format("    what to do: rerun the tool that made {} so it picks up {}", win.plugin, newer) :
					                                          std::format("    what to do: move {} above {} in the load order, or make a patch that keeps {}'s change", win.plugin, newer, newer));
				}
			}
			if (found.empty()) return;
			a_out.push_back({ true, a_title });
			std::string chain = "    edited by (load order): ";
			for (std::size_t i = 0; i < a_v.size(); ++i) chain += (i ? " > " : "") + a_v[i].plugin;
			a_out.push_back({ false, chain });
			for (auto& l : found) a_out.push_back({ false, std::move(l) });
		}
	}

	std::vector<Line> Check(RE::TESObjectCELL* a_cell)
	{
		std::vector<Line> out;
		if (!a_cell || !a_cell->sourceFiles.array || a_cell->sourceFiles.array->empty()) {
			out.push_back({ false, "  (no current cell, or it has no plugin list)" });
			return out;
		}
		const auto dh = RE::TESDataHandler::GetSingleton();
		const RE::TESFile* owner = (*a_cell->sourceFiles.array)[0];
		const auto         cellID = a_cell->GetFormID();
		const bool         interior = a_cell->IsInteriorCell();

		// plugins in load order (the array is already in load order), tool-made ones left out
		std::vector<const RE::TESFile*> files;
		std::vector<std::string>        skipped;
		for (const auto f : *a_cell->sourceFiles.array) {
			if (!f) continue;
			const std::string n(f->GetFilename());
			if (ToolMade(n)) skipped.push_back(n);
			else files.push_back(f);
		}
		out.push_back({ false, std::format("  cell {} '{}' ({}) is in {} plugin(s): checked {}{}", Hex(cellID), a_cell->GetName() ? a_cell->GetName() : "",
										 interior ? "interior" : "exterior", a_cell->sourceFiles.array->size(), files.size(),
										 skipped.empty() ? std::string() : ", left out as tool-made: " + [&] { std::string s; for (auto& x : skipped) s += (s.empty() ? "" : ", ") + x; return s; }()) });
		if (files.size() < 2) {
			out.push_back({ false, "  only one plugin edits this cell: nothing can be undone here" });
			return out;
		}

		std::vector<Version>                        cellV;
		std::map<std::uint32_t, std::vector<Version>> refV;
		std::vector<std::uint32_t>                  refOrder;
		int                                         unread = 0;
		for (const auto f : files) {
			Plugin p;
			p.name = std::string(f->GetFilename());
			if (!OpenPlugin(p)) { ++unread; out.push_back({ false, "  could not read " + p.name }); continue; }
			const auto local = Local(p, f, owner, cellID);
			std::uint64_t gs = 0, ge = 0, cellAt = 0, childAt = 0, childEnd = 0;
			bool          ok = TopGroup(p, interior ? "CELL" : "WRLD", gs, ge) && FindCell(p, gs, ge, local, cellAt, childAt, childEnd);
			if (!ok && !cellAt && !interior) {
				// exterior cells can also sit in the persistent cell of the world: try the CELL group too
				if (TopGroup(p, "CELL", gs, ge)) FindCell(p, gs, ge, local, cellAt, childAt, childEnd);
			}
			if (!cellAt) { out.push_back({ false, "  " + p.name + ": cell record not found in the file" }); continue; }
			Record cr;
			if (LoadRecord(p, cellAt, cr)) cellV.push_back({ p.name, CellFields(cr, p, f) });
			if (childAt) {
				std::vector<std::uint64_t> at;
				ChildRecords(p, childAt, childEnd, at);
				for (const auto a : at) {
					Record rr;
					if (!LoadRecord(p, a, rr)) continue;
					const auto id = Runtime(p, f, rr.localID);
					if (!refV.count(id)) refOrder.push_back(id);
					refV[id].push_back({ p.name, RefFields(rr, p, f) });
				}
			}
		}
		(void)dh;

		int major = 0, minor = 0;
		std::vector<Line> found;
		Analyze(std::format("CELL {} '{}'", Hex(cellID), a_cell->GetName() ? a_cell->GetName() : ""), cellV, found, major, minor);
		int multi = 0;
		for (const auto id : refOrder) {
			const auto& v = refV[id];
			if (v.size() < 2) continue;
			++multi;
			std::string title = "REF " + Hex(id);
			if (const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id)) {
				if (const auto base = ref->GetBaseObject()) {
					const char* n = base->GetName();
					title += std::format(" base {} '{}'", Hex(base->GetFormID()), n && *n ? n : (base->GetFormEditorID() ? base->GetFormEditorID() : ""));
				}
			}
			Analyze(title, v, found, major, minor);
		}
		out.push_back({ false, std::format("  {} reference(s) in this cell are edited by two or more of these plugins; {} major and {} minor undone change(s) found",
										 multi, major, minor) });
		if (major + minor == 0) out.push_back({ false, "  no mod change in this cell is undone by a later plugin" });
		if (!interior) out.push_back({ false, "  (outdoors: persistent references are stored in the worldspace's persistent cell and are not part of this check)" });
		out.push_back({ false, "  REVERTED = the winning plugin puts back the original (usually vanilla) value after another mod changed it." });
		out.push_back({ false, "  OUTDATED = the winning plugin carries an older mod's value, so a newer mod's change is lost." });
		out.push_back({ false, "  Major = doors leading elsewhere, objects swapped, moved far, enabled/disabled, lighting template, water, location." });
		for (auto& l : found) out.push_back(std::move(l));
		return out;
	}
}
