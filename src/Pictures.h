#pragma once

#include "Ground.h"

#include <filesystem>
#include <string>

// Snapshot 19: a picture of the screen with every snapshot, and the picture test.
//
// The picture is what Windows shows on the monitor (Desktop Duplication, from Tony's Super Screen Capture), so ENB,
// ReShade and the upscaler are in it. The picture test takes the same frozen view again and again: ENB off, then with one
// ENB effect off at a time (ENB's own SDK interface; nothing is written to ENB's files), then with the "casts a shadow"
// flag switched on for the solid meshes on the ground that have it off. Everything is put back afterwards.
namespace Pictures
{
	void LoadSettings(const std::string& a_ini);  // [Pictures] bPicture, bPictureTest
	bool Picture();
	bool Test();
	void SetPicture(bool a_on);
	void SetTest(bool a_on);  // main thread
	void OnPostLoad();        // SKSE kPostLoad: finds ENB when the test is on

	void Freeze(bool a_on);  // main thread

	// Worker thread, with the game frozen by Freeze(true). Saves the pictures in a_dir and adds a section to a_report.
	void Take(const std::filesystem::path& a_dir, const std::filesystem::path& a_report, Ground::View a_view, bool a_menuOpen);
}
