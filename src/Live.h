#pragma once

#include <functional>
#include <string>
#include <vector>

// Live (Snapshot 5): live game data for SnapshotLive.exe (a window for a second monitor, or a browser / iPad).
//   - Twice a second, on the game's main thread, it gathers the player, followers (with their AI package history:
//     the last 50 package changes each, with real and game date / time), nearby NPCs and running quests.
//   - A small local web API (127.0.0.1, [Live] iPort, default 8765) hands that out:
//       GET  /api/live                  everything above, as JSON
//       GET  /api/events?since=N        the event feed (package changes, quest stages, ghost, combat, journal, fixes)
//       POST /api/fix?actor=XXXXXXXX    runs the next animation fix on that actor (player or follower)
//       POST /api/fixresult?actor=X&ok=1|0   "it worked" / "it did not"
//       POST /api/snapshot?open=1|0     takes a full snapshot (open=1: open its HTML report when done)
//       POST /api/openlatest            opens the newest snapshot's HTML report
//   - Fix animation: a ladder of fixes, gentlest first, one per click, each logged with the actor's state to
//     SKSE\Snapshot\AnimationFixes.log. Player: back to normal (IdleStop), ragdoll and get up.
//     Followers: back to normal, restart its AI package, ragdoll and get up, reload it (disable / enable).
namespace Live
{
	void LoadSettings(const std::string& a_ini);
	void OnMessage(SKSE::MessagingInterface::Message* a_msg);

	// adds a line to the live event feed (any thread)
	void Event(const std::string& a_kind, const std::string& a_text);

	// hooks into Main.cpp: take a snapshot (open in browser when done), open the newest snapshot's HTML report
	void SetCallbacks(std::function<void(bool)> a_takeSnapshot, std::function<void()> a_openLatest);

	// AI package history of an actor for the report, newest first (main thread)
	std::vector<std::string> PackageHistory(RE::FormID a_actor);

	bool IsEnabled();
	int  Port();

	void __stdcall RenderFixPage();  // F1 > Snapshot > Fix Animations
}
