// Live (Snapshot 5) - see Live.h.

#include "Live.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <Windows.h>

#include <chrono>
#include <deque>
#include <filesystem>
#include <map>
#include <set>

#include "SKSEMenuFramework.h"

namespace fs = std::filesystem;

namespace Live
{
	namespace
	{
		// ---------------------------------------------------------------- settings
		bool g_enabled = true;
		int  g_port = 8765;

		// ---------------------------------------------------------------- shared state
		std::atomic<bool> g_inGame{ false };
		std::mutex        g_jsonLock;
		std::string       g_liveJson = R"({"connected":true,"inGame":false})";

		std::function<void(bool)> g_takeSnapshot;
		std::function<void()>     g_openLatest;

		const auto g_start = std::chrono::steady_clock::now();
		double     Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count(); }

		std::string Clock()
		{
			SYSTEMTIME t{};
			GetLocalTime(&t);
			return std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
		}

		std::string GameClock()
		{
			const auto cal = RE::Calendar::GetSingleton();
			if (!cal) {
				return {};
			}
			char buf[128]{};
			cal->GetTimeDateString(buf, sizeof(buf), true);
			return buf;
		}

		// ---------------------------------------------------------------- JSON helpers
		std::string J(std::string_view a_text)
		{
			std::string out = "\"";
			for (const char ch : a_text) {
				const auto c = static_cast<unsigned char>(ch);
				switch (c) {
				case '"':
					out += "\\\"";
					break;
				case '\\':
					out += "\\\\";
					break;
				case '\n':
					out += "\\n";
					break;
				case '\r':
					break;
				case '\t':
					out += "\\t";
					break;
				default:
					if (c < 0x20) {
						out += std::format("\\u{:04x}", c);
					} else {
						out += ch;
					}
				}
			}
			return out + "\"";
		}
		std::string J(const char* a_text) { return J(std::string_view(a_text ? a_text : "")); }
		std::string J(const std::string& a_text) { return J(std::string_view(a_text)); }
		const char* B(bool a_b) { return a_b ? "true" : "false"; }
		std::string F(float a_v) { return std::isfinite(a_v) ? std::format("{:.1f}", a_v) : "0"; }

		std::string S(const char* a) { return a ? a : ""; }

		std::string PluginOf(const RE::TESForm* a_form)
		{
			if (!a_form) {
				return "";
			}
			if (const auto file = a_form->GetFile(0)) {
				return std::string(file->GetFilename());
			}
			return a_form->IsDynamicForm() ? "created in game" : "?";
		}

		std::string NameOf(const RE::TESForm* a_form)
		{
			if (!a_form) {
				return "";
			}
			std::string n = S(a_form->GetName());
			if (n.empty()) {
				n = S(a_form->GetFormEditorID());
			}
			return n;
		}

		std::string ActorName(RE::Actor* a) { return a ? S(a->GetDisplayFullName()) : ""; }

		// ---------------------------------------------------------------- event feed
		struct Ev
		{
			std::uint64_t id;
			std::string   time, kind, text;
		};
		std::mutex        g_evLock;
		std::deque<Ev>    g_events;
		std::uint64_t     g_nextEv = 1;
		constexpr size_t  kMaxEvents = 600;

		// ---------------------------------------------------------------- AI package history (main thread only)
		struct PkgEntry
		{
			std::string realTime, gameTime, label, type, where;
			double      start = 0.0;
			double      seconds = -1.0;  // -1: still running
			bool        marker = false;  // "save loaded" line
		};
		struct Track
		{
			std::string           name;
			RE::FormID            pkg = 0;
			bool                  seen = false;
			std::deque<PkgEntry>  hist;  // oldest first, at most 50
		};
		std::map<RE::FormID, Track> g_tracks;
		constexpr size_t            kMaxHistory = 50;

		void AddHistory(Track& a_t, PkgEntry a_e)
		{
			if (!a_t.hist.empty() && a_t.hist.back().seconds < 0 && !a_t.hist.back().marker) {
				a_t.hist.back().seconds = a_e.start - a_t.hist.back().start;
			}
			a_t.hist.push_back(std::move(a_e));
			while (a_t.hist.size() > kMaxHistory) {
				a_t.hist.pop_front();
			}
		}

		std::string Where(RE::Actor* a)
		{
			std::string out;
			if (const auto cell = a->GetParentCell()) {
				out = NameOf(cell);
			}
			if (const auto loc = a->GetCurrentLocation()) {
				const auto l = NameOf(loc);
				if (!l.empty() && l != out) {
					out += out.empty() ? l : " (" + l + ")";
				}
			}
			const auto p = a->GetPosition();
			return out + std::format(" @ {:.0f}, {:.0f}, {:.0f}", p.x, p.y, p.z);
		}

		std::string PackageType(RE::TESPackage* a_pkg) { return a_pkg ? S(a_pkg->GetObjectTypeName()) : ""; }

