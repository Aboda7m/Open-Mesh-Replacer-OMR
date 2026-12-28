#pragma once

#include "omr/Definitions.h"
#include "omr/Physics.h"

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

// 0.4.2: "bonePose" on a component turns bone chains of the worn piece while the component is shown, e.g. the
// SMP tail bones of GR Inari tails ("HDT TailBone..."). Nothing on disk is changed (NIF, physics XML, BodySlide).
//
// How (after reading Faster HDT-SMP's source, DaymareOn/hdtSMP64):
//  - the chains are found through the worn shapes' skin: every bone whose name contains "chain" (Faster HDT-SMP puts
//    "hdtSSEPhysics_AutoRename_Armor_XXXXXXXX " before it), up to the node they hang on (only chains a shape is skinned to);
//  - the first bones' LOCAL rotations are turned (Faster HDT-SMP writes only world transforms; the system takes its joint
//    frames from the pose the bones have when it is built);
//  - Physics::Update rebuilds the addon's system with the file it uses now (a_rebuild).
// Each bone's rotation before OMR touched it is kept, so equipping again never bends twice; it is given back when the
// component is hidden, the piece is taken off, or the definition goes. Player, third person only. Off while
// TailBender.dll is loaded (it bends the same bones).
namespace OMR::BonePose
{
	struct Want
	{
		RE::NiAVObject*                     root       = nullptr;  // the piece's part clone
		RE::TESObjectARMA*                  addon      = nullptr;
		RE::TESObjectARMO*                  armor      = nullptr;
		const std::vector<RE::BSGeometry*>* geometries = nullptr;  // its shapes (their skin names the bones)
		const Definitions::BonePose*        pose       = nullptr;  // the shown component's pose; null: straight
		std::string                         component;
	};

	// main thread, every tick: one entry per worn third-person piece of a managed armor that has "bonePose" components.
	// Adds to a_rebuild the pieces whose pose changed this tick.
	void Update(const std::vector<Want>& a_wants, const std::vector<RE::NiAVObject*>& a_worn, std::vector<Physics::Rebuild>& a_rebuild);

	// 0.4.2 Body page: tails found without a definition (worn armour, the race's skin, RaceMenu head parts), the
	// player's pose in User/Tails.json (direction, curl, bones held, single bones). Main thread, every tick, before
	// Update. a_posed: the part clones a definition poses itself ("bonePose"); those are left to it. Adds the rebuilds
	// of worn armour to a_rebuild.
	void UpdateBody(RE::Actor* a_actor, const std::vector<RE::NiAVObject*>& a_posed, std::vector<Physics::Rebuild>& a_rebuild);
	// what the menu shows (main thread)
	[[nodiscard]] nlohmann::json BodyState();
	// menu: {cmd "tail" | "tailBone" | "tailReset", key, field "side" | "up" | "curlSide" | "curlUp" | "hold", value,
	// set {field: value}, bone, save}; applied at once
	nlohmann::json ApplyBody(const nlohmann::json& a_command);

	// game loaded: the old 3D is gone
	void Reset();
}
