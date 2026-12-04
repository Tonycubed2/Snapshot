#pragma once

#include <filesystem>

// Snapshot 4: HTML version of a snapshot, for easy viewing in a web browser.
// Reads "Snapshot report.txt" in a snapshot folder and writes "Snapshot report.html" next to it: one page with a
// sidebar (Overview / Characters / Quests / Game data / Setup / Logs and files), a search box over everything,
// collapsible entries per NPC and quest, stats as tables, warnings collected on the Overview, the tail of the
// GhostWatch / CombatWatch / Progress Journal logs, and links to every log and save that was copied.
// Uses only the standard library (no game data), so it can run on a background thread.
namespace Html
{
	// Returns the path of the HTML file, or an empty path if the report could not be read or the HTML written.
	std::filesystem::path Build(const std::filesystem::path& a_snapshotDir);
}
