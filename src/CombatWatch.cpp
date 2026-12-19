// CombatWatch (Snapshot) - see CombatWatch.h.

#include "CombatWatch.h"
#include "Live.h"
#include "LogCap.h"

#include <Windows.h>
#include <atomic>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>

namespace fs = std::filesystem;

namespace CombatWatch
{
	namespace
	{
		std::atomic<bool> g_active{ false };
		std::atomic<bool> g_started{ false };
		bool              g_listening = false;  // log open and combat / hit sinks added (main thread only)
		bool              g_enabled = false;  // [CombatWatch] bEnabled in Snapshot.ini (off by default)

		std::mutex    g_lock;  // guards g_log and g_hits
		std::ofstream g_log;
		LogCap::Log   g_cap;  // (9) CombatWatch.log kept under LogCap::kMax (under g_lock)

		std::map<RE::FormID, int> g_hits;  // hits landed per tracked actor since its last COMBAT START (under g_lock)

		// global variable values seen on the last poll (main thread only)
		std::map<RE::FormID, float> g_lastGlobals;
		std::map<RE::FormID, int>   g_globalChanges;  // how often each changed; a global that changes constantly gets muted

		// ---------------------------------------------------------------- helpers
		std::string Clock()
		{
			SYSTEMTIME t{};
			GetLocalTime(&t);
			return std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03}", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
		}

		const char* S(const char* a) { return a ? a : ""; }

		std::string PluginOf(const RE::TESForm* a_form)
		{
			if (!a_form) {
				return "?";
			}
			if (const auto file = a_form->GetFile(0)) {
				return std::string(file->GetFilename());
			}
			return a_form->IsDynamicForm() ? "created-in-game" : "?";
		}

		bool IsVanillaPlugin(const std::string& a_name)
		{
			static const char* const vanilla[] = { "Skyrim.esm", "Update.esm", "Dawnguard.esm", "HearthFires.esm", "Dragonborn.esm" };
			for (auto v : vanilla) {
				if (_stricmp(a_name.c_str(), v) == 0) {
					return true;
				}
			}
			return false;
		}

		std::string Label(const RE::TESForm* a_form)
		{
			if (!a_form) {
				return "(none)";
			}
			return std::format("\"{}\" {:08X} <{}>", S(a_form->GetName()), a_form->GetFormID(), PluginOf(a_form));
		}

		void WriteLine(const std::string& a_line)
		{
			Live::Event("combat", a_line);
			std::scoped_lock l{ g_lock };
			if (g_log.is_open()) {
				g_log << a_line << '\n';  // flushed by the poll thread about twice a second, not on the game thread
			}
		}

		void LoadSettings()
		{
			const auto ini = fs::absolute("Data\\SKSE\\Plugins\\Snapshot.ini").string();
			char       buf[16]{};
			GetPrivateProfileStringA("CombatWatch", "bEnabled", "0", buf, sizeof(buf), ini.c_str());
			g_enabled = std::atoi(buf) != 0;
			logger::info("CombatWatch settings: enabled {}", g_enabled);
		}

		// the player, followers, teammates and summons of the player
		bool Tracked(RE::Actor* a_actor)
		{
			if (!a_actor) {
				return false;
			}
			if (a_actor == RE::PlayerCharacter::GetSingleton()) {
				return true;
			}
			static const auto followerFaction = RE::TESForm::LookupByID<RE::TESFaction>(0x0005C84E);  // CurrentFollowerFaction
			return a_actor->IsPlayerTeammate() || a_actor->IsSummonedByPlayer() || (followerFaction && a_actor->IsInFaction(followerFaction));
		}

		std::string WhoIs(RE::Actor* a_actor)
		{
			if (!a_actor) {
				return "(none)";
			}
			return std::format("{}{} ref {:08X}", a_actor == RE::PlayerCharacter::GetSingleton() ? "PLAYER " : "", S(a_actor->GetDisplayFullName()), a_actor->GetFormID());
		}

