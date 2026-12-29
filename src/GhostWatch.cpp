// GhostWatch (Snapshot 1.3.0)
// Polls IsGhost() on every loaded actor every 500 ms. The moment any actor's ghost flag flips from
// false to true the event is written to GhostWatch.log with:
//   - wall-clock time
//   - actor display name, ref formID, base formID, source plugin
//   - every active magic effect currently on that actor (the responsible spell almost always shows up here)
//
// Log location: Documents\My Games\Skyrim Special Edition\SKSE\Snapshot\GhostWatch.log
// (same folder as the Snapshot report and the Progress Journal)

#include "GhostWatch.h"
#include "Bodies.h"
#include "Live.h"
#include "LogCap.h"

#include <Windows.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <mutex>
#include <string>
#include <thread>

namespace fs = std::filesystem;

namespace GhostWatch
{
	namespace
	{
		std::atomic<bool> g_active{ false };   // true while in-game and not loading
		std::atomic<bool> g_started{ false };  // true once the thread is launched

		std::mutex    g_logLock;
		std::ofstream g_log;
		LogCap::Log   g_cap;  // (9) GhostWatch.log kept under LogCap::kMax (under g_logLock)

		// ghost state seen on the last poll, keyed by ref formID
		std::mutex                    g_stateLock;
		std::map<RE::FormID, bool>    g_lastGhost;

		// ---------------------------------------------------------------- helpers

		std::string Clock()
		{
			SYSTEMTIME t{};
			GetLocalTime(&t);
			return std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03}", t.wYear, t.wMonth, t.wDay,
				t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
		}

		const char* S(const char* a) { return a ? a : ""; }

		std::string PluginOf(const RE::TESForm* a_form)
		{
			if (!a_form) return "?";
			if (const auto file = a_form->GetFile(0)) return std::string(file->GetFilename());
			return a_form->IsDynamicForm() ? "created-in-game" : "?";
		}

		std::string ActorIdent(RE::Actor* a)
		{
			// "Name" ref 0xABCDEF12 <Plugin.esp>  base 0xABCDEF12 <Plugin.esp>
			const auto base = a->GetActorBase();
			return std::format("\"{}\"  ref {:08X} <{}>  base {:08X} <{}>",
				S(a->GetDisplayFullName()),
				a->GetFormID(), PluginOf(a),
				base ? base->GetFormID() : 0u, PluginOf(base));
		}

		void WriteEntry(RE::Actor* a, const std::string& a_clock)
		{
			// Collect all active magic effects while still on the main thread.
			// The source spell for each effect tells us what applied it.
			std::string effects;
			if (const auto mt = a->AsMagicTarget())
			{
				if (const auto list = mt->GetActiveEffectList())
				{
					for (auto ae : *list)
					{
						if (!ae) continue;
						const auto mgef = ae->GetBaseObject();
						const auto spell = ae->spell;
						effects += std::format("\n      effect {:08X} \"{}\" <{}>  from spell {:08X} \"{}\" <{}>  mag {:.1f}  elapsed {:.0f}/{:.0f}s{}",
							mgef ? mgef->GetFormID() : 0u,
							mgef ? S(mgef->GetName()) : "",
							PluginOf(mgef),
							spell ? spell->GetFormID() : 0u,
							spell ? S(spell->GetName()) : "",
							PluginOf(spell),
							ae->magnitude, ae->elapsedSeconds, ae->duration,
							ae->flags.any(RE::ActiveEffect::Flag::kInactive) ? " (inactive)" : "");
					}
				}
			}

			// Also list base spells (the always-on abilities that ride with the race/NPC)
			std::string baseSpells;
			if (const auto base = a->GetActorBase(); base && base->actorEffects)
			{
				for (std::uint32_t i = 0; i < base->actorEffects->numSpells; ++i)
				{
					const auto sp = base->actorEffects->spells[i];
					if (!sp) continue;
					baseSpells += std::format("\n      base-spell {:08X} \"{}\" <{}>", sp->GetFormID(), S(sp->GetName()), PluginOf(sp));
				}
			}

			const std::string line = std::format(
				"[{}]  GHOST ON  {}\n"
				"   ghost flags: actor.IsGhost()=true\n"
				"   active magic effects (most recent on top):{}{}",
				a_clock,
				ActorIdent(a),
				effects.empty() ? " (none)" : effects,
				baseSpells.empty() ? "" : "\n   base spells (always-on abilities):" + baseSpells);

			std::scoped_lock l{ g_logLock };
			if (g_log.is_open())
			{
				g_log << line << "\n\n";
				g_log.flush();
				g_cap.Wrote(g_log, line.size() + 2);
			}
			logger::info("GhostWatch: {}", line);
			Live::Event("ghost", "GHOST ON " + ActorIdent(a));
		}

