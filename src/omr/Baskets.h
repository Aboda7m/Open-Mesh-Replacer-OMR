#pragma once

// 0.4.5 baskets as data: which basket uses which config, who owns it, whose clothes are in it; what happens when an
// actor activates one; the co-save payloads; the real-mode ledger. No game types: it can be tested
// outside the game. The anchor itself (the reference held in place) is omr/BasketSpike.
//
// A basket is four things: the anchor, a config (Baskets/*.json: mode, access, what
// it takes), an optional owner, and at most one occupant. The config file is reusable; which config and which mode a
// given basket reference uses, and who owns it, belong to that reference in that save and go into the co-save.
#include "omr/BasketFit.h"
#include "omr/Claims.h"

#include <nlohmann/json.hpp>

#include <bit>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace OMR::Baskets
{
	using Mode = Claims::Mode;

	enum class Access : std::uint8_t
	{
		kAnyone = 0,  // any actor that activates it uses it (default)
		kOwner  = 1   // only its owner
	};

	// What undressing into a basket takes off: a list of what comes off ("take"; not written: everything) and a list of
	// what stays on ("keep"), which wins. The same rule as the "basket" profiles of an armour definition.
	struct Pick
	{
		bool                     set = false;  // something was written: only what it names
		std::vector<std::string> parts;        // undress parts ("head", "hands", "feet", "top", "bottom", custom)
		std::vector<std::string> layers;       // layer ids of armour definitions
		std::vector<std::string> components;   // component ids of armour definitions
		std::uint32_t            slots = 0;    // biped slots of the worn item

		[[nodiscard]] bool Empty() const { return parts.empty() && layers.empty() && components.empty() && !slots; }
		[[nodiscard]] bool Names(const std::string& a_layer, const std::string& a_component, const std::string& a_part, std::uint32_t a_slots) const
		{
			const auto in = [](const std::vector<std::string>& a_list, const std::string& a_word) {
				return !a_word.empty() && std::any_of(a_list.begin(), a_list.end(), [&](const std::string& a_entry) { return Claims::Lower(a_entry) == Claims::Lower(a_word); });
			};
			return (slots & a_slots) || in(components, a_component) || in(layers, a_layer) || in(parts, a_part);
		}
		bool operator==(const Pick&) const = default;
	};
	struct Selection
	{
		Pick take, keep;

		[[nodiscard]] bool Everything() const { return !take.set && keep.Empty(); }
		// a component of an armour definition, or a whole worn item without one (a_layer and a_component empty)
		[[nodiscard]] bool Takes(const std::string& a_layer, const std::string& a_component, const std::string& a_part, std::uint32_t a_slots) const
		{
			return (!take.set || take.Names(a_layer, a_component, a_part, a_slots)) && !keep.Names(a_layer, a_component, a_part, a_slots);
		}
		bool operator==(const Selection&) const = default;
	};

	// 0.5.4 "undressMode": how a basket undresses you, and how it undresses NPCs.
	//   "real"                                    the form of 0.5.3: you for real, NPCs visually (files were written with that promise)
	//   { "everyone": "real" }                    both
	//   { "player": "real", "npcs": "visual" }    each; one that is missing is as "everyone" says, else visual
	struct How
	{
		Mode player = Mode::kVisual;
		Mode npcs   = Mode::kVisual;
		bool operator==(const How&) const = default;
	};
	// False: something in it cannot be read (that part is visual).
	[[nodiscard]] inline bool ReadHow(const nlohmann::json& a_value, How& a_out)
	{
		a_out           = {};
		const auto word = [](const nlohmann::json& a_word, Mode& a_to) {
			const auto text = a_word.is_string() ? Claims::Lower(a_word.get<std::string>()) : std::string("?");
			a_to            = text == "real" ? Mode::kReal : Mode::kVisual;
			return text == "real" || text == "visual";
		};
		if (!a_value.is_object()) {
			return word(a_value, a_out.player);
		}
		bool ok = false, bad = false;
		if (const auto it = a_value.find("everyone"); it != a_value.end()) {
			ok         = true;
			bad        = !word(*it, a_out.player);
			a_out.npcs = a_out.player;
		}
		if (const auto it = a_value.find("player"); it != a_value.end()) {
			ok  = true;
			bad = !word(*it, a_out.player) || bad;
		}
		if (const auto it = a_value.find("npcs"); it != a_value.end()) {
			ok  = true;
			bad = !word(*it, a_out.npcs) || bad;
		}
		return ok && !bad;
	}
	[[nodiscard]] inline nlohmann::json WriteHow(const How& a_how)
	{
		const auto word = [](Mode a_mode) { return a_mode == Mode::kReal ? "real" : "visual"; };
		if (a_how.player == a_how.npcs) {
			return { { "everyone", word(a_how.player) } };
		}
		return { { "player", word(a_how.player) }, { "npcs", word(a_how.npcs) } };
	}

	// Baskets/*.json
	struct Config
	{
		std::string              id;
		std::string              name;
		std::string              file;
		How                      how;                              // "undressMode": missing = visual
		Access                   access          = Access::kAnyone;
		int                      priority        = 0;
		Selection                what;                             // "take" / "keep"
		bool                     automatic       = true;           // "auto": baskets without a choice of their own may use it (false: only where it is picked)
		bool                     interruptCombat = true;           // "interrupt": [ "combat" ] (default); [] = none
		float                    size            = 1.0f;           // 0.5.1 "size": how big the pieces lie in the basket, times what fits (an armour's own "basketSize" wins)
		nlohmann::json           match;                            // "match" as written (bases, conditions): read by the game side
	};

	[[nodiscard]] inline std::uint32_t SlotBits(const nlohmann::json& a_list)
	{
		std::uint32_t bits = 0;
		if (a_list.is_array()) {
			for (const auto& slot : a_list) {
				if (slot.is_number_integer() && slot.get<int>() >= 30 && slot.get<int>() <= 61) {
					bits |= 1u << (slot.get<int>() - 30);
				}
			}
		}
		return bits;
	}

	[[nodiscard]] inline std::vector<std::string> Words(const nlohmann::json& a_list)
	{
		std::vector<std::string> out;
		if (a_list.is_array()) {
			for (const auto& word : a_list) {
				if (word.is_string()) {
					out.push_back(Claims::Lower(word.get<std::string>()));
				}
			}
		}
		return out;
	}

	[[nodiscard]] inline std::vector<std::string> Texts(const nlohmann::json& a_object, const char* a_key)
	{
		std::vector<std::string> out;
		if (const auto it = a_object.find(a_key); it != a_object.end() && it->is_array()) {
			for (const auto& text : *it) {
				if (text.is_string() && !text.get<std::string>().empty()) {
					out.push_back(text.get<std::string>());
				}
			}
		}
		return out;
	}

	// One config from its JSON. Anything it cannot read is said in a_problems; the config is still usable (defaults).
	[[nodiscard]] inline Config ParseConfig(const nlohmann::json& a_root, const std::string& a_file, std::vector<std::string>& a_problems)
	{
		Config     config;
		const auto stem = a_file.substr(0, a_file.rfind('.'));
		config.file     = a_file;
		config.id       = stem;
		config.name     = stem;
		if (!a_root.is_object()) {
			a_problems.push_back(a_file + ": not a JSON object");
			return config;
		}
		const auto text = [&](const char* a_key, std::string& a_out) {
			if (const auto it = a_root.find(a_key); it != a_root.end() && it->is_string() && !it->get<std::string>().empty()) {
				a_out = it->get<std::string>();
			}
		};
		text("id", config.id);
		config.name = config.id;
		text("name", config.name);
		if (const auto it = a_root.find("undressMode"); it != a_root.end()) {
			if (!ReadHow(*it, config.how)) {
				a_problems.push_back(a_file + ": \"undressMode\" is \"visual\" (default), \"real\" (you only), or { \"everyone\" / \"player\" / \"npcs\": \"visual\" or \"real\" }; what cannot be read is visual");
			}
		}
		if (const auto it = a_root.find("access"); it != a_root.end()) {
			const auto value = it->is_string() ? Claims::Lower(it->get<std::string>()) : std::string("?");
			if (value == "owner") {
				config.access = Access::kOwner;
			} else if (value != "anyone") {
				a_problems.push_back(a_file + ": \"access\" is \"anyone\" (default) or \"owner\"; read as anyone");
			}
		}
		if (const auto it = a_root.find("priority"); it != a_root.end() && it->is_number_integer()) {
			config.priority = it->get<int>();
		}
		for (const bool take : { true, false }) {
			const auto it = a_root.find(take ? "take" : "keep");
			if (it == a_root.end() || !it->is_object()) {
				continue;
			}
			auto& pick      = take ? config.what.take : config.what.keep;
			pick.parts      = Words(it->value("parts", nlohmann::json::array()));
			pick.layers     = Texts(*it, "layers");
			pick.components = Texts(*it, "components");
			pick.slots      = SlotBits(it->value("slots", nlohmann::json::array()));
			pick.set        = !pick.Empty();  // (an empty "take" names nothing to choose from: everything, as without it)
		}
		if (const auto it = a_root.find("auto"); it != a_root.end()) {
			if (it->is_boolean()) {
				config.automatic = it->get<bool>();
			} else {
				a_problems.push_back(a_file + ": \"auto\" is true (default) or false; read as true");
			}
		}
		if (const auto it = a_root.find("size"); it != a_root.end()) {
			if (it->is_number() && it->get<float>() > 0.0f) {
				config.size = std::clamp(it->get<float>(), BasketFit::kSizeMin, BasketFit::kSizeMax);
			} else {
				a_problems.push_back(a_file + ": \"size\" is a number over 0 (1 = as it fits); read as 1");
			}
		}
		if (const auto it = a_root.find("interrupt"); it != a_root.end() && it->is_array()) {
			const auto words       = Words(*it);
			config.interruptCombat = std::find(words.begin(), words.end(), "combat") != words.end();
		}
		if (const auto it = a_root.find("match"); it != a_root.end() && it->is_object()) {
			config.match = *it;
		}
		return config;
	}

	// The claims of a session that is about whole worn items: everything, or an API undress with these parts. (What a
	// basket takes off by layer or component depends on what is worn: Actors.cpp, PickClaims.)
	[[nodiscard]] inline std::vector<Claims::Claim> SessionClaims(const Selection& a_what, Mode a_mode)
	{
		std::vector<Claims::Claim> out;
		Claims::Claim              take;
		take.tier       = Claims::Tier::kBasket;
		take.hide       = true;
		take.mode       = a_mode;
		take.what.parts = a_what.take.parts;
		take.what.slots = a_what.take.slots;
		take.what.all   = !a_what.take.set;
		out.push_back(take);
		if (!a_what.keep.parts.empty() || a_what.keep.slots) {
			Claims::Claim keep;
			keep.tier       = Claims::Tier::kBasket;
			keep.priority   = 1;  // above the take
			keep.hide       = false;
			keep.what.parts = a_what.keep.parts;
			keep.what.slots = a_what.keep.slots;
			out.push_back(keep);
		}
		return out;
	}

	// One line for logs: "layer plate, part feet; stays on: lace_suit".
	[[nodiscard]] inline std::string Describe(const Selection& a_what)
	{
		const auto list = [](const Pick& a_pick) {
			std::string out;
			const auto  add = [&](const std::string& a_text) { out += (out.empty() ? "" : ", ") + a_text; };
			for (const auto& part : a_pick.parts) {
				add("part " + part);
			}
			for (const auto& layer : a_pick.layers) {
				add("layer " + layer);
			}
			for (const auto& component : a_pick.components) {
				add(component);
			}
			for (int bit = 0; bit < 32; ++bit) {
				if (a_pick.slots & (1u << bit)) {
					add("slot " + std::to_string(bit + 30));
				}
			}
			return out;
		};
		const auto taken = a_what.take.set ? list(a_what.take) : std::string("everything");
		return (taken.empty() ? std::string("nothing") : taken) + (a_what.keep.Empty() ? std::string() : "; stays on: " + list(a_what.keep));
	}

	// A text cut to a_bytes at most, never inside a character of more than one byte (UTF-8).
	[[nodiscard]] inline std::string Clip(std::string a_text, std::size_t a_bytes)
	{
		if (a_text.size() > a_bytes) {
			while (a_bytes && (static_cast<unsigned char>(a_text[a_bytes]) & 0xC0) == 0x80) {
				--a_bytes;
			}
			a_text.resize(a_bytes);
		}
		return a_text;
	}

	// ── config files written by the menu ────────────────────────────────────────────────────────────────────────
	// A file name (without ".json") for a name the player typed: what every file system takes. The name itself is kept in
	// the file, in any script.
	[[nodiscard]] inline std::string FileStem(const std::string& a_name)
	{
		std::string out;
		for (const char c : a_name) {
			if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
				out += c;
			} else if (c == ' ' && !out.empty() && out.back() != ' ') {
				out += c;
			}
		}
		out = out.substr(0, 60);
		while (!out.empty() && out.back() == ' ') {
			out.pop_back();
		}
		static const std::set<std::string> kReserved{ "con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5",
			"lpt6", "lpt7", "lpt8", "lpt9" };
		if (out.empty()) {
			return "basket";
		}
		return kReserved.contains(Claims::Lower(out)) ? out + "-basket" : out;
	}

	// What the menu's editor changed, put into the file's JSON (a new file: an empty object). Keys it does not edit
	// ("id", "priority", "match", "slots", anything unknown) stay as they are.
	[[nodiscard]] inline nlohmann::json EditConfig(nlohmann::json a_file, const nlohmann::json& a_edit)
	{
		if (!a_file.is_object()) {
			a_file = nlohmann::json::object();
		}
		if (const auto it = a_edit.find("name"); it != a_edit.end() && it->is_string() && !it->get<std::string>().empty()) {
			a_file["name"] = *it;
		}
		if (const auto it = a_edit.find("access"); it != a_edit.end() && it->is_string()) {
			a_file["access"] = it->get<std::string>() == "owner" ? "owner" : "anyone";
		}
		if (const auto it = a_edit.find("undressMode"); it != a_edit.end()) {  // only when it says something else than the file: the old form stays as written
			How now, wanted;
			if (const auto old = a_file.find("undressMode"); old != a_file.end()) {
				static_cast<void>(ReadHow(*old, now));
			}
			if (ReadHow(*it, wanted) && wanted != now) {
				if (wanted == How{}) {
					a_file.erase("undressMode");
				} else {
					a_file["undressMode"] = WriteHow(wanted);
				}
			}
		}
		if (const auto it = a_edit.find("combat"); it != a_edit.end() && it->is_boolean()) {
			a_file["interrupt"] = it->get<bool>() ? nlohmann::json::array({ "combat" }) : nlohmann::json::array();
		}
		if (const auto it = a_edit.find("auto"); it != a_edit.end() && it->is_boolean()) {
			a_file["auto"] = *it;
		}
		if (const auto it = a_edit.find("size"); it != a_edit.end() && it->is_number()) {
			const double size = std::round(std::clamp(it->get<double>(), static_cast<double>(BasketFit::kSizeMin), static_cast<double>(BasketFit::kSizeMax)) * 100.0) / 100.0;
			if (size == 1.0) {
				a_file.erase("size");
			} else {
				a_file["size"] = size;
			}
		}
		for (const char* side : { "take", "keep" }) {
			const auto from = a_edit.find(side);
			if (from == a_edit.end() || !from->is_object()) {
				continue;
			}
			auto to = a_file.contains(side) && a_file[side].is_object() ? a_file[side] : nlohmann::json::object();
			for (const char* list : { "parts", "layers", "components" }) {
				const auto texts = Texts(*from, list);
				if (texts.empty()) {
					to.erase(list);
				} else {
					to[list] = texts;
				}
			}
			if (to.empty()) {
				a_file.erase(side);
			} else {
				a_file[side] = std::move(to);
			}
		}
		return a_file;
	}

	// What a basket's "config" can say besides a config's id.
	constexpr auto kAutomatic  = "";             // the first config that is for every basket and matches; else the armour's own plan
	constexpr auto kArmourPlan = "@armour";      // the "basket" profiles of the armour definitions worn
	constexpr auto kEverything = "@everything";
	constexpr auto kAsGroup    = "@group";       // 0.5.1: whatever its group says

	// A colour tag: "#rrggbb", or "" (none).
	[[nodiscard]] inline std::string Colour(const std::string& a_text)
	{
		const bool ok = a_text.size() == 7 && a_text[0] == '#' && std::all_of(a_text.begin() + 1, a_text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); });
		return ok ? Claims::Lower(a_text) : std::string();
	}

	// 0.5.1: baskets that belong together (a bathhouse's row of them): one choice, made once, for each that follows it.
	struct Group
	{
		std::uint32_t id = 0;  // 1 and up, for this save
		std::string   name;
		std::string   colour;  // a tag for the menu, "" none
		std::string   config;  // as Basket::config, but never kAsGroup
		std::int8_t   mode    = -1;  // 0.5.4: how you undress, for its baskets without a choice of their own (as Basket::mode)
		std::int8_t   npcMode = -1;  // ... and NPCs
		bool          operator==(const Group&) const = default;
	};

	// One basket reference in this save.
	struct Basket
	{
		std::uint32_t ref      = 0;   // the anchored reference
		std::string   config;         // the config id the user chose for it, or kAutomatic, kArmourPlan, kEverything
		std::int8_t   mode     = -1;  // how YOU undress into it: -1 no choice (its group's, else the file's), 0 visual, 1 real
		std::uint32_t owner    = 0;   // an actor, or 0
		std::uint32_t occupant = 0;   // whose clothes are in it now, or 0 (visual sessions: not saved)
		std::string   name;           // the player's name for it; "" = none
		std::string   place;          // where it stands (the cell or location, as last seen): it may not be loaded when the menu asks
		std::string   colour;         // 0.5.1: a tag for the menu; "" = its group's
		std::uint32_t group    = 0;   // 0.5.1: the group it is in, or 0
		std::int8_t   npcMode  = -1;  // 0.5.4: how NPCs undress into it (as mode). "Everyone" is no value of its own: both are set
		bool          operator==(const Basket&) const = default;
	};

	enum class Verdict : std::uint8_t
	{
		kUndress,        // uses it
		kRedress,        // the occupant: gets dressed from it
		kAssignUndress,  // a commanded follower and an empty, unowned basket: it becomes the owner and undresses
		kBusy,           // someone else's clothes are in it
		kNotOwner,       // "access": "owner" and this is not the owner
		kOwnsAnother,    // a commanded follower whose own basket is in use (someone's clothes are in it)
		kElsewhere       // the actor's clothes are in another basket
	};

	[[nodiscard]] inline const char* VerdictName(Verdict a_verdict)
	{
		switch (a_verdict) {
		case Verdict::kUndress:
			return "undress";
		case Verdict::kRedress:
			return "redress";
		case Verdict::kAssignUndress:
			return "assigned, undress";
		case Verdict::kBusy:
			return "refused: the basket is in use";
		case Verdict::kNotOwner:
			return "refused: not its owner";
		case Verdict::kOwnsAnother:
			return "refused: its own basket is in use";
		default:
			return "refused: its clothes are in another basket";
		}
	}

	class Book
	{
	public:
		[[nodiscard]] Basket* Find(std::uint32_t a_ref)
		{
			const auto it = std::find_if(m_list.begin(), m_list.end(), [&](const Basket& a_basket) { return a_basket.ref == a_ref; });
			return it != m_list.end() ? &*it : nullptr;
		}
		[[nodiscard]] const Basket* Find(std::uint32_t a_ref) const { return const_cast<Book*>(this)->Find(a_ref); }
		Basket& Ensure(std::uint32_t a_ref)
		{
			if (auto* found = Find(a_ref)) {
				return *found;
			}
			Basket basket;
			basket.ref = a_ref;
			m_list.push_back(std::move(basket));
			return m_list.back();
		}
		void Remove(std::uint32_t a_ref)
		{
			std::erase_if(m_list, [&](const Basket& a_basket) { return a_basket.ref == a_ref; });
		}
		[[nodiscard]] const Basket* OwnedBy(std::uint32_t a_actor) const
		{
			const auto it = std::find_if(m_list.begin(), m_list.end(), [&](const Basket& a_basket) { return a_actor && a_basket.owner == a_actor; });
			return it != m_list.end() ? &*it : nullptr;
		}
		[[nodiscard]] const Basket* OccupiedBy(std::uint32_t a_actor) const
		{
			const auto it = std::find_if(m_list.begin(), m_list.end(), [&](const Basket& a_basket) { return a_actor && a_basket.occupant == a_actor; });
			return it != m_list.end() ? &*it : nullptr;
		}
		[[nodiscard]] const std::vector<Basket>& List() const { return m_list; }
		void                                     Set(std::vector<Basket> a_list, std::vector<Group> a_groups = {})
		{
			m_list   = std::move(a_list);
			m_groups = std::move(a_groups);
			for (auto& basket : m_list) {  // a group that is not there: on its own again
				if (basket.group && !FindGroup(basket.group)) {
					Leave(basket);
				}
			}
		}
		void Clear()
		{
			m_list.clear();
			m_groups.clear();
		}

		// ── groups (0.5.1) ──
		[[nodiscard]] const std::vector<Group>& Groups() const { return m_groups; }
		[[nodiscard]] Group*                    FindGroup(std::uint32_t a_id)
		{
			const auto it = std::find_if(m_groups.begin(), m_groups.end(), [&](const Group& a_group) { return a_group.id == a_id; });
			return a_id && it != m_groups.end() ? &*it : nullptr;
		}
		[[nodiscard]] const Group* FindGroup(std::uint32_t a_id) const { return const_cast<Book*>(this)->FindGroup(a_id); }
		Group& AddGroup()
		{
			Group group;
			for (const auto& other : m_groups) {
				group.id = (std::max)(group.id, other.id);
			}
			++group.id;
			group.name = "Group " + std::to_string(group.id);
			m_groups.push_back(std::move(group));
			return m_groups.back();
		}
		// Into a group (0: out of the one it is in). One that joins does what the group does; one that leaves goes on doing it.
		void Join(std::uint32_t a_ref, std::uint32_t a_group)
		{
			auto& basket = Ensure(a_ref);
			if (basket.group == a_group) {
				return;
			}
			Leave(basket);
			if (FindGroup(a_group)) {
				basket.group  = a_group;
				basket.config = kAsGroup;
				basket.mode   = basket.npcMode = -1;
			}
		}
		void RemoveGroup(std::uint32_t a_id)
		{
			for (auto& basket : m_list) {
				if (basket.group == a_id) {
					Leave(basket);
				}
			}
			std::erase_if(m_groups, [&](const Group& a_group) { return a_group.id == a_id; });
		}
		// What was chosen for a basket: its own choice, or its group's.
		[[nodiscard]] std::string ChoiceOf(std::uint32_t a_ref) const
		{
			const auto* basket = Find(a_ref);
			if (!basket || basket->config != kAsGroup) {
				return basket ? basket->config : std::string();
			}
			const auto* group = FindGroup(basket->group);
			return group ? group->config : std::string();
		}
		// 0.5.4: how you (or a_npc: NPCs) undress into it: its own choice, else its group's. -1: neither says; the file does.
		[[nodiscard]] std::int8_t ModeOf(std::uint32_t a_ref, bool a_npc) const
		{
			const auto* basket = Find(a_ref);
			if (!basket) {
				return -1;
			}
			if (const auto own = a_npc ? basket->npcMode : basket->mode; own >= 0) {
				return own;
			}
			const auto* group = FindGroup(basket->group);
			return group ? (a_npc ? group->npcMode : group->mode) : std::int8_t{ -1 };
		}

		// What happens when a_actor activates the anchored basket a_ref. a_commanded: the actor is doing
		// the player's command (the vanilla follower command). a_otherOccupant: someone OMR does not keep in this book
		// has clothes in it (the player's own session).
		[[nodiscard]] Verdict Decide(std::uint32_t a_ref, std::uint32_t a_actor, bool a_commanded, Access a_access, bool a_otherOccupant = false) const
		{
			const auto* basket   = Find(a_ref);
			const auto  owner    = basket ? basket->owner : 0u;
			const auto  occupant = basket ? basket->occupant : 0u;
			if (occupant == a_actor && a_actor) {
				return Verdict::kRedress;
			}
			if (occupant || a_otherOccupant) {
				return Verdict::kBusy;
			}
			if (OccupiedBy(a_actor)) {
				return Verdict::kElsewhere;
			}
			if (owner == a_actor) {
				return Verdict::kUndress;
			}
			if (a_commanded && !owner) {
				const auto* own = OwnedBy(a_actor);
				if (own && own->occupant) {
					return Verdict::kOwnsAnother;
				}
				return Verdict::kAssignUndress;  // (an empty basket it owned before is given up: Apply)
			}
			if (a_access == Access::kOwner) {
				return Verdict::kNotOwner;
			}
			return Verdict::kUndress;
		}

		// Carries a verdict out on the book.
		void Apply(Verdict a_verdict, std::uint32_t a_ref, std::uint32_t a_actor)
		{
			switch (a_verdict) {
			case Verdict::kAssignUndress:
				for (auto& basket : m_list) {
					if (basket.owner == a_actor) {
						basket.owner = 0;  // an actor owns one basket
					}
				}
				Ensure(a_ref).owner = a_actor;
				[[fallthrough]];
			case Verdict::kUndress:
				Ensure(a_ref).occupant = a_actor;
				break;
			case Verdict::kRedress:
				if (auto* basket = Find(a_ref)) {
					basket->occupant = 0;
				}
				break;
			default:
				break;
			}
		}

		// The actor is gone for good (dead, deleted): it owns and occupies nothing any more. True: something changed.
		bool Forget(std::uint32_t a_actor)
		{
			bool changed = false;
			for (auto& basket : m_list) {
				if (basket.owner == a_actor) {
					basket.owner = 0;
					changed      = true;
				}
				if (basket.occupant == a_actor) {
					basket.occupant = 0;
					changed         = true;
				}
			}
			return changed;
		}

	private:
		void Leave(Basket& a_basket)
		{
			if (a_basket.config == kAsGroup) {
				const auto* group = FindGroup(a_basket.group);
				a_basket.config   = group ? group->config : std::string();
			}
			a_basket.mode    = ModeOf(a_basket.ref, false);  // (goes on as it was)
			a_basket.npcMode = ModeOf(a_basket.ref, true);
			a_basket.group = 0;
		}

		std::vector<Basket> m_list;
		std::vector<Group>  m_groups;
	};

	// ── co-save payloads (little endian, as the game's platforms are) ──────────────────────────────────────────────
	class Writer
	{
	public:
		template <class T>
		void Put(T a_value)
		{
			const auto* bytes = reinterpret_cast<const std::uint8_t*>(&a_value);
			m_data.insert(m_data.end(), bytes, bytes + sizeof(T));
		}
		void Put(const std::string& a_text)
		{
			Put(static_cast<std::uint16_t>((std::min<std::size_t>)(a_text.size(), 0xFFFF)));
			m_data.insert(m_data.end(), a_text.begin(), a_text.begin() + static_cast<std::ptrdiff_t>((std::min<std::size_t>)(a_text.size(), 0xFFFF)));
		}
		[[nodiscard]] const std::vector<std::uint8_t>& Data() const { return m_data; }

	private:
		std::vector<std::uint8_t> m_data;
	};

	class Reader
	{
	public:
		Reader(const std::uint8_t* a_data, std::size_t a_size) :
			m_data(a_data), m_size(a_size) {}
		template <class T>
		bool Get(T& a_out)
		{
			if (m_bad || m_at + sizeof(T) > m_size) {
				m_bad = true;
				return false;
			}
			std::memcpy(&a_out, m_data + m_at, sizeof(T));
			m_at += sizeof(T);
			return true;
		}
		bool Get(std::string& a_out)
		{
			std::uint16_t length = 0;
			if (!Get(length) || m_at + length > m_size) {
				m_bad = true;
				return false;
			}
			a_out.assign(reinterpret_cast<const char*>(m_data + m_at), length);
			m_at += length;
			return true;
		}
		[[nodiscard]] bool Bad() const { return m_bad; }
		[[nodiscard]] bool AtEnd() const { return m_at == m_size; }

	private:
		const std::uint8_t* m_data;
		std::size_t         m_size;
		std::size_t         m_at  = 0;
		bool                m_bad = false;
	};

	// Record BSK2 v1: the baskets' per-reference choices and owners. Occupants are written only for real sessions
	// (a_real says which actors those are): a visual session is not saved, its actor is simply dressed after a load.
	// v2 (0.5.1): the basket's name and place. v1 is still read.
	// v3 (0.5.1): its colour tag and group, and after the baskets the groups. v1 and v2 are still read.
	// v4 (0.5.4): how NPCs undress into it, and both choices for a group. v1 to v3 are still read: a choice made there
	// was made when only the player could be undressed for real, so for NPCs it becomes "visually", never "really".
	constexpr std::uint32_t kBookVersion = 4;

	[[nodiscard]] inline std::vector<std::uint8_t> EncodeBook(const std::vector<Basket>& a_list, const std::set<std::uint32_t>& a_real = {}, const std::vector<Group>& a_groups = {})
	{
		Writer out;
		out.Put(static_cast<std::uint32_t>(a_list.size()));
		for (const auto& basket : a_list) {
			out.Put(basket.ref);
			out.Put(basket.config);
			out.Put(basket.mode);
			out.Put(basket.owner);
			out.Put(a_real.contains(basket.occupant) ? basket.occupant : 0u);
			out.Put(basket.name);
			out.Put(basket.place);
			out.Put(basket.colour);
			out.Put(basket.group);
			out.Put(basket.npcMode);
		}
		out.Put(static_cast<std::uint32_t>(a_groups.size()));
		for (const auto& group : a_groups) {
			out.Put(group.id);
			out.Put(group.name);
			out.Put(group.colour);
			out.Put(group.config);
			out.Put(group.mode);
			out.Put(group.npcMode);
		}
		return out.Data();
	}

	// False: damaged or a version this build does not know; a_out is left empty.
	[[nodiscard]] inline bool DecodeBook(const std::uint8_t* a_data, std::size_t a_size, std::uint32_t a_version, std::vector<Basket>& a_out, std::vector<Group>* a_groups = nullptr)
	{
		a_out.clear();
		if (a_groups) {
			a_groups->clear();
		}
		if (a_version < 1 || a_version > kBookVersion) {
			return false;
		}
		Reader        in(a_data, a_size);
		std::uint32_t count = 0;
		if (!in.Get(count) || count > 4096) {
			return false;
		}
		const auto choice = [](std::int8_t& a_mode) { a_mode = a_mode < -1 || a_mode > 1 ? std::int8_t{ -1 } : a_mode; };
		std::vector<Basket> list;
		for (std::uint32_t i = 0; i < count; ++i) {
			Basket basket;
			if (!in.Get(basket.ref) || !in.Get(basket.config) || !in.Get(basket.mode) || !in.Get(basket.owner) || !in.Get(basket.occupant)) {
				return false;
			}
			if (a_version >= 2 && (!in.Get(basket.name) || !in.Get(basket.place))) {
				return false;
			}
			if (a_version >= 3 && (!in.Get(basket.colour) || !in.Get(basket.group))) {
				return false;
			}
			if (a_version >= 4 && !in.Get(basket.npcMode)) {
				return false;
			}
			choice(basket.mode);
			choice(basket.npcMode);
			if (a_version < 4 && basket.mode >= 0) {
				basket.npcMode = 0;
			}
			list.push_back(std::move(basket));
		}
		std::vector<Group> groups;
		if (a_version >= 3) {
			if (!in.Get(count) || count > 4096) {
				return false;
			}
			for (std::uint32_t i = 0; i < count; ++i) {
				Group group;
				if (!in.Get(group.id) || !in.Get(group.name) || !in.Get(group.colour) || !in.Get(group.config)) {
					return false;
				}
				if (a_version >= 4 && (!in.Get(group.mode) || !in.Get(group.npcMode))) {
					return false;
				}
				choice(group.mode);
				choice(group.npcMode);
				groups.push_back(std::move(group));
			}
		}
		if (!in.AtEnd()) {
			return false;
		}
		a_out = std::move(list);
		if (a_groups) {
			*a_groups = std::move(groups);
		}
		return true;
	}

	// ── the real-mode ledger (record LEDG) ─────────────────────────────────────────────────────────────────────────
	// Per actor: the items OMR unequipped (never removed from the inventory), so they can be put back on. The game
	// saves what is worn, OMR saves the ledger; Reconcile settles the two when they disagree.
	// 0.5.3: used for the player, 0.5.4 for NPCs too (omr/Real). v2 adds what tells one instance of an item from another; v1 was never
	// written with anything in it, but is read.
	struct LedgerEntry
	{
		std::uint32_t item  = 0;   // the armour's form id
		std::uint32_t slots = 0;   // the slots it was worn in
		std::string   claimant;    // who asked ("basket:<ref>", "rule:...", "api:...")
		// which one, when several of the form are carried (0: the item has nothing of the kind)
		std::uint32_t unique  = 0;     // its unique id
		std::uint32_t enchant = 0;     // the form id of an enchantment of its own
		float         health  = 0.0f;  // its tempering
		std::vector<std::string> kept;  // 0.5.5: components of its definition that stay visible without it (worn as an underlayer)
		bool          operator==(const LedgerEntry&) const = default;
	};
	using Ledger = std::map<std::uint32_t, std::vector<LedgerEntry>>;  // by actor

	constexpr std::uint32_t kLedgerVersion = 3;  // v3 (0.5.5): what stays visible. v1 and v2 are still read

	[[nodiscard]] inline std::vector<std::uint8_t> EncodeLedger(const Ledger& a_ledger)
	{
		Writer out;
		out.Put(static_cast<std::uint32_t>(a_ledger.size()));
		for (const auto& [actor, entries] : a_ledger) {
			out.Put(actor);
			out.Put(static_cast<std::uint32_t>(entries.size()));
			for (const auto& entry : entries) {
				out.Put(entry.item);
				out.Put(entry.slots);
				out.Put(entry.claimant);
				out.Put(entry.unique);
				out.Put(entry.enchant);
				out.Put(std::bit_cast<std::uint32_t>(entry.health));
				out.Put(static_cast<std::uint32_t>(entry.kept.size()));
				for (const auto& id : entry.kept) {
					out.Put(id);
				}
			}
		}
		return out.Data();
	}

	[[nodiscard]] inline bool DecodeLedger(const std::uint8_t* a_data, std::size_t a_size, std::uint32_t a_version, Ledger& a_out)
	{
		a_out.clear();
		if (a_version < 1 || a_version > kLedgerVersion) {
			return false;
		}
		Reader        in(a_data, a_size);
		std::uint32_t actors = 0;
		if (!in.Get(actors) || actors > 4096) {
			return false;
		}
		Ledger ledger;
		for (std::uint32_t a = 0; a < actors; ++a) {
			std::uint32_t actor = 0, count = 0;
			if (!in.Get(actor) || !in.Get(count) || count > 256) {
				return false;
			}
			auto& entries = ledger[actor];
			for (std::uint32_t i = 0; i < count; ++i) {
				LedgerEntry entry;
				if (!in.Get(entry.item) || !in.Get(entry.slots) || !in.Get(entry.claimant)) {
					return false;
				}
				if (std::uint32_t health = 0; a_version >= 2) {
					if (!in.Get(entry.unique) || !in.Get(entry.enchant) || !in.Get(health)) {
						return false;
					}
					entry.health = std::bit_cast<float>(health);
				}
				if (std::uint32_t kept = 0; a_version >= 3) {
					if (!in.Get(kept) || kept > 1024) {
						return false;
					}
					entry.kept.resize(kept);
					for (auto& id : entry.kept) {
						if (!in.Get(id)) {
							return false;
						}
					}
				}
				entries.push_back(std::move(entry));
			}
		}
		if (!in.AtEnd()) {
			return false;
		}
		a_out = std::move(ledger);
		return true;
	}

	// How well a carried instance fits a ledger entry: the best one is put back on.
	[[nodiscard]] inline int InstanceScore(const LedgerEntry& a_entry, std::uint32_t a_unique, std::uint32_t a_enchant, float a_health)
	{
		int score = 0;
		score += a_entry.unique != 0 && a_entry.unique == a_unique ? 8 : 0;
		score += a_entry.enchant == a_enchant ? 4 : 0;
		score += a_entry.health - a_health < 0.001f && a_health - a_entry.health < 0.001f ? 2 : 0;
		return score;
	}

	// What to do about one entry, from what the inventory says now (omr/Real asks ten times a second).
	enum class LedgerAct : std::uint8_t
	{
		kNone,
		kSeenOff,    // it came off: from now on worn means worn again
		kCalm,       // nobody put it on for a while: the count starts over
		kGone,       // no longer carried
		kNotOff,     // asked to come off and still worn after a while: give up
		kTakenOut,   // worn again and allowed to, or for too many times in a row: it leaves the basket
		kOffAgain    // worn again: unequip it once more
	};
	struct LedgerLook
	{
		int   carried = 0;      // copies in the inventory, the worn one included
		int   entries = 1;      // entries of this form
		bool  worn    = false;  // one of the copies is worn
		bool  off     = false;  // this entry was seen off
		float age     = 0.0f;   // seconds since it was last asked to come off
		int   fights  = 0;      // times it was put on again in a row
		bool  block   = true;   // it may not be worn from the inventory
	};
	constexpr float kLedgerGiveUp = 3.0f;
	constexpr float kLedgerCalm   = 10.0f;
	constexpr int   kLedgerFights = 3;

	[[nodiscard]] inline LedgerAct Judge(const LedgerLook& a_look)
	{
		if (a_look.carried < a_look.entries) {
			return LedgerAct::kGone;
		}
		if (!a_look.worn) {
			return !a_look.off ? LedgerAct::kSeenOff : a_look.fights && a_look.age > kLedgerCalm ? LedgerAct::kCalm : LedgerAct::kNone;
		}
		if (a_look.carried > a_look.entries) {  // another copy: that one may be worn. Which one came off cannot be told apart
			return !a_look.off && a_look.age > kLedgerGiveUp ? LedgerAct::kSeenOff : LedgerAct::kNone;
		}
		if (!a_look.off) {
			return a_look.age > kLedgerGiveUp ? LedgerAct::kNotOff : LedgerAct::kNone;
		}
		return !a_look.block || a_look.fights >= kLedgerFights ? LedgerAct::kTakenOut : LedgerAct::kOffAgain;
	}

	// 0.5.4: an NPC gets an item back on (omr/Real). Its entry stays until the item is seen worn: a request the engine
	// swallowed is made again, and a save in between still knows about it.
	enum class BackAct : std::uint8_t
	{
		kWait,
		kEquip,   // ask for it (again)
		kDone,    // it is worn
		kGone,    // no longer carried
		kNoRoom,  // something else is worn there
		kGiveUp   // asked for too often: it stays in the inventory
	};
	struct BackLook
	{
		int   carried = 0;
		bool  worn    = false;
		bool  off     = false;  // it was seen off (else its unequipping may still be on the way)
		bool  asked   = false;  // it was asked to go back on
		float age     = 0.0f;   // seconds since the last request, either way
		int   tries   = 0;
		bool  room    = true;
	};
	[[nodiscard]] inline BackAct JudgeBack(const BackLook& a_look)
	{
		if (a_look.carried < 1) {
			return BackAct::kGone;
		}
		if (a_look.worn) {
			return a_look.asked || a_look.off || a_look.age > kLedgerGiveUp ? BackAct::kDone : BackAct::kWait;
		}
		if (a_look.asked && a_look.age <= kLedgerGiveUp) {
			return BackAct::kWait;
		}
		return a_look.tries >= kLedgerFights ? BackAct::kGiveUp : a_look.room ? BackAct::kEquip : BackAct::kNoRoom;
	}

	// The basket a claimant "basket:<8 hex digits>" names, or 0.
	[[nodiscard]] inline std::uint32_t BasketOf(const std::string& a_claimant)
	{
		constexpr std::string_view kPrefix = "basket:";
		if (!a_claimant.starts_with(kPrefix) || a_claimant.size() == kPrefix.size()) {
			return 0;
		}
		std::uint32_t ref = 0;
		const auto*   end = a_claimant.data() + a_claimant.size();
		const auto    got = std::from_chars(a_claimant.data() + kPrefix.size(), end, ref, 16);
		return got.ec == std::errc{} && got.ptr == end ? ref : 0;
	}

	struct Reconciled
	{
		std::vector<LedgerEntry>   stillOff;   // the session goes on for these
		std::vector<std::uint32_t> wornAgain;  // someone put them back on: out of the ledger (and out of the basket)
		std::vector<std::uint32_t> gone;       // no longer in the inventory: out of the ledger, nothing to put on
	};

	// a_worn: the armour forms the actor wears now. a_owned: the armour forms in its inventory (worn ones included).
	[[nodiscard]] inline Reconciled Reconcile(const std::vector<LedgerEntry>& a_entries, const std::set<std::uint32_t>& a_worn, const std::set<std::uint32_t>& a_owned)
	{
		Reconciled out;
		for (const auto& entry : a_entries) {
			if (a_worn.contains(entry.item)) {
				out.wornAgain.push_back(entry.item);
			} else if (!a_owned.contains(entry.item)) {
				out.gone.push_back(entry.item);
			} else {
				out.stillOff.push_back(entry);
			}
		}
		return out;
	}
}
