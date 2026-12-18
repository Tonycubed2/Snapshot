#pragma once

#include <string>
#include <vector>

// Snapshot 8: undone mod changes in the player's current cell.
//
// For the cell and every reference in it, every plugin that edits it is read straight from its file, and the records
// are compared field by field (position, door destination, base object, enable parent, disabled flag, lighting,
// lighting template, water, image space, music, ...). A field the winning plugin puts back to the vanilla value after
// an earlier mod changed it is REVERTED; a field where the winner carries an older mod's value over a newer mod's
// change is OUTDATED. Tool-made plugins (Occlusion, DynDOLOD, Synthesis) are left out.
namespace Undone
{
	struct Line
	{
		bool        entry = false;  // an object heading (not indented)
		std::string text;
	};

	// Main thread (reads the cell and the data handler). Returns the report lines for the section.
	std::vector<Line> Check(RE::TESObjectCELL* a_cell);
}
