#pragma once

#include "omr/Definitions.h"
#include "omr/Drop.h"

#include <string>
#include <vector>

// The player's worn armor, per frame (PlayerCharacter::Update).
//
// JSON mode (default): armor with a definition in Data/SKSE/Plugins/OpenMeshReplacer/*.json. Each component (a set of
// shape names) is shown or hidden from, in order: its own rules, else its layer (layer hotkey override, layer rules,
// layer default) when it follows one, else its default. A change fades the shapes' material alpha, then culls them.
// Shapes in no component, and body skin shapes, are never touched. Armor without a definition is never touched.
// Test mode (bTestHideAll = 1): the 0.1 behaviour, every worn armor hidden while sheathed / sneaking.
//
// When all managed shapes of a piece are hidden, SkinRestore shows the skin under it (head, hands, feet, body).
namespace OMR::ArmorFade
{
	void Install();

	// New game / save loaded: snap straight to the wanted state instead of fading.
	void OnGameLoaded();

	// 0.4.1 basket (BasketSpike). Called from SKSE tasks, except BasketHolds.
	// The player activated the anchored basket: the next tick undresses into it, or dresses from it while it holds pieces.
	void UseBasket(RE::TESObjectREFR* a_basket);
	// Pieces of the undress session lie in this basket now (it must stay anchored). Any thread.
	[[nodiscard]] bool BasketHolds(RE::FormID a_basket);
	// The anchored basket is gone (deleted, disabled, released): what lies in it is put back on.
	void BasketGone(RE::FormID a_basket, const char* a_why);

	// 0.5.0, shared with omr/Actors (undressing of other actors is timed and placed as the player's).
	// The undress part of a component: its "undress", else guessed from its names and slots.
	[[nodiscard]] std::string PartOf(const Definitions::Component& a_component, const std::vector<RE::BSGeometry*>& a_geometries, std::uint32_t a_slots);
	// 0.5.1: a shown shape of the component leaves the skin under it to be seen ("coversBody": false, or lace / sheer by name).
	[[nodiscard]] bool IsSheer(const Definitions::Component& a_component, RE::BSGeometry* a_geometry);
	// The clip that puts a part back on. False: there is none (a custom part).
	struct DressTiming
	{
		std::string event;
		float       pick     = 0.0f;
		float       duration = 0.0f;
	};
	[[nodiscard]] bool DressClipOf(const std::string& a_part, DressTiming& a_out);
	// One more step into a basket (a_used: the ones before it; the new one is added), -1: it takes no more.
	[[nodiscard]] int PickBasketPlace(std::vector<int>& a_used);
	// Is the event in the actor's behavior (Pandora ran)? 1 yes, 0 no, -1 no graph yet.
	[[nodiscard]] int HasEvent(RE::Actor* a_actor, const std::string& a_event);
	// The item's ground model for the actor's sex ("" none).
	[[nodiscard]] std::string GroundModelOf(const RE::TESObjectARMO* a_armor, RE::Actor* a_actor);

	// After 0.4.4, the "IsLayerShown" condition (omr/Conditions): the actor wears an armor of the definition in a_file
	// and a shape of the layer a_layer is drawn now (a_layer empty: any shape of the definition's components). What is
	// drawn, not what the rules say. Since 0.4.5 for any actor (until then false for everyone but the player).
	[[nodiscard]] bool LayerShown(RE::Actor* a_actor, const std::string& a_file, const std::string& a_layer);
}
