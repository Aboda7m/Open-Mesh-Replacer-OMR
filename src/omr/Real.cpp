#include "omr/Real.h"

#include "omr/Actors.h"
#include "omr/BasketSpike.h"
#include "omr/Claims.h"
#include "omr/Compat.h"
#include "omr/Settings.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <map>
#include <mutex>
#include <set>

namespace OMR::Real
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		constexpr float kCheckEvery = 0.1f;  // seconds between two looks into the inventory (only while something is off)
		constexpr auto  kOursFor    = std::chrono::seconds(3);

		struct Entry
		{
			Item                 item;
			Baskets::LedgerEntry data;
			bool                 off    = false;  // seen unequipped (else: asked, on its way)
			float                age    = 0.0f;   // since it was last asked to come off
			int                  fights = 0;
			// NPCs: it is to be given back
			bool back  = false;
			bool asked = false;
			int  tries = 0;
		};

		// The lock is for the data alone: nothing of the game is called while it is held (equip events come back into Ours).
		std::mutex                              s_lock;
		std::vector<Entry>                      s_entries;
		std::map<std::pair<RE::FormID, RE::FormID>, Clock::time_point> s_ours;  // (actor, item) equipped or unequipped by OMR just now
		std::map<RE::FormID, std::string>       s_back;    // Back(): basket (0: all) -> why
		int                                     s_serial = 0;
		bool                                    s_settle = false;  // a ledger was loaded
		float                                   s_checkIn = 0.0f;
		constexpr RE::FormID                    kPlayer   = 0x14;

		std::map<RE::FormID, std::vector<Entry>> s_npcs;  // by actor (from omr/Actors' tick alone: no lock)
		float                                    s_npcIn = 0.0f;

		std::vector<Entry> Copy()
		{
			const std::scoped_lock lock(s_lock);
			return s_entries;
		}
		void Mark(RE::Actor* a_actor, RE::FormID a_item)
		{
			const std::scoped_lock lock(s_lock);
			std::erase_if(s_ours, [](const auto& a_entry) { return a_entry.second < Clock::now(); });
			s_ours[{ a_actor->GetFormID(), a_item }] = Clock::now() + kOursFor;
		}
		void Erase(int a_serial)
		{
			const std::scoped_lock lock(s_lock);
			std::erase_if(s_entries, [&](const Entry& a_entry) { return a_entry.item.serial == a_serial; });
		}
		template <class F>
		void Change(int a_serial, F a_change)
		{
			const std::scoped_lock lock(s_lock);
			for (auto& entry : s_entries) {
				if (entry.item.serial == a_serial) {
					a_change(entry);
				}
			}
		}

		RE::TESObjectARMO* ArmorOf(RE::FormID a_id) { return RE::TESForm::LookupByID<RE::TESObjectARMO>(a_id); }

		std::string NameOf(RE::FormID a_id)
		{
			const auto* armor = ArmorOf(a_id);
			const char* name  = armor ? armor->GetName() : nullptr;
			return name && *name ? name : std::format("{:08X}", a_id);
		}

		bool Worn(const RE::ExtraDataList* a_list)
		{
			return a_list && (a_list->HasType(RE::ExtraDataType::kWorn) || a_list->HasType(RE::ExtraDataType::kWornLeft));
		}

		// what tells this instance from another of the same form
		void Describe(const RE::ExtraDataList* a_list, Baskets::LedgerEntry& a_out)
		{
			if (!a_list) {
				return;
			}
			if (const auto* unique = a_list->GetByType<RE::ExtraUniqueID>()) {
				a_out.unique = unique->uniqueID;
			}
			if (const auto* enchant = a_list->GetByType<RE::ExtraEnchantment>(); enchant && enchant->enchantment) {
				a_out.enchant = enchant->enchantment->GetFormID();
			}
			if (const auto* health = a_list->GetByType<RE::ExtraHealth>()) {
				a_out.health = health->health;
			}
		}

		struct Carried
		{
			std::int32_t count = 0;
			bool         worn  = false;
			bool         quest = false;
		};
		// the armour of these forms the player carries
		std::map<RE::FormID, Carried> Look(RE::Actor* a_player, const std::set<RE::FormID>& a_items)
		{
			std::map<RE::FormID, Carried> out;
			for (const auto& [object, data] : a_player->GetInventory([&](RE::TESBoundObject& a_object) { return a_object.IsArmor() && a_items.contains(a_object.GetFormID()); })) {
				const auto& [count, entry] = data;
				if (object && count > 0) {
					out[object->GetFormID()] = { count, entry && entry->IsWorn(), entry && entry->IsQuestObject() };
				}
			}
			return out;
		}

		// the slots of everything the player wears
		std::uint32_t WornSlots(RE::Actor* a_player)
		{
			std::uint32_t slots = 0;
			for (const auto& [object, data] : a_player->GetInventory([](RE::TESBoundObject& a_object) { return a_object.IsArmor(); })) {
				if (object && data.first > 0 && data.second && data.second->IsWorn()) {
					slots |= Compat::SlotMask(object->As<RE::TESObjectARMO>());
				}
			}
			return slots;
		}

		// The extra data list of the worn instance (a_worn), or of the carried one that fits the entry best. Null is an answer
		// too: an item with nothing special has none.
		RE::ExtraDataList* ListOf(RE::Actor* a_player, RE::FormID a_item, const Baskets::LedgerEntry* a_entry, bool a_worn)
		{
			RE::ExtraDataList* best      = nullptr;
			int                bestScore = -1;
			const auto         inventory = a_player->GetInventory([&](RE::TESBoundObject& a_object) { return a_object.GetFormID() == a_item; });
			for (const auto& [object, data] : inventory) {
				if (!data.second || !data.second->extraLists) {
					continue;
				}
				for (auto* list : *data.second->extraLists) {
					if (!list) {
						continue;
					}
					if (a_worn) {
						if (Worn(list)) {
							return list;
						}
						continue;
					}
					Baskets::LedgerEntry found;
					Describe(list, found);
					if (const int score = a_entry ? Baskets::InstanceScore(*a_entry, found.unique, found.enchant, found.health) : 0; score > bestScore) {
						best      = list;
						bestScore = score;
					}
				}
			}
			// an item that had nothing special goes back on without a list when no list says "nothing special" either
			if (a_entry && bestScore < Baskets::InstanceScore(*a_entry, 0, 0, 0.0f)) {
				return nullptr;
			}
			return best;
		}

		void Unequip(RE::Actor* a_player, RE::TESObjectARMO* a_armor, RE::ExtraDataList* a_list)
		{
			Mark(a_player, a_armor->GetFormID());
			if (auto* manager = RE::ActorEquipManager::GetSingleton()) {
				manager->UnequipObject(a_player, a_armor, a_list, 1, nullptr, true, false, false);  // queued, without its sound
			}
		}

		void Equip(RE::Actor* a_actor, RE::TESObjectARMO* a_armor, const Baskets::LedgerEntry& a_data)
		{
			const auto id   = a_armor->GetFormID();
			auto*      list = ListOf(a_actor, id, &a_data, false);
			Mark(a_actor, id);
			if (auto* manager = RE::ActorEquipManager::GetSingleton()) {
				manager->EquipObject(a_actor, a_armor, list, 1, nullptr, true, false, false);
			}
			logger::info("[Real] '{}' {:08X} is equipped again{} ({}).", NameOf(id), id, a_actor->IsPlayerRef() ? std::string() : std::format(" on {:08X}", a_actor->GetFormID()),
				list ? "with its extra data" : "plain");
		}

		// Can this worn item be unequipped? True: a_entry says what it is, a_list is the worn instance's.
		bool Prepare(RE::Actor* a_actor, RE::TESObjectARMO* a_armor, Entry& a_entry, RE::ExtraDataList*& a_list, std::string& a_why)
		{
			if (!a_actor || !a_armor || !RE::ActorEquipManager::GetSingleton()) {
				a_why = "the game's equip manager is not there";
				return false;
			}
			const auto id      = a_armor->GetFormID();
			const auto carried = Look(a_actor, { id });
			const auto it      = carried.find(id);
			if (it == carried.end() || !it->second.worn) {
				a_why = "it is not worn any more";
				return false;
			}
			if (it->second.quest) {
				a_why = "it is a quest item";
				return false;
			}
			a_list             = ListOf(a_actor, id, nullptr, true);
			a_entry.item.item  = id;
			a_entry.data.item  = id;
			a_entry.data.slots = Compat::SlotMask(a_armor);
			Describe(a_list, a_entry.data);
			return true;
		}

		std::string Place(RE::FormID a_basket)
		{
			const auto label = Actors::BasketLabel(a_basket);
			return label.empty() ? std::string("your basket") : "your basket (" + label + ")";
		}
	}

	std::string PileKey(int a_serial) { return std::format("(real)/{}", a_serial); }
	bool        IsPileKey(const std::string& a_key) { return a_key.starts_with("(real)/"); }

	bool TakeOff(RE::Actor* a_player, RE::TESObjectARMO* a_armor, RE::FormID a_basket, const std::string& a_part, std::vector<std::string> a_keys, std::vector<std::string> a_kept, std::string& a_why)
	{
		RE::ExtraDataList* list = nullptr;
		Entry              entry;
		if (!Prepare(a_player, a_armor, entry, list, a_why)) {
			return false;
		}
		const auto id       = a_armor->GetFormID();
		entry.item.basket   = a_basket;
		entry.item.part     = a_part;
		entry.item.keys     = std::move(a_keys);
		entry.data.claimant = std::format("basket:{:08X}", a_basket);
		entry.data.kept     = std::move(a_kept);
		{
			// written before it is asked for: a save in between only finds it worn again and forgets it
			const std::scoped_lock lock(s_lock);
			entry.item.serial = ++s_serial;
			entry.item.keys.push_back(PileKey(entry.item.serial));
			s_entries.push_back(entry);
			s_checkIn = 0.0f;
		}
		logger::info("[Real] '{}' {:08X} is unequipped: it lies in basket {:08X} ({}, unique id {}, enchantment {:08X}, health {:.2f}). It stays in the inventory.", NameOf(id), id, a_basket,
			a_part, entry.data.unique, entry.data.enchant, entry.data.health);
		Unequip(a_player, a_armor, list);
		return true;
	}

	bool PutOn(RE::Actor* a_player, int a_serial)
	{
		const auto entries = Copy();
		const auto it      = std::ranges::find_if(entries, [&](const Entry& a_entry) { return a_entry.item.serial == a_serial; });
		if (it == entries.end()) {
			return false;
		}
		const auto id    = it->item.item;
		auto*      armor = ArmorOf(id);
		Erase(a_serial);  // first: its equip event is not a player who wears it behind the basket's back
		if (!armor || !a_player || !Look(a_player, { id }).contains(id)) {
			logger::info("[Real] {:08X} is no longer carried: nothing to put back on.", id);
			return false;
		}
		Equip(a_player, armor, it->data);
		return true;
	}

	std::vector<std::string> Update(RE::Actor* a_player, float a_delta)
	{
		std::vector<std::string>          done;
		std::map<RE::FormID, std::string> back;
		bool                              settle = false;
		{
			const std::scoped_lock lock(s_lock);
			if (s_entries.empty()) {
				s_back.clear();
				s_settle = false;
				return done;
			}
			for (auto& entry : s_entries) {
				entry.age += a_delta;
			}
			s_checkIn -= a_delta;
			if (s_checkIn > 0.0f && s_back.empty() && !s_settle) {
				return done;
			}
			s_checkIn = kCheckEvery;
			back.swap(s_back);
			settle = std::exchange(s_settle, false);
		}
		const auto let = [&](const Entry& a_entry) {
			Erase(a_entry.item.serial);
			done.insert(done.end(), a_entry.item.keys.begin(), a_entry.item.keys.end());
		};

		auto                 entries = Copy();
		std::set<RE::FormID> items;
		for (const auto& entry : entries) {
			items.insert(entry.item.item);
		}
		const auto carried = Look(a_player, items);

		if (settle) {  // after a load: the game saved what is worn, OMR the ledger
			std::vector<Baskets::LedgerEntry> list;
			std::set<std::uint32_t>           worn, owned;
			for (const auto& entry : entries) {
				list.push_back(entry.data);
			}
			for (const auto& [id, item] : carried) {
				owned.insert(id);
				if (item.worn && item.count <= std::ranges::count_if(entries, [&](const Entry& a_entry) { return a_entry.item.item == id; })) {
					worn.insert(id);  // (with another copy in the inventory, that one is worn)
				}
			}
			const auto settled = Baskets::Reconcile(list, worn, owned);
			logger::info("[Real] after the load: {} item(s) still in their basket, {} worn again, {} no longer carried.", settled.stillOff.size(), settled.wornAgain.size(), settled.gone.size());
			for (const auto& entry : entries) {
				if (std::ranges::find(settled.stillOff, entry.data) == settled.stillOff.end()) {
					let(entry);
				} else if (!Settings::Get().basketSpike) {
					back.try_emplace(0, "baskets are switched off");  // nothing could give them back
				} else if (!BasketSpike::Anchored(entry.item.basket)) {
					back.try_emplace(entry.item.basket, "its basket is not in this save");
				}
			}
			entries = Copy();
		}

		if (!back.empty()) {
			auto slots = WornSlots(a_player);
			int  on = 0, free = 0;
			for (const auto& entry : entries) {
				const auto why = back.contains(0) ? back.find(0) : back.find(entry.item.basket);
				if (why == back.end()) {
					continue;
				}
				const bool room = (slots & entry.data.slots) == 0;
				logger::info("[Real] '{}' {:08X} is given back ({}){}.", NameOf(entry.item.item), entry.item.item, why->second, room ? "" : ": something else is worn there, it stays in the inventory");
				done.insert(done.end(), entry.item.keys.begin(), entry.item.keys.end());
				if (room && PutOn(a_player, entry.item.serial)) {
					slots |= entry.data.slots;
					++on;
				} else {
					Erase(entry.item.serial);
					++free;
				}
			}
			if (on || free) {
				RE::DebugNotification(free ? std::format("OMR: {} item(s) back on, {} free to wear in your inventory.", on, free).c_str() : "OMR: you have everything back on.");
			}
			return done;  // (the rest on the next look)
		}

		std::map<RE::FormID, int> entriesOf;
		for (const auto& entry : entries) {
			++entriesOf[entry.item.item];
		}
		for (const auto& entry : entries) {
			const auto id = entry.item.item;
			const auto it = carried.find(id);
			const auto act = Baskets::Judge({ it != carried.end() ? it->second.count : 0, entriesOf[id], it != carried.end() && it->second.worn, entry.off, entry.age, entry.fights,
				Settings::Get().realBlockWear });
			switch (act) {
			case Baskets::LedgerAct::kNone:
				break;
			case Baskets::LedgerAct::kSeenOff:
				logger::info("[Real] '{}' {:08X} is off.", NameOf(id), id);
				Change(entry.item.serial, [](Entry& a_entry) { a_entry.off = true; });
				break;
			case Baskets::LedgerAct::kCalm:
				Change(entry.item.serial, [](Entry& a_entry) { a_entry.fights = 0; });
				break;
			case Baskets::LedgerAct::kGone:
				logger::info("[Real] '{}' {:08X} is no longer in the inventory (sold, dropped, taken): it leaves the basket.", NameOf(id), id);
				--entriesOf[id];
				let(entry);
				break;
			case Baskets::LedgerAct::kNotOff:
				logger::warn("[Real] '{}' {:08X} could not be unequipped (something holds it on, or puts it back at once): it is worn.", NameOf(id), id);
				let(entry);
				break;
			case Baskets::LedgerAct::kTakenOut:
				logger::info("[Real] '{}' {:08X} is worn again: taken out of the basket (bRealBlockWear = {}, {} time(s) in a row).", NameOf(id), id, Settings::Get().realBlockWear, entry.fights + 1);
				RE::DebugNotification(std::format("OMR: {} is out of {}.", NameOf(id), Place(entry.item.basket)).c_str());
				let(entry);
				break;
			case Baskets::LedgerAct::kOffAgain:
				if (auto* armor = ArmorOf(id)) {
					logger::info("[Real] '{}' {:08X} was put on, but it lies in basket {:08X}: unequipped again (bRealBlockWear = 1).", NameOf(id), id, entry.item.basket);
					RE::DebugNotification(std::format("OMR: {} is in {}. Get it there first.", NameOf(id), Place(entry.item.basket)).c_str());
					Change(entry.item.serial, [](Entry& a_entry) {
						a_entry.off = false;
						a_entry.age = 0.0f;
						++a_entry.fights;
					});
					Unequip(a_player, armor, ListOf(a_player, id, nullptr, true));
				}
				break;
			}
		}
		return done;
	}

	bool Waiting(RE::FormID a_item)
	{
		const std::scoped_lock lock(s_lock);
		return std::ranges::any_of(s_entries, [&](const Entry& a_entry) { return a_entry.item.item == a_item && !a_entry.off; });
	}

	bool Any()
	{
		const std::scoped_lock lock(s_lock);
		return !s_entries.empty();
	}

	bool Holds(RE::FormID a_basket)
	{
		const std::scoped_lock lock(s_lock);
		return a_basket && std::ranges::any_of(s_entries, [&](const Entry& a_entry) { return a_entry.item.basket == a_basket; });
	}

	std::vector<Item> In(RE::FormID a_basket)
	{
		std::vector<Item>      out;
		const std::scoped_lock lock(s_lock);
		for (const auto& entry : s_entries) {
			if (!a_basket || entry.item.basket == a_basket) {
				out.push_back(entry.item);
			}
		}
		return out;
	}

	bool Ours(RE::FormID a_item) { return Ours(kPlayer, a_item); }

	bool Ours(RE::FormID a_actor, RE::FormID a_item)
	{
		const std::scoped_lock lock(s_lock);
		const auto             it = s_ours.find({ a_actor, a_item });
		return it != s_ours.end() && it->second >= Clock::now();
	}

	void Back(RE::FormID a_basket, const char* a_why)
	{
		const std::scoped_lock lock(s_lock);
		s_back[a_basket] = a_why;
	}

	nlohmann::json MenuState()
	{
		auto out = nlohmann::json::array();
		for (const auto& item : In(0)) {
			out.push_back({ { "name", NameOf(item.item) }, { "part", item.part }, { "basket", std::format("{:08X}", item.basket) }, { "label", Actors::BasketLabel(item.basket) } });
		}
		return out;
	}

	std::vector<Baskets::LedgerEntry> Ledger()
	{
		std::vector<Baskets::LedgerEntry> out;
		const std::scoped_lock            lock(s_lock);
		for (const auto& entry : s_entries) {
			out.push_back(entry.data);
		}
		return out;
	}

	void SetLedger(std::vector<Baskets::LedgerEntry> a_entries)
	{
		const std::scoped_lock lock(s_lock);
		s_entries.clear();
		s_back.clear();
		std::erase_if(s_ours, [](const auto& a_entry) { return a_entry.first.first == kPlayer; });
		for (auto& data : a_entries) {
			Entry entry;
			entry.item.serial = ++s_serial;
			entry.item.item   = data.item;
			entry.item.basket = Baskets::BasketOf(data.claimant);
			entry.item.part   = Claims::PartOf(data.slots);
			entry.item.keys   = { PileKey(entry.item.serial) };
			entry.off         = true;
			entry.data        = std::move(data);
			s_entries.push_back(std::move(entry));
		}
		s_settle  = !s_entries.empty();
		s_checkIn = 0.0f;
	}

	void Clear()
	{
		SetLedger({});
		s_npcs.clear();
	}

	// ── 0.5.4: NPCs ─────────────────────────────────────────────────────────────────────────────────────────────
	bool NpcTakeOff(RE::Actor* a_actor, RE::TESObjectARMO* a_armor, const std::string& a_claimant, const std::string& a_part, std::vector<std::string> a_keys, std::vector<std::string> a_kept, std::string& a_why)
	{
		RE::ExtraDataList* list = nullptr;
		Entry              entry;
		if (!Prepare(a_actor, a_armor, entry, list, a_why)) {
			return false;
		}
		entry.item.serial   = ++s_serial;
		entry.item.basket   = Baskets::BasketOf(a_claimant);
		entry.item.part     = a_part;
		entry.item.keys     = std::move(a_keys);
		entry.data.claimant = a_claimant;
		entry.data.kept     = std::move(a_kept);
		logger::info("[Real] {:08X}: '{}' {:08X} is unequipped ({}, {}, unique id {}, enchantment {:08X}, health {:.2f}). It stays in the inventory.", a_actor->GetFormID(),
			NameOf(entry.item.item), entry.item.item, a_claimant, a_part, entry.data.unique, entry.data.enchant, entry.data.health);
		s_npcs[a_actor->GetFormID()].push_back(std::move(entry));  // first: a save in between only finds it worn again
		Unequip(a_actor, a_armor, list);
		return true;
	}

	void NpcBack(RE::FormID a_actor, const char* a_why)
	{
		const auto it = s_npcs.find(a_actor);
		if (it == s_npcs.end()) {
			return;
		}
		int count = 0;
		for (auto& entry : it->second) {
			count += entry.back ? 0 : 1;
			entry.back = true;
		}
		if (count) {
			logger::info("[Real] {:08X} gets {} item(s) back ({}).", a_actor, count, a_why);
		}
	}

	void NpcForget(RE::FormID a_actor, std::vector<std::string>* a_keys)
	{
		if (const auto it = s_npcs.find(a_actor); it != s_npcs.end()) {
			for (const auto& entry : it->second) {
				if (a_keys) {
					a_keys->insert(a_keys->end(), entry.item.keys.begin(), entry.item.keys.end());
				}
			}
			s_npcs.erase(it);
		}
	}

	std::vector<NpcNews> NpcUpdate(float a_delta, const std::function<bool(RE::FormID, const std::string&)>& a_held)
	{
		std::vector<NpcNews> news;
		if (s_npcs.empty()) {
			return news;
		}
		for (auto& [id, entries] : s_npcs) {
			for (auto& entry : entries) {
				entry.age += a_delta;
			}
		}
		if ((s_npcIn -= a_delta) > 0.0f) {
			return news;
		}
		s_npcIn         = kCheckEvery;
		using What      = NpcNews::What;
		using LedgerAct = Baskets::LedgerAct;
		using BackAct   = Baskets::BackAct;
		for (auto& [id, entries] : s_npcs) {
			auto* form  = RE::TESForm::LookupByID(id);
			auto* actor = form ? form->As<RE::Actor>() : nullptr;
			if (actor && actor->IsDead()) {  // nothing is put on a corpse
				for (auto& entry : entries) {
					news.push_back({ What::kLost, id, entry.item.item, entry.item.keys });
				}
				entries.clear();
				continue;
			}
			if (!actor || !actor->Is3DLoaded() || actor->IsDisabled()) {  // not here: later. What was asked of it may have been dropped with its 3D
				for (auto& entry : entries) {
					entry.asked = false;
					entry.tries = 0;
					entry.age   = 0.0f;
				}
				continue;
			}
			std::set<RE::FormID> items;
			for (const auto& entry : entries) {
				items.insert(entry.item.item);
			}
			const auto carried = Look(actor, items);
			const auto who     = std::string(actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?");
			for (auto it = entries.begin(); it != entries.end();) {
				auto&      entry = *it;
				const auto item  = entry.item.item;
				const auto found = carried.find(item);
				const int  count = found != carried.end() ? found->second.count : 0;
				const bool worn  = found != carried.end() && found->second.worn;
				auto*      armor = ArmorOf(item);
				bool       done  = false;
				const auto tell  = [&](What a_what, const char* a_text) {
					logger::info("[Real] {} {:08X}: '{}' {:08X} {}.", who, id, NameOf(item), item, a_text);
					news.push_back({ a_what, id, item, entry.item.keys });
				};
				if (entry.back) {
					if (a_held(id, PileKey(entry.item.serial))) {
						++it;
						continue;
					}
					auto taken = WornSlots(actor);
					for (const auto& other : entries) {  // asked for a moment ago: as good as worn
						taken |= &other != &entry && other.asked ? other.data.slots : 0u;
					}
					const bool room = (taken & entry.data.slots) == 0;
					switch (armor ? Baskets::JudgeBack({ count, worn, entry.off, entry.asked, entry.age, entry.tries, room }) : BackAct::kGone) {
					case BackAct::kWait:
						break;
					case BackAct::kEquip:
						if (!entry.asked) {
							news.push_back({ What::kOn, id, item, entry.item.keys });
						}
						entry.off   = true;
						entry.asked = true;
						entry.age   = 0.0f;
						++entry.tries;
						Equip(actor, armor, entry.data);
						break;
					case BackAct::kDone:
						tell(What::kOn, "is worn again");
						done = true;
						break;
					case BackAct::kGone:
						tell(What::kLost, "is no longer carried: nothing to put back on");
						done = true;
						break;
					case BackAct::kNoRoom:
						tell(What::kOn, "stays in the inventory: something else is worn there now");
						done = true;
						break;
					case BackAct::kGiveUp:
						tell(What::kOn, "could not be equipped after three tries: it stays in the inventory");
						done = true;
						break;
					}
				} else {
					switch (Baskets::Judge({ count, 1, worn, entry.off, entry.age, entry.fights, true })) {
					case LedgerAct::kNone:
						break;
					case LedgerAct::kSeenOff:
						tell(What::kOff, "is off");
						entry.off = true;
						break;
					case LedgerAct::kCalm:
						entry.fights = 0;
						break;
					case LedgerAct::kGone:
						tell(What::kLost, "is no longer carried: it leaves the basket");
						done = true;
						break;
					case LedgerAct::kNotOff:
						tell(What::kNotOff, "could not be unequipped (something holds it on, or puts it back at once): it is only hidden");
						done = true;
						break;
					case LedgerAct::kTakenOut:
						tell(What::kKeeps, "was put on again and again, by the NPC's AI or another mod: it keeps it on");
						done = true;
						break;
					case LedgerAct::kOffAgain:
						logger::info("[Real] {} {:08X}: '{}' {:08X} was put on again (time {}): unequipped once more.", who, id, NameOf(item), item, entry.fights + 1);
						entry.off = false;
						entry.age = 0.0f;
						++entry.fights;
						if (armor) {
							Unequip(actor, armor, ListOf(actor, item, nullptr, true));
						}
						break;
					}
				}
				it = done ? entries.erase(it) : std::next(it);
			}
		}
		std::erase_if(s_npcs, [](const auto& a_entry) { return a_entry.second.empty(); });
		return news;
	}

	namespace
	{
		template <class F>
		bool AnyOf(RE::FormID a_actor, F a_test)
		{
			const auto it = s_npcs.find(a_actor);
			return it != s_npcs.end() && std::ranges::any_of(it->second, a_test);
		}
	}

	std::vector<KeptItem> Kept(RE::FormID a_actor)
	{
		std::vector<KeptItem> out;
		const auto            add = [&](const std::vector<Entry>& a_entries) {
			for (const auto& entry : a_entries) {
				if (!entry.data.kept.empty()) {
					out.push_back({ entry.item.item, entry.data.kept });
				}
			}
		};
		if (a_actor == kPlayer) {
			const std::scoped_lock lock(s_lock);
			add(s_entries);
		} else if (const auto it = s_npcs.find(a_actor); it != s_npcs.end()) {
			add(it->second);
		}
		return out;
	}

	bool NpcHas(RE::FormID a_actor) { return AnyOf(a_actor, [](const Entry&) { return true; }); }
	bool NpcWaiting(RE::FormID a_actor) { return AnyOf(a_actor, [](const Entry& a_entry) { return !a_entry.back && !a_entry.off; }); }
	bool NpcDressing(RE::FormID a_actor) { return AnyOf(a_actor, [](const Entry& a_entry) { return a_entry.back; }); }
	bool NpcHolds(RE::FormID a_actor, RE::FormID a_item)
	{
		return AnyOf(a_actor, [&](const Entry& a_entry) { return a_entry.item.item == a_item; });
	}
	bool NpcKeeps(RE::FormID a_actor, const std::string& a_dropKey)
	{
		return AnyOf(a_actor, [&](const Entry& a_entry) { return !a_entry.asked && std::ranges::find(a_entry.item.keys, a_dropKey) != a_entry.item.keys.end(); });
	}

	std::vector<NpcItem> NpcItems(RE::FormID a_actor)
	{
		std::vector<NpcItem> out;
		if (const auto it = s_npcs.find(a_actor); it != s_npcs.end()) {
			for (const auto& entry : it->second) {
				out.push_back({ entry.item.item, entry.item.part, PileKey(entry.item.serial), entry.back });
			}
		}
		return out;
	}

	std::vector<RE::FormID> NpcActors()
	{
		std::vector<RE::FormID> out;
		for (const auto& [id, entries] : s_npcs) {
			out.push_back(id);
		}
		return out;
	}

	Baskets::Ledger NpcLedger()
	{
		Baskets::Ledger out;
		for (const auto& [id, entries] : s_npcs) {
			for (const auto& entry : entries) {
				out[id].push_back(entry.data);
			}
		}
		return out;
	}

	void SetNpcLedger(const Baskets::Ledger& a_ledger)
	{
		s_npcs.clear();
		s_npcIn = 0.0f;
		for (const auto& [id, list] : a_ledger) {
			for (const auto& data : list) {
				Entry entry;
				entry.item.serial = ++s_serial;
				entry.item.item   = data.item;
				entry.item.basket = Baskets::BasketOf(data.claimant);
				entry.item.part   = Claims::PartOf(data.slots);
				entry.data        = data;
				entry.off         = true;
				entry.back        = true;
				s_npcs[id].push_back(std::move(entry));
			}
		}
	}
}
