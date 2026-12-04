#pragma once

// Progress Journal (part of Snapshot since 1.1.0): a crash-safe running record of player progress.
namespace Journal
{
	void LoadSettings(const std::string& a_ini);
	void OnMessage(SKSE::MessagingInterface::Message* a_msg);

	// Snapshot 4: for F1 > Snapshot (pages are added by Main.cpp)
	bool  IsEnabled();  // as loaded when the game started (turning it on or off takes effect at the next game start)
	float GetPositionSeconds();
	void  SetPositionSeconds(float a_seconds);  // at once
	float GetPositionMinMove();
	void  SetPositionMinMove(float a_units);    // at once
	void __stdcall RenderMenuPage();            // the Progress Journal page
}
