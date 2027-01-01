// Snapshot - hold a key (default L) for 8 seconds in game and it writes a full troubleshooting
// snapshot: running quests, player stats, every NPC's factions, nearby NPCs with their AI packages,
// followers, load order, SKSE plugins, plus copies of the last 3 saves and all logs.
// 1.1.0: Progress Journal (Journal.cpp) - a crash-safe running record of progress, with restore in F1 > Snapshot.
// 1.1.1: quest stages are replayed one by one in the order they happened (every stage's script runs).
// 1.2.0: body / skeleton lines for every loaded NPC (drawn height vs real position, node offsets, extra data,
//        physics state, graph variables, animation clips playing) - to find what makes an NPC look like it floats.
// 1.3.0: GhostWatch - polls IsGhost() on every loaded actor every 500 ms; logs to GhostWatch.log the moment
//        any actor's ghost flag flips from false to true, with their active magic effects, to find what set it.
// 2:    CombatWatch (3: off by default, bEnabled in Snapshot.ini; log buffered) - logs combat start/end, every hit landed or taken, and every global variable change for the
//        player and all followers (with their combat actor values and active effects) to CombatWatch.log; the report
//        also gets a GLOBAL VARIABLES section. Built to find why the player sometimes deals zero damage.
// 4:    F1 > Snapshot menu: "Take Snapshot" page (take one, view any snapshot in the web browser, open folders) and
//        "Settings" page (every Snapshot.ini setting with buttons, sliders and checkboxes, saved at once).
//        HTML report (Html.cpp) next to the text report, optionally opened in the browser when done.
//        The GhostWatch / CombatWatch / Progress Journal logs are now copied into each snapshot too.
// 5:    Live (Live.cpp): live data for SnapshotLive.exe (second monitor / iPad), followers' AI package history
//        (last 50 changes each, also in the report), and Fix animation (F1 > Snapshot > Fix Animations, or the app).
// 6:    Worn gear vs what is drawn, for the player and followers (GearDetail): the skin and its body/hands addon, what the
//        inventory says is worn per slot, every biped slot actually drawn (3rd and 1st person: item, armor addon, model,
//        3D node attached or hidden), changes still waiting to be drawn, and every shape in the 3D. Marks
//        "DRAWN BUT NOT WORN", "WORN BUT NOT DRAWN", "CHANGE NOT APPLIED YET" and "NO HANDS". Built for 2026-12-15
//        (Ustengrav): armor stayed on the player after unequipping it, and the hands were gone.
// 7:    "CHANGE NOT APPLIED YET" was shown on every drawn slot in 6: the buffered slots are empty when nothing is
//        waiting, which is the normal state. Now it is shown only when something is really waiting to be drawn.
// 8:    Undone mod changes (Undone.cpp): for the current cell, every plugin that edits the cell and its references is read
//        from its file and compared field by field; REVERTED / OUTDATED changes, rated major or minor, with what to do.
//        Last session (SessionLog.cpp): how the previous game session ended and the errors it kept running through,
//        grouped by mod (The Watcher's LastSession.txt is included when present). Ideas inspired by BlackBox.
// 13:   PLAYER section: controls (which ones a script switched off, input context stack), input (blocked, auto-move,
//        what the move keys give, each input handler on/off), AI driving the player, open menus, camera state.
// 11:   New section WHAT IS DRAWN AROUND THE PLAYER: loaded objects near the player with model, plugins, every 3D piece
//        with its texture and bounds, collision; pieces reaching the player's spot, objects drawn twice, the crosshair target.
// 10:   Fix: crash at the main menu (reported on Nexus): GhostWatch called IsGhost on an actor whose base object
//        was not set yet (SimpleStart's Realm of Lorkhan actor); actors without a base object are now skipped.
// 18:   New section GROUND AND OBJECTS NEAR YOU (Ground.cpp), read from the running game's 3D scene: the landscape of each
//        cell around you (loaded, shown, which plugins), 42 spots of the screen and the line under your feet measured against
//        the real meshes, who put each mesh there, and every picture: loaded or not, size against its file. Built for the
//        dark water-like ground in Whiterun (2026-12-29).
// 17:   Every actor block (player, followers, nearby NPCs) gets a "ragdoll" line: her skeleton's Havok bodies, how many
//        are in the physics world, motion types, layers, the farthest body and the drawn COM distance, flagged when a
//        standing actor's ragdoll bodies move by themselves. GhostWatch.log also logs BODY OFF / BODY BACK for loaded
//        actors whose drawn body leaves their real place (Bodies.h). Built for Herika drawn 145 m up, Inigo 5 m up and
//        Willow dragged along the ground after DeliriumGate 16 ended stuck get-ups (2026-12-29).
// 16:   Fix: crash to desktop at the end of a bed sleep (EXCEPTION_SINGLE_STEP in VCRUNTIME140 memcpy). Snapshot 15's
//        CPU data breakpoints on the Sleep/Wait Menu flags could stay set on the main thread after the menu closed;
//        Scaleform then reused the freed menu memory and its memcpy hit the breakpoint. The breakpoints are removed
//        (no debug registers, no single-step handler); all other SleepTiming logging stays.
// 15:   SleepTiming TRACE: every sleep step with who called it (menu loop / PlayerCharacter::Update / free camera /
//        prison), the menu's getSliderValue result, per-frame pause state, and CPU data breakpoints naming the code
//        that writes the UI pause count or the Sleep/Wait Menu flags while the menu is open. Built to find why bed
//        sleep ran per frame (game unpaused under the menu) while Wait ran at the vanilla 1 game hour per second.
// 14:   SleepTiming (SleepTiming.cpp): while the Sleep/Wait Menu is open, SKSE\Snapshot\SleepTiming.log gets the frame time,
//        time multiplier, iFPSClamp, iSecondsToSleepPerUpdate, game clock and sleep steps every second, plus a check for
//        DLL hooks on the engine functions that run sleep. Built because sleep went by almost instantly.
// 9:    CombatWatch.log and GhostWatch.log are kept under 8 MB (LogCap.h): past it the oldest lines are dropped and the
//        newest 4 MB kept, with a note at the top (they grew without end: 26 MB and 11 MB seen).
// 21:   New section SCENES NEAR YOU (SceneLive.cpp, shared with ReSaverHelper): every scene with somebody near the player: the
//        phase it is in, what that phase waits for (each condition, true or not, its value now), what holds the scene up,
//        each actor and what is wrong with them, what happens in each phase. Built for scenes that hang (2027-01-01).
// 20:   New section SOUND (Sound.cpp): every Windows playback device and which one the game plays on, its level, volume and
//        mute, Skyrim's audio engine (voices, final mix, listener, echo), every sound category's volume, every sound playing
//        now with its speaker volumes; broken numbers are marked. SoundWatch.log records route and volume changes and the
//        moment the output breaks or goes silent. Built for all sound lost in Lost Knife Hideout (2026-12-31).
#include "Journal.h"
#include "Sound.h"
#include "Undone.h"
#include "Scene.h"
#include "SceneLive.h"

#include <sstream>
#include "Ground.h"
#include "Pictures.h"
#include "SessionLog.h"
#include "SleepTiming.h"
#include "GhostWatch.h"
#include "Bodies.h"
#include "CombatWatch.h"
#include "Html.h"
#include "Live.h"
#include "SKSEMenuFramework.h"
#include <Windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <filesystem>
#include <optional>
#include <map>
#include <numbers>
#include <set>

SKSEPluginInfo(
	.Version = REL::Version{ 20, 0, 0, 0 },
	.Name = "Snapshot"sv,
	.Author = "tonycubed2"sv,
	.StructCompatibility = SKSE::StructCompatibility::Independent,
	.RuntimeCompatibility = SKSE::VersionIndependence::AddressLibrary)

namespace fs = std::filesystem;

namespace
{
	// ---------------------------------------------------------------- settings (Data\SKSE\Plugins\Snapshot.ini)
	std::uint32_t g_key = 0x26;     // DirectX scan code: 0x26 = L
	float         g_holdSecs = 8.0f;
	int           g_saves = 3;
	float         g_radius = 10000.0f;
	bool          g_html = true;          // [Report] bHtmlReport: also write Snapshot report.html
	bool          g_openBrowser = false;  // [Report] bOpenInBrowser: open it in the web browser when done

	std::string IniPath() { return fs::absolute("Data\\SKSE\\Plugins\\Snapshot.ini").string(); }

	void WriteIni(const char* a_section, const char* a_key, const std::string& a_value)
	{
		if (!WritePrivateProfileStringA(a_section, a_key, a_value.c_str(), IniPath().c_str())) {
			logger::error("could not write {}={} to Snapshot.ini (error {})", a_key, a_value, GetLastError());
		}
	}

	void LoadSettings()
	{
		const auto ini = IniPath();
		char       buf[32]{};
		GetPrivateProfileStringA("General", "iHotkey", "38", buf, sizeof(buf), ini.c_str());
		g_key = static_cast<std::uint32_t>(std::strtoul(buf, nullptr, 10));
		GetPrivateProfileStringA("General", "fHoldSeconds", "8", buf, sizeof(buf), ini.c_str());
		g_holdSecs = std::strtof(buf, nullptr);
		GetPrivateProfileStringA("General", "iSavesToCopy", "3", buf, sizeof(buf), ini.c_str());
		g_saves = std::atoi(buf);
		GetPrivateProfileStringA("General", "fOutdoorRadius", "10000", buf, sizeof(buf), ini.c_str());
		g_radius = std::strtof(buf, nullptr);
		GetPrivateProfileStringA("Report", "bHtmlReport", "1", buf, sizeof(buf), ini.c_str());
		g_html = std::atoi(buf) != 0;
		GetPrivateProfileStringA("Report", "bOpenInBrowser", "0", buf, sizeof(buf), ini.c_str());
		g_openBrowser = std::atoi(buf) != 0;
		logger::info("Settings: key {} hold {}s saves {} radius {} html {} open in browser {}", g_key, g_holdSecs, g_saves, g_radius, g_html, g_openBrowser);
		Journal::LoadSettings(ini);
		Live::LoadSettings(ini);
		Pictures::LoadSettings(ini);
	}

	void ShowNotification(const char* a_text)
	{
		using func_t = void (*)(const char*, const char*, bool);
		static REL::Relocation<func_t> func{ RELOCATION_ID(52050, 52933) };
		func(a_text, nullptr, false);
	}

	// ---------------------------------------------------------------- text helpers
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

	std::string Label(const RE::TESForm* a_form)
	{
		if (!a_form) {
			return "(none)";
		}
		std::string out = "\"" + S(a_form->GetName()) + "\"";
		const auto  ed = S(a_form->GetFormEditorID());
		if (!ed.empty()) {
			out += " [" + ed + "]";
		}
		return out + std::format(" {:08X} <{}>", a_form->GetFormID(), PluginOf(a_form));
	}

