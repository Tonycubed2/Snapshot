#pragma once

// Snapshot 14/15/16: SleepTiming - why sleeping / waiting goes too fast (or too slow).
//
// While the Sleep/Wait Menu is open (sleeping in a bed and Wait, T, use the same menu) it writes to
// Documents\My Games\Skyrim Special Edition\SKSE\Snapshot\SleepTiming.log:
//   OPEN  block: the settings that set the sleep speed, and the first bytes of the engine functions involved
//                (an E9 / FF 25 / mov-jmp at the start means another DLL hooked it, with that DLL named)
//   one line every real second: frame time, global time multiplier, game hour, sleep steps done, ...
//   CLOSE block: totals - real seconds, game hours passed, game hours per real second, steps.
//
// 15 adds a TRACE (Skyrim AE 1.6.1170 only, every hook checked against the game's bytes first):
//   - every sleep step with WHO called it (the menu loop, PlayerCharacter::Update, the free-camera update or
//     ServePrisonTime), the seconds left before/after and whether the game was paused at that moment
//   - what the menu loop's getSliderValue call returned and every timer reset (modifySliderValue)
//   - every change of the game's pause state, UI pause count, the menu's flags and the camera state, per frame
// 16 removes 15's CPU data breakpoints ("WHO WROTE the pause count / the menu's flags"): they could stay armed on a
//   thread after the menu closed and crashed the game (single-step exception in a Scaleform memcpy). Their job was
//   done: they showed SkyrimSoulsRE writing the menu flags. No debug registers are set any more.
//
// How vanilla sleep runs (traced in SkyrimSE.exe 1.6.1170):
//   The Sleep/Wait Menu pauses the game. SleepWaitMenu::ProcessMessage (ID 52486) adds each frame's time
//   (ID 410199) to the menu timer; once it reaches 1.0 it calls the player's sleep step (ID 40485) on every
//   update, each step taking iSecondsToSleepPerUpdate (ID 371317, default 900) game seconds off the seconds still
//   to sleep (PlayerCharacter +0x8EC), until a whole hour has gone (getSliderValue > hours left): then it resets
//   the timer to 0 and moves the slider down 1 (modifySliderValue). So vanilla runs 1 game hour per real second
//   (4 steps per second with 900), for Wait and for bed sleep alike.
//   The step is also called every frame from PlayerCharacter::Update (vtable 0xAD, ID 40447, call at +0xD42) when
//   the player flag at +0xBE1 has bit 0x04 set - but Main::Update (ID 36564 -> 36581) calls that Update only while
//   the game is NOT paused, so in vanilla it never runs while the menu is up. Also called from the free-camera
//   player update (ID 40450 +0xFD) and in a loop by PlayerCharacter::ServePrisonTime (ID 40657 +0x20F).
namespace SleepTiming
{
	void Start();  // call once from kDataLoaded: opens the log, installs the trace hooks, listens for the Sleep/Wait Menu
}
