#pragma once

#include "omr/Baskets.h"

#include <optional>
#include <string>

#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

// 0.4.5 NPC support: the per-actor manager and executor for everyone but the player. On by default ([Actors] bActors).
//
//   armour definitions  +  behaviour rules (Actors/*.json)  +  managed by hand (omr/Managed.h)  +  baskets  +  the API
//                                   | claims, per actor (omr/Claims.h)
//                              the executor, per actor: claims -> wanted state -> applied
//
// What runs here in this build:
//  - Definitions: an armour definition acts on everyone who wears its armour, as it does on the player: forced
//    choices of the user file, rules (evaluated on that actor), layers, defaults. "appliesTo": "player" keeps a
//    definition to the player, "npcs" to everyone else; "actors": { target } narrows which other actors.
//  - Tracking: every non-player actor with 3D near the player (the high-process list) that something applies to: it
//    wears an armour with a definition, a rule file's target matches it, the user manages it by hand, or it has an
//    undress session. No limit unless iActorLimit sets one. Children are never tracked. State is per actor, by
//    handle; nothing is kept for an actor whose 3D is gone.
//  - Rules: "when" -> "do", state-based. While a rule's conditions hold (for its "delay") its claims exist; when they
//    stop holding the claims are withdrawn and the executor gives back what nobody else asks for.
//  - Managed by hand: the menu lists who is near (the one under the crosshair first); an actor added there is always
//    tracked and gets the user's own choices (parts, layers, components: over everything) and its own rules (over
//    every rule file), kept in User/Actors.json.
//  - Baskets: any actor that activates the anchored basket uses it (omr/BasketSpike forwards the activation); a
//    follower sent by the vanilla command becomes its owner. Baskets/*.json are the reusable configs; the choice per
//    basket reference and its owner are in the co-save (record BSK2).
//  - The executor's backend is visual: shapes are culled and shown again, the skin under hidden pieces comes from
//    omr/SkinRestore (per actor), an armour definition's own "underlayers" from omr/Underlayer (TickActor).
//    0.5.0 (bActorAnimations): a definition's "transitions" play their portal and the piece switches inside it; a basket
//    or script session and a definition's "undress" take pieces off part by part with the undress clips, into the
//    basket or onto the floor, and a session's end puts them back on with the dress clips (when: omr/Timeline.h).
//    Not for other actors yet: fades, texture sets, physics files, bone poses, hair under a hidden hood component, the
//    entries of Underlayers/*.json (the player's alone).
//  - 0.5.4 real mode: a basket or script session that asks for it also unequips, once its clips have ended, every item of
//    which nothing is left to see (UnequipHidden; omr/Real does it, keeps the ledger and gives everything back when the
//    session ends). A rule's "mode": "real" only hides.
//  - The player is NOT on this executor: the player's armour is still omr/ArmorFade.
//
// Threads: Tick runs in the player's update, and in ArmorFade's paused pass while a menu pauses the game. Everything
// that comes from elsewhere (activation hooks, Papyrus natives, event sinks, the menu) only puts a command into one
// locked queue that Tick drains; queries from elsewhere read a locked copy of the state.
namespace OMR::Actors
{
	// SKSEPlugin_Load, after the settings: the Papyrus natives (script OMR). Nothing with bActors = 0.
	void RegisterPapyrus();
	// kDataLoaded, after ArmorFade and BasketSpike. Reads Actors/*.json, Baskets/*.json and User/Actors.json. Nothing with bActors = 0.
	void Install();
	[[nodiscard]] bool Enabled();

	// Every frame, from the PlayerCharacter::Update hook. a_paused: from ArmorFade's paused pass instead (a menu pauses
	// the game): commands are carried out and actors they touched are applied; no time passes for rule delays.
	void Tick(RE::PlayerCharacter* a_player, float a_delta, bool a_paused);

	// New game / save loaded: every 3D is new. Forgets what was applied without touching it.
	void OnGameLoaded();

	// Co-save (called from BasketSpike's callbacks, which own the plugin's serialization). LoadRecord: true when the
	// record was one of this module's (BSK2, LEDG) and has been read.
	void               Save(SKSE::SerializationInterface* a_intf);
	[[nodiscard]] bool LoadRecord(SKSE::SerializationInterface* a_intf, std::uint32_t a_type, std::uint32_t a_version, std::uint32_t a_length);
	void               Revert();

	// Any thread. A non-player actor activated the anchored basket (a_commanded: it is doing the player's command).
	void BasketActivated(RE::FormID a_basket, RE::FormID a_actor, bool a_commanded);
	// Any thread. The actor whose clothes are in the basket (0: none of the actors this module manages).
	[[nodiscard]] RE::FormID BasketOccupant(RE::FormID a_basket);

	// 0.5.1. What the player's basket takes off when a config or "everything" decides for this basket (the player's choice for
	// it on the Baskets page, or a config that is for every basket). Nothing: the armour's own "basket" profiles do. From
	// the player's tick.
	struct BasketTakes
	{
		std::string        name;
		Baskets::Selection what;
	};
	[[nodiscard]] std::optional<BasketTakes> TakesFor(RE::TESObjectREFR* a_basket, RE::Actor* a_actor);
	// 0.5.3. How the player undresses into this basket: 1 real, 0 visual (the player's choice for it, else the file or
	// "everything" that decides), -1 nothing said: the armour's own plan. From the player's tick.
	[[nodiscard]] int PlayerMode(RE::TESObjectREFR* a_basket, RE::Actor* a_player);
	// 0.5.3. The player's own undressing into a basket, told to scripts like an NPC's: a_event is a mod event of script OMR
	// (null: only what the queries answer changes). From the player's tick. Nothing with bActors = 0.
	void PlayerUndress(const char* a_event, bool a_undressed, RE::FormID a_basket, bool a_real);

	// 0.5.1. How big the pieces of a_who lie in this basket, as the file that decides for it says ("size"; 1: as they fit).
	// From the player's tick.
	[[nodiscard]] float BasketSize(RE::TESObjectREFR* a_basket, RE::Actor* a_who);
	// Any thread. What the player called this basket, else its group's name, else "".
	[[nodiscard]] std::string BasketLabel(RE::FormID a_basket);

	// The menu's Actors and Baskets pages (state: a copy made in Tick; commands "actor..." are queued).
	[[nodiscard]] nlohmann::json MenuState();
	bool                         MenuCommand(const nlohmann::json& a_command, nlohmann::json& a_replies);
}
