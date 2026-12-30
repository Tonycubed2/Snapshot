#pragma once

#include <string>
#include <vector>

// Snapshot 18: what the ground is and who put it there.
//
// Reads the game's live 3D scene (not the plugin files): the landscape of the loaded cells, every mesh around the
// player, distant land (LOD), water and effects. Rays through the screen and straight down through the player's feet
// tell which mesh is seen at each spot, with its textures (loaded or not), its model file and the plugins behind it.
namespace Ground
{
	// Main thread. Returns the report lines for the section. Never throws; an unreadable part is named and left out.
	std::vector<std::string> Check(RE::PlayerCharacter* a_player);
}
