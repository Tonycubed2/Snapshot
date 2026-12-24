// Snapshot 11: what is drawn around the player (see Scene.h).

#include "Scene.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <map>

namespace
{
	constexpr float kRadius = 1500.0f;  // objects with their 3D loaded within this distance
	constexpr float kLow = 30.0f;       // the player's spot: from just above the feet ...
	constexpr float kHigh = 200.0f;     // ... to above the head

	std::string S(const char* a) { return a ? a : ""; }

	std::string Plugins(const RE::TESForm* a_form)
	{
		std::string out;
		const auto  arr = a_form ? a_form->sourceFiles.array : nullptr;
		if (arr) {
			for (auto f : *arr) {
				if (f) out += (out.empty() ? "" : " > ") + std::string(f->GetFilename());
			}
		}
		if (out.empty()) out = a_form && a_form->IsDynamicForm() ? "created in game" : "?";
		return out;
	}

	std::string Model(RE::TESBoundObject* a_base)
	{
		if (const auto m = a_base ? skyrim_cast<RE::TESModel*>(a_base) : nullptr) return S(m->GetModel());
		return "";
	}

	std::string Texture(RE::BSGeometry* a_geo)
	{
		auto* prop = a_geo->GetGeometryRuntimeData().shaderProperty.get();
		if (auto* l = netimmerse_cast<RE::BSLightingShaderProperty*>(prop)) {
			auto* mat = static_cast<RE::BSLightingShaderMaterialBase*>(l->material);
			if (mat && mat->textureSet) return S(mat->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse));
		}
		if (auto* e = netimmerse_cast<RE::BSEffectShaderProperty*>(prop)) {
			auto* mat = static_cast<RE::BSEffectShaderMaterial*>(e->material);
			if (mat) return "(effect) " + S(mat->sourceTexturePath.c_str());
		}
		return "";
	}

	bool HasCollision(RE::NiAVObject* a_obj, int a_depth = 0)
	{
		if (!a_obj || a_depth > 40) return false;
		if (a_obj->GetCollisionObject()) return true;
		if (auto* node = a_obj->AsNode()) {
			for (auto& child : node->GetChildren()) {
				if (HasCollision(child.get(), a_depth + 1)) return true;
			}
		}
		return false;
	}

	struct Piece
	{
		std::string   name, texture;
		RE::NiPoint3  center;
		float         radius = 0;
		bool          culled = false;
	};

	struct Obj
	{
		RE::TESObjectREFR* ref = nullptr;
		std::string        model, plugins, basePlugins;
		bool               collision = false;
		float              dist = 0;
		std::vector<Piece> pieces;
	};
}

