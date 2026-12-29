#pragma once

#include "omr/Baskets.h"

#include <nlohmann/json.hpp>

#include <functional>
#include <string>
#include <vector>

// 0.5.3 real undressing, for the player (NPCs: at the end of this file): what the basket took off is also UNEQUIPPED, so other mods see bare slots.
//
// The visual sequence (omr/ArmorFade) runs as always. When it has ended, every item of which nothing is left on is
// unequipped here and written into the ledger (Baskets::LedgerEntry, co-save record LEDG, kept by omr/Actors).
//  - Items never leave the inventory: only ActorEquipManager's Equip / UnequipObject are called. Without OMR (uninstalled,
//    co-save lost) the player simply wears less and puts it on again.
//  - An entry stays until its basket is used again: over cell changes, saves and restarts.
//  - Worn again by anything but the basket: taken off again with a message (bRealBlockWear = 1), or let go ("taken out of
//    the basket", 0). Another copy of the same item may be worn. After three times in a row OMR gives in: something else
//    wants it on.
//  - The basket is lost, or "Get everything back" in the menu: put back on where its slots are free, else only let go.
//  - An item that is a quest object is never unequipped; it stays a visual one.
namespace OMR::Real
{
	struct Item
	{
		int                      serial = 0;    // names the entry until it is gone
		RE::FormID               item   = 0;
		RE::FormID               basket = 0;
		std::string              part;          // undress part, for the dress clips
		std::vector<std::string> keys;          // what it is called in omr/Drop: its components, and PileKey(serial)
	};

	// ── from the player's tick ──────────────────────────────────────────────────────────────────────────────────
	// Unequips a worn item and writes it into the ledger. False: not possible (a_why says it); nothing was done.
	// a_kept (0.5.5): components of its definition that stay visible; omr/Underlayer wears them while the item is off.
	bool TakeOff(RE::Actor* a_player, RE::TESObjectARMO* a_armor, RE::FormID a_basket, const std::string& a_part, std::vector<std::string> a_keys, std::vector<std::string> a_kept, std::string& a_why);
	// Equips it again and takes it out of the ledger. False: it is no longer there, or no longer carried.
	bool PutOn(RE::Actor* a_player, int a_serial);
	// Every tick: checks what is worn and carried, answers Back(). The keys whose pieces are no longer a matter of the
	// basket (worn again, sold, given back): their piles go.
	std::vector<std::string> Update(RE::Actor* a_player, float a_delta);
	// The item's unequipping has not been seen yet.
	[[nodiscard]] bool Waiting(RE::FormID a_item);

	// ── any thread ─────────────────────────────────────────────────────────────────────────────────────────────────
	[[nodiscard]] bool              Any();
	[[nodiscard]] bool              Holds(RE::FormID a_basket);
	[[nodiscard]] std::vector<Item> In(RE::FormID a_basket);  // 0: every basket
	// This equip / unequip event is OMR's own doing (no "onEquip" / "onUnequip" portal for it).
	[[nodiscard]] bool              Ours(RE::FormID a_item);                      // the player's
	[[nodiscard]] bool              Ours(RE::FormID a_actor, RE::FormID a_item);
	// Everything back, of one basket or (0) of all of them; done in the next Update.
	void Back(RE::FormID a_basket, const char* a_why);
	[[nodiscard]] std::string PileKey(int a_serial);
	[[nodiscard]] bool        IsPileKey(const std::string& a_key);
	[[nodiscard]] nlohmann::json MenuState();

	// ── co-save (omr/Actors) ──────────────────────────────────────────────────────────────────────────────────────
	[[nodiscard]] std::vector<Baskets::LedgerEntry> Ledger();
	void SetLedger(std::vector<Baskets::LedgerEntry> a_entries);  // a load; settled with what is worn in the next Update
	void Clear();

	// 0.5.5, the player and NPCs: items that are off and of which pieces stay visible (omr/Underlayer asks).
	struct KeptItem
	{
		RE::FormID               item = 0;
		std::vector<std::string> ids;  // components of its definition
		bool                     operator==(const KeptItem&) const = default;
	};
	[[nodiscard]] std::vector<KeptItem> Kept(RE::FormID a_actor);

	// ── 0.5.4: NPCs ─────────────────────────────────────────────────────────────────────────────────────────────
	// The same, for whoever omr/Actors undresses for real: a basket, or a script's OMR.Undress(..., "real"). What an NPC wore
	// is in the ledger, item by item, and exactly that goes back on. Outfits are neither read nor changed.
	//  - An entry lives as long as the undress session. When that ends, for whatever reason, the item is given back: with a
	//    dress clip when there is one, else at once, and when the NPC is not there (unloaded, a load), as soon as it is again.
	//  - The entry goes only when the item is seen worn; a request the engine swallowed is made again.
	//  - The NPC puts it on by itself (its AI may): off again, three times in a row at most; then it keeps it.
	// All of it from omr/Actors' tick (and the co-save callbacks), like the rest of that module's state.
	struct NpcItem
	{
		RE::FormID  item = 0;
		std::string part;
		std::string key;           // PileKey: names it in a dress step
		bool        back = false;  // on its way back on
	};
	struct NpcNews
	{
		enum class What
		{
			kOff,     // seen unequipped
			kNotOff,  // could not be unequipped: it is only hidden, as with "visual"
			kKeeps,   // the NPC wears it again, whatever OMR does
			kLost,    // no longer carried
			kOn       // it was asked to go back on, or no longer has to: what lies in the basket for it goes
		};
		What                     what;
		RE::FormID               actor = 0;
		RE::FormID               item  = 0;
		std::vector<std::string> keys;  // omr/Drop's
	};
	bool NpcTakeOff(RE::Actor* a_actor, RE::TESObjectARMO* a_armor, const std::string& a_claimant, const std::string& a_part, std::vector<std::string> a_keys, std::vector<std::string> a_kept, std::string& a_why);
	void NpcBack(RE::FormID a_actor, const char* a_why);  // give everything back
	void NpcForget(RE::FormID a_actor, std::vector<std::string>* a_keys = nullptr);  // it died: its things are in its inventory
	// a_held: a dress step has not come to this item (its key) yet.
	std::vector<NpcNews> NpcUpdate(float a_delta, const std::function<bool(RE::FormID, const std::string&)>& a_held);
	[[nodiscard]] bool                 NpcHas(RE::FormID a_actor);      // something of it is off, or on its way off or back
	[[nodiscard]] bool                 NpcWaiting(RE::FormID a_actor);  // ... on its way off
	[[nodiscard]] bool                 NpcDressing(RE::FormID a_actor); // ... on its way back
	[[nodiscard]] bool                 NpcHolds(RE::FormID a_actor, RE::FormID a_item);
	[[nodiscard]] bool                 NpcKeeps(RE::FormID a_actor, const std::string& a_dropKey);  // this pile is one of a really unequipped item
	[[nodiscard]] std::vector<NpcItem> NpcItems(RE::FormID a_actor);
	[[nodiscard]] std::vector<RE::FormID> NpcActors();
	[[nodiscard]] Baskets::Ledger      NpcLedger();
	void                               SetNpcLedger(const Baskets::Ledger& a_ledger);  // a load: everyone in it gets dressed (sessions are not saved)
}