		// ---------------------------------------------------------------- actor state
		const char* SitName(RE::SIT_SLEEP_STATE a_s)
		{
			switch (a_s) {
			case RE::SIT_SLEEP_STATE::kNormal:
				return "normal";
			case RE::SIT_SLEEP_STATE::kWantToSit:
				return "wants to sit";
			case RE::SIT_SLEEP_STATE::kWaitingForSitAnim:
				return "waiting for sit animation";
			case RE::SIT_SLEEP_STATE::kIsSitting:
				return "sitting / riding";
			case RE::SIT_SLEEP_STATE::kWantToStand:
				return "wants to stand";
			case RE::SIT_SLEEP_STATE::kWantToSleep:
				return "wants to sleep";
			case RE::SIT_SLEEP_STATE::kWaitingForSleepAnim:
				return "waiting for sleep animation";
			case RE::SIT_SLEEP_STATE::kIsSleeping:
				return "sleeping";
			case RE::SIT_SLEEP_STATE::kWantToWake:
				return "wants to wake";
			default:
				return "?";
			}
		}

		const char* KnockName(RE::KNOCK_STATE_ENUM a_s)
		{
			switch (a_s) {
			case RE::KNOCK_STATE_ENUM::kNormal:
				return "normal";
			case RE::KNOCK_STATE_ENUM::kExplode:
				return "explode";
			case RE::KNOCK_STATE_ENUM::kExplodeLeadIn:
				return "explode lead-in";
			case RE::KNOCK_STATE_ENUM::kOut:
				return "knocked out";
			case RE::KNOCK_STATE_ENUM::kOutLeadIn:
				return "knocked out lead-in";
			case RE::KNOCK_STATE_ENUM::kQueued:
				return "queued";
			case RE::KNOCK_STATE_ENUM::kGetUp:
				return "getting up";
			case RE::KNOCK_STATE_ENUM::kDown:
				return "down";
			case RE::KNOCK_STATE_ENUM::kWaitForTaskQueue:
				return "waiting for task queue";
			default:
				return "?";
			}
		}

		bool GraphBool(RE::Actor* a, const char* a_var)
		{
			bool b = false;
			a->GetGraphVariableBool(RE::BSFixedString(a_var), b);
			return b;
		}

		// one line with everything that says "this actor's animation is stuck" (for the fix log and the live view)
		std::string AnimState(RE::Actor* a)
		{
			std::string out;
			if (const auto st = a->AsActorState()) {
				out += std::format("sit/sleep {} | knock {} | ", SitName(st->GetSitSleepState()), KnockName(st->GetKnockState()));
			}
			out += std::format("kill move {} | ragdoll {} | in midair {} | animation driven {} | synced {} | mounted {}", a->IsInKillMove(), a->IsInRagdollState(), a->IsInMidair(),
				GraphBool(a, "bAnimationDriven"), GraphBool(a, "bIsSynced"), a->IsOnMount());
			std::int32_t i = 0;
			if (a->GetGraphVariableInt(RE::BSFixedString("iState"), i)) {
				out += std::format(" | iState {}", i);
			}
			if (const auto pkg = a->GetCurrentPackage()) {
				out += " | package " + NameOf(pkg) + " (" + PackageType(pkg) + ")";
			}
			return out;
		}

		// ---------------------------------------------------------------- who is a follower
		static RE::TESFaction* FollowerFaction()
		{
			static const auto f = RE::TESForm::LookupByID<RE::TESFaction>(0x0005C84E);  // CurrentFollowerFaction
			return f;
		}

		bool IsFollower(RE::Actor* a)
		{
			if (!a || a->IsPlayerRef()) {
				return false;
			}
			return a->IsPlayerTeammate() || a->IsSummonedByPlayer() || (FollowerFaction() && a->IsInFaction(FollowerFaction()));
		}

		// every actor that has an AI process (loaded ones and the ones the game still runs nearby)
		std::vector<RE::Actor*> ProcessActors(bool a_highOnly)
		{
			std::vector<RE::Actor*> out;
			const auto              pl = RE::ProcessLists::GetSingleton();
			if (!pl) {
				return out;
			}
			auto add = [&](RE::BSTArray<RE::ActorHandle>& a_list) {
				for (auto& h : a_list) {
					if (auto p = h.get(); p && p.get()) {
						out.push_back(p.get());
					}
				}
			};
			add(pl->highActorHandles);
			if (!a_highOnly) {
				add(pl->middleHighActorHandles);
				add(pl->middleLowActorHandles);
				add(pl->lowActorHandles);
			}
			return out;
		}

		// ---------------------------------------------------------------- animation fix ladder
		using PushActorAway_t = float (*)(RE::AIProcess*, RE::Actor*, RE::NiPoint3&, float);

