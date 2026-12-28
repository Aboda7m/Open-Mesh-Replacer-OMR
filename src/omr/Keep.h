#pragma once

// The keep list: worn items that undressing never takes off (a wig, ears, a piercing, an effect item). Read from
// Data/SKSE/Plugins/OpenMeshReplacer/Keep/*.json; every file counts, an item stays on when any of them names it.
// Format and reasons: README, "The keep list"; docs/examples/Keep.example.json.
//
// It counts when someone undresses into a basket or by the script functions, for an armour with a definition and for
// one without. It does not touch a definition's rules, and the player's own "Always show / hide" is asked first.
//
// This part has no game types and can be tested outside the game. The game side (the files,
// forms, keywords, the cache per armour) is omr/Keeper.cpp.
#include "omr/Claims.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace OMR::Keep
{
	enum class Scope : std::uint8_t
	{
		kAll    = 0,  // "appliesTo": "all" (also when missing)
		kPlayer = 1,
		kNpcs   = 2
	};

	// One Keep/*.json.
	struct List
	{
		std::string                file;
		std::string                name;
		Scope                      scope = Scope::kAll;
		std::vector<std::string>   keywords;    // editor ids, lower case
		std::vector<std::uint32_t> forms;       // armour form ids, resolved
		std::vector<std::string>   plugins;     // file names, lower case
		std::uint32_t              slots = 0;   // bit 0 = slot 30; one shared slot is enough
		std::vector<std::string>   parts;       // undress parts, lower case
		std::vector<std::string>   layers;      // layer ids of armour definitions, lower case
		std::vector<std::string>   components;  // component ids, lower case

		[[nodiscard]] bool For(bool a_player) const { return scope == Scope::kAll || (scope == Scope::kPlayer) == a_player; }
		// names whole items / single components (or whole items without a definition, by their part)
		[[nodiscard]] bool Items() const { return !keywords.empty() || !forms.empty() || !plugins.empty() || slots; }
		[[nodiscard]] bool Units() const { return !parts.empty() || !layers.empty() || !components.empty(); }
	};

	// A worn armour item as the lists see it.
	struct Facts
	{
		std::uint32_t            form  = 0;
		std::string              plugin;    // the file its record comes from, lower case
		std::uint32_t            slots = 0;  // bit 0 = slot 30
		std::vector<std::string> keywords;  // editor ids, lower case
	};

	// What the game side looks up while a file is read: a form reference as written -> the armour's form id (0: not in
	// this game), and a keyword written as a form -> its editor id ("": not in this game).
	struct Lookup
	{
		std::function<std::uint32_t(const nlohmann::json&)> armour;
		std::function<std::string(const nlohmann::json&)>   keyword;
	};

	namespace detail
	{
		[[nodiscard]] inline bool In(const std::vector<std::string>& a_list, const std::string& a_word)
		{
			if (a_word.empty()) {
				return false;
			}
			const auto word = Claims::Lower(a_word);
			return std::find(a_list.begin(), a_list.end(), word) != a_list.end();
		}

		inline void Words(const nlohmann::json& a_keep, const char* a_key, const std::string& a_file, std::vector<std::string>& a_out,
			std::vector<std::string>& a_problems)
		{
			const auto it = a_keep.find(a_key);
			if (it == a_keep.end()) {
				return;
			}
			if (!it->is_array()) {
				a_problems.push_back(a_file + ": \"" + a_key + "\" is a list; skipped");
				return;
			}
			for (const auto& word : *it) {
				if (word.is_string() && !word.get<std::string>().empty()) {
					a_out.push_back(Claims::Lower(word.get<std::string>()));
				} else {
					a_problems.push_back(a_file + ": an entry of \"" + a_key + "\" is not a text: " + word.dump() + "; skipped");
				}
			}
		}
	}

	// Reads one file. Entries the game does not have (a form, a keyword given as a form) are left out and named in
	// a_missing: that is normal for a list that names many mods, so it is not a problem. A keyword given by editor id
	// is kept as written: whether the game has it shows only when an item carries it.
	[[nodiscard]] inline List Parse(const nlohmann::json& a_root, const std::string& a_file, const Lookup& a_lookup,
		std::vector<std::string>& a_problems, std::vector<std::string>& a_missing)
	{
		List list;
		list.file = a_file;
		list.name = a_file.size() > 5 && Claims::Lower(a_file.substr(a_file.size() - 5)) == ".json" ? a_file.substr(0, a_file.size() - 5) : a_file;
		if (!a_root.is_object()) {
			a_problems.push_back(a_file + ": not a JSON object; nothing read");
			return list;
		}
		if (const auto it = a_root.find("name"); it != a_root.end() && it->is_string() && !it->get<std::string>().empty()) {
			list.name = it->get<std::string>();
		}
		if (const auto it = a_root.find("appliesTo"); it != a_root.end()) {
			const auto value = it->is_string() ? Claims::Lower(it->get<std::string>()) : std::string("?");
			if (value == "player") {
				list.scope = Scope::kPlayer;
			} else if (value == "npcs") {
				list.scope = Scope::kNpcs;
			} else if (value != "all") {
				a_problems.push_back(a_file + ": \"appliesTo\" is \"all\" (default), \"player\" or \"npcs\"; read as all");
			}
		}
		const auto keep = a_root.find("keep");
		if (keep == a_root.end()) {
			a_problems.push_back(a_file + ": no \"keep\" block; it names nothing");
			return list;
		}
		if (!keep->is_object()) {
			a_problems.push_back(a_file + ": \"keep\" is an object with lists; nothing read");
			return list;
		}
		if (const auto it = keep->find("keywords"); it != keep->end()) {
			if (!it->is_array()) {
				a_problems.push_back(a_file + ": \"keywords\" is a list; skipped");
			} else {
				for (const auto& entry : *it) {
					if (entry.is_string() && !entry.get<std::string>().empty()) {
						list.keywords.push_back(Claims::Lower(entry.get<std::string>()));
					} else if (entry.is_object()) {
						const auto id = a_lookup.keyword ? a_lookup.keyword(entry) : std::string();
						if (id.empty()) {
							a_missing.push_back("keyword " + entry.dump());
						} else {
							list.keywords.push_back(Claims::Lower(id));
						}
					} else {
						a_problems.push_back(a_file + ": an entry of \"keywords\" is neither an editor id nor a form: " + entry.dump() + "; skipped");
					}
				}
			}
		}
		if (const auto it = keep->find("forms"); it != keep->end()) {
			if (!it->is_array()) {
				a_problems.push_back(a_file + ": \"forms\" is a list; skipped");
			} else {
				for (const auto& entry : *it) {
					if (!entry.is_object() && !entry.is_string()) {
						a_problems.push_back(a_file + ": an entry of \"forms\" is not a form ({ \"pluginName\", \"formID\" }): " + entry.dump() + "; skipped");
						continue;
					}
					const auto id = a_lookup.armour ? a_lookup.armour(entry) : 0u;
					if (!id) {
						a_missing.push_back("armour " + entry.dump());
					} else if (std::find(list.forms.begin(), list.forms.end(), id) == list.forms.end()) {
						list.forms.push_back(id);
					}
				}
			}
		}
		detail::Words(*keep, "plugins", a_file, list.plugins, a_problems);
		detail::Words(*keep, "parts", a_file, list.parts, a_problems);
		detail::Words(*keep, "layers", a_file, list.layers, a_problems);
		detail::Words(*keep, "components", a_file, list.components, a_problems);
		if (const auto it = keep->find("slots"); it != keep->end()) {
			if (!it->is_array()) {
				a_problems.push_back(a_file + ": \"slots\" is a list of numbers from 30 to 61; skipped");
			} else {
				for (const auto& slot : *it) {
					if (slot.is_number_integer() && slot.get<int>() >= 30 && slot.get<int>() <= 61) {
						list.slots |= 1u << (slot.get<int>() - 30);
					} else {
						a_problems.push_back(a_file + ": a slot is a number from 30 to 61, not " + slot.dump() + "; skipped");
					}
				}
			}
		}
		for (const auto& [key, value] : keep->items()) {
			if (key != "keywords" && key != "forms" && key != "plugins" && key != "slots" && key != "parts" && key != "layers" && key != "components") {
				a_problems.push_back(a_file + ": \"keep\" has no list \"" + key + "\"; ignored");
			}
		}
		return list;
	}

	// Why this whole item stays on ("": it does not): the first entry that names it, with its file.
	// a_keywords false: the "keywords" lists are not asked ([Keep] bKeepKeywords = 0).
	[[nodiscard]] inline std::string Item(const std::vector<List>& a_lists, const Facts& a_facts, bool a_player, bool a_keywords = true)
	{
		for (const auto& list : a_lists) {
			if (!list.For(a_player)) {
				continue;
			}
			if (a_facts.form && std::find(list.forms.begin(), list.forms.end(), a_facts.form) != list.forms.end()) {
				return "its form (" + list.file + ")";
			}
			if (detail::In(list.plugins, a_facts.plugin)) {
				return "plugin " + a_facts.plugin + " (" + list.file + ")";
			}
			if (a_keywords) {
				for (const auto& keyword : a_facts.keywords) {
					if (detail::In(list.keywords, keyword)) {
						return "keyword " + keyword + " (" + list.file + ")";
					}
				}
			}
			if (const auto shared = list.slots & a_facts.slots) {
				for (int bit = 0; bit < 32; ++bit) {
					if (shared & (1u << bit)) {
						return "slot " + std::to_string(bit + 30) + " (" + list.file + ")";
					}
				}
			}
		}
		return {};
	}

	// Why this component of an armour definition stays on ("": it does not). For a whole item without a definition:
	// a_layer and a_component empty, a_part its part.
	[[nodiscard]] inline std::string Unit(const std::vector<List>& a_lists, const std::string& a_layer, const std::string& a_component,
		const std::string& a_part, bool a_player)
	{
		for (const auto& list : a_lists) {
			if (!list.For(a_player)) {
				continue;
			}
			if (detail::In(list.components, a_component)) {
				return "component " + a_component + " (" + list.file + ")";
			}
			if (detail::In(list.layers, a_layer)) {
				return "layer " + a_layer + " (" + list.file + ")";
			}
			if (detail::In(list.parts, a_part)) {
				return "part " + a_part + " (" + list.file + ")";
			}
		}
		return {};
	}

	// Some list names single components or parts for this side: "everything" can then no longer be one claim.
	[[nodiscard]] inline bool HasUnits(const std::vector<List>& a_lists, bool a_player)
	{
		return std::any_of(a_lists.begin(), a_lists.end(), [&](const List& a_list) { return a_list.For(a_player) && a_list.Units(); });
	}

	// The parts every list for this side keeps (a claim about whole worn pieces can name parts).
	[[nodiscard]] inline std::vector<std::string> Parts(const std::vector<List>& a_lists, bool a_player)
	{
		std::vector<std::string> out;
		for (const auto& list : a_lists) {
			if (!list.For(a_player)) {
				continue;
			}
			for (const auto& part : list.parts) {
				if (std::find(out.begin(), out.end(), part) == out.end()) {
					out.push_back(part);
				}
			}
		}
		return out;
	}

	// One line for the log: "3 keyword(s), 5 plugin(s), slots 50 51 61".
	[[nodiscard]] inline std::string Describe(const List& a_list)
	{
		std::string out;
		const auto  add = [&](std::size_t a_count, const char* a_what) {
			if (a_count) {
				out += (out.empty() ? "" : ", ") + std::to_string(a_count) + " " + a_what;
			}
		};
		add(a_list.keywords.size(), "keyword(s)");
		add(a_list.forms.size(), "armour form(s)");
		add(a_list.plugins.size(), "plugin(s)");
		if (a_list.slots) {
			out += (out.empty() ? "" : ", ") + std::string("slots");
			for (int bit = 0; bit < 32; ++bit) {
				if (a_list.slots & (1u << bit)) {
					out += " " + std::to_string(bit + 30);
				}
			}
		}
		add(a_list.parts.size(), "part(s)");
		add(a_list.layers.size(), "layer(s)");
		add(a_list.components.size(), "component(s)");
		return out.empty() ? "nothing" : out;
	}

}
