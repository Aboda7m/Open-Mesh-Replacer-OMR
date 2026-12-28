#pragma once

#include <string>
#include <vector>

// The keep list in the game (the rules: omr/Keep.h). Reads Data/SKSE/Plugins/OpenMeshReplacer/Keep/*.json and answers
// for worn armour. [Keep] bKeepFiles = 0: no file is read and every answer is "comes off as usual".
//
// Asked from the player's update (omr/ArmorFade) and from the other actors' (omr/Actors), which run one after the
// other; Load can also come from a menu command. Everything here is behind one lock.
namespace OMR::Keeper
{
	// kDataLoaded (after the definitions) and "Read files again" / "Reload JSON files" in the menu.
	void Load();

	// Why undressing leaves this whole item on ("": it does not): a keyword, its form, its plugin or a slot.
	[[nodiscard]] std::string Item(RE::TESObjectARMO* a_armor, bool a_player);

	// Why undressing leaves this component of an armour definition on ("": it does not): its id, its layer or its
	// part. For a whole item without a definition: a_layer and a_component empty, a_part its part.
	[[nodiscard]] std::string Unit(const std::string& a_layer, const std::string& a_component, const std::string& a_part, bool a_player);

	// Some file names single components, layers or parts for this side.
	[[nodiscard]] bool HasUnits(bool a_player);

	// The parts the files keep for this side.
	[[nodiscard]] std::vector<std::string> Parts(bool a_player);
}