		// every active effect that is not inactive: name (magnitude) <plugin that made the effect> from spell
		std::string EffectsOf(RE::Actor* a_actor)
		{
			std::string out;
			if (const auto mt = a_actor->AsMagicTarget()) {
				if (const auto list = mt->GetActiveEffectList()) {
					for (auto ae : *list) {
						if (!ae || ae->flags.any(RE::ActiveEffect::Flag::kInactive)) {
							continue;
						}
						const auto mgef = ae->GetBaseObject();
						out += std::format("{}{} ({:.1f}) <{}> from \"{}\"", out.empty() ? "" : " | ", mgef ? S(mgef->GetName()) : "?", ae->magnitude, PluginOf(mgef),
							ae->spell ? S(ae->spell->GetName()) : "");
					}
				}
			}
			return out.empty() ? "none" : out;
		}

		std::string ValuesOf(RE::Actor* a_actor)
		{
			const auto av = a_actor->AsActorValueOwner();
			if (!av) {
				return "(no actor values)";
			}
			auto v = [&](RE::ActorValue a) { return av->GetActorValue(a); };
			std::string s = std::format("WeaponSpeedMult {:.3f} | LeftWeaponSpeedMultiply {:.3f} | AttackDamageMult {:.3f} | MeleeDamage {:.2f} | UnarmedDamage {:.2f} | "
										"CriticalChance {:.2f} | SpeedMult {:.2f} | Paralysis {:.1f} | Invisibility {:.1f} | Aggression {:.0f} | Confidence {:.0f} | "
										"CombatHealthRegenMultiply {:.3f} | Health {:.0f} | Stamina {:.0f}",
				v(RE::ActorValue::kWeaponSpeedMult), v(RE::ActorValue::kLeftWeaponSpeedMultiply), v(RE::ActorValue::kAttackDamageMult), v(RE::ActorValue::kMeleeDamage),
				v(RE::ActorValue::kUnarmedDamage), v(RE::ActorValue::kCriticalChance), v(RE::ActorValue::kSpeedMult), v(RE::ActorValue::kParalysis),
				v(RE::ActorValue::kInvisibility), v(RE::ActorValue::kAggression), v(RE::ActorValue::kConfidence), v(RE::ActorValue::kCombatHealthRegenMultiply),
				v(RE::ActorValue::kHealth), v(RE::ActorValue::kStamina));
			return s;
		}

		std::string StateOf(RE::Actor* a_actor)
		{
			const auto st = a_actor->AsActorState();
			bool       blocking = false;
			a_actor->GetGraphVariableBool(RE::BSFixedString("IsBlocking"), blocking);
			std::string weapons = std::format("right {} | left {}", Label(a_actor->GetEquippedObject(false)), Label(a_actor->GetEquippedObject(true)));
			return std::format("ghost {} | weapon drawn {} | attacking {} | knock {} | ragdoll {} | blocking {} | in combat {} | combat group {} | teammate {} | {}",
				a_actor->IsGhost(), st ? st->IsWeaponDrawn() : false, a_actor->IsAttacking(), st ? static_cast<int>(st->GetKnockState()) : -1, a_actor->IsInRagdollState(),
				blocking, a_actor->IsInCombat(), a_actor->GetCombatGroup() != nullptr, a_actor->IsPlayerTeammate(), weapons);
		}

		void LogCombat(RE::Actor* a_actor, RE::ACTOR_COMBAT_STATE a_state, RE::TESObjectREFR* a_target)
		{
			const char* what = a_state == RE::ACTOR_COMBAT_STATE::kCombat ? "COMBAT START" : a_state == RE::ACTOR_COMBAT_STATE::kSearching ? "COMBAT SEARCHING" : "COMBAT END";
			int         hits = 0;
			{
				std::scoped_lock l{ g_lock };
				const auto       id = a_actor->GetFormID();
				if (a_state == RE::ACTOR_COMBAT_STATE::kCombat) {
					g_hits[id] = 0;
				} else if (a_state == RE::ACTOR_COMBAT_STATE::kNone) {
					hits = g_hits[id];
				}
			}
			std::string line = std::format("[{}] {} {}", Clock(), what, WhoIs(a_actor));
			if (a_target) {
				line += std::format("  target {}", S(a_target->GetDisplayFullName()));
			}
			if (a_state == RE::ACTOR_COMBAT_STATE::kNone) {
				line += std::format("\n      hits landed by this actor during that fight: {}{}", hits, hits == 0 ? "   <-- NOTHING REGISTERED" : "");
			}
			line += "\n      values  " + ValuesOf(a_actor);
			line += "\n      state   " + StateOf(a_actor);
			line += "\n      effects " + EffectsOf(a_actor);
			WriteLine(line);
		}

