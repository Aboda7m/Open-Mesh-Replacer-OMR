#pragma once

#include "omr/Claims.h"

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

// 0.4.5: the actors the user manages by hand (the menu's Actors page: "Manage"), with what the user chose for each.
// No game types in here, so it can be tested outside the game.
//
// Data/SKSE/Plugins/OpenMeshReplacer/User/Actors.json, written by the menu, hand-editable:
//
//   { "managed": [ {
//       "ref":  { "pluginName": "Skyrim.esm", "formID": "1A69A" },   // the reference (not the base)
//       "name": "Ysolda",                                             // for people; not used to find the actor
//       "parts":      { "head": false },                              // whole worn pieces by part: false hidden, true shown
//       "layers":     { "Stormcloak.json": { "chainmail": false } },  // a layer of an armour definition, for this actor
//       "components": { "Stormcloak.json": { "belt": true } },        // one component
//       "rules":      [ { "id": "...", "when": [ ... ], "do": [ ... ] } ]   // as in Actors/*.json, for this actor only
//   } ] }
//
// A choice that is not written leaves the piece to everything else (rule files, the armour's own definition). A
// choice is the user's word for that actor: it wins over rules, baskets and definitions (tier "forced"). A component
// choice wins over a layer choice. "rules" are evaluated on that actor and win over every rule file.
//
// An actor made by the game at run time (form id FFxxxxxx: most soldiers, bandits, guards of a levelled list) has no
// id that survives the session: it can be managed until the game closes and is not written to the file.
namespace OMR::Managed
{
	using Key = std::pair<std::string, std::string>;  // (definition file, layer or component id)

	struct Entry
	{
		nlohmann::json            ref;                // { "pluginName", "formID" }; null while temporary
		std::uint32_t             id = 0;             // the reference's form id in this session (the game side fills it)
		std::string               name;
		bool                      temporary = false;  // not written to the file
		std::map<std::string, bool> parts;            // part -> shown
		std::map<Key, bool>       layers;             // -> shown
		std::map<Key, bool>       components;         // -> shown
		nlohmann::json            rules = nlohmann::json::array();  // as written; parsed by the game side

		[[nodiscard]] bool HasChoices() const { return !parts.empty() || !layers.empty() || !components.empty(); }
	};

	[[nodiscard]] inline bool IsPart(const std::string& a_part)
	{
		return a_part == "head" || a_part == "hands" || a_part == "feet" || a_part == "top" || a_part == "bottom";
	}

	namespace detail
	{
		inline void ReadKeyed(const nlohmann::json& a_object, const char* a_key, std::map<Key, bool>& a_out, const std::string& a_who, std::vector<std::string>& a_problems)
		{
			const auto it = a_object.find(a_key);
			if (it == a_object.end()) {
				return;
			}
			if (!it->is_object()) {
				a_problems.push_back(a_who + ": \"" + a_key + "\" is { \"<definition file>\": { \"<id>\": true / false } }; not read");
				return;
			}
			for (const auto& [file, ids] : it->items()) {
				if (!ids.is_object()) {
					a_problems.push_back(a_who + ": \"" + a_key + "\": \"" + file + "\" is { \"<id>\": true / false }; not read");
					continue;
				}
				for (const auto& [id, shown] : ids.items()) {
					if (shown.is_boolean()) {
						a_out[{ file, id }] = shown.get<bool>();
					}
				}
			}
		}

		inline nlohmann::json WriteKeyed(const std::map<Key, bool>& a_map)
		{
			auto out = nlohmann::json::object();
			for (const auto& [key, shown] : a_map) {
				out[key.first][key.second] = shown;
			}
			return out;
		}
	}

