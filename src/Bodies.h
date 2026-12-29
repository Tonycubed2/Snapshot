#pragma once

#include <map>
#include <xmmintrin.h>

// Snapshot 17: the Havok bodies of an actor's skeleton (her ragdoll bodies): how many there are, how many are in the
// physics world, their motion types and collision layers, how far the farthest one is from where the actor really
// is, and how far her drawn COM bone is from it.
//
// Why: a living actor who stands has her skeleton's bodies follow her animation (keyframed, motion type 4, biped
// layer 8). Skyrim's own end of a get-up (SkyrimSE.exe 1.6.1170, Address Library 39897) takes the ragdoll out of the
// world and sets the skeleton back to keyframed and biped. When that end is skipped, the bodies stay dynamic
// (motion 1-3) on the dead-biped layer (32), simulate on their own and her drawn body follows them while her real
// self walks on: seen 2026-12-29 on Herika (drawn 145 m above her real place), Inigo (5 m above) and Willow (dragged
// along the ground, thrown into the sky).
namespace Bodies
{
	struct Summary
	{
		bool        has3D = false;
		int         bodies = 0;          // rigid bodies on the skeleton's nodes
		int         inWorld = 0;         // of those, in a Havok world
		int         dynamicInWorld = 0;  // in the world and not keyframed / fixed: they move by themselves
		float       farthest = 0.0f;     // farthest body from the actor's real position (game units)
		std::string farthestName;
		float       fastest = 0.0f;      // fastest body, m/s
		float       comDistance = -1.0f; // drawn COM bone to the actor's real position + 70 up (game units)
		std::string motions;             // "4 x18" style
		std::string layers;              // "8 x18" style
		bool        standing = false;    // alive, knock state normal, not ragdolled
		bool        loose = false;       // standing, yet bodies in the world move by themselves
	};

	inline void Walk(RE::NiAVObject* a_obj, std::vector<RE::NiAVObject*>& a_out, int a_depth)
	{
		if (!a_obj || a_depth > 64 || a_out.size() > 512) {
			return;
		}
		if (a_obj->collisionObject) {
			a_out.push_back(a_obj);
		}
		if (auto* node = a_obj->AsNode()) {
			for (auto& child : node->GetChildren()) {
				Walk(child.get(), a_out, a_depth + 1);
			}
		}
	}

	inline RE::hkpRigidBody* BodyOf(RE::NiAVObject* a_node)
	{
		auto* col = a_node ? a_node->collisionObject.get() : nullptr;
		auto* nicol = col ? col->AsBhkNiCollisionObject() : nullptr;
		auto* bhk = nicol ? nicol->body.get() : nullptr;
		auto* rigid = bhk ? skyrim_cast<RE::bhkRigidBody*>(bhk) : nullptr;
		return rigid ? static_cast<RE::hkpRigidBody*>(rigid->referencedObject.get()) : nullptr;
	}

	inline void Get4(const RE::hkVector4& a_v, float (&a_out)[4])
	{
		alignas(16) float f[4];
		_mm_store_ps(f, a_v.quad);
		a_out[0] = f[0];
		a_out[1] = f[1];
		a_out[2] = f[2];
		a_out[3] = f[3];
	}

	inline std::string Counts(const std::map<int, int>& a_map)
	{
		std::string s;
		for (const auto& [k, n] : a_map) {
			s += std::format("{}{} x{}", s.empty() ? "" : ", ", k, n);
		}
		return s.empty() ? "-" : s;
	}

	inline const char* MotionName(int a_type)
	{
		switch (a_type) {
		case 1: return "dynamic";
		case 2: return "dynamic (sphere)";
		case 3: return "dynamic (box)";
		case 4: return "keyframed";
		case 5: return "fixed";
		case 6: return "dynamic (thin box)";
		case 7: return "character";
		default: return "?";
		}
	}

	// main thread
	inline Summary Read(RE::Actor* a_actor)
	{
		Summary s;
		auto* root = a_actor ? a_actor->Get3D(false) : nullptr;
		if (!root) {
			return s;
		}
		s.has3D = true;
		const auto pos = a_actor->GetPosition();
		if (auto* com = root->GetObjectByName(RE::BSFixedString("NPC COM [COM ]"))) {
			const auto& t = com->world.translate;
			const float dx = t.x - pos.x, dy = t.y - pos.y, dz = t.z - (pos.z + 70.0f * a_actor->GetScale());
			s.comDistance = std::sqrt(dx * dx + dy * dy + dz * dz);
		}
		if (auto* st = a_actor->AsActorState()) {
			s.standing = !a_actor->IsDead() && !a_actor->IsInRagdollState() && st->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal;
		}

		std::vector<RE::NiAVObject*> nodes;
		Walk(root, nodes, 0);
		std::map<int, int> motions, layers;
		const float        inv = RE::bhkWorld::GetWorldScaleInverse();
		for (auto* node : nodes) {
			auto* body = BodyOf(node);
			if (!body) {
				continue;
			}
			++s.bodies;
			const int type = static_cast<int>(body->motion.type.get());
			++motions[type];
			++layers[static_cast<int>(body->collidable.broadPhaseHandle.collisionFilterInfo.filter & 0x7F)];
			if (!body->world) {
				continue;
			}
			++s.inWorld;
			if (type != 4 && type != 5) {
				++s.dynamicInWorld;
			}
			float p[4], v[4];
			Get4(body->motion.motionState.transform.translation, p);
			Get4(body->motion.linearVelocity, v);
			const float dx = p[0] * inv - pos.x, dy = p[1] * inv - pos.y, dz = p[2] * inv - pos.z;
			const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
			if (d > s.farthest) {
				s.farthest = d;
				s.farthestName = node->name.c_str() ? node->name.c_str() : "";
			}
			s.fastest = (std::max)(s.fastest, std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]));
		}
		s.motions = Counts(motions);
		s.layers = Counts(layers);
		s.loose = s.standing && s.dynamicInWorld > 0;
		return s;
	}

	// one report line
	inline std::string Line(const Summary& a_s)
	{
		if (!a_s.has3D) {
			return "3D not loaded";
		}
		if (a_s.bodies == 0) {
			return "no Havok bodies on the skeleton";
		}
		std::string line = std::format("{} on the skeleton, {} in the physics world ({} moving by themselves) | motion types {} (4 = keyframed: follow the animation; 1-3 = dynamic) | layers {} (8 = biped, 32 = dead biped)",
			a_s.bodies, a_s.inWorld, a_s.dynamicInWorld, a_s.motions, a_s.layers);
		if (a_s.inWorld > 0) {
			line += std::format(" | farthest {:.0f} units from her real place ({}) | fastest {:.2f} m/s", a_s.farthest, a_s.farthestName, a_s.fastest);
		}
		if (a_s.comDistance >= 0.0f) {
			line += std::format(" | drawn COM {:.0f} units from where it belongs", a_s.comDistance);
		}
		if (a_s.loose) {
			line += "   <-- STANDING BUT HER RAGDOLL BODIES MOVE BY THEMSELVES (her drawn body follows them, not her)";
		} else if (a_s.comDistance > 150.0f && a_s.standing) {
			line += "   <-- DRAWN BODY AWAY FROM HER REAL PLACE";
		}
		return line;
	}
}