namespace Scene
{
	std::vector<std::string> Check(RE::PlayerCharacter* a_player)
	{
		std::vector<std::string> out;
		if (!a_player || !a_player->GetParentCell()) {
			out.push_back("  the player is not in a loaded cell");
			return out;
		}
		const auto P = a_player->GetPosition();
		out.push_back(std::format("  player at x {:.1f}  y {:.1f}  z {:.1f}; the player's spot below is z {:.0f} to {:.0f} (feet +{:.0f} to +{:.0f})", P.x, P.y, P.z,
			P.z + kLow, P.z + kHigh, kLow, kHigh));
		if (auto* cam = RE::PlayerCamera::GetSingleton(); cam && cam->cameraRoot) {
			const auto c = cam->cameraRoot->world.translate;
			out.push_back(std::format("  camera at x {:.1f}  y {:.1f}  z {:.1f} ({:+.0f} units above the feet)", c.x, c.y, c.z, c.z - P.z));
		}
		if (auto* pick = RE::CrosshairPickData::GetSingleton()) {
			const auto t = pick->target.get();
			if (t) {
				const auto base = t->GetBaseObject();
				out.push_back(std::format("  crosshair on: {:08X} <{}>  base {:08X}  model {}", t->GetFormID(), Plugins(t.get()), base ? base->GetFormID() : 0u,
					Model(base)));
				// (12) its lock, owner and open state: a door you cannot open (locked by a script at run time, not by any
				// plugin) shows here with the lock the save holds
				std::string lockText = "no lock";
				if (auto* lock = t->GetLock()) {
					static constexpr const char* kLevels[] = { "Novice", "Apprentice", "Adept", "Expert", "Master", "Requires Key" };
					const auto level = static_cast<int>(lock->baseLevel);
					lockText = std::format("lock {} level {} ({}), key {:08X}", lock->IsLocked() ? "LOCKED" : "unlocked", level,
						level >= 0 && level < 6 ? kLevels[level] : (level == -1 ? "none" : "?"), lock->key ? lock->key->GetFormID() : 0u);
				}
				const auto* own = t->GetOwner();
				const auto* ownHere = t->extraList.GetOwner();
				std::string open;
				if (base && base->Is(RE::FormType::Door)) {
					switch (RE::BGSOpenCloseForm::GetOpenState(t.get())) {
					case RE::BGSOpenCloseForm::OPEN_STATE::kOpen: open = ", open"; break;
					case RE::BGSOpenCloseForm::OPEN_STATE::kOpening: open = ", opening"; break;
					case RE::BGSOpenCloseForm::OPEN_STATE::kClosing: open = ", closing"; break;
					default: open = ", closed"; break;
					}
				}
				out.push_back(std::format("    {}{}; owner {:08X} {} ({}){}", lockText, open, own ? own->GetFormID() : 0u, own ? own->GetName() : "none",
					ownHere ? "its own" : "the cell's", t->IsDisabled() ? "; DISABLED" : ""));
			} else {
				out.push_back("  crosshair on: nothing that can be activated");
			}
		}

		std::vector<Obj> objs;
		if (auto* tes = RE::TES::GetSingleton()) {
			tes->ForEachReferenceInRange(a_player, kRadius, [&](RE::TESObjectREFR* a_r) {
				if (!a_r) return RE::BSContainer::ForEachResult::kContinue;
				auto& r = *a_r;
				if (&r == a_player) return RE::BSContainer::ForEachResult::kContinue;
				auto* root = r.Get3D();
				if (!root || r.IsDisabled()) return RE::BSContainer::ForEachResult::kContinue;
				Obj o;
				o.ref = &r;
				const auto base = r.GetBaseObject();
				o.model = Model(base);
				o.plugins = Plugins(&r);
				o.basePlugins = Plugins(base);
				o.collision = HasCollision(root);
				o.dist = r.GetPosition().GetDistance(P);
				RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) {
					Piece p;
					p.name = S(g->name.c_str());
					p.texture = Texture(g);
					p.center = g->worldBound.center;
					p.radius = g->worldBound.radius;
					p.culled = g->GetAppCulled();
					o.pieces.push_back(std::move(p));
					return RE::BSVisit::BSVisitControl::kContinue;
				});
				objs.push_back(std::move(o));
				return RE::BSContainer::ForEachResult::kContinue;
			});
		}
		std::ranges::sort(objs, {}, &Obj::dist);
		out.push_back(std::format("  {} objects with their 3D loaded within {:.0f} units", objs.size(), kRadius));

		auto refLine = [&](const Obj& o) {
			const auto pos = o.ref->GetPosition();
			const auto ang = o.ref->GetAngle();
			const auto base = o.ref->GetBaseObject();
			return std::format("REF {:08X} <{}>  base {:08X} <{}>  {}\n      model {}\n      at x {:.1f} y {:.1f} z {:.1f} ({:+.0f} from the feet)  angle {:.2f} {:.2f} {:.2f}  scale {:.2f}  "
							   "collision {}  {:.0f} units away",
				o.ref->GetFormID(), o.plugins, base ? base->GetFormID() : 0u, o.basePlugins, base ? "\"" + S(base->GetName()) + "\"" : "", o.model.empty() ? "-" : o.model,
				pos.x, pos.y, pos.z, pos.z - P.z, ang.x, ang.y, ang.z, o.ref->GetScale(), o.collision ? "yes" : "NO (drawn only, you walk through it)", o.dist);
		};

		// 1. pieces of 3D that reach the player's own spot (from just above the feet to above the head)
		out.push_back("\n  PIECES OF 3D THAT REACH THE PLAYER'S SPOT (a mesh here is drawn around the player's body)");
		std::size_t shown = 0;
		for (const auto& o : objs) {
			std::vector<const Piece*> hit;
			for (const auto& p : o.pieces) {
				const float dx = p.center.x - P.x, dy = p.center.y - P.y;
				const bool  overXY = std::sqrt(dx * dx + dy * dy) < p.radius;
				const bool  overZ = p.center.z - p.radius < P.z + kHigh && p.center.z + p.radius > P.z + kLow;
				if (overXY && overZ && !p.culled) hit.push_back(&p);
			}
			if (hit.empty()) continue;
			++shown;
			out.push_back("    " + refLine(o));
			for (const auto* p : hit) {
				out.push_back(std::format("        piece \"{}\"  texture {}  bound: center z {:.0f} ({:+.0f} from the feet), radius {:.0f}", p->name,
					p->texture.empty() ? "-" : p->texture, p->center.z, p->center.z - P.z, p->radius));
			}
		}
		if (!shown) {
			out.push_back("    none: nothing loaded near the player reaches the player's spot. A layer drawn there is then distant scenery (LOD), not an object.");
		}

		// 2. objects drawn twice: same model at (nearly) the same place, or two models at one spot
		out.push_back("\n  OBJECTS DRAWN TWICE OR STACKED (same model at the same place, or different models at one spot)");
		std::size_t twins = 0;
		for (std::size_t i = 0; i < objs.size(); ++i) {
			for (std::size_t j = i + 1; j < objs.size(); ++j) {
				const auto& a = objs[i];
				const auto& b = objs[j];
				if (a.model.empty() || b.model.empty()) continue;
				const float d = a.ref->GetPosition().GetDistance(b.ref->GetPosition());
				if (d > 8.0f) continue;
				const bool same = _stricmp(a.model.c_str(), b.model.c_str()) == 0;
				auto big = [](const Obj& o) { return std::ranges::any_of(o.pieces, [](const Piece& p) { return p.radius > 100.0f; }); };
				const bool samePlace = !same && big(a) && big(b);  // two large models at one spot (small clutter left out)
				if (!same && !samePlace) continue;
				++twins;
				out.push_back(std::format("    {} {:.1f} units apart:", same ? "SAME MODEL" : "two models at one spot,", d));
				out.push_back("      " + refLine(a));
				out.push_back("      " + refLine(b));
			}
		}
		if (!twins) out.push_back("    none");

		// 3. everything loaded within 600 units, nearest first
		out.push_back("\n  ALL OBJECTS WITH 3D WITHIN 600 UNITS (nearest first)");
		for (const auto& o : objs) {
			if (o.dist > 600.0f) break;
			out.push_back("    " + refLine(o));
		}
		return out;
	}
}
