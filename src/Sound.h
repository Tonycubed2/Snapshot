#pragma once
// Snapshot 20: sound. The report's SOUND section (where the sound goes: Windows devices and the game's line in the mixer,
// Skyrim's own audio engine, sound categories, sounds playing now) and SoundWatch.log (every change, and the moment the
// output breaks or goes silent). Built for 2026-12-31: all sound lost in Lost Knife Hideout.
#include <string>
#include <vector>

namespace Sound
{
	std::vector<std::string> Check();  // main thread
	void                     Start();  // kDataLoaded
}
