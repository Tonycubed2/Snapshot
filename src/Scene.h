#pragma once

#include <string>
#include <vector>

// Snapshot 11: what is drawn around the player.
//
// For graphics problems (a floor showing through, a layer of snow at shoulder height, things flickering) the report
// lists the objects whose 3D is loaded near the player, with their model, the plugins that edit them, every piece of
// their 3D with its texture and size, and whether they have collision. Pieces that reach the player's own spot from
// the feet up to above the head are marked, so a mesh floating where nothing should be can be named; objects drawn
// twice in the same place (same model, or two models at one spot) are marked too. The crosshair target is named.
namespace Scene
{
	// Main thread. Returns the report lines for the section.
	std::vector<std::string> Check(RE::PlayerCharacter* a_player);
}
