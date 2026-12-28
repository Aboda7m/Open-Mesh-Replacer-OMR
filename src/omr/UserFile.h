#pragma once

#include <nlohmann/json.hpp>

#include <cmath>
#include <set>
#include <string>
#include <utility>
#include <vector>

// The player's file for one definition, Data/SKSE/Plugins/OpenMeshReplacer/User/<file> (0.3.9).
//
// Until 0.3.8 the file was written from scratch on every menu edit, which dropped anything this build did not know:
// keys of a newer build, and the choices for layers / components / rules that are not in the definition right now (the
// author renamed one, or the definition did not load). Merge() changes only what the definition has now and leaves the
// rest of the file as it is.
//
// No game types in here, so it can be tested outside the game.
namespace OMR::UserFile
{
	struct Values
	{
		std::string comment;
		bool        managed = true;  // false: OMR leaves the armor alone ("managed": false); true: no key
		int         autoUndress = -1;  // 0.4.1 "autoUndress": -1 no key (the author decides), 0 false, 1 true
		int         manageHeadgear = -1;  // 0.5.0 "manageHeadgear": -1 no key (the author decides), 0 false, 1 true
		float       basketSize = 0.0f;    // 0.5.1 "basketSize": 0 no key (the author, the basket's file, or as it fits)
		// every id the definition has now, with the player's choice
		std::vector<std::pair<std::string, int>>            layers;           // -1 rules decide (no entry), 0 hide, 1 show
		std::vector<std::pair<std::string, int>>            components;       // the same
		std::vector<std::pair<std::string, bool>>           rules;            // enabled (false: listed in "disabledRules")
		std::vector<std::pair<std::string, std::string>>    textures;         // component -> set id, "" automatic (no entry)
		std::vector<std::pair<std::string, nlohmann::json>> userTextureSets;  // component -> array, empty: no entry
	};

	// a_existing: the file as it is on disk (anything but an object counts as empty). Returns what to write.
	inline nlohmann::json Merge(nlohmann::json a_existing, const Values& a_values)
	{
		if (!a_existing.is_object()) {
			a_existing = nlohmann::json::object();
		}
		auto& j = a_existing;
		j["comment"] = a_values.comment;
		const auto section = [&](const char* a_key) -> nlohmann::json& {
			auto& o = j[a_key];
			if (!o.is_object()) {
				o = nlohmann::json::object();
			}
			return o;
		};
		const auto forced = [&](const char* a_key, const std::vector<std::pair<std::string, int>>& a_list) {
			auto& o = section(a_key);
			for (const auto& [id, value] : a_list) {
				if (value >= 0) {
					o[id] = value == 1;
				} else {
					o.erase(id);
				}
			}
		};
		forced("layers", a_values.layers);
		forced("components", a_values.components);

		// rules: the entries of rules the definition does not have now stay; its own are written again
		std::set<std::string> known;
		for (const auto& [id, enabled] : a_values.rules) {
			known.insert(id);
		}
		auto disabled = nlohmann::json::array();
		if (const auto it = j.find("disabledRules"); it != j.end() && it->is_array()) {
			for (const auto& entry : *it) {
				if (!entry.is_string() || !known.contains(entry.get<std::string>())) {
					disabled.push_back(entry);
				}
			}
		}
		for (const auto& [id, enabled] : a_values.rules) {
			if (!enabled) {
				disabled.push_back(id);
			}
		}
		j["disabledRules"] = std::move(disabled);

		auto& textures = section("textures");
		for (const auto& [id, value] : a_values.textures) {
			if (!value.empty()) {
				textures[id] = value;
			} else {
				textures.erase(id);
			}
		}
		auto& sets = section("userTextureSets");
		for (const auto& [id, value] : a_values.userTextureSets) {
			if (value.is_array() && !value.empty()) {
				sets[id] = value;
			} else {
				sets.erase(id);
			}
		}

		if (a_values.autoUndress >= 0) {
			j["autoUndress"] = a_values.autoUndress == 1;
		} else {
			j.erase("autoUndress");
		}
		if (a_values.manageHeadgear >= 0) {
			j["manageHeadgear"] = a_values.manageHeadgear == 1;
		} else {
			j.erase("manageHeadgear");
		}
		if (a_values.basketSize > 0.0f) {
			j["basketSize"] = std::round(static_cast<double>(a_values.basketSize) * 100.0) / 100.0;  // 1.25, not 1.2500000476837158
		} else {
			j.erase("basketSize");
		}
		if (a_values.managed) {
			j.erase("managed");
		} else {
			j["managed"] = false;
		}
		return a_existing;
	}

	// "managed" of a user file's content; anything else than false means managed
	inline bool Managed(const nlohmann::json& a_file)
	{
		if (!a_file.is_object()) {
			return true;
		}
		const auto it = a_file.find("managed");
		return it == a_file.end() || !it->is_boolean() || it->get<bool>();
	}
}