	std::string RefLabel(RE::TESObjectREFR* a_ref)
	{
		if (!a_ref) {
			return "(none)";
		}
		const auto base = a_ref->GetBaseObject();
		return std::format("\"{}\" ref {:08X} <{}>  base {:08X} <{}>", S(a_ref->GetDisplayFullName()), a_ref->GetFormID(), PluginOf(a_ref),
			base ? base->GetFormID() : 0u, PluginOf(base));
	}

	std::string Pos(RE::TESObjectREFR* a_ref)
	{
		const auto p = a_ref->GetPosition();
		const auto r = a_ref->GetAngle();
		return std::format("x {:.1f}  y {:.1f}  z {:.1f}  facing {:.0f} deg", p.x, p.y, p.z, r.z * 180.0f / std::numbers::pi_v<float>);
	}

	std::string Where(RE::TESObjectREFR* a_ref)
	{
		std::string out;
		const auto  cell = a_ref->GetParentCell();
		if (cell) {
			out += "cell " + Label(cell);
			if (cell->IsInteriorCell()) {
				out += " (interior)";
			} else if (const auto c = cell->GetCoordinates()) {
				out += std::format(" (exterior grid {},{})", c->cellX, c->cellY);
			}
		} else {
			out += "cell (not loaded)";
		}
		if (const auto ws = a_ref->GetWorldspace()) {
			out += " | worldspace " + Label(ws);
		}
		std::string chain;
		for (auto loc = a_ref->GetCurrentLocation(); loc; loc = loc->parentLoc) {
			chain += (chain.empty() ? "" : " > ") + Label(loc);
		}
		if (!chain.empty()) {
			out += " | location " + chain;
		}
		return out;
	}

	const char* ObjState(RE::QUEST_OBJECTIVE_STATE a_s)
	{
		switch (a_s) {
		case RE::QUEST_OBJECTIVE_STATE::kDormant:
			return "dormant";
		case RE::QUEST_OBJECTIVE_STATE::kDisplayed:
			return "DISPLAYED";
		case RE::QUEST_OBJECTIVE_STATE::kCompleted:
			return "completed";
		case RE::QUEST_OBJECTIVE_STATE::kCompletedDisplayed:
			return "completed (shown)";
		case RE::QUEST_OBJECTIVE_STATE::kFailed:
			return "failed";
		case RE::QUEST_OBJECTIVE_STATE::kFailedDisplayed:
			return "failed (shown)";
		default:
			return "?";
		}
	}

	// ---------------------------------------------------------------- report writer
	struct Out
	{
		std::ofstream f;
		void          L(const std::string& a_line) { f << a_line << '\n'; }
		void          H(const std::string& a_title)
		{
			f << "\n================================================================================\n"
			  << a_title << "\n================================================================================\n";
		}
	};

	std::vector<RE::Actor*> AllActors()
	{
		std::vector<RE::Actor*> out;
		const auto& [map, lock] = RE::TESForm::GetAllForms();
		RE::BSReadLockGuard l{ lock };
		if (map) {
			for (auto& [id, form] : *map) {
				if (form && form->Is(RE::FormType::ActorCharacter) && !form->IsDeleted()) {
					if (const auto a = form->As<RE::Actor>(); a && a->GetBaseObject()) {  // (10) skip actors without a base yet
						out.push_back(a);
					}
				}
			}
		}
		std::sort(out.begin(), out.end(), [](auto x, auto y) { return x->GetFormID() < y->GetFormID(); });
		return out;
	}

	std::string Factions(RE::Actor* a_actor)
	{
		std::string out;
		a_actor->VisitFactions([&](RE::TESFaction* a_faction, std::int8_t a_rank) {
			if (a_faction) {
				out += std::format("{}    {} rank {}{}\n", "", Label(a_faction), a_rank, a_rank < 0 ? " (removed)" : "");
			}
			return false;
		});
		return out;
	}


	// ---------------------------------------------------------------- body / skeleton (1.2.0)
	// Why an NPC can look like it floats while it really stands on the ground: the game keeps its real position
	// (the reference / character controller) separate from where its skeleton is drawn. These lines show both,
	// the node chain from the 3D root down to the skeleton with each node's own offset (a high-heel offset sits on
	// the "NPC" node), the extra data mods put on those nodes, the physics state, and the animation clips playing.

	const char* CharState(RE::hkpCharacterStateType a_s)
	{
		switch (a_s) {
		case RE::hkpCharacterStateType::kOnGround:
			return "on ground";
		case RE::hkpCharacterStateType::kJumping:
			return "jumping";
		case RE::hkpCharacterStateType::kInAir:
			return "in air";
		case RE::hkpCharacterStateType::kClimbing:
			return "climbing";
		case RE::hkpCharacterStateType::kFlying:
			return "FLYING";
		case RE::hkpCharacterStateType::kSwimming:
			return "swimming";
		default:
			return "other";
		}
	}

	std::string ExtraDataOf(RE::NiAVObject* a_node)
	{
		std::string out;
		if (!a_node) {
			return out;
		}
		const auto n = a_node->GetExtraDataSize();
		for (std::uint16_t i = 0; i < n && i < 64; ++i) {
			auto* ed = a_node->GetExtraDataAt(i);
			if (!ed) {
				continue;
			}
			std::string item = S(ed->GetName().c_str());
			if (item.empty()) {
				item = "(unnamed)";
			}
			if (const auto f = netimmerse_cast<RE::NiFloatExtraData*>(ed)) {
				item += std::format(" = {:.2f}", f->value);
			} else if (const auto t = netimmerse_cast<RE::NiStringExtraData*>(ed); t && t->value) {
				std::string v = t->value;
				if (v.size() > 60) {
					v = v.substr(0, 60) + "...";
				}
				item += " = \"" + v + "\"";
			}
			out += (out.empty() ? "" : ", ") + item;
		}
		return out;
	}

	// Animation clips the behaviour graphs are playing right now (raw pointers only, read under SEH so a graph
	// that is being rebuilt can't crash the snapshot).
	struct ClipList
	{
		const char* name[48]{};
		float       weight[48]{};
		int         count = 0;
	};

	void CollectClipsRaw(RE::hkbBehaviorGraph* a_graph, ClipList* a_out, int a_depth)
	{
		__try {
			if (!a_graph || !a_graph->activeNodes || a_depth > 4) {
				return;
			}
			auto&     nodes = *a_graph->activeNodes;
			const int size = nodes.size();
			for (int i = 0; i < size && i < 512; ++i) {
				auto& info = nodes[i];
				auto* node = info.nodeClone ? info.nodeClone : info.nodeTemplate;
				if (!node) {
					continue;
				}
				const auto* cls = node->GetClassType();
				if (!cls || !cls->name) {
					continue;
				}
				if (std::strcmp(cls->name, "hkbClipGenerator") == 0) {
					auto* clip = static_cast<RE::hkbClipGenerator*>(node);
					const char* n = clip->animationName.data();
					if (n && a_out->count < 48) {
						a_out->name[a_out->count] = n;
						a_out->weight[a_out->count] = 0.0f;
						++a_out->count;
					}
				}
				if (info.behavior && info.behavior != a_graph) {
					CollectClipsRaw(info.behavior, a_out, a_depth + 1);
				}
			}
		} __except (1) {
		}
	}

	// ---------------------------------------------------------------- face: everything that decides what the face shows
	// The animation data (expression / modifier / phoneme / custom keyframes: the ones scripts and the console set, the
	// dialogue ones and the "final" ones), blinking state, the face node on the head and whether it uses the same
	// animation data, every shape on the face node with its type and extra data, and the head parts with their morph files.
	const char* const kExprNames[] = { "DialogueAnger", "DialogueFear", "DialogueHappy", "DialogueSad", "DialogueSurprise", "DialoguePuzzled",
		"DialogueDisgusted", "MoodNeutral", "MoodAnger", "MoodFear", "MoodHappy", "MoodSad", "MoodSurprise", "MoodPuzzled", "MoodDisgusted",
		"CombatAnger", "CombatShout" };
	const char* const kModNames[] = { "BlinkLeft", "BlinkRight", "BrowDownLeft", "BrowDownRight", "BrowInLeft", "BrowInRight", "BrowUpLeft",
		"BrowUpRight", "LookDown", "LookLeft", "LookRight", "LookUp", "SquintLeft", "SquintRight", "HeadPitch", "HeadRoll", "HeadYaw" };
	const char* const kPhonNames[] = { "Aah", "BigAah", "BMP", "ChJSh", "DST", "Eee", "Eh", "FV", "I", "K", "N", "Oh", "OohQ", "R", "Th", "W" };

	std::string Keyframe(const RE::BSFaceGenKeyframeMultiple& k, const char* const* a_names, std::size_t a_nameCount, bool a_always)
	{
		std::string out = std::format("count {} updated {}:", k.count, k.isUpdated);
		if (!k.values) {
			return out + " (no values)";
		}
		bool any = false;
		for (std::uint32_t i = 0; i < k.count && i < 64; ++i) {
			const float v = k.values[i];
			if (a_always || v != 0.0f) {
				out += std::format(" {}={:.2f}", i < a_nameCount ? a_names[i] : std::to_string(i).c_str(), v);
				any = true;
			}
		}
		return any ? out : out + " all 0";
	}

