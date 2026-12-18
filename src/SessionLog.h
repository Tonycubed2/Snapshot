#pragma once

#include <string>
#include <vector>

// Snapshot 8: how the previous game session ended and the errors it kept running through.
// The Watcher (17+) writes a fuller LastSession.txt; when it is there and newer, its text is used.
namespace SessionLog
{
	void Start();                           // plugin load: read the previous session's record, start this one
	void OnDetach(bool a_processExit);      // DllMain: an orderly process end
	std::vector<std::string> ReportLines();  // the LAST SESSION section
}
