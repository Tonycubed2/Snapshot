#pragma once

#include <fstream>

// CombatWatch (Snapshot): written to find why the player sometimes deals zero damage while followers are fine.
// Everything goes into one timeline file, Documents\My Games\Skyrim Special Edition\SKSE\Snapshot\CombatWatch.log:
//   - COMBAT START / END lines for the player and every follower, each with their combat actor values
//     and every active magic effect (with the plugin it came from)
//   - HIT lines: every hit the player or a follower lands, and every hit they take (a hit that registered)
//   - at COMBAT END: how many hits that actor landed during the fight (0 = nothing registered)
//   - GLOBAL lines: the moment any global variable changes value (checked every 500 ms)
namespace CombatWatch
{
	void Start();   // call once from kDataLoaded
	void Pause();   // call from kPreLoadGame
	void Resume();  // call from kPostLoadGame / kNewGame

	// Snapshot 4: turned on / off from F1 > Snapshot > Settings, at once (no restart). Call on the main thread.
	bool IsEnabled();
	void SetEnabled(bool a_on);

	// Writes every global variable (mod-made ones first) into the Snapshot report.
	void DumpGlobals(std::ofstream& a_out);
}