	void FaceDetail(Out& o, RE::Actor* a)
	{
		auto* data = a->GetFaceGenAnimationData();
		if (!data) {
			o.L("  face       no face animation data");
		} else {
			o.L(std::format("  face       animation data {:p} | blink stage {} timer {:.2f} | eyes hold (unk21A) {} | expression override {} | eyes heading {:.2f} pitch {:.2f} | unk214..219 {} {} {} {} {} {}",
				static_cast<void*>(data), static_cast<std::uint32_t>(data->eyesBlinkingStage), data->eyesBlinkingTimer, data->unk21A, data->exprOverride,
				data->eyesHeading, data->eyesPitch, data->unk214, data->unk215, data->unk216, data->unk217, data->unk218, data->unk219));
			o.L("    expression (script/console)  " + Keyframe(data->expressionKeyFrame, kExprNames, std::size(kExprNames), false));
			o.L("    expression final             " + Keyframe(data->expression3, kExprNames, std::size(kExprNames), false));
			o.L("    modifier   (script/console)  " + Keyframe(data->modifierKeyFrame, kModNames, std::size(kModNames), false));
			o.L("    modifier   dialogue          " + Keyframe(data->modifier1, kModNames, std::size(kModNames), false));
			o.L("    modifier   final             " + Keyframe(data->modifier3, kModNames, std::size(kModNames), false));
			o.L("    phoneme    (script/console)  " + Keyframe(data->phenomeKeyFrame, kPhonNames, std::size(kPhonNames), false));
			o.L("    phoneme    dialogue          " + Keyframe(data->phoneme1, kPhonNames, std::size(kPhonNames), false));
			o.L("    phoneme    final             " + Keyframe(data->phoneme3, kPhonNames, std::size(kPhonNames), false));
			o.L("    custom     (script/console)  " + Keyframe(data->customKeyFrame, nullptr, 0, false));
			o.L("    custom     final             " + Keyframe(data->custom3, nullptr, 0, false));
		}
		auto* node = a->GetFaceNodeSkinned();
		if (!node) {
			o.L("  face node  none (no BSFaceGenNiNode on the head)");
		} else {
			auto& rd = node->GetRuntimeData();
			auto* nodeData = rd.animationData.get();
			o.L(std::format("  face node  \"{}\" flags 0x{:04X} last time {:.2f} | its animation data {:p} {} | {} shapes",
				S(node->name.c_str()), rd.flags, rd.lastTime, static_cast<void*>(nodeData),
				nodeData == data ? "(same as the actor's)" : "<-- NOT THE ACTOR'S ANIMATION DATA", node->GetChildren().size()));
			for (auto& child : node->GetChildren()) {
				if (!child) {
					continue;
				}
				std::string extras;
				for (std::uint16_t i = 0; i < child->extraDataSize; ++i) {
					auto* x = child->extra ? child->extra[i] : nullptr;
					if (x) {
						extras += std::format(" {}({})", S(x->name.c_str()), x->GetRTTI() ? S(x->GetRTTI()->GetName()) : "?");
					}
				}
				o.L(std::format("    shape  \"{}\" {} | hidden {} | extra data:{}", S(child->name.c_str()),
					child->GetRTTI() ? S(child->GetRTTI()->GetName()) : "?", child->GetFlags().any(RE::NiAVObject::Flag::kHidden),
					extras.empty() ? " none" : extras));
			}
		}
		if (auto* base = a->GetActorBase(); base && base->headParts) {
			for (std::int8_t i = 0; i < base->numHeadParts; ++i) {
				auto* hp = base->headParts[i];
				if (!hp) {
					continue;
				}
				o.L(std::format("    head part {} type {} model \"{}\" | morphs race \"{}\" expression \"{}\" chargen \"{}\"", Label(hp),
					static_cast<std::uint32_t>(hp->type.underlying()), S(hp->model.c_str()),
					S(hp->morphs[0].model.c_str()), S(hp->morphs[1].model.c_str()), S(hp->morphs[2].model.c_str())));
			}
		}
	}

	void BodyDetail(Out& o, RE::Actor* a)
	{
		auto* root = a->Get3D(false);
		if (!root) {
			o.L("  body       3D not loaded");
			return;
		}
		const float rz = a->GetPositionZ();
		auto        find = [&](const char* a_name) { return root->GetObjectByName(RE::BSFixedString(a_name)); };
		auto        h = [&](RE::NiAVObject* a_n) { return a_n ? std::format("{:+.1f}", a_n->world.translate.z - rz) : std::string("-"); };
		auto* npcRoot = find("NPC Root [Root]");
		auto* npc = find("NPC");
		auto* com = find("NPC COM [COM ]");
		auto* pelvis = find("NPC Pelvis [Pelv]");
		auto* lf = find("NPC L Foot [Lft ]");
		auto* rf = find("NPC R Foot [Rft ]");
		auto* head = find("NPC Head [Head]");
		o.L(std::format("  body       drawn height above its real position (z {:.1f}): 3D root {} | NPC {} | NPC Root {} | COM {} | pelvis {} | L foot {} | R foot {} | head {}   scale {:.2f}",
			rz, h(root), h(npc), h(npcRoot), h(com), h(pelvis), h(lf), h(rf), h(head), a->GetScale()));
		if (lf && rf) {
			const float low = (std::min)(lf->world.translate.z, rf->world.translate.z) - rz;
			o.L(std::format("  feet       lowest foot {:+.1f} above its real position{}", low, low > 20.0f ? "   <-- BOTH FEET OFF THE GROUND" : ""));
		}
		std::string chain;
		for (auto* n = npcRoot ? npcRoot : (com ? com : npc); n; n = n->parent) {
			const auto& t = n->local.translate;
			chain = std::format("\"{}\" (offset {:.1f} {:.1f} {:+.1f}, scale {:.2f})", S(n->name.c_str()), t.x, t.y, t.z, n->local.scale) + (chain.empty() ? "" : " > ") + chain;
			if (n == root) {
				break;
			}
		}
		o.L("  skeleton   " + chain);
		for (auto* n : { root, npc, npcRoot }) {
			if (n) {
				const auto ed = ExtraDataOf(n);
				if (!ed.empty()) {
					o.L("  extra data on \"" + S(n->name.c_str()) + "\": " + ed);
				}
			}
		}
		std::string phys = std::format("ragdoll {} | in midair {}", a->IsInRagdollState(), a->IsInMidair());
		if (const auto st = a->AsActorState()) {
			phys += std::format(" | knock state {} | flying {} | sit/sleep state {}", static_cast<int>(st->GetKnockState()), st->IsFlying(), static_cast<int>(st->GetSitSleepState()));
		}
		if (const auto cc = a->GetCharController()) {
			phys += std::format(" | controller {} | fall time {:.2f} | flags {:#x}{}{}", CharState(cc->context.currentState), cc->fallTime, cc->flags.underlying(),
				cc->flags.any(RE::CHARACTER_FLAGS::kNoGravityOnGround) ? " NoGravityOnGround" : "", cc->flags.any(RE::CHARACTER_FLAGS::kNoSim) ? " NoSim" : "");
		} else {
			phys += " | controller (none)";
		}
		o.L("  physics    " + phys);
		// 17: her skeleton's Havok bodies (loose ragdoll bodies drag her drawn body away from her real place)
		o.L("  ragdoll    " + Bodies::Line(Bodies::Read(a)));
		std::string vars;
		for (const char* v : { "bInJumpState", "bAnimationDriven", "bIsSynced", "bHumanoidFootIKEnable", "bHeadTrackSpine", "IsBlocking", "bIsRiding", "bAllowRotation" }) {
			bool b = false;
			if (a->GetGraphVariableBool(RE::BSFixedString(v), b)) {
				vars += std::format("{} {} | ", v, b);
			}
		}
		for (const char* v : { "iState", "iSyncIdleLocomotion", "iLeftHandType", "iRightHandType" }) {
			std::int32_t i = 0;
			if (a->GetGraphVariableInt(RE::BSFixedString(v), i)) {
				vars += std::format("{} {} | ", v, i);
			}
		}
		for (const char* v : { "Speed", "Direction" }) {
			float f = 0.0f;
			if (a->GetGraphVariableFloat(RE::BSFixedString(v), f)) {
				vars += std::format("{} {:.1f} | ", v, f);
			}
		}
		if (!vars.empty()) {
			o.L("  graph      " + vars.substr(0, vars.size() - 3));
		}
		RE::BSTSmartPointer<RE::BSAnimationGraphManager> mgr;
		if (a->GetAnimationGraphManager(mgr) && mgr) {
			for (std::uint32_t gi = 0; gi < mgr->graphs.size(); ++gi) {
				auto* g = mgr->graphs[gi].get();
				if (!g) {
					continue;
				}
				ClipList clips;
				CollectClipsRaw(g->behaviorGraph, &clips, 0);
				std::string list;
				std::set<std::string> seen;
				for (int i = 0; i < clips.count; ++i) {
					std::string n = clips.name[i];
					if (seen.insert(n).second) {
						list += (list.empty() ? "" : ", ") + n;
					}
				}
				o.L(std::format("  animation  graph {} \"{}\": {}", gi, S(g->projectName.c_str()), list.empty() ? "(no clips found)" : list));
			}
		}
	}

	// Snapshot 6: what the character wears (inventory) next to what is really drawn on the body (the biped, 3rd and
	// 1st person), the skin (body / hands) and every shape in the 3D. Built for "armor stays on after unequipping,
	// no hands": it shows a piece drawn but no longer worn, a piece worn but not drawn, a change still waiting
	// (buffered), and whether the hands slot (33) has anything drawn at all.
	const char* kSlotNames[32] = { "Head", "Hair", "Body", "Hands", "Forearms", "Amulet", "Ring", "Feet", "Calves", "Shield", "Tail", "LongHair",
		"Circlet", "Ears", "Face/mouth", "Neck", "Chest primary", "Back", "Misc1", "Pelvis primary", "Decapitate head", "Decapitate",
		"Pelvis secondary", "Leg right", "Leg left", "Face jewelry", "Chest secondary", "Shoulder", "Arm left", "Arm right", "Misc2", "FX01" };

	std::string NodeState(RE::NiAVObject* a_node, RE::NiAVObject* a_root)
	{
		if (!a_node) {
			return "no 3D";
		}
		bool inTree = false;
		bool hidden = false;
		for (auto* n = a_node; n; n = n->parent) {
			if (n->GetFlags().any(RE::NiAVObject::Flag::kHidden)) {
				hidden = true;
			}
			if (n == a_root) {
				inTree = true;
				break;
			}
		}
		return std::format("node \"{}\" {}{}", S(a_node->name.c_str()), inTree ? "attached to the body" : "NOT attached to the body", hidden ? ", HIDDEN" : "");
	}

	void BipedDetail(Out& o, RE::Actor* a, bool a_first, RE::TESObjectARMO* a_skin)
	{
		const char* view = a_first ? "1st person" : "3rd person";
		auto*       root = a->Get3D(a_first);
		const auto& bipPtr = a->GetBiped(a_first);
		auto*       bip = bipPtr.get();
		if (!bip) {
			o.L(std::format("  drawn {}: no biped", view));
			return;
		}
		o.L(std::format("  drawn {} (biped slots: item / armor addon / model / 3D node):", view));
		for (std::uint32_t i = 0; i < RE::BIPED_OBJECTS::kTotal; ++i) {
			const auto& b = bip->objects[i];
			const auto& p = bip->bufferedObjects[i];
			const bool  pending = (p.item || p.addon) && (p.item != b.item || p.addon != b.addon);  // an empty buffer is the normal state
			if (!b.item && !b.addon && !b.partClone && !pending) {
				continue;
			}
			std::string slot = i < 32 ? std::format("{} {}", 30 + i, kSlotNames[i]) : std::format("weapon {}", i);
			std::string what = b.item == a_skin && a_skin ? "SKIN " + Label(b.item) : Label(b.item);
			std::string line = std::format("    slot {}: {} | addon {} | model \"{}\" | {}{}", slot, what, Label(b.addon), b.part ? S(b.part->GetModel()) : std::string(),
				NodeState(b.partClone.get(), root), b.skinned ? " | skinned" : "");
			if (i < 32 && b.item && b.item != a_skin) {
				auto* worn = a->GetWornArmor(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(1u << i), true);
				if (worn != b.item && b.item->IsArmor()) {
					line += "   <-- DRAWN BUT NOT WORN";
				}
			}
			o.L(line);
			if (pending) {
				o.L(std::format("        waiting to be drawn (buffered): {} | addon {}   <-- CHANGE NOT APPLIED YET", Label(p.item), Label(p.addon)));
			}
		}
		for (std::uint32_t i = 0; i < 32; ++i) {
			auto* worn = a->GetWornArmor(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(1u << i), true);
			if (worn && bip->objects[i].item != worn) {
				o.L(std::format("    slot {} {}: worn {} but drawn {}   <-- WORN BUT NOT DRAWN", 30 + i, kSlotNames[i], Label(worn), Label(bip->objects[i].item)));
			}
		}
		const auto& hands = bip->objects[RE::BIPED_OBJECTS::kHands];
		if (!hands.partClone) {
			o.L(std::format("    slot 33 Hands: nothing drawn ({})   <-- NO HANDS", hands.item ? "item " + Label(hands.item) + " but no 3D" : "no item"));
		}
	}

