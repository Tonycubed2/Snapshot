#pragma once

// GhostWatch (Snapshot 1.3.0): detects the exact moment any actor's ghost flag flips from false to true.
// When it fires it writes a timestamped entry to GhostWatch.log with the actor's identifiers and every
// active magic effect on them, so you can see which spell/ability caused the ghost state.
namespace GhostWatch
{
	void Start();   // call once from kDataLoaded
	void Pause();   // call from kPreLoadGame (stops polling during load screen)
	void Resume();  // call from kPostLoadGame / kNewGame
}
