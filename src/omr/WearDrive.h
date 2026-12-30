#pragma once

#include "omr/wear/Drive.h"

#include <cstdint>
#include <vector>

#include <nlohmann/json.hpp>

// 0.5.7: how worn each of the player's items is. Three may say it (omr/wear/Drive.h has the order):
//   the menu's test panel  - tried out by hand, damage over time; gone with the next loaded game
//   other mods             - they send a value or a stage: OMR_API.h, the script OMR, or the mod events OMR_SetWear, OMR_SetWearStage, OMR_ClearWear
//   the durability mod     - OMR reads the condition of what is worn once a second (Equipment Durability System NG; [Wear] bWearDurability)
// OMR never changes an item here and keeps nothing in the save: whoever sends values sends them again after OMR_WearAsk.
// omr/WearLook draws it. The player only, for now.
namespace OMR::WearDrive
{
	// This thread steps back behind the game's own: -1 below normal, -2 the lowest.
	void Quiet(int a_priority);
	void Install();           // kDataLoaded: the mod events, and is the durability mod there?
	void RegisterPapyrus();   // the wear functions of script OMR, whatever bActors says
	void Forget();            // another game is about to be loaded: everything sent and tried out is gone
	void Loaded();            // a game was loaded: the next Tick asks other mods for their values (mod event OMR_WearAsk)

	// The player's update. a_worn: the items worn now. True: something is worn out.
	bool Tick(RE::Actor* a_player, float a_delta, const std::vector<RE::TESObjectARMO*>& a_worn);
	// Main thread.
	[[nodiscard]] Wear::Shown Of(const RE::TESObjectARMO* a_armor);

	// Any thread. a_armor 0: everything worn. a_pattern -1: OMR picks one. False: not the player, or not a number.
	bool Send(RE::FormID a_actor, RE::FormID a_armor, float a_damage, int a_pattern);
	bool Clear(RE::FormID a_actor, RE::FormID a_armor);
	// What is shown now, 0 to 1; -1: not worn (or not the player).
	[[nodiscard]] float Get(RE::FormID a_actor, RE::FormID a_armor);

	// The test panel of both menus, main thread. False: not its command ("wearTest").
	bool                         MenuCommand(const nlohmann::json& a_command);
	[[nodiscard]] nlohmann::json MenuState();
}