	void GearDetail(Out& o, RE::Actor* a, bool a_isPlayer)
	{
		auto* base = a->GetActorBase();
		auto* race = a->GetRace();
		auto* skin = a->GetSkin();
		o.L(std::format("  skin       {} (from {})", Label(skin), base && base->skin ? "the NPC" : "the race"));
		if (skin && race) {
			for (auto* arma : skin->armorAddons) {
				if (arma && (arma->race == race || std::ranges::find(arma->additionalRaces, race) != arma->additionalRaces.end())) {
					const std::size_t sex = base && base->GetSex() == RE::SEX::kFemale ? 1 : 0;
					o.L(std::format("    skin addon {} slots {:#010x} model \"{}\" 1st person \"{}\"", Label(arma), arma->GetSlotMask().underlying(),
						S(arma->bipedModels[sex].GetModel()), S(arma->bipedModel1stPersons[sex].GetModel())));
				}
			}
		}
		o.L("  worn (inventory, by slot):");
		std::set<RE::TESObjectARMO*> listed;
		for (std::uint32_t i = 0; i < 32; ++i) {
			auto* worn = a->GetWornArmor(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(1u << i), true);
			if (worn && listed.insert(worn).second) {
				o.L(std::format("    {} (slots {:#010x}, first slot {} {})", Label(worn), worn->GetSlotMask().underlying(), 30 + i, kSlotNames[i]));
			}
		}
		if (listed.empty()) {
			o.L("    nothing");
		}
		if (!a->Is3DLoaded()) {
			o.L("  drawn      3D not loaded");
			return;
		}
		BipedDetail(o, a, false, skin);
		if (a_isPlayer) {
			BipedDetail(o, a, true, skin);
		}
		for (bool first : { false, true }) {
			if (first && !a_isPlayer) {
				break;
			}
			auto* root = a->Get3D(first);
			if (!root) {
				continue;
			}
			std::vector<std::string> shapes;
			RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) {
				bool hidden = false;
				for (RE::NiAVObject* n = g; n; n = n->parent) {
					if (n->GetFlags().any(RE::NiAVObject::Flag::kHidden)) {
						hidden = true;
						break;
					}
					if (n == root) {
						break;
					}
				}
				shapes.push_back(std::format("\"{}\" in \"{}\"{}", S(g->name.c_str()), g->parent ? S(g->parent->name.c_str()) : std::string(), hidden ? " HIDDEN" : ""));
				return shapes.size() >= 300 ? RE::BSVisit::BSVisitControl::kStop : RE::BSVisit::BSVisitControl::kContinue;
			});
			o.L(std::format("  shapes in the {} 3D ({}):", first ? "1st person" : "3rd person", shapes.size()));
			for (auto& s : shapes) {
				o.L("    " + s);
			}
		}
	}

	// (13) why the player may not move or turn as asked: controls a script switched off, input blocked, AI driving
	// the player, open menus, the camera, what the movement keys are giving
	void PlayerControlDetail(Out& o, RE::Actor* a)
	{
		auto* pc = a->As<RE::PlayerCharacter>();
		if (auto* cm = RE::ControlMap::GetSingleton()) {
			using F = RE::UserEvents::USER_EVENT_FLAG;
			const std::pair<F, const char*> names[] = { { F::kMovement, "movement" }, { F::kLooking, "looking" }, { F::kActivate, "activate" },
				{ F::kMenu, "menu" }, { F::kConsole, "console" }, { F::kPOVSwitch, "camera switch" }, { F::kFighting, "fighting" },
				{ F::kSneaking, "sneaking" }, { F::kMainFour, "main menus" }, { F::kWheelZoom, "wheel zoom" }, { F::kJumping, "jumping" },
				{ F::kVATS, "VATS" } };
			const auto& rt = cm->GetRuntimeData();
			std::string off;
			for (auto& [f, n] : names) {
				if (!rt.enabledControls.all(f)) {
					off += (off.empty() ? "" : ", ") + std::string(n);
				}
			}
			std::string ctx;
			for (auto c : rt.contextPriorityStack) {
				ctx += (ctx.empty() ? "" : " > ") + std::to_string(static_cast<int>(c));
			}
			o.L(std::format("  controls   switched OFF: {}   (flags 0x{:X})   input context stack (bottom > top, 0 = gameplay): {}",
				off.empty() ? std::string("none") : off, static_cast<std::uint32_t>(rt.enabledControls.underlying()), ctx.empty() ? std::string("(empty)") : ctx));
		}
		if (auto* ctl = RE::PlayerControls::GetSingleton()) {
			const auto& d = ctl->data;
			auto hs = [](RE::PlayerInputHandler* h) { return h ? (h->IsInputEventHandlingEnabled() ? "on" : "OFF") : "none"; };
			o.L(std::format("  input      blockPlayerInput {} | auto-move {} | running {} | move keys ({:.2f}, {:.2f}) prev ({:.2f}, {:.2f}) | look ({:.2f}, {:.2f}) | "
							"POV script mode {} | beast POV {} | remap mode {} | handlers: movement {} look {} sprint {} jump {} activate {} attack/block {} sneak {} auto-move {} toggle run {} camera {}",
				ctl->blockPlayerInput, d.autoMove, d.running, d.moveInputVec.x, d.moveInputVec.y, d.prevMoveVec.x, d.prevMoveVec.y, d.lookInputVec.x, d.lookInputVec.y,
				d.povScriptMode, d.povBeastMode, d.remapMode, hs(ctl->movementHandler), hs(ctl->lookHandler), hs(ctl->sprintHandler), hs(ctl->jumpHandler),
				hs(ctl->activateHandler), hs(ctl->attackBlockHandler), hs(ctl->sneakHandler), hs(ctl->autoMoveHandler), hs(ctl->toggleRunHandler), hs(ctl->togglePOVHandler)));
		}
		if (pc) {
			const auto& f = pc->GetPlayerRuntimeData().playerFlags;
			const auto  pkg = pc->GetCurrentPackage();
			o.L(std::format("  AI         driven by AI: to position {} | from position {} | package {} | movement controller {} | current package {}",
				f.aiControlledToPos, f.aiControlledFromPos, f.aiControlledPackage, pc->GetActorRuntimeData().movementController ? "YES" : "no",
				pkg ? Label(pkg) + "  type " + S(pkg->GetObjectTypeName()) : std::string("(none)")));
		}
		if (auto* ui = RE::UI::GetSingleton()) {
			std::string open;
			for (auto& [name, entry] : ui->menuMap) {
				if (entry.menu && ui->IsMenuOpen(name)) {
					open += (open.empty() ? "" : ", ") + std::string(name.c_str());
				}
			}
			o.L(std::format("  menus      open: {} | game paused {}", open.empty() ? std::string("none") : open, ui->GameIsPaused()));
		}
		if (auto* cam = RE::PlayerCamera::GetSingleton(); cam && cam->currentState) {
			static const char* kCam[] = { "first person", "auto vanity", "VATS", "free", "iron sights", "furniture", "transition", "tween menu",
				"third person 1", "third person 2", "horse", "bleedout", "dragon" };
			const auto id = static_cast<std::uint32_t>(cam->currentState->id);
			o.L(std::format("  camera     {} ({})", id < std::size(kCam) ? kCam[id] : "?", id));
		}
	}

	void ActorDetail(Out& o, RE::Actor* a, RE::Actor* a_player, bool a_isPlayer)
	{
		auto base = a->GetActorBase();
		o.L("--------------------------------------------------------------------------------");
		o.L(RefLabel(a));
		o.L("  base NPC   " + Label(base));
		o.L("  race       " + Label(a->GetRace()) + std::format("   sex {}   level {}", base && base->GetSex() == RE::SEX::kFemale ? "female" : "male", a->GetLevel()));
		o.L("  position   " + Pos(a));
		o.L("  where      " + Where(a));
		if (a->Is3DLoaded()) {
			BodyDetail(o, a);
			FaceDetail(o, a);
		}
		if (!a_isPlayer) {
			o.L(std::format("  distance to player {:.0f} units   3D loaded {}", a->GetDistance(a_player), a->Is3DLoaded()));
		}
		o.L(std::format("  state      dead {} | disabled {} | in combat {} | hostile to player {} | essential {} | protected {} | AI enabled {} | teammate {} | summoned {} | sneaking {} | mounted {} | weapon drawn {} | ghost {}",
			a->IsDead(false), a->IsDisabled(), a->IsInCombat(), (a_isPlayer || !a->Is3DLoaded()) ? false : a->IsHostileToActor(a_player), a->IsEssential(), a->IsProtected(),
			a->IsAIEnabled(), a->IsPlayerTeammate(), a->IsSummoned(), a->IsSneaking(), a->IsOnMount(),
			a->AsActorState() ? a->AsActorState()->IsWeaponDrawn() : false, a->IsGhost()));
		if (const auto target = a->GetActorRuntimeData().currentCombatTarget.get()) {
			o.L("  combat target " + RefLabel(target.get()));
		}
		if (a_isPlayer) {
			PlayerControlDetail(o, a);
		}
		if (!a_isPlayer) {
			const auto pkg = a->GetCurrentPackage();
			o.L("  CURRENT PACKAGE " + (pkg ? Label(pkg) + "  type " + S(pkg->GetObjectTypeName()) : std::string("(none)")));
			if (const auto hist = Live::PackageHistory(a->GetFormID()); !hist.empty()) {
				o.L("  AI package history this game session (newest first, last 50):");
				for (auto& h : hist) {
					o.L("    " + h);
				}
			}
			o.L("  packages on NPC (in priority order):");
			if (base) {
				for (auto p : base->aiPackages.packages) {
					if (p) {
						o.L("    " + Label(p) + "  type " + S(p->GetObjectTypeName()));
					}
				}
			}
		}
		o.L("  factions (base, then script changes):");
		o.f << Factions(a);
		o.L("  stats (current / base / permanent):");
		if (const auto av = a->AsActorValueOwner()) {
			for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(RE::ActorValue::kTotal); ++i) {
				const auto v = static_cast<RE::ActorValue>(i);
				o.L(std::format("    {:<28} {:>10.2f} {:>10.2f} {:>10.2f}", S(RE::ActorValueList::GetActorValueName(v)), av->GetActorValue(v), av->GetBaseActorValue(v), av->GetPermanentActorValue(v)));
			}
		}
		o.L("  equipped: right " + Label(a->GetEquippedObject(false)) + " | left " + Label(a->GetEquippedObject(true)));
		{
			static const auto followerFac = RE::TESForm::LookupByID<RE::TESFaction>(0x0005C84E);  // CurrentFollowerFaction
			if (a_isPlayer || a->IsPlayerTeammate() || (followerFac && a->IsInFaction(followerFac))) {
				GearDetail(o, a, a_isPlayer);
			}
		}
		o.L("  spells:");
		if (base && base->actorEffects) {
			for (std::uint32_t i = 0; i < base->actorEffects->numSpells; ++i) {
				if (const auto sp = base->actorEffects->spells[i]) {
					o.L("    (base) " + Label(sp));
				}
			}
		}
		for (auto sp : a->GetActorRuntimeData().addedSpells) {
			if (sp) {
				o.L("    (added) " + Label(sp));
			}
		}
		o.L("  active magic effects:");
		if (const auto mt = a->AsMagicTarget()) {
			if (const auto list = mt->GetActiveEffectList()) {
				for (auto ae : *list) {
					if (!ae) {
						continue;
					}
					o.L(std::format("    {} from {}  magnitude {:.1f}  {:.0f}/{:.0f} s{}", Label(ae->GetBaseObject()), Label(ae->spell), ae->magnitude, ae->elapsedSeconds, ae->duration,
						ae->flags.any(RE::ActiveEffect::Flag::kInactive) ? "  (inactive)" : ""));
				}
			}
		}
	}

	// ---------------------------------------------------------------- the report
	void WriteReport(const fs::path& a_file)
	{
		Out o;
		o.f.open(a_file, std::ios::out | std::ios::trunc);
		if (!o.f) {
			logger::error("cannot write {}", a_file.string());
			return;
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto dh = RE::TESDataHandler::GetSingleton();

		SYSTEMTIME t{};
		GetLocalTime(&t);
		o.L("Snapshot 21 troubleshooting report");
		o.L(std::format("Taken {:04}-{:02}-{:02} {:02}:{:02}:{:02}   game runtime {}", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, REL::Module::get().version().string()));
		if (const auto cal = RE::Calendar::GetSingleton()) {
			char buf[256]{};
			cal->GetTimeDateString(buf, sizeof(buf), true);
			o.L(std::format("Game date: {}   days passed {:.2f}   hour {:.2f}   timescale {:.0f}", buf, cal->GetDaysPassed(), cal->GetHour(), cal->GetTimescale()));
		}
		if (const auto sky = RE::Sky::GetSingleton()) {
			o.L("Weather: " + Label(sky->currentWeather));
		}
		if (const auto ui = RE::UI::GetSingleton()) {
			std::string menus;
			for (auto m : { "Console", "Dialogue Menu", "InventoryMenu", "ContainerMenu", "BarterMenu", "MapMenu", "Journal Menu", "Sleep/Wait Menu", "MessageBoxMenu",
					 "Lockpicking Menu", "Crafting Menu", "Book Menu", "TweenMenu", "StatsMenu", "MagicMenu", "FavoritesMenu", "Loading Menu", "Training Menu", "GiftMenu" }) {
				if (ui->IsMenuOpen(m)) {
					menus += std::string(menus.empty() ? "" : ", ") + m;
				}
			}
			o.L("Open menus: " + (menus.empty() ? std::string("none") : menus));
		}

		// ---- (8) how the previous session ended
		o.H("LAST SESSION (how the previous game session ended, errors it kept running through)");
		for (const auto& l : SessionLog::ReportLines()) {
			o.L(l);
		}

		// ---- (20) sound
		o.H("SOUND (where it goes, and what Skyrim's audio engine is doing)");
		for (const auto& l : Sound::Check()) {
			o.L(l);
		}

		// ---- player
		o.H("PLAYER");
		ActorDetail(o, player, player, true);
		o.L("  perks:");
		for (auto perk : dh->GetFormArray<RE::BGSPerk>()) {
			if (perk && player->HasPerk(perk)) {
				o.L("    " + Label(perk));
			}
		}
		o.L("  bounties (crime gold per crime faction):");
		for (auto fac : dh->GetFormArray<RE::TESFaction>()) {
			if (fac && fac->TracksCrimes()) {
				if (const auto gold = player->GetCrimeGoldValue(fac); gold > 0) {
					o.L(std::format("    {}  {} gold", Label(fac), gold));
				}
			}
		}
		o.L("  inventory (count, worn):");
		for (auto& [obj, data] : player->GetInventory()) {
			o.L(std::format("    {:>6}  {}{}", data.first, Label(obj), data.second && data.second->IsWorn() ? "  [WORN]" : ""));
		}

		// ---- followers
		const auto actors = AllActors();
		static const auto followerFaction = RE::TESForm::LookupByID<RE::TESFaction>(0x0005C84E);  // CurrentFollowerFaction
		o.H("FOLLOWERS (player teammates, CurrentFollowerFaction members, summons)");
		for (auto a : actors) {
			if (a == player) {
				continue;
			}
			if (a->IsPlayerTeammate() || a->IsSummonedByPlayer() || (followerFaction && a->IsInFaction(followerFaction))) {
				ActorDetail(o, a, player, false);
			}
		}

		// ---- nearby
		const auto pcell = player->GetParentCell();
		const bool inside = pcell && pcell->IsInteriorCell();
		o.H(inside ? "NPCs IN THE SAME INTERIOR (dungeon / building) AS THE PLAYER" : std::format("NPCs WITHIN {:.0f} UNITS OF THE PLAYER (outdoors)", g_radius));
		int nearby = 0;
		for (auto a : actors) {
			if (a == player || a->IsDisabled()) {
				continue;
			}
			const bool hit = inside ? a->GetParentCell() == pcell :
			                          (a->GetParentCell() && !a->GetParentCell()->IsInteriorCell() && a->GetWorldspace() == player->GetWorldspace() && a->GetDistance(player) <= g_radius);
			if (hit) {
				ActorDetail(o, a, player, false);
				++nearby;
			}
		}
		o.L(std::format("{} NPCs listed", nearby));

		// ---- (21) scenes
		o.H("SCENES NEAR YOU (playing ones first: the phase, what it waits for, the actors)");
		try {
			std::vector<std::string> playing, idle;
			for (auto q : dh->GetFormArray<RE::TESQuest>()) {
				if (!q || !(q->IsEnabled() || q->IsStarting() || q->IsStopping()) || q->scenes.empty()) {
					continue;
				}
				const auto fills = SceneLive::FillsOf(q);
				for (const auto sc : q->scenes) {
					if (!sc) {
						continue;
					}
					bool here = player->GetCurrentScene() == sc;
					for (const auto id : sc->actors) {
						const auto r = SceneLive::FillOf(fills, id);
						here = here || (r && !r->IsPlayerRef() && SceneLive::Distance(r.get()) <= (inside ? SceneLive::kFar : 5000.0f));
					}
					if (here && (sc->isPlaying || idle.size() < 60)) {
						(sc->isPlaying ? playing : idle).push_back("  of quest " + Label(q) + std::format(", stage {}\n", q->GetCurrentStageID()) + SceneLive::Text(sc, fills, "  ", sc->isPlaying));
					}
				}
			}
			auto put = [&](const std::vector<std::string>& a_list) {
				for (const auto& s : a_list) {
					std::istringstream in(s);
					for (std::string l; std::getline(in, l);) {
						o.L(l);
					}
					o.L("");
				}
			};
			put(playing);
			put(idle);
			o.L(std::format("  {} playing, {} not playing with somebody here", playing.size(), idle.size()));
		} catch (const std::exception& e) {
			o.L(std::string("  the check failed: ") + e.what());
		}

		// ---- quests
		o.H("RUNNING QUESTS (full detail)");
		std::vector<RE::TESQuest*> completed;
		for (auto q : dh->GetFormArray<RE::TESQuest>()) {
			if (!q) {
				continue;
			}
			if (q->IsCompleted()) {
				completed.push_back(q);
			}
			// running = the quest's Enabled flag (what Papyrus IsRunning reports); also list quests caught mid start/stop
			if (!(q->IsEnabled() || q->IsStarting() || q->IsStopping())) {
				continue;
			}
			o.L("--------------------------------------------------------------------------------");
			o.L("QUEST " + Label(q));
			o.L(std::format("  stage {} | running {} | starting {} | stopping {} | completed {} | failed {} | active in journal {} | already run {} | type {} | flags {:04X}", q->GetCurrentStageID(),
				q->IsEnabled(), q->IsStarting(), q->IsStopping(), q->IsCompleted(), q->data.flags.all(RE::QuestFlag::kFailed), q->IsActive(), q->alreadyRun,
				static_cast<int>(q->GetType()), static_cast<std::uint16_t>(q->data.flags.underlying())));
			for (auto obj : q->objectives) {
				if (obj) {
					o.L(std::format("  objective {:>4}  {:<18} {}", obj->index, ObjState(obj->state.get()), obj->displayText.c_str() ? obj->displayText.c_str() : ""));
				}
			}
			for (auto sc : q->scenes) {
				if (sc && sc->isPlaying) {
					o.L("  scene PLAYING: " + Label(sc));
				}
			}
			RE::BSReadLockGuard l{ q->aliasAccessLock };
			for (auto al : q->aliases) {
				if (!al) {
					continue;
				}
				std::string filled = "(empty / not a reference alias)";
				if (const auto it = q->refAliasMap.find(al->aliasID); it != q->refAliasMap.end()) {
					if (const auto r = it->second.get()) {
						filled = RefLabel(r.get());
						if (r->GetParentCell()) {
							filled += "  @ " + Where(r.get());
						}
					}
				}
				o.L(std::format("  alias {:>3} {:<32} {}", al->aliasID, al->aliasName.c_str() ? al->aliasName.c_str() : "", filled));
			}
		}
		o.H("COMPLETED QUESTS");
		for (auto q : completed) {
			o.L(std::format("  stage {:>4}  {}", q->GetCurrentStageID(), Label(q)));
		}

		// ---- every NPC's factions
		o.H(std::format("EVERY NPC IN MEMORY ({} actors): location and factions", actors.size()));
		for (auto a : actors) {
			o.L(RefLabel(a) + std::format("  | dead {} disabled {}", a->IsDead(false), a->IsDisabled()));
			o.L("    " + Where(a));
			o.f << Factions(a);
		}

		// ---- global variables (mod-made ones first)
		o.H("GLOBAL VARIABLES (current value, form id, plugin)");
		CombatWatch::DumpGlobals(o.f);

		// ---- (8) undone mod changes in the current cell
		o.H("UNDONE MOD CHANGES IN THE CURRENT CELL (a later plugin undoing an earlier mod's edit)");
		try {
			for (const auto& l : Undone::Check(player->GetParentCell())) {
				o.L(l.text);
			}
		} catch (const std::exception& e) {
			o.L(std::string("  the check failed: ") + e.what());
		}

		// ---- (18) what the ground is and who put it there
		o.H("GROUND AND OBJECTS NEAR YOU (what you see, what is under your feet, who put it there)");
		try {
			for (const auto& l : Ground::Check(player)) {
				o.L(l);
			}
		} catch (const std::exception& e) {
			o.L(std::string("  the check failed: ") + e.what());
		}

		// ---- (11) what is drawn around the player
		o.H("WHAT IS DRAWN AROUND THE PLAYER (objects, their 3D pieces and textures, collision)");
		try {
			for (const auto& l : Scene::Check(player)) {
				o.L(l);
			}
		} catch (const std::exception& e) {
			o.L(std::string("  the check failed: ") + e.what());
		}

		// ---- load order and SKSE plugins
		o.H("LOAD ORDER");
		for (auto f : dh->compiledFileCollection.files) {
			if (f) {
				o.L(std::format("  {:02X}     {}", f->GetCompileIndex(), f->GetFilename()));
			}
		}
		for (auto f : dh->compiledFileCollection.smallFiles) {
			if (f) {
				o.L(std::format("  FE {:03X} {}", f->GetSmallFileCompileIndex(), f->GetFilename()));
			}
		}
		o.H("SKSE PLUGINS (Data\\SKSE\\Plugins\\*.dll)");
		std::error_code ec;
		for (auto& e : fs::directory_iterator("Data\\SKSE\\Plugins", ec)) {
			if (e.is_regular_file(ec) && e.path().extension() == ".dll") {
				o.L(std::format("  {:<48} {:>10} bytes", e.path().filename().string(), e.file_size(ec)));
			}
		}
		o.L("\n(end of report)");
	}

	// ---------------------------------------------------------------- browser / folder windows, status for the F1 page
	// Opens a file (the HTML report, in the default web browser) or a folder (in Explorer) on a thread of its own.
	void OpenInShell(const fs::path& a_path)
	{
		std::thread([a_path]() {
			const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
			const auto    r = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", a_path.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
			if (r <= 32) {
				logger::error("could not open {} (ShellExecute {})", a_path.string(), static_cast<std::int64_t>(r));
			}
			if (SUCCEEDED(hr)) {
				CoUninitialize();
			}
		}).detach();
	}

	std::mutex        g_statusLock;
	std::string       g_status;              // shown on F1 > Snapshot > Take Snapshot
	std::atomic<bool> g_listDirty{ true };   // the list of snapshots needs reading again

	void SetStatus(const std::string& a_text)
	{
		std::scoped_lock l{ g_statusLock };
		g_status = a_text;
		g_listDirty = true;
	}

	std::optional<fs::path> OutRoot()
	{
		auto dir = SKSE::log::log_directory();
		if (!dir) {
			return std::nullopt;
		}
		return *dir / "Snapshot";
	}

	// ---------------------------------------------------------------- file copies (background thread)
	void CopyTree(const fs::path& a_from, const fs::path& a_to, const fs::path& a_skip, std::vector<std::string>& a_errors)
	{
		std::error_code ec;
		for (auto it = fs::recursive_directory_iterator(a_from, fs::directory_options::skip_permission_denied, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
			if (ec) {
				break;
			}
			const auto& p = it->path();
			if (fs::equivalent(p, a_skip, ec)) {
				it.disable_recursion_pending();
				continue;
			}
			if (!it->is_regular_file(ec)) {
				continue;
			}
			const auto dest = a_to / fs::relative(p, a_from, ec);
			fs::create_directories(dest.parent_path(), ec);
			if (!fs::copy_file(p, dest, fs::copy_options::overwrite_existing, ec)) {
				a_errors.push_back(p.string() + ": " + ec.message());
			}
		}
	}

	void CopyFiles(fs::path a_myGames, fs::path a_skseDir, fs::path a_outRoot, fs::path a_outDir, fs::path a_savesDir, bool a_open)
	{
		std::vector<std::string> errors;
		std::error_code          ec;
		CopyTree(a_skseDir, a_outDir / "Logs" / "SKSE", a_outRoot, errors);
		CopyTree(a_myGames / "Logs", a_outDir / "Logs" / "Logs", a_outRoot, errors);
		// Snapshot's own logs (GhostWatch, CombatWatch, Progress Journal) sit in SKSE\Snapshot, which the copy above skips
		fs::create_directories(a_outDir / "Logs" / "Snapshot", ec);
		for (auto& e : fs::directory_iterator(a_outRoot, ec)) {
			if (e.is_regular_file(ec) && !fs::copy_file(e.path(), a_outDir / "Logs" / "Snapshot" / e.path().filename(), fs::copy_options::overwrite_existing, ec)) {
				errors.push_back(e.path().string() + ": " + ec.message());
			}
		}

		std::vector<fs::directory_entry> saves;
		for (auto& e : fs::directory_iterator(a_savesDir, ec)) {
			if (e.is_regular_file(ec) && e.path().extension() == ".ess") {
				saves.push_back(e);
			}
		}
		std::sort(saves.begin(), saves.end(), [](auto& x, auto& y) {
			std::error_code e1;
			return x.last_write_time(e1) > y.last_write_time(e1);
		});
		fs::create_directories(a_outDir / "Saves", ec);
		for (int i = 0; i < static_cast<int>(saves.size()) && i < g_saves; ++i) {
			for (auto ext : { ".ess", ".skse" }) {
				auto src = saves[i].path();
				src.replace_extension(ext);
				if (fs::exists(src, ec) && !fs::copy_file(src, a_outDir / "Saves" / src.filename(), fs::copy_options::overwrite_existing, ec)) {
					errors.push_back(src.string() + ": " + ec.message());
				}
			}
		}
		if (!errors.empty()) {
			std::ofstream f(a_outDir / "copy_errors.txt");
			for (auto& e : errors) {
				f << e << '\n';
			}
		}
		logger::info("Snapshot files copied to {} ({} errors)", a_outDir.string(), errors.size());
		fs::path html;
		if (g_html) {
			html = Html::Build(a_outDir);
			logger::info("HTML report: {}", html.empty() ? std::string("could not be written") : html.string());
			if (!html.empty() && a_open) {
				OpenInShell(html);
			}
		}
		SetStatus("Done: " + a_outDir.filename().string() + (html.empty() ? "" : " (with HTML report)"));
		Live::Event("snapshot", "snapshot taken: " + a_outDir.string());
		auto msg = "Data Collected\n\n" + a_outDir.string();
		if (!html.empty()) {
			msg += "\n\nTo read it in your web browser: F1 > Snapshot > Take Snapshot > View in browser";
		}
		if (const auto tasks = SKSE::GetTaskInterface()) {
			tasks->AddTask([msg]() { RE::DebugMessageBox(msg.c_str()); });
		}
	}

	std::atomic<bool> g_busy{ false };

	void TakeSnapshot(bool a_openInBrowser)
	{
		if (g_busy.exchange(true)) {
			return;
		}
		SetStatus("Working: writing the report and copying your logs and saves...");
		auto skseDir = SKSE::log::log_directory();
		if (!skseDir) {
			SetStatus("Could not find the SKSE log folder - nothing written.");
			g_busy = false;
			return;
		}
		const fs::path myGames = skseDir->parent_path();
		const fs::path outRoot = *skseDir / "Snapshot";
		SYSTEMTIME     t{};
		GetLocalTime(&t);
		const fs::path outDir = outRoot / std::format("Snapshot_{:04}-{:02}-{:02}_{:02}-{:02}-{:02}", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
		std::error_code ec;
		fs::create_directories(outDir, ec);

		std::string savePath = "Saves\\";
		if (const auto ini = RE::INISettingCollection::GetSingleton()) {
			if (const auto s = ini->GetSetting("sLocalSavePath:General"); s && s->GetString() && *s->GetString()) {
				savePath = s->GetString();
			}
		}
		const fs::path savesDir = myGames / savePath;

		logger::info("Snapshot: writing report to {}", outDir.string());
		bool menuOpen = SKSEMenuFramework::IsInstalled() && SKSEMenuFramework::IsAnyBlockingWindowOpened();
		if (const auto ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) {
			menuOpen = true;
		}
		const bool pictures = Pictures::Picture() || Pictures::Test();
		ShowNotification(Pictures::Test() && !menuOpen ? "Snapshot: collecting data. The game stands still for about half a minute..." : "Snapshot: collecting data...");
		if (pictures) {
			Pictures::Freeze(true);  // the pictures must show what the report describes; Pictures::Take lets the game run on
		}
		try {
			WriteReport(outDir / "Snapshot report.txt");  // main thread: reads live game data
		} catch (const std::exception& e) {
			logger::error("the report stopped: {}", e.what());
		}
		const auto view = std::make_shared<Ground::View>(Ground::TakeView());
		const bool open = a_openInBrowser || g_openBrowser;
		std::thread([=]() {
			if (pictures) {
				try {
					Pictures::Take(outDir, outDir / "Snapshot report.txt", std::move(*view), menuOpen);
				} catch (const std::exception& e) {
					logger::error("pictures: {}", e.what());
					if (const auto tasks = SKSE::GetTaskInterface()) {
						tasks->AddTask([]() { Pictures::Freeze(false); });
					}
				}
			}
			CopyFiles(myGames, *skseDir, outRoot, outDir, savesDir, open);
			g_busy = false;
		}).detach();
	}

	// ---------------------------------------------------------------- F1 > Snapshot (SKSE Menu Framework)
	struct KeyName
	{
		std::uint32_t code;
		const char*   name;
	};
	// DirectX scan codes. F1 (opens this menu) and the console key are left out on purpose.
	constexpr KeyName kKeys[] = { { 0x26, "L" }, { 0x1E, "A" }, { 0x30, "B" }, { 0x2E, "C" }, { 0x20, "D" }, { 0x12, "E" }, { 0x21, "F" }, { 0x22, "G" },
		{ 0x23, "H" }, { 0x17, "I" }, { 0x24, "J" }, { 0x25, "K" }, { 0x32, "M" }, { 0x31, "N" }, { 0x18, "O" }, { 0x19, "P" }, { 0x10, "Q" }, { 0x13, "R" },
		{ 0x1F, "S" }, { 0x14, "T" }, { 0x16, "U" }, { 0x2F, "V" }, { 0x11, "W" }, { 0x2D, "X" }, { 0x15, "Y" }, { 0x2C, "Z" }, { 0x02, "1" }, { 0x03, "2" },
		{ 0x04, "3" }, { 0x05, "4" }, { 0x06, "5" }, { 0x07, "6" }, { 0x08, "7" }, { 0x09, "8" }, { 0x0A, "9" }, { 0x0B, "0" }, { 0x0C, "- (minus)" },
		{ 0x0D, "= (equals)" }, { 0x1A, "[" }, { 0x1B, "]" }, { 0x27, ";" }, { 0x28, "' (apostrophe)" }, { 0x2B, "\\ (backslash)" }, { 0x33, ", (comma)" },
		{ 0x34, ". (period)" }, { 0x35, "/ (slash)" }, { 0x3C, "F2" }, { 0x3D, "F3" }, { 0x3E, "F4" }, { 0x3F, "F5" }, { 0x40, "F6" }, { 0x41, "F7" },
		{ 0x42, "F8" }, { 0x43, "F9" }, { 0x44, "F10" }, { 0x57, "F11" }, { 0x58, "F12" }, { 0x52, "Numpad 0" }, { 0x4F, "Numpad 1" }, { 0x50, "Numpad 2" },
		{ 0x51, "Numpad 3" }, { 0x4B, "Numpad 4" }, { 0x4C, "Numpad 5" }, { 0x4D, "Numpad 6" }, { 0x47, "Numpad 7" }, { 0x48, "Numpad 8" },
		{ 0x49, "Numpad 9" }, { 0x53, "Numpad ." }, { 0x4E, "Numpad +" }, { 0x4A, "Numpad -" }, { 0x37, "Numpad *" }, { 0xB5, "Numpad /" },
		{ 0x9C, "Numpad Enter" }, { 0xD2, "Insert" }, { 0xD3, "Delete" }, { 0xC7, "Home" }, { 0xCF, "End" }, { 0xC9, "Page Up" }, { 0xD1, "Page Down" },
		{ 0xC5, "Pause" }, { 0x46, "Scroll Lock" }, { 0x45, "Num Lock" } };

	std::string KeyLabel(std::uint32_t a_code)
	{
		for (auto& k : kKeys) {
			if (k.code == a_code) {
				return k.name;
			}
		}
		return std::format("key code {}", a_code);
	}

	void Txt(const std::string& a_text) { ImGuiMCP::TextUnformatted(a_text.c_str()); }
	void Dim(const std::string& a_text) { ImGuiMCP::TextDisabled("%s", a_text.c_str()); }
	void Note(const std::string& a_text) { ImGuiMCP::TextColored(ImGuiMCP::ImVec4{ 1.0f, 0.78f, 0.3f, 1.0f }, "%s", a_text.c_str()); }

	// ---- page: Take Snapshot
	std::vector<fs::path> g_snapshots;  // newest first (render thread only)

	void ReadSnapshotList()
	{
		g_snapshots.clear();
		const auto root = OutRoot();
		std::error_code ec;
		if (!root) {
			return;
		}
		for (auto& e : fs::directory_iterator(*root, ec)) {
			if (e.is_directory(ec) && e.path().filename().string().starts_with("Snapshot_")) {
				g_snapshots.push_back(e.path());
			}
		}
		std::sort(g_snapshots.begin(), g_snapshots.end(), std::greater<>());  // names hold the date and time
		if (g_snapshots.size() > 20) {
			g_snapshots.resize(20);
		}
	}

	// view a snapshot in the browser; makes its HTML report first if it has none (older snapshots, or HTML turned off)
	void ViewInBrowser(const fs::path& a_dir)
	{
		std::thread([a_dir]() {
			std::error_code ec;
			auto            html = a_dir / "Snapshot report.html";
			if (!fs::exists(html, ec)) {
				SetStatus("Making the HTML report for " + a_dir.filename().string() + "...");
				html = Html::Build(a_dir);
				SetStatus(html.empty() ? "Could not make an HTML report for " + a_dir.filename().string() + " (no Snapshot report.txt in it?)" :
				                         "Opened " + a_dir.filename().string() + " in your web browser.");
			} else {
				SetStatus("Opened " + a_dir.filename().string() + " in your web browser.");
			}
			if (!html.empty()) {
				OpenInShell(html);
			}
		}).detach();
	}

	void RequestSnapshot(bool a_open)
	{
		if (g_busy) {
			return;
		}
		SetStatus("Working: writing the report and copying your logs and saves...");
		if (const auto tasks = SKSE::GetTaskInterface()) {
			tasks->AddTask([a_open]() { TakeSnapshot(a_open); });  // reads live game data: main thread
		}
	}

	void OpenNewestSnapshot()
	{
		const auto root = OutRoot();
		if (!root) {
			return;
		}
		std::vector<fs::path> dirs;
		std::error_code       ec;
		for (auto& e : fs::directory_iterator(*root, ec)) {
			if (e.is_directory(ec) && e.path().filename().string().starts_with("Snapshot_")) {
				dirs.push_back(e.path());
			}
		}
		if (!dirs.empty()) {
			ViewInBrowser(*std::max_element(dirs.begin(), dirs.end()));
		}
	}

	// SnapshotLive.exe sits next to Snapshot.dll; opened through the game, so a mod manager's virtual Data folder finds it
	void OpenLiveApp()
	{
		const auto exe = fs::absolute("Data\\SKSE\\Plugins\\SnapshotLive.exe");
		std::error_code ec;
		if (!fs::exists(exe, ec)) {
			SetStatus("SnapshotLive.exe was not found in Data\\SKSE\\Plugins.");
			return;
		}
		OpenInShell(exe);
		SetStatus("Snapshot Live opened. Drag its window to your second monitor; it remembers the spot.");
	}

	void __stdcall RenderSnapshotPage()
	{
		if (g_listDirty.exchange(false)) {
			ReadSnapshotList();
		}
		ImGuiMCP::TextWrapped("%s", std::format("Collects a troubleshooting report, all your logs and your {} newest saves into one folder. Send that folder to a mod author with your bug report.", g_saves).c_str());
		Dim(std::format("Shortcut: hold {} for {:.0f} seconds anywhere in the game (change it in Settings).", KeyLabel(g_key), g_holdSecs));
		ImGuiMCP::Spacing();
		const bool busy = g_busy;
		ImGuiMCP::BeginDisabled(busy);
		if (ImGuiMCP::Button("Take snapshot")) {
			RequestSnapshot(false);
		}
		ImGuiMCP::SameLine();
		ImGuiMCP::BeginDisabled(!g_html);
		if (ImGuiMCP::Button("Take snapshot and open it in my web browser")) {
			RequestSnapshot(true);
		}
		ImGuiMCP::EndDisabled();
		ImGuiMCP::EndDisabled();
		{
			std::scoped_lock l{ g_statusLock };
			if (!g_status.empty()) {
				Note(g_status);
			}
		}
		if (!g_html) {
			Dim("The HTML report is turned off in Settings; \"View in browser\" still makes one for a snapshot when you click it.");
		}

		ImGuiMCP::SeparatorText("Live view (outside the game)");
		ImGuiMCP::BeginDisabled(!Live::IsEnabled());
		if (ImGuiMCP::Button("Open Snapshot Live (a window for your second monitor)")) {
			OpenLiveApp();
		}
		ImGuiMCP::EndDisabled();
		Dim(Live::IsEnabled() ? "Shows you, your followers (with their AI package history), nearby NPCs, quests and events as you play, and has Fix animation buttons." :
		                        "The live part is off: turn it on in Settings.");

		ImGuiMCP::SeparatorText("Your snapshots (newest first)");
		if (ImGuiMCP::Button("Open the Snapshot folder")) {
			if (const auto root = OutRoot()) {
				std::error_code ec;
				fs::create_directories(*root, ec);
				OpenInShell(*root);
			}
		}
		ImGuiMCP::SameLine();
		if (ImGuiMCP::Button("Refresh list")) {
			g_listDirty = true;
		}
		if (g_snapshots.empty()) {
			Dim("No snapshots yet.");
		}
		for (std::size_t i = 0; i < g_snapshots.size(); ++i) {
			const auto& dir = g_snapshots[i];
			std::error_code ec;
			const bool hasHtml = fs::exists(dir / "Snapshot report.html", ec);
			if (ImGuiMCP::Button(std::format("View in browser##v{}", i).c_str())) {
				ViewInBrowser(dir);
			}
			ImGuiMCP::SameLine();
			if (ImGuiMCP::Button(std::format("Open folder##f{}", i).c_str())) {
				OpenInShell(dir);
			}
			ImGuiMCP::SameLine();
			// "Snapshot_2026-12-04_13-50-00" -> "2026-12-04  13:50:00"
			auto name = dir.filename().string().substr(9);
			if (name.size() == 19) {
				name[10] = ' ';
				name[13] = ':';
				name[16] = ':';
			}
			Txt(name + (hasHtml ? "" : "   (text report only - the HTML is made when you click View)"));
		}
		ImGuiMCP::Spacing();
		Dim("Your web browser opens on top of the game. Switch back with Alt+Tab.");
	}

	// ---- page: Settings (every change is written to Snapshot.ini at once)
	bool g_journalWanted = true;   // [Journal] bEnabled as saved (takes effect at the next game start)
	bool g_combatWanted = false;   // CombatWatch on / off as last clicked
	bool g_liveWanted = true;      // [Live] bEnabled as saved (takes effect at the next game start)

	std::string Num(float a_value) { return std::format("{:g}", a_value); }

	void SaveSlider(const char* a_section, const char* a_key, float a_value)
	{
		if (ImGuiMCP::IsItemDeactivatedAfterEdit()) {
			WriteIni(a_section, a_key, Num(a_value));
		}
	}

	void __stdcall RenderSettingsPage()
	{
		Dim("Every change is saved to Data\\SKSE\\Plugins\\Snapshot.ini right away.");

		ImGuiMCP::SeparatorText("Taking a snapshot");
		std::vector<const char*> names;
		int                      current = -1;
		for (int i = 0; i < static_cast<int>(std::size(kKeys)); ++i) {
			names.push_back(kKeys[i].name);
			if (kKeys[i].code == g_key) {
				current = i;
			}
		}
		const auto other = std::format("key code {} (from Snapshot.ini)", g_key);
		if (current < 0) {
			names.push_back(other.c_str());
			current = static_cast<int>(names.size()) - 1;
		}
		ImGuiMCP::SetNextItemWidth(220.0f);
		if (ImGuiMCP::Combo("Key to hold", &current, names.data(), static_cast<int>(names.size()), 15) && current < static_cast<int>(std::size(kKeys))) {
			g_key = kKeys[current].code;
			WriteIni("General", "iHotkey", std::to_string(g_key));
		}
		ImGuiMCP::SetNextItemWidth(220.0f);
		ImGuiMCP::SliderFloat("Hold it for", &g_holdSecs, 1.0f, 30.0f, "%.0f seconds");
		SaveSlider("General", "fHoldSeconds", g_holdSecs);
		ImGuiMCP::SetNextItemWidth(220.0f);
		ImGuiMCP::SliderInt("Newest saves to copy", &g_saves, 0, 10, g_saves == 1 ? "%d save" : "%d saves");
		if (ImGuiMCP::IsItemDeactivatedAfterEdit()) {
			WriteIni("General", "iSavesToCopy", std::to_string(g_saves));
		}
		ImGuiMCP::SetNextItemWidth(220.0f);
		ImGuiMCP::SliderFloat("Outdoors: list NPCs within", &g_radius, 1000.0f, 50000.0f, "%.0f units");
		SaveSlider("General", "fOutdoorRadius", g_radius);
		Dim("Indoors, every NPC in the same interior is listed.");

		ImGuiMCP::SeparatorText("HTML report (for your web browser)");
		if (ImGuiMCP::Checkbox("Also make an HTML report (Snapshot report.html) with every snapshot", &g_html)) {
			WriteIni("Report", "bHtmlReport", g_html ? "1" : "0");
		}
		ImGuiMCP::BeginDisabled(!g_html);
		if (ImGuiMCP::Checkbox("Open it in my web browser as soon as a snapshot is done", &g_openBrowser)) {
			WriteIni("Report", "bOpenInBrowser", g_openBrowser ? "1" : "0");
		}
		ImGuiMCP::EndDisabled();
		Dim("The browser opens on top of the game. Off: open it any time from Take Snapshot > View in browser.");

		ImGuiMCP::SeparatorText("Pictures");
		bool picture = Pictures::Picture();
		if (ImGuiMCP::Checkbox("Save a picture of the screen with every snapshot", &picture)) {
			Pictures::SetPicture(picture);
			WriteIni("Pictures", "bPicture", picture ? "1" : "0");
		}
		bool pictureTest = Pictures::Test();
		if (ImGuiMCP::Checkbox("Picture test: when something LOOKS wrong, find which ENB effect draws it", &pictureTest)) {
			WriteIni("Pictures", "bPictureTest", pictureTest ? "1" : "0");
			if (const auto tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask([pictureTest]() { Pictures::SetTest(pictureTest); });
			}
		}
		Dim("The game stands still for about half a minute while ENB's effects are switched off one by one, with a picture of each.");
		Dim("Everything is switched back on afterwards and ENB's files are not touched. Take the snapshot with the key, not from this menu.");

		ImGuiMCP::SeparatorText("Progress Journal (crash-safe record of your progress)");
		if (ImGuiMCP::Checkbox("Record my progress", &g_journalWanted)) {
			WriteIni("Journal", "bEnabled", g_journalWanted ? "1" : "0");
		}
		if (g_journalWanted != Journal::IsEnabled()) {
			Note(g_journalWanted ? "It starts recording the next time you start the game." : "It stops recording the next time you start the game.");
		}
		float posSeconds = Journal::GetPositionSeconds();
		ImGuiMCP::SetNextItemWidth(220.0f);
		if (ImGuiMCP::SliderFloat("Check where you and your followers are every", &posSeconds, 1.0f, 60.0f, "%.0f seconds")) {
			Journal::SetPositionSeconds(posSeconds);
		}
		SaveSlider("Journal", "fPositionSeconds", Journal::GetPositionSeconds());
		float minMove = Journal::GetPositionMinMove();
		ImGuiMCP::SetNextItemWidth(220.0f);
		if (ImGuiMCP::SliderFloat("Write a new position after moving", &minMove, 0.0f, 2048.0f, "%.0f units")) {
			Journal::SetPositionMinMove(minMove);
		}
		SaveSlider("Journal", "fPositionMinMove", Journal::GetPositionMinMove());

		ImGuiMCP::SeparatorText("CombatWatch (for zero-damage bug reports)");
		ImGuiMCP::TextWrapped("Logs every fight, every hit you and your followers land or take, and every global variable change to SKSE\\Snapshot\\CombatWatch.log. Turn it on only when a bug report asks for it.");
		if (ImGuiMCP::Checkbox("CombatWatch on", &g_combatWanted)) {
			WriteIni("CombatWatch", "bEnabled", g_combatWanted ? "1" : "0");
			const bool on = g_combatWanted;
			if (const auto tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask([on]() { CombatWatch::SetEnabled(on); });
			}
		}
		Dim(g_combatWanted ? "On now. No restart needed." : "Off.");

		ImGuiMCP::SeparatorText("Live view (Snapshot Live window, Fix Animations)");
		if (ImGuiMCP::Checkbox("Share live game data with Snapshot Live", &g_liveWanted)) {
			WriteIni("Live", "bEnabled", g_liveWanted ? "1" : "0");
		}
		if (g_liveWanted != Live::IsEnabled()) {
			Note(g_liveWanted ? "It starts the next time you start the game." : "It stops the next time you start the game.");
		}
		Dim(std::format("Only this PC can reach it (127.0.0.1, port {}). To use an iPad, turn that on in SnapshotLive.ini.", Live::Port()));

		ImGuiMCP::SeparatorText("GhostWatch");
		Dim("Always on: logs to SKSE\\Snapshot\\GhostWatch.log the moment any actor turns into a ghost (invulnerable).");

		ImGuiMCP::Spacing();
		ImGuiMCP::Separator();
		if (ImGuiMCP::Button("Reset all to defaults")) {
			g_key = 0x26;
			g_holdSecs = 8.0f;
			g_saves = 3;
			g_radius = 10000.0f;
			g_html = true;
			g_openBrowser = false;
			g_journalWanted = true;
			g_liveWanted = true;
			WriteIni("Live", "bEnabled", "1");
			Journal::SetPositionSeconds(5.0f);
			Journal::SetPositionMinMove(256.0f);
			WriteIni("General", "iHotkey", "38");
			WriteIni("General", "fHoldSeconds", "8");
			WriteIni("General", "iSavesToCopy", "3");
			WriteIni("General", "fOutdoorRadius", "10000");
			WriteIni("Report", "bHtmlReport", "1");
			WriteIni("Report", "bOpenInBrowser", "0");
			WriteIni("Journal", "bEnabled", "1");
			WriteIni("Journal", "fPositionSeconds", "5");
			WriteIni("Journal", "fPositionMinMove", "256");
			if (g_combatWanted) {
				g_combatWanted = false;
				WriteIni("CombatWatch", "bEnabled", "0");
				if (const auto tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([]() { CombatWatch::SetEnabled(false); });
				}
			}
		}
	}

	void AddMenuPages()
	{
		g_journalWanted = Journal::IsEnabled();
		g_combatWanted = CombatWatch::IsEnabled();
		g_liveWanted = Live::IsEnabled();
		if (!SKSEMenuFramework::IsInstalled()) {
			logger::warn("SKSE Menu Framework not found - no F1 > Snapshot pages (the hotkey, the HTML report and the journal still work)");
			return;
		}
		SKSEMenuFramework::SetSection("Snapshot");
		SKSEMenuFramework::AddSectionItem("Take Snapshot", RenderSnapshotPage);
		SKSEMenuFramework::AddSectionItem("Settings", RenderSettingsPage);
		SKSEMenuFramework::AddSectionItem("Fix Animations", Live::RenderFixPage);
		SKSEMenuFramework::AddSectionItem("Progress Journal", Journal::RenderMenuPage);
		logger::info("F1 > Snapshot pages added: Take Snapshot, Settings, Fix Animations, Progress Journal");
	}

	// ---------------------------------------------------------------- hotkey
	class InputSink : public RE::BSTEventSink<RE::InputEvent*>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
		{
			for (auto e = a_event ? *a_event : nullptr; e; e = e->next) {
				if (e->GetEventType() != RE::INPUT_EVENT_TYPE::kButton || e->GetDevice() != RE::INPUT_DEVICES::kKeyboard) {
					continue;
				}
				const auto b = e->AsButtonEvent();
				if (!b || b->GetIDCode() != g_key) {
					continue;
				}
				if (!b->IsPressed()) {
					_fired = false;
				} else if (!_fired && b->HeldDuration() >= g_holdSecs) {
					_fired = true;
					TakeSnapshot(false);
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}

	private:
		bool _fired{ false };
	};

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		Journal::OnMessage(a_msg);
		Live::OnMessage(a_msg);
		if (!a_msg) return;
		switch (a_msg->type)
		{
		case SKSE::MessagingInterface::kPostLoad:
			Pictures::OnPostLoad();
			break;
		case SKSE::MessagingInterface::kDataLoaded:
			GhostWatch::Start();
			CombatWatch::Start();
			SleepTiming::Start();
			Sound::Start();
			AddMenuPages();
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
			GhostWatch::Pause();
			CombatWatch::Pause();
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
			if (a_msg->data) {  // load succeeded
				GhostWatch::Resume();
				CombatWatch::Resume();
			}
			break;
		case SKSE::MessagingInterface::kNewGame:
			GhostWatch::Resume();
			CombatWatch::Resume();
			break;
		case SKSE::MessagingInterface::kInputLoaded:
			{
				static InputSink sink;
				if (const auto mgr = RE::BSInputDeviceManager::GetSingleton()) {
					mgr->AddEventSink(&sink);
					logger::info("Hotkey listener installed");
				}
			}
			break;
		default:
			break;
		}
	}
}

// (8) An orderly process end (ExitProcess) unloads the plugin with a non-null lpReserved; a crash never gets here.
BOOL APIENTRY DllMain(HMODULE, DWORD a_reason, LPVOID a_reserved)
{
	if (a_reason == DLL_PROCESS_DETACH) SessionLog::OnDetach(a_reserved != nullptr);
	return TRUE;
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	logger::info("Snapshot 21 loading; game runtime {}", REL::Module::get().version().string());
	LoadSettings();
	SessionLog::Start();
	Live::SetCallbacks([](bool a_open) { RequestSnapshot(a_open); }, []() { OpenNewestSnapshot(); });
	SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
	return true;
}
