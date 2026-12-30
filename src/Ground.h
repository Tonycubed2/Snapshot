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
	// Snapshot 19: what the screen rays of the last Check() found, for the picture test.
	struct Spot
	{
		float       x, y;   // place on the screen, 0..1
		std::string what;   // the solid mesh you see there
		int         casts;  // its "casts a shadow" flag: 1 on, 0 off, -1 none, -2 the real ground
	};
	struct View
	{
		std::vector<Spot>                                                   spots;
		std::vector<std::pair<RE::NiPointer<RE::BSGeometry>, std::string>> noShadow;  // solid meshes in the lower half of the screen that cast no shadow
	};
	View TakeView();  // main thread, right after Check()

	// Main thread. Returns the report lines for the section. Never throws; an unreadable part is named and left out.
	std::vector<std::string> Check(RE::PlayerCharacter* a_player);
}