		RE::TESIdleForm* IdleByEditorID(const char* a_edid)
		{
			const auto dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return nullptr;
			}
			for (auto idle : dh->GetFormArray<RE::TESIdleForm>()) {
				if (idle && _stricmp(S(idle->GetFormEditorID()).c_str(), a_edid) == 0) {
					return idle;
				}
			}
			return nullptr;
		}

		struct FixState
		{
			int         next = 0;        // next step to run
			bool        awaiting = false;  // a step ran, waiting for "it worked" / "try the next fix"
			std::string last;            // what the last step did
		};
		std::map<RE::FormID, FixState> g_fix;  // main thread only

		struct FixView  // copy for the F1 page (render thread)
		{
			RE::FormID  id;
			std::string name, state, last, nextName;
			int         next, total;
			bool        awaiting, isPlayer;
		};
		std::mutex           g_viewLock;
		std::vector<FixView> g_fixView;

		std::vector<const char*> StepNames(bool a_player)
		{
			if (a_player) {
				return { "Back to normal (the game's IdleStop)", "Ragdoll and get up" };
			}
			return { "Back to normal (the game's IdleStop)", "Restart its AI package", "Ragdoll and get up", "Reload it (disable / enable)" };
		}

		void FixLog(const std::string& a_line)
		{
			const auto dir = SKSE::log::log_directory();
			if (!dir) {
				return;
			}
			std::error_code ec;
			fs::create_directories(*dir / "Snapshot", ec);
			std::ofstream f(*dir / "Snapshot" / "AnimationFixes.log", std::ios::app);
			f << "[" << Clock() << "] " << a_line << '\n';
		}

		// runs on the main thread
		std::string RunStep(RE::Actor* a, int a_step)
		{
			const bool player = a->IsPlayerRef();
			const auto names = StepNames(player);
			const std::string name = names[a_step];
			std::string       did;
			if (a_step == 0) {
				// the console's "sae IdleForceDefaultState" is only sent if the game has an idle with that editor ID;
				// IdleStop is what vanilla scripts play (PlayIdle(IdleStop)) to put an actor back to normal
				static RE::TESIdleForm* forceDefault = IdleByEditorID("IdleForceDefaultState");
				static RE::TESIdleForm* idleStop = IdleByEditorID("IdleStop");
				if (a->IsInKillMove()) {
					a->GetActorRuntimeData().boolFlags.reset(RE::Actor::BOOL_FLAGS::kIsInKillMove);
					did += "cleared the stuck kill-move flag; ";
				}
				if (forceDefault && !forceDefault->animEventName.empty()) {
					a->NotifyAnimationGraph(forceDefault->animEventName);
					did += std::format("sent \"{}\"; ", forceDefault->animEventName.c_str());
				}
				const auto proc = a->GetActorRuntimeData().currentProcess;
				if (idleStop && proc) {
					const bool ok = proc->PlayIdle(a, idleStop, nullptr);
					did += std::format("played IdleStop ({:08X}) - {}", idleStop->GetFormID(), ok ? "accepted" : "the game refused it");
				} else if (!idleStop) {
					did += "IdleStop not found in the load order";
				} else {
					did += "no AI process (not loaded?)";
				}
			} else if (!player && a_step == 1) {
				a->EvaluatePackage(true, false);
				did = "asked the game to pick its AI package again";
			} else if ((player && a_step == 1) || (!player && a_step == 2)) {
				if (a->IsOnMount()) {
					did = "skipped: mounted (dismount first)";
				} else if (const auto proc = a->GetActorRuntimeData().currentProcess) {
					// Precision's own fix for bugged get-ups: push the actor away from where it stands, with force 0
					static REL::Relocation<PushActorAway_t> push{ RELOCATION_ID(38858, 39895) };
					auto origin = a->GetPosition();
					push(proc, a, origin, 0.0f);
					did = "ragdolled in place; it gets up by itself";
				} else {
					did = "no AI process (not loaded?)";
				}
			} else if (!player && a_step == 3) {
				if (a->IsOnMount()) {
					did = "skipped: mounted";
				} else {
					a->Disable();
					const auto id = a->GetFormID();
					std::thread([id]() {
						std::this_thread::sleep_for(std::chrono::milliseconds(700));
						if (const auto tasks = SKSE::GetTaskInterface()) {
							tasks->AddTask([id]() {
								if (const auto actor = RE::TESForm::LookupByID<RE::Actor>(id)) {
									actor->Enable(false);
								}
							});
						}
					}).detach();
					did = "disabled, enabled again 0.7 s later (reloads its 3D and animation graph)";
				}
			}
			return name + ": " + did;
		}

		void RunNextFix(RE::FormID a_id)
		{
			const auto a = RE::TESForm::LookupByID<RE::Actor>(a_id);
			if (!a) {
				return;
			}
			auto&      st = g_fix[a_id];
			const auto total = static_cast<int>(StepNames(a->IsPlayerRef()).size());
			if (st.next >= total) {
				st = {};
				st.last = "All fixes tried. Only a game restart is left for this one.";
				Event("fix", ActorName(a) + ": all fixes tried - only a game restart is left");
				FixLog(ActorName(a) + std::format(" {:08X}: all fixes tried, none worked", a_id));
				return;
			}
			const auto before = AnimState(a);
			const auto did = RunStep(a, st.next);
			st.last = std::format("Fix {} of {}: {}", st.next + 1, total, did);
			st.awaiting = true;
			++st.next;
			Event("fix", ActorName(a) + " - " + st.last);
			FixLog(std::format("{} {:08X} fix {}/{} | before: {} | {}", ActorName(a), a_id, st.next, total, before, did));
		}

		void FixResult(RE::FormID a_id, bool a_ok)
		{
			const auto a = RE::TESForm::LookupByID<RE::Actor>(a_id);
			auto&      st = g_fix[a_id];
			if (!st.awaiting) {
				return;
			}
			FixLog(std::format("{} {:08X} fix {} {} | now: {}", ActorName(a), a_id, st.next, a_ok ? "WORKED" : "did not work", a ? AnimState(a) : ""));
			Event("fix", ActorName(a) + std::format(" - fix {} {}", st.next, a_ok ? "worked" : "did not work"));
			if (a_ok) {
				st = {};
				st.last = "Fixed.";
			} else {
				st.awaiting = false;
			}
		}

		// ---------------------------------------------------------------- JSON for one actor (main thread)
		std::string ActorJson(RE::Actor* a, RE::Actor* a_player, bool a_full)
		{
			auto        av = a->AsActorValueOwner();
			auto        bar = [&](RE::ActorValue v) { return std::format("[{},{}]", F(av->GetActorValue(v)), F(a->GetActorValueMax(v))); };
			const auto  st = a->AsActorState();
			const auto  pkg = a->GetCurrentPackage();
			const auto  target = a->GetActorRuntimeData().currentCombatTarget.get();
			const auto  p = a->GetPosition();
			const bool  isPlayer = a == a_player;
			std::string o = "{";
			o += std::format("\"id\":\"{:08X}\",\"name\":{},\"plugin\":{},\"level\":{},\"race\":{}", a->GetFormID(), J(ActorName(a)), J(PluginOf(a)), a->GetLevel(), J(NameOf(a->GetRace())));
			o += ",\"hp\":" + bar(RE::ActorValue::kHealth) + ",\"mp\":" + bar(RE::ActorValue::kMagicka) + ",\"sp\":" + bar(RE::ActorValue::kStamina);
			o += std::format(",\"dead\":{},\"combat\":{},\"target\":{},\"ghost\":{},\"sneak\":{},\"drawn\":{},\"ragdoll\":{},\"mount\":{},\"killmove\":{},\"disabled\":{}", B(a->IsDead(false)),
				B(a->IsInCombat()), J(target ? ActorName(target.get()) : ""), B(a->IsGhost()), B(a->IsSneaking()), B(st && st->IsWeaponDrawn()), B(a->IsInRagdollState()), B(a->IsOnMount()),
				B(a->IsInKillMove()), B(a->IsDisabled()));
			o += std::format(",\"sit\":{},\"knock\":{},\"animDriven\":{},\"synced\":{}", J(st ? SitName(st->GetSitSleepState()) : "?"), J(st ? KnockName(st->GetKnockState()) : "?"),
				B(GraphBool(a, "bAnimationDriven")), B(GraphBool(a, "bIsSynced")));
			o += std::format(",\"where\":{},\"pos\":[{},{},{}],\"dist\":{}", J(Where(a)), F(p.x), F(p.y), F(p.z), isPlayer ? "0" : F(a->GetDistance(a_player)));
			o += std::format(",\"pkg\":{{\"name\":{},\"type\":{},\"id\":\"{:08X}\",\"plugin\":{}}}", J(NameOf(pkg)), J(PackageType(pkg)), pkg ? pkg->GetFormID() : 0u, J(PluginOf(pkg)));
			if (!isPlayer && !a_full) {
				o += std::format(",\"hostile\":{}", B(a->Is3DLoaded() && a->IsHostileToActor(a_player)));
			}
			if (a_full) {
				o += ",\"effects\":[";
				int n = 0;
				if (const auto mt = a->AsMagicTarget()) {
					if (const auto list = mt->GetActiveEffectList()) {
						for (auto ae : *list) {
							if (!ae || ae->flags.any(RE::ActiveEffect::Flag::kInactive) || n >= 40) {
								continue;
							}
							const auto spell = ae->spell;
							o += std::format("{}{{\"name\":{},\"from\":{},\"plugin\":{},\"mag\":{},\"left\":{}}}", n++ ? "," : "", J(NameOf(ae->GetBaseObject())), J(NameOf(spell)), J(PluginOf(spell)),
								F(ae->magnitude), ae->duration > 0 ? F(ae->duration - ae->elapsedSeconds) : "-1");
						}
					}
				}
				o += "]";
				// fix ladder state
				const auto& fx = g_fix[a->GetFormID()];
				const auto  names = StepNames(isPlayer);
				o += std::format(",\"fix\":{{\"next\":{},\"total\":{},\"awaiting\":{},\"last\":{},\"nextName\":{}}}", fx.next, names.size(), B(fx.awaiting), J(fx.last),
					J(fx.next < static_cast<int>(names.size()) ? names[fx.next] : ""));
				o += ",\"anim\":" + J(AnimState(a));
				// package history, newest first
				o += ",\"history\":[";
				if (const auto it = g_tracks.find(a->GetFormID()); it != g_tracks.end()) {
					const double now = Now();
					bool         first = true;
					for (auto e = it->second.hist.rbegin(); e != it->second.hist.rend(); ++e) {
						const double secs = e->marker ? -1.0 : (e->seconds >= 0 ? e->seconds : now - e->start);
						o += std::format("{}{{\"real\":{},\"game\":{},\"pkg\":{},\"type\":{},\"where\":{},\"secs\":{},\"current\":{},\"marker\":{}}}", first ? "" : ",", J(e->realTime), J(e->gameTime),
							J(e->label), J(e->type), J(e->where), F(static_cast<float>(secs)), B(e->seconds < 0 && !e->marker), B(e->marker));
						first = false;
					}
				}
				o += "]";
			}
			return o + "}";
		}

		// ---------------------------------------------------------------- the poll (main thread, twice a second)
		std::map<RE::FormID, std::uint16_t> g_questStages;  // running quests and their stage
		bool                                g_questsPrimed = false;
		int                                 g_pollCount = 0;
		std::string                         g_questJson = "[]";

		void PollQuests()
		{
			const auto dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return;
			}
			std::map<RE::FormID, std::uint16_t> now;
			std::string                         o = "[";
			bool                                first = true;
			for (auto q : dh->GetFormArray<RE::TESQuest>()) {
				if (!q || !(q->IsEnabled() || q->IsStarting())) {
					continue;
				}
				const auto stage = q->GetCurrentStageID();
				now[q->GetFormID()] = stage;
				const std::string name = S(q->GetName());
				o += std::format("{}{{\"id\":\"{:08X}\",\"name\":{},\"edid\":{},\"plugin\":{},\"stage\":{},\"active\":{}}}", first ? "" : ",", q->GetFormID(), J(name), J(S(q->GetFormEditorID())),
					J(PluginOf(q)), stage, B(q->IsActive()));
				first = false;
				if (g_questsPrimed) {
					const auto label = (name.empty() ? S(q->GetFormEditorID()) : name) + std::format(" [{:08X} {}]", q->GetFormID(), PluginOf(q));
					if (const auto it = g_questStages.find(q->GetFormID()); it == g_questStages.end()) {
						Event("quest", "started: " + label + std::format(" - stage {}", stage));
					} else if (it->second != stage) {
						Event("quest", label + std::format(" - stage {} -> {}", it->second, stage));
					}
				}
			}
			if (g_questsPrimed) {
				for (auto& [id, stage] : g_questStages) {
					if (!now.contains(id)) {
						const auto q = RE::TESForm::LookupByID<RE::TESQuest>(id);
						Event("quest", "stopped: " + (q ? (S(q->GetName()).empty() ? S(q->GetFormEditorID()) : S(q->GetName())) : std::format("{:08X}", id)) +
						                   std::format(" (last stage {})", q ? q->GetCurrentStageID() : stage));
					}
				}
			}
			g_questStages = std::move(now);
			g_questsPrimed = true;
			g_questJson = o + "]";
		}

		void TrackPackage(RE::Actor* a)
		{
			auto&      t = g_tracks[a->GetFormID()];
			const auto pkg = a->GetCurrentPackage();
			const auto id = pkg ? pkg->GetFormID() : 0u;
			t.name = ActorName(a);
			if (t.seen && t.pkg == id) {
				return;
			}
			PkgEntry e;
			e.realTime = Clock();
			e.gameTime = GameClock();
			e.label = pkg ? std::format("{} [{:08X} {}]", NameOf(pkg), id, PluginOf(pkg)) : "(no package)";
			e.type = PackageType(pkg);
			e.where = Where(a);
			e.start = Now();
			if (t.seen) {
				Event("package", t.name + ": " + e.label + (e.type.empty() ? "" : " (" + e.type + ")"));
			}
			AddHistory(t, std::move(e));
			t.pkg = id;
			t.seen = true;
		}

		void Poll()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!g_inGame || !player || !player->Is3DLoaded()) {
				std::scoped_lock l{ g_jsonLock };
				g_liveJson = std::format(R"({{"connected":true,"inGame":false,"version":5,"time":{}}})", J(Clock()));
				return;
			}
			++g_pollCount;
			if (g_pollCount % 4 == 1) {
				PollQuests();  // every 2 seconds
			}
			std::vector<RE::Actor*> followers, nearby;
			for (auto a : ProcessActors(false)) {
				if (IsFollower(a)) {
					followers.push_back(a);
				}
			}
			for (auto a : ProcessActors(true)) {
				if (a != player && !IsFollower(a) && !a->IsDisabled()) {
					nearby.push_back(a);
				}
			}
			std::sort(nearby.begin(), nearby.end(), [&](auto x, auto y) { return x->GetDistance(player) < y->GetDistance(player); });
			if (nearby.size() > 40) {
				nearby.resize(40);
			}
			std::sort(followers.begin(), followers.end(), [](auto x, auto y) { return x->GetFormID() < y->GetFormID(); });
			for (auto f : followers) {
				TrackPackage(f);
			}

			std::string o = std::format(R"({{"connected":true,"inGame":true,"version":5,"time":{},"gameTime":{},"paused":{})", J(Clock()), J(GameClock()),
				B(RE::UI::GetSingleton() && RE::UI::GetSingleton()->GameIsPaused()));
			if (const auto sky = RE::Sky::GetSingleton(); sky && sky->currentWeather) {
				o += ",\"weather\":" + J(NameOf(sky->currentWeather));
			}
			o += ",\"player\":" + ActorJson(player, player, true);
			o += ",\"followers\":[";
			for (std::size_t i = 0; i < followers.size(); ++i) {
				o += (i ? "," : "") + ActorJson(followers[i], player, true);
			}
			o += "],\"nearby\":[";
			for (std::size_t i = 0; i < nearby.size(); ++i) {
				o += (i ? "," : "") + ActorJson(nearby[i], player, false);
			}
			o += "],\"quests\":" + g_questJson + "}";
			{
				std::scoped_lock l{ g_jsonLock };
				g_liveJson = std::move(o);
			}

			// F1 page copy
			std::vector<FixView> view;
			auto                 addView = [&](RE::Actor* a) {
                const auto& fx = g_fix[a->GetFormID()];
                const auto  names = StepNames(a == player);
                view.push_back({ a->GetFormID(), ActorName(a), AnimState(a), fx.last, fx.next < static_cast<int>(names.size()) ? names[fx.next] : "", fx.next,
                                    static_cast<int>(names.size()), fx.awaiting, a == player });
			};
			addView(player);
			for (auto f : followers) {
				addView(f);
			}
			std::scoped_lock l{ g_viewLock };
			g_fixView = std::move(view);
		}

		void PollThread()
		{
			while (true) {
				std::this_thread::sleep_for(std::chrono::milliseconds(500));
				if (const auto tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([]() { Poll(); });
				}
			}
		}

		// ---------------------------------------------------------------- the local web API
		std::string Query(const std::string& a_query, const std::string& a_key)
		{
			std::size_t i = 0;
			while (i < a_query.size()) {
				auto amp = a_query.find('&', i);
				if (amp == std::string::npos) {
					amp = a_query.size();
				}
				const auto part = a_query.substr(i, amp - i);
				const auto eq = part.find('=');
				if (part.substr(0, eq) == a_key) {
					return eq == std::string::npos ? "" : part.substr(eq + 1);
				}
				i = amp + 1;
			}
			return {};
		}

		void Send(SOCKET a_s, int a_code, const std::string& a_body, const char* a_type = "application/json; charset=utf-8")
		{
			const char* text = a_code == 200 ? "OK" : a_code == 204 ? "No Content" : a_code == 404 ? "Not Found" : "Bad Request";
			std::string out = std::format(
				"HTTP/1.1 {} {}\r\nContent-Type: {}\r\nContent-Length: {}\r\nAccess-Control-Allow-Origin: *\r\nAccess-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
				"Cache-Control: no-store\r\nConnection: close\r\n\r\n",
				a_code, text, a_type, a_body.size());
			out += a_body;
			std::size_t sent = 0;
			while (sent < out.size()) {
				const int n = send(a_s, out.data() + sent, static_cast<int>(std::min<std::size_t>(out.size() - sent, 1 << 20)), 0);
				if (n <= 0) {
					break;
				}
				sent += static_cast<std::size_t>(n);
			}
		}

		void Handle(SOCKET a_s)
		{
			DWORD timeout = 2000;
			setsockopt(a_s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
			std::string req;
			char        buf[4096];
			while (req.find("\r\n\r\n") == std::string::npos && req.size() < 16384) {
				const int n = recv(a_s, buf, sizeof(buf), 0);
				if (n <= 0) {
					break;
				}
				req.append(buf, n);
			}
			const auto sp1 = req.find(' ');
			const auto sp2 = sp1 == std::string::npos ? std::string::npos : req.find(' ', sp1 + 1);
			if (sp2 == std::string::npos) {
				return;
			}
			const auto method = req.substr(0, sp1);
			auto       target = req.substr(sp1 + 1, sp2 - sp1 - 1);
			std::string query;
			if (const auto q = target.find('?'); q != std::string::npos) {
				query = target.substr(q + 1);
				target.resize(q);
			}
			if (method == "OPTIONS") {
				Send(a_s, 204, "");
				return;
			}
			if (target == "/api/live") {
				std::string body;
				{
					std::scoped_lock l{ g_jsonLock };
					body = g_liveJson;
				}
				Send(a_s, 200, body);
			} else if (target == "/api/events") {
				const auto  since = std::strtoull(Query(query, "since").c_str(), nullptr, 10);
				std::string o = "{\"events\":[";
				std::uint64_t last = 0;
				{
					std::scoped_lock l{ g_evLock };
					bool first = true;
					for (auto& e : g_events) {
						if (e.id > since) {
							o += std::format("{}{{\"id\":{},\"time\":{},\"kind\":{},\"text\":{}}}", first ? "" : ",", e.id, J(e.time), J(e.kind), J(e.text));
							first = false;
						}
					}
					last = g_nextEv - 1;
				}
				Send(a_s, 200, o + std::format("],\"last\":{}}}", last));
			} else if (target == "/api/ping") {
				Send(a_s, 200, std::format(R"({{"ok":true,"version":5,"inGame":{}}})", B(g_inGame)));
			} else if (method == "POST" && (target == "/api/fix" || target == "/api/fixresult")) {
				const auto id = static_cast<RE::FormID>(std::strtoul(Query(query, "actor").c_str(), nullptr, 16));
				const bool ok = Query(query, "ok") == "1";
				const bool result = target == "/api/fixresult";
				if (const auto tasks = SKSE::GetTaskInterface(); tasks && id) {
					tasks->AddTask([id, ok, result]() {
						if (result) {
							FixResult(id, ok);
						} else {
							RunNextFix(id);
						}
					});
				}
				Send(a_s, 200, R"({"queued":true})");
			} else if (method == "POST" && target == "/api/snapshot") {
				if (g_takeSnapshot) {
					g_takeSnapshot(Query(query, "open") == "1");
				}
				Send(a_s, 200, R"({"queued":true})");
			} else if (method == "POST" && target == "/api/openlatest") {
				if (g_openLatest) {
					g_openLatest();
				}
				Send(a_s, 200, R"({"queued":true})");
			} else {
				Send(a_s, 404, R"({"error":"not found"})");
			}
		}

		void ServerThread()
		{
			WSADATA wsa{};
			if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
				logger::error("Live: WSAStartup failed");
				return;
			}
			SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
			if (listener == INVALID_SOCKET) {
				logger::error("Live: socket failed ({})", WSAGetLastError());
				return;
			}
			BOOL excl = TRUE;
			setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&excl), sizeof(excl));
			sockaddr_in addr{};
			addr.sin_family = AF_INET;
			addr.sin_port = htons(static_cast<u_short>(g_port));
			inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);  // this PC only; SnapshotLive.exe passes it on to other devices
			if (bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR || listen(listener, 16) == SOCKET_ERROR) {
				logger::error("Live: cannot listen on 127.0.0.1:{} (error {}) - is another program using that port? Change iPort under [Live] in Snapshot.ini", g_port,
					WSAGetLastError());
				closesocket(listener);
				return;
			}
			logger::info("Live: API on http://127.0.0.1:{}/api/live", g_port);
			while (true) {
				SOCKET s = accept(listener, nullptr, nullptr);
				if (s == INVALID_SOCKET) {
					std::this_thread::sleep_for(std::chrono::milliseconds(100));
					continue;
				}
				Handle(s);
				shutdown(s, SD_SEND);
				closesocket(s);
			}
		}

		// ---------------------------------------------------------------- F1 > Snapshot > Fix Animations
		void Txt(const std::string& a_text) { ImGuiMCP::TextUnformatted(a_text.c_str()); }
	}

	// ---------------------------------------------------------------- public
	void LoadSettings(const std::string& a_ini)
	{
		char buf[32]{};
		GetPrivateProfileStringA("Live", "bEnabled", "1", buf, sizeof(buf), a_ini.c_str());
		g_enabled = std::atoi(buf) != 0;
		GetPrivateProfileStringA("Live", "iPort", "8765", buf, sizeof(buf), a_ini.c_str());
		g_port = std::clamp(std::atoi(buf), 1024, 65535);
		logger::info("Live settings: enabled {} port {}", g_enabled, g_port);
	}

	bool IsEnabled() { return g_enabled; }
	int  Port() { return g_port; }

	void SetCallbacks(std::function<void(bool)> a_takeSnapshot, std::function<void()> a_openLatest)
	{
		g_takeSnapshot = std::move(a_takeSnapshot);
		g_openLatest = std::move(a_openLatest);
	}

	void Event(const std::string& a_kind, const std::string& a_text)
	{
		std::scoped_lock l{ g_evLock };
		g_events.push_back({ g_nextEv++, Clock(), a_kind, a_text });
		while (g_events.size() > kMaxEvents) {
			g_events.pop_front();
		}
	}

	std::vector<std::string> PackageHistory(RE::FormID a_actor)
	{
		std::vector<std::string> out;
		const auto               it = g_tracks.find(a_actor);
		if (it == g_tracks.end()) {
			return out;
		}
		const double now = Now();
		for (auto e = it->second.hist.rbegin(); e != it->second.hist.rend(); ++e) {
			if (e->marker) {
				out.push_back(std::format("{}  --- {} ---", e->realTime, e->label));
				continue;
			}
			const double secs = e->seconds >= 0 ? e->seconds : now - e->start;
			out.push_back(std::format("{}  game {}  {}  type {}  for {:.0f} s{}  at {}", e->realTime, e->gameTime, e->label, e->type, secs, e->seconds < 0 ? " (current)" : "", e->where));
		}
		return out;
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		if (!a_msg) {
			return;
		}
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kDataLoaded:
			if (g_enabled) {
				std::thread(ServerThread).detach();
				std::thread(PollThread).detach();
			}
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
			g_inGame = false;
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			if (a_msg->type == SKSE::MessagingInterface::kNewGame || a_msg->data) {
				const bool newGame = a_msg->type == SKSE::MessagingInterface::kNewGame;
				for (auto& [id, t] : g_tracks) {
					PkgEntry e;
					e.realTime = Clock();
					e.label = newGame ? "new game started" : "save loaded";
					e.start = Now();
					e.marker = true;
					AddHistory(t, std::move(e));
					t.seen = false;  // the next poll records the package the save put it on
				}
				g_fix.clear();
				g_questsPrimed = false;
				Event("game", newGame ? "new game started" : "save loaded");
				g_inGame = true;
			}
			break;
		case SKSE::MessagingInterface::kSaveGame:
			Event("game", "game saved");
			break;
		default:
			break;
		}
	}

	void __stdcall RenderFixPage()
	{
		ImGuiMCP::TextWrapped("When you or a follower is stuck in an animation, press Fix animation. Each press tries the next fix, gentlest first. Then tell it whether it worked.");
		ImGuiMCP::TextDisabled("Every try is logged with the actor's state to SKSE\\Snapshot\\AnimationFixes.log.");
		ImGuiMCP::Spacing();
		std::vector<FixView> view;
		{
			std::scoped_lock l{ g_viewLock };
			view = g_fixView;
		}
		if (!g_enabled) {
			ImGuiMCP::TextWrapped("The live part of Snapshot is off ([Live] bEnabled=0 in Snapshot.ini), so this page has no data. Turn it on and restart the game.");
			return;
		}
		if (view.empty()) {
			Txt("Load a save first.");
			return;
		}
		for (std::size_t i = 0; i < view.size(); ++i) {
			const auto& v = view[i];
			ImGuiMCP::SeparatorText(std::format("{}{}", v.name.empty() ? std::format("{:08X}", v.id) : v.name, v.isPlayer ? " (you)" : "").c_str());
			ImGuiMCP::TextWrapped("%s", v.state.c_str());
			if (!v.last.empty()) {
				ImGuiMCP::TextColored(ImGuiMCP::ImVec4{ 1.0f, 0.78f, 0.3f, 1.0f }, "%s", v.last.c_str());
			}
			const auto id = v.id;
			if (v.awaiting) {
				Txt("Did it work?");
				ImGuiMCP::SameLine();
				if (ImGuiMCP::Button(std::format("Yes, fixed##y{}", i).c_str())) {
					if (const auto tasks = SKSE::GetTaskInterface()) {
						tasks->AddTask([id]() { FixResult(id, true); });
					}
				}
				ImGuiMCP::SameLine();
				if (ImGuiMCP::Button(std::format("No - try the next fix##n{}", i).c_str())) {
					if (const auto tasks = SKSE::GetTaskInterface()) {
						tasks->AddTask([id]() {
							FixResult(id, false);
							RunNextFix(id);
						});
					}
				}
			} else if (ImGuiMCP::Button(std::format("Fix animation##f{}", i).c_str())) {
				if (const auto tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([id]() { RunNextFix(id); });
				}
			}
			if (!v.awaiting && v.next < v.total) {
				ImGuiMCP::SameLine();
				ImGuiMCP::TextDisabled("next: %s (%d of %d)", v.nextName.c_str(), v.next + 1, v.total);
			}
		}
	}
}