		// ---------------------------------------------------------------- (17) BodyWatch
		// Every poll: each loaded actor in high process whose drawn body leaves her real place while she stands
		// (her skeleton's ragdoll bodies moving by themselves, or her drawn COM more than 200 units from where it
		// belongs) gets a BODY OFF entry, and a BODY BACK entry when it is over. Riders and sitting actors are left out.
		std::map<RE::FormID, std::chrono::steady_clock::time_point> g_bodyOff;  // main thread only

		void WriteBody(RE::Actor* a, bool a_off, const Bodies::Summary& a_s, double a_secs)
		{
			std::string state;
			if (const auto st = a->AsActorState()) {
				state = std::format("knock state {} | sit/sleep state {} | ", static_cast<int>(st->GetKnockState()), static_cast<int>(st->GetSitSleepState()));
			}
			state += std::format("ragdoll {} | in combat {} | AI {}", a->IsInRagdollState(), a->IsInCombat(), a->IsAIEnabled());
			if (const auto pkg = a->GetCurrentPackage()) {
				state += std::format(" | package {:08X} <{}>", pkg->GetFormID(), PluginOf(pkg));
			}
			const auto  pos = a->GetPosition();
			std::string line = a_off ?
				std::format("[{}]  BODY OFF  {}\n   at {:.0f} {:.0f} {:.0f} | {}\n   ragdoll bodies: {}", Clock(), ActorIdent(a), pos.x, pos.y, pos.z, state, Bodies::Line(a_s)) :
				std::format("[{}]  BODY BACK  {}  (after {:.1f} s)\n   {}\n   ragdoll bodies: {}", Clock(), ActorIdent(a), a_secs, state, Bodies::Line(a_s));
			std::scoped_lock l{ g_logLock };
			if (g_log.is_open()) {
				g_log << line << "\n\n";
				g_log.flush();
				g_cap.Wrote(g_log, line.size() + 2);
			}
			logger::info("BodyWatch: {}", line);
			Live::Event("body", std::string(a_off ? "BODY OFF " : "BODY BACK ") + ActorIdent(a));
		}

		void PollBodies()
		{
			auto* lists = RE::ProcessLists::GetSingleton();
			if (!lists) return;
			const auto now = std::chrono::steady_clock::now();
			std::set<RE::FormID> seen;
			std::vector<RE::NiPointer<RE::Actor>> actors;
			for (auto& h : lists->highActorHandles) {
				if (auto ap = h.get()) actors.push_back(ap);
			}
			if (auto* player = RE::PlayerCharacter::GetSingleton()) {
				actors.emplace_back(player);
			}
			for (auto& ap : actors) {
				auto* a = ap.get();
				if (!a || !a->GetBaseObject() || a->IsDisabled() || !a->Get3D(false)) continue;
				if (a->IsOnMount()) continue;
				if (const auto st = a->AsActorState(); st && st->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal) continue;
				const auto s = Bodies::Read(a);
				const bool off = s.standing && (s.loose || s.comDistance > 200.0f);
				const auto id = a->GetFormID();
				seen.insert(id);
				auto it = g_bodyOff.find(id);
				if (off && it == g_bodyOff.end()) {
					g_bodyOff[id] = now;
					WriteBody(a, true, s, 0.0);
				} else if (!off && it != g_bodyOff.end() && s.standing) {
					WriteBody(a, false, s, std::chrono::duration<double>(now - it->second).count());
					g_bodyOff.erase(it);
				}
			}
			for (auto it = g_bodyOff.begin(); it != g_bodyOff.end();) {
				it = seen.contains(it->first) ? std::next(it) : g_bodyOff.erase(it);
			}
		}

		// ---------------------------------------------------------------- main-thread poll callback
		// SKSE::TaskInterface runs this on the game's main thread, so CommonLib calls are safe.

