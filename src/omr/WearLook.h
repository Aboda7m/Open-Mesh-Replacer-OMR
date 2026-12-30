#pragma once

#include <vector>

// 0.5.7: worn armour as a filter that the graphics card runs once per texture.
//
// The shape's own colour and normal texture are drawn into two new ones with wear on them; the shape gets a copy of its material that uses those, and, for
// holes, an alpha property (alpha test) when it has none. The mesh, the texture files and other actors' materials are never touched; damage 0 puts it all back.
//
// How worn an item is comes from omr/WearDrive, for the player only. Where a tear may be an opening is worked out in the background from
// the shapes themselves (omr/wear/Open.h), once for what is worn; until that is known, and in first person, tears are only drawn.
namespace OMR::WearLook
{
	struct Shape
	{
		RE::BSGeometry*           geometry = nullptr;
		const RE::TESObjectARMO* armor    = nullptr;  // the item it belongs to
		float                     damage   = 0.0f;     // 0 as new to 1 ruined (omr/wear/Drive.h)
		int                       pattern  = 0;        // another number, another pattern
		bool                      firstPerson = false;
	};
	// At the main menu: reads the filter from the cache, or compiles it on a thread of its own (one to two seconds, once; it used to stop the game).
	void Prepare();
	// Main thread, each tick. a_shapes: the actor's worn shapes that are shown, without body skin and without those in the middle of a fade.
	// True: worn textures are on something, call it again.
	bool Update(RE::Actor* a_actor, const std::vector<Shape>& a_shapes);
	// Each tick, whatever the setting: lets go of what nobody wears any more.
	void Tidy();
	// Everything back to its own textures and forgotten (a game was loaded).
	void Reset();
}