		// ---------------------------------------------------------------- events
		class Sinks :
			public RE::BSTEventSink<RE::TESCombatEvent>,
			public RE::BSTEventSink<RE::TESHitEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESCombatEvent* a_event, RE::BSTEventSource<RE::TESCombatEvent>*) override
			{
				if (!g_active || !a_event || !a_event->actor) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto actor = a_event->actor->As<RE::Actor>();
				if (actor && Tracked(actor)) {
					LogCombat(actor, a_event->newState.get(), a_event->targetActor.get());
				}
				return RE::BSEventNotifyControl::kContinue;
			}

			RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override
			{
				if (!g_active || !a_event) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto cause = a_event->cause ? a_event->cause->As<RE::Actor>() : nullptr;
				const auto target = a_event->target ? a_event->target->As<RE::Actor>() : nullptr;
				const bool landed = cause && Tracked(cause) && cause != target;
				const bool taken = target && Tracked(target) && !Tracked(cause);
				if (!landed && !taken) {
					return RE::BSEventNotifyControl::kContinue;
				}
				if (landed) {
					std::scoped_lock l{ g_lock };
					++g_hits[cause->GetFormID()];
				}
				const auto flags = a_event->flags;
				const auto src = RE::TESForm::LookupByID(a_event->source);
				WriteLine(std::format("[{}] {} {} -> {} | weapon/source {} | power {} sneak {} bash {} blocked {}", Clock(), landed ? "HIT LANDED" : "HIT TAKEN ", WhoIs(cause),
					WhoIs(target), Label(src), flags.any(RE::TESHitEvent::Flag::kPowerAttack), flags.any(RE::TESHitEvent::Flag::kSneakAttack),
					flags.any(RE::TESHitEvent::Flag::kBashAttack), flags.any(RE::TESHitEvent::Flag::kHitBlocked)));
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		Sinks g_sinks;

		// ---------------------------------------------------------------- global variables: log every change
		bool IgnoredGlobal(const std::string& a_editorID)
		{
			// these change constantly with the game clock
			static const char* const ignored[] = { "GameHour", "GameDay", "GameMonth", "GameYear", "GameDaysPassed", "TimeScale" };
			for (auto n : ignored) {
				if (_stricmp(a_editorID.c_str(), n) == 0) {
					return true;
				}
			}
			return false;
		}

		void PollGlobals()
		{
			if (!g_active) {
				return;
			}
			const auto dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return;
			}
			const bool baseline = g_lastGlobals.empty();
			int        logged = 0;
			for (auto g : dh->GetFormArray<RE::TESGlobal>()) {
				if (!g) {
					continue;
				}
				const auto id = g->GetFormID();
				const auto it = g_lastGlobals.find(id);
				if (it == g_lastGlobals.end()) {
					g_lastGlobals[id] = g->value;
					continue;
				}
				if (it->second == g->value || baseline) {
					continue;
				}
				const float old = it->second;
				it->second = g->value;
				const std::string ed = S(g->GetFormEditorID());
				if (IgnoredGlobal(ed)) {
					continue;
				}
				int& count = g_globalChanges[id];
				++count;
				if (count > 40) {
					if (count == 41) {
						WriteLine(std::format("[{}] GLOBAL {} [{}] {:08X} <{}> keeps changing - muted from now on", Clock(), S(g->GetName()), ed, id, PluginOf(g)));
					}
					continue;
				}
				if (++logged > 200) {
					continue;
				}
				WriteLine(std::format("[{}] GLOBAL {} {:.4f} -> {:.4f}   {:08X} <{}>{}", Clock(), ed.empty() ? std::string(S(g->GetName())) : ed, old, g->value, id, PluginOf(g),
					IsVanillaPlugin(PluginOf(g)) ? "" : "  [MOD]"));
			}
			if (logged > 200) {
				WriteLine(std::format("[{}] GLOBAL ... {} more globals changed in the same poll (not listed)", Clock(), logged - 200));
			}
		}

		void ThreadProc()
		{
			while (true) {
				std::this_thread::sleep_for(std::chrono::milliseconds(500));
				{
					std::scoped_lock l{ g_lock };
					if (g_log.is_open()) {
						g_log.flush();
						// (9) every 10 s: past the cap, the oldest lines go (on this thread, not the game's)
						static int tick = 0;
						if (++tick % 20 == 0) {
							g_cap.Opened();
							if (g_cap.size > LogCap::kMax) {
								g_cap.Trim(g_log);
							}
						}
					}
				}
				if (g_active) {
					if (const auto tasks = SKSE::GetTaskInterface()) {
						tasks->AddTask([]() { PollGlobals(); });
					}
				}
			}
		}

		void OpenLog()
		{
			const auto dir = SKSE::log::log_directory();
			if (!dir) {
				return;
			}
			std::error_code ec;
			fs::create_directories(*dir / "Snapshot", ec);
			const auto path = *dir / "Snapshot" / "CombatWatch.log";
			std::scoped_lock l{ g_lock };
			g_log.open(path, std::ios::out | std::ios::app | std::ios::binary);
			if (g_log.is_open()) {
				g_cap.path = path;
				g_cap.Opened();
				if (g_cap.size > LogCap::kMax) {
					g_cap.Trim(g_log);
				}
				g_log << std::format("\n=== CombatWatch session started {} ===\n", Clock());
				g_log.flush();
				logger::info("CombatWatch: logging to {}", path.string());
			} else {
				logger::error("CombatWatch: could not open {}", path.string());
			}
		}

		// open the log, add the combat / hit sinks and start the poll thread - once per game session
		void Listen()
		{
			if (g_listening) {
				return;
			}
			g_listening = true;
			OpenLog();
			if (const auto holder = RE::ScriptEventSourceHolder::GetSingleton()) {
				holder->AddEventSink<RE::TESCombatEvent>(&g_sinks);
				holder->AddEventSink<RE::TESHitEvent>(&g_sinks);
				logger::info("CombatWatch: listening (combat, hits, global variable changes)");
			}
			if (!g_started.exchange(true)) {
				std::thread(ThreadProc).detach();
			}
		}
	}

	void Start()
	{
		LoadSettings();
		if (!g_enabled) {
			logger::info("CombatWatch: off (set bEnabled=1 under [CombatWatch] in Snapshot.ini to turn it on)");
			return;
		}
		Listen();
		g_active = true;
	}

	bool IsEnabled() { return g_enabled; }

	void SetEnabled(bool a_on)
	{
		if (a_on == g_enabled) {
			return;
		}
		g_enabled = a_on;
		if (a_on) {
			Listen();
			g_lastGlobals.clear();  // the next poll is the baseline
			g_globalChanges.clear();
			{
				std::scoped_lock l{ g_lock };
				g_hits.clear();
			}
			WriteLine(std::format("[{}] --- CombatWatch turned on (F1 > Snapshot > Settings) ---", Clock()));
			g_active = true;
		} else {
			g_active = false;
			WriteLine(std::format("[{}] --- CombatWatch turned off (F1 > Snapshot > Settings) ---", Clock()));
		}
		logger::info("CombatWatch: turned {} from the F1 menu", a_on ? "on" : "off");
	}

	void Pause()
	{
		if (!g_enabled) {
			return;
		}
		g_active = false;
		g_lastGlobals.clear();
		g_globalChanges.clear();
	}

	void Resume()
	{
		if (!g_enabled) {
			return;
		}
		g_lastGlobals.clear();  // the next poll is the baseline for the loaded save
		g_globalChanges.clear();
		{
			std::scoped_lock l{ g_lock };
			g_hits.clear();
		}
		WriteLine(std::format("[{}] --- game loaded / new game ---", Clock()));
		g_active = true;
	}

	void DumpGlobals(std::ofstream& a_out)
	{
		const auto dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return;
		}
		std::vector<RE::TESGlobal*> mod, vanilla;
		for (auto g : dh->GetFormArray<RE::TESGlobal>()) {
			if (g) {
				(IsVanillaPlugin(PluginOf(g)) ? vanilla : mod).push_back(g);
			}
		}
		auto line = [&](RE::TESGlobal* g) {
			const std::string ed = S(g->GetFormEditorID());
			a_out << std::format("  {:<44} {:>16.4f}  {:08X} <{}>\n", ed.empty() ? std::string(S(g->GetName())) : ed, g->value, g->GetFormID(), PluginOf(g));
		};
		a_out << std::format("  --- made by mods ({}) ---\n", mod.size());
		for (auto g : mod) {
			line(g);
		}
		a_out << std::format("  --- vanilla ({}) ---\n", vanilla.size());
		for (auto g : vanilla) {
			line(g);
		}
	}
}
