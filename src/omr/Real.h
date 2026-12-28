#pragma once

#include "omr/Baskets.h"

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

// 0.5.3 real undressing, for the player: what the basket took off is also UNEQUIPPED, so other mods see bare slots.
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
// NPCs are not here: what they take off stays visual.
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
	bool TakeOff(RE::Actor* a_player, RE::TESObjectARMO* a_armor, RE::FormID a_basket, const std::string& a_part, std::vector<std::string> a_keys, std::string& a_why);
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
	[[nodiscard]] bool              Ours(RE::FormID a_item);
	// Everything back, of one basket or (0) of all of them; done in the next Update.
	void Back(RE::FormID a_basket, const char* a_why);
	[[nodiscard]] std::string PileKey(int a_serial);
	[[nodiscard]] bool        IsPileKey(const std::string& a_key);
	[[nodiscard]] nlohmann::json MenuState();

	// ── co-save (omr/Actors) ──────────────────────────────────────────────────────────────────────────────────────
	[[nodiscard]] std::vector<Baskets::LedgerEntry> Ledger();
	void SetLedger(std::vector<Baskets::LedgerEntry> a_entries);  // a load; settled with what is worn in the next Update
	void Clear();
}