	// The file's entries. An entry without a readable "ref" is skipped and reported.
	[[nodiscard]] inline std::vector<Entry> Parse(const nlohmann::json& a_root, std::vector<std::string>& a_problems)
	{
		std::vector<Entry> out;
		if (!a_root.is_object()) {
			a_problems.push_back("User/Actors.json: not a JSON object; nobody is managed by hand");
			return out;
		}
		const auto list = a_root.find("managed");
		if (list == a_root.end() || !list->is_array()) {
			return out;
		}
		std::size_t number = 0;
		for (const auto& item : *list) {
			++number;
			Entry entry;
			if (item.is_object()) {
				entry.name = item.value("name", std::string());
			}
			const auto who = "User/Actors.json: entry " + std::to_string(number) + (entry.name.empty() ? std::string() : " (" + entry.name + ")");
			if (!item.is_object() || !item.contains("ref") || !item["ref"].is_object() || !item["ref"].contains("pluginName") || !item["ref"]["pluginName"].is_string() ||
				!item["ref"].contains("formID") || !item["ref"]["formID"].is_string()) {
				a_problems.push_back(who + ": needs \"ref\": { \"pluginName\", \"formID\" }; skipped");
				continue;
			}
			entry.ref = { { "pluginName", item["ref"]["pluginName"] }, { "formID", item["ref"]["formID"] } };
			if (const auto parts = item.find("parts"); parts != item.end() && parts->is_object()) {
				for (const auto& [part, shown] : parts->items()) {
					const auto lower = Claims::Lower(part);
					if (IsPart(lower) && shown.is_boolean()) {
						entry.parts[lower] = shown.get<bool>();
					} else {
						a_problems.push_back(who + ": \"parts\": \"" + part + "\" is not head / hands / feet / top / bottom with true or false; not read");
					}
				}
			}
			detail::ReadKeyed(item, "layers", entry.layers, who, a_problems);
			detail::ReadKeyed(item, "components", entry.components, who, a_problems);
			if (const auto rules = item.find("rules"); rules != item.end()) {
				if (rules->is_array()) {
					entry.rules = *rules;
				} else {
					a_problems.push_back(who + ": \"rules\" is a list; not read");
				}
			}
			out.push_back(std::move(entry));
		}
		return out;
	}

	// The file for these entries (temporary ones are left out).
	[[nodiscard]] inline nlohmann::json Dump(const std::vector<Entry>& a_entries)
	{
		auto list = nlohmann::json::array();
		for (const auto& entry : a_entries) {
			if (entry.temporary || !entry.ref.is_object()) {
				continue;
			}
			auto item    = nlohmann::json::object();
			item["ref"]  = entry.ref;
			item["name"] = entry.name;
			if (!entry.parts.empty()) {
				item["parts"] = entry.parts;
			}
			if (!entry.layers.empty()) {
				item["layers"] = detail::WriteKeyed(entry.layers);
			}
			if (!entry.components.empty()) {
				item["components"] = detail::WriteKeyed(entry.components);
			}
			if (entry.rules.is_array() && !entry.rules.empty()) {
				item["rules"] = entry.rules;
			}
			list.push_back(std::move(item));
		}
		return { { "omrVersion", 1 }, { "managed", std::move(list) } };
	}

	// One choice from the menu. a_kind: "part" (a_key: the part), "layer" or "component" (a_file: the definition's file,
	// a_key: its id). a_value: 1 shown, 0 hidden, -1 no choice. False: nothing changed, or it could not be read.
	inline bool SetChoice(Entry& a_entry, const std::string& a_kind, const std::string& a_file, const std::string& a_key, int a_value)
	{
		const auto set = [&](auto& a_map, const auto& a_at) {
			const auto it = a_map.find(a_at);
			if (a_value < 0) {
				if (it == a_map.end()) {
					return false;
				}
				a_map.erase(it);
				return true;
			}
			const bool shown = a_value != 0;
			if (it != a_map.end() && it->second == shown) {
				return false;
			}
			a_map[a_at] = shown;
			return true;
		};
		if (a_kind == "part") {
			const auto part = Claims::Lower(a_key);
			return IsPart(part) && set(a_entry.parts, part);
		}
		if (a_file.empty() || a_key.empty()) {
			return false;
		}
		if (a_kind == "layer") {
			return set(a_entry.layers, Key{ a_file, a_key });
		}
		if (a_kind == "component") {
			return set(a_entry.components, Key{ a_file, a_key });
		}
		return false;
	}

	// The entry's choices as claims of the top tier. The caller names the claimant.
	[[nodiscard]] inline std::vector<Claims::Claim> ChoiceClaims(const Entry& a_entry)
	{
		std::vector<Claims::Claim> claims;
		std::size_t                order = 0;
		const auto                 make  = [&](bool a_shown, int a_priority) {
			Claims::Claim claim;
			claim.tier     = Claims::Tier::kForced;
			claim.priority = a_priority;
			claim.order    = order++;
			claim.hide     = !a_shown;
			return claim;
		};
		for (const auto& [part, shown] : a_entry.parts) {
			auto claim       = make(shown, 0);
			claim.what.parts = { part };
			claims.push_back(std::move(claim));
		}
		for (const auto& [key, shown] : a_entry.layers) {
			auto claim            = make(shown, 0);
			claim.what.definition = key.first;
			claim.what.layer      = key.second;
			claims.push_back(std::move(claim));
		}
		for (const auto& [key, shown] : a_entry.components) {
			auto claim            = make(shown, 1);  // the single component, over its layer
			claim.what.definition = key.first;
			claim.what.component  = key.second;
			claims.push_back(std::move(claim));
		}
		return claims;
	}
}