		void Poll()
		{
			if (!g_active) return;

			const auto& [map, lock] = RE::TESForm::GetAllForms();
			RE::BSReadLockGuard formLock{ lock };
			if (!map) return;

			// Snapshot of changed actors: collect first (under formLock), write log after.
			struct Changed { RE::Actor* actor; std::string clock; };
			std::vector<Changed> flips;

			for (auto& [id, form] : *map)
			{
				if (!form || !form->Is(RE::FormType::ActorCharacter) || form->IsDeleted()) continue;
				const auto a = form->As<RE::Actor>();
				// (10) an actor whose base object isn't set yet (seen at the main menu with SimpleStart's Realm of Lorkhan
				// actor) crashed in IsGhost, which reads the base object without a check
				if (!a || !a->GetBaseObject() || a->IsDisabled()) continue;

				const bool ghost = a->IsGhost();
				const RE::FormID fid = a->GetFormID();

				std::scoped_lock sl{ g_stateLock };
				auto it = g_lastGhost.find(fid);
				if (it == g_lastGhost.end())
				{
					// First time we see this actor: record but don't fire (we don't know the previous state)
					g_lastGhost[fid] = ghost;
				}
				else
				{
					const bool prev = it->second;
					it->second = ghost;
					if (!prev && ghost)
					{
						// Ghost just switched on: capture time now (still main thread) and actor pointer.
						// The actor stays valid until at least the next frame; we write the entry below.
						flips.push_back({ a, Clock() });
					}
				}
			}

			// Write log entries (still on main thread, so CommonLib calls inside WriteEntry are safe)
			for (auto& c : flips)
			{
				WriteEntry(c.actor, c.clock);
			}

			PollBodies();  // (17)

			// Purge entries for actors that are no longer in the form map (deleted/unloaded)
			// — do it lazily once every 60 polls to avoid holding the state lock too long.
			static int s_purgeTick = 0;
			if (++s_purgeTick >= 60)
			{
				s_purgeTick = 0;
				std::scoped_lock sl{ g_stateLock };
				for (auto it = g_lastGhost.begin(); it != g_lastGhost.end(); )
				{
					if (!RE::TESForm::LookupByID(it->first))
						it = g_lastGhost.erase(it);
					else
						++it;
				}
			}
		}

		// ---------------------------------------------------------------- background timer
		void ThreadProc()
		{
			constexpr auto kPollMs = std::chrono::milliseconds(500);
			while (true)
			{
				std::this_thread::sleep_for(kPollMs);
				if (g_active)
				{
					if (const auto tasks = SKSE::GetTaskInterface())
					{
						tasks->AddTask([]() { Poll(); });
					}
				}
			}
		}

		void OpenLog()
		{
			const auto dir = SKSE::log::log_directory();
			if (!dir) return;
			std::error_code ec;
			fs::create_directories(*dir / "Snapshot", ec);
			const auto path = *dir / "Snapshot" / "GhostWatch.log";

			std::scoped_lock l{ g_logLock };
			g_log.open(path, std::ios::out | std::ios::app | std::ios::binary);
			if (g_log.is_open())
			{
				g_cap.path = path;
				g_cap.Opened();
				if (g_cap.size > LogCap::kMax) {
					g_cap.Trim(g_log);
				}
				SYSTEMTIME t{};
				GetLocalTime(&t);
				g_log << std::format("\n=== GhostWatch session started {:04}-{:02}-{:02} {:02}:{:02}:{:02} ===\n",
					t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
				g_log.flush();
				logger::info("GhostWatch: logging to {}", path.string());
			}
			else
			{
				logger::error("GhostWatch: could not open {}", path.string());
			}
		}
	}  // anonymous namespace

	void Start()
	{
		OpenLog();
		if (!g_started.exchange(true))
		{
			std::thread(ThreadProc).detach();
			logger::info("GhostWatch: poll thread started (every 500 ms)");
		}
		g_active = true;
	}

	void Pause()
	{
		g_active = false;
		// Clear cached states so actors that are reloaded don't trigger a spurious flip.
		std::scoped_lock l{ g_stateLock };
		g_lastGhost.clear();
		g_bodyOff.clear();  // (17)
	}

	void Resume()
	{
		// Ghost states reset on load; clear history so we baseline again on the first poll.
		{
			std::scoped_lock l{ g_stateLock };
			g_lastGhost.clear();
		}

		std::scoped_lock l{ g_logLock };
		if (g_log.is_open())
		{
			g_log << std::format("[{}]  --- game loaded / new game ---\n\n", Clock());
			g_log.flush();
		}

		g_active = true;
	}
}
