#pragma once

#include "omr/Overlap.h"

#include <nlohmann/json.hpp>

// Underlayers: attach, the body's weights, inspect. Positions are not fitted yet.
//
// An underlayer is a mesh worn under armour that is not an equipped item: the player's own JSON
// (Data/SKSE/Plugins/OpenMeshReplacer/Underlayers/*.json, also written by the menu's Underlayers page) names a NIF and
// the shapes in it, OMR loads it, binds a clone to the player's skeleton and attaches it. No armour item carries it
// and no equipment slot is used.
//
//   {
//     "sources":     [ { "id": "lace", "nif": "BlackthornArmorDynamic\\armor_1.nif" } ],
//     "underlayers": [ { "source": "lace", "shapes": [ "lace_suit" ], "weights": "body" } ]
//   }
//
// "weights": "body" (the default): each vertex takes the weights of the body surface under it (omr/Reskin.h), so the
// shape moves as the skin does, with whatever moves the skin. The body is the one drawn now; when another is drawn (an
// armour with its own body put on, taken off or hidden) the underlayers are made again. "authored": the NIF's own.
//
// When it is worn: always, unless the entry says otherwise. "when": "armour" wears it only while an armour piece is
// drawn on the body, arms or legs (off with nothing on, and when everything worn is hidden). "conditions": a list of
// OMR conditions (omr/Conditions.h) on the player, all true. Both must hold. An underlayer that is not wanted is culled
// and stays attached; it is looked at a few times a second.
//
// On request (iOverlapReportKey, the menu, or bOverlapReportOnChange) OMR copies the geometry the engine holds for the
// underlayer and for everything worn, skins the copies with the current bone transforms and writes where the
// underlayer overlaps the armour to SKSE/OpenMeshReplacerOverlap.log (omr/Overlap.h; docs/underlayers.md).
//
// What is written, and where: only data OMR made itself, on its own clone. The NIF, the cached model (and the skin
// partition and skin data every clone of it shares) and every worn shape are never written to. The body's weights live
// in a vertex buffer, a skin partition and skin data that OMR builds and frees; the clone gets its engine-made data back
// before it is released.
namespace OMR::Underlayer
{
	// At data load, after ArmorFade::Install (the key handler exists). Nothing with bUnderlayers = 0.
	void Install();

	// Every frame, from the PlayerCharacter::Update hook: the player's underlayers, the reports, files read again.
	void Tick(RE::PlayerCharacter* a_player);

	// 0.4.5: an armour definition can carry underlayers of its own, as a top-level "underlayers" list with the same
	// entries as above ("nif", "shapes", "weights", "conditions", "enabled", and "layer": a layer id of the definition):
	//
	//   "underlayers": [ { "nif": "BlackthornArmorDynamic\\armor_1.nif", "shapes": [ "lace_suit" ], "layer": "layer1" } ]
	//
	// Such an entry is worn by everyone the definition acts on (the player and other actors) while an armour of the
	// definition is drawn on them, and with "layer" only while that layer is drawn. Each wearer gets its own clone, with
	// the weights of its own body. The entries of Underlayers/*.json stay the player's alone.
	//
	// TickActor: another actor's turn, from omr/Actors (every frame, for everyone it manages; main thread, after Tick).
	// Forget: OMR no longer manages the actor (its 3D may be gone). ForgetOthers: every actor but the player (a save
	// was loaded). DefinitionsChanged: the armour definitions were read again.
	void TickActor(RE::Actor* a_actor);
	void Forget(RE::FormID a_actor);
	void ForgetOthers(const char* a_reason);
	void DefinitionsChanged();

	// 0.5.5: pieces that stay visible while their item is really unequipped (omr/Real.h, Kept). The shapes of these components
	// are taken from the item's own NIF and worn as an underlayer with the body's weights, from the moment the item's 3D is
	// gone until it is there again. Nobody has to ask for that: each wearer's turn looks at what Real keeps.
	// CanKeep: is there something to wear? False: a_why says it (then the item had better stay equipped).
	[[nodiscard]] bool CanKeep(RE::Actor* a_actor, RE::TESObjectARMO* a_armor, const std::vector<std::string>& a_components, std::string& a_why);

	// 0.5.1: a copy of what the engine holds of a skinned shape (vertices, bones as they are now). Reads only; a_out.unread
	// says why when it could not be read. (omr/Drop measures the pieces in a basket with it.)
	void ReadShape(RE::BSGeometry* a_geometry, Overlap::RawShape& a_out);

	// 0.5.7: every skin shape that is drawn on the actor now (its own, an armour's, what SkinRestore attached). Third person.
	void DrawnSkin(RE::Actor* a_actor, std::vector<RE::BSGeometry*>& a_out);

	// The menu's Underlayers page (main thread). MenuState: the entries of Underlayers/*.json with what became of each,
	// and the last report's line. MenuCommand: true when a_command was one of this module's ("under..."); a reply for
	// the page is added to a_replies. underPlugins / underModel list where a mesh can come from (any plugin's armours and
	// the shapes in their NIFs), underAdd writes Underlayers/<name>.json, underEnable / underWeights / underWhen /
	// underConditions / underRemove change a file the menu wrote, underReport asks for an overlap report.
	[[nodiscard]] nlohmann::json MenuState();
	bool                         MenuCommand(const nlohmann::json& a_command, nlohmann::json& a_replies);
}
