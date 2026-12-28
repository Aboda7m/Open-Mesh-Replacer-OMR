#pragma once

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

// The body an armour brings along inside its NIF (0.5.1, the menu's Body page): the player's choice per armour item, with
// or without a definition. An armour made for another body (CBBE 3BA on a BHUNP character) shows that body's shape, with the
// character's textures laid out for another one.
//
//   Data/SKSE/Plugins/OpenMeshReplacer/User/Bodies.json, written by the menu, hand-editable:
//   { "armors": [ { "form": { "pluginName": "Gladiator.esp", "formID": "D68" }, "name": "Gladiator Top",
//                   "body": "mine",                    // "armour" (not written), "mine" or "hidden"
//                   "hide": [ "3BA_Vagina" ] } ] }     // single meshes of its body that are never drawn
//
//   mine    its body shapes are not drawn; the wearer's own body (the race skin) is, under the visible armour
//   hidden  its body shapes are not drawn, and nothing takes their place while the armour is visible
//
// No game types. omr/Bodies reads and writes the file, omr/SkinRestore acts.
namespace OMR::BodyChoice
{
	enum class Mode
	{
		kArmour,
		kMine,
		kHidden
	};

	struct Choice
	{
		Mode                  mode = Mode::kArmour;
		std::set<std::string> hide;  // shape names

		[[nodiscard]] bool Any() const { return mode != Mode::kArmour || !hide.empty(); }
	};

	struct Entry
	{
		std::string   plugin;
		std::uint32_t formID = 0;  // without the load order
		std::string   name;        // for people
		Choice        choice;
	};

	[[nodiscard]] inline const char* ModeName(Mode a_mode) { return a_mode == Mode::kMine ? "mine" : a_mode == Mode::kHidden ? "hidden" : "armour"; }
	[[nodiscard]] inline Mode        ModeOf(const std::string& a_name) { return a_name == "mine" ? Mode::kMine : a_name == "hidden" ? Mode::kHidden : Mode::kArmour; }

	[[nodiscard]] inline std::string Lower(std::string a_text)
	{
		for (auto& c : a_text) {
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
		return a_text;
	}

	[[nodiscard]] inline std::string Key(const std::string& a_plugin, std::uint32_t a_formID) { return Lower(a_plugin) + "|" + std::to_string(a_formID); }

	using Map = std::map<std::string, Entry>;  // by Key

	[[nodiscard]] inline Map Parse(const nlohmann::json& a_root, std::vector<std::string>& a_problems)
	{
		Map        out;
		const auto list = a_root.is_object() ? a_root.find("armors") : a_root.end();
		if (!a_root.is_object() || list == a_root.end() || !list->is_array()) {
			a_problems.push_back("no \"armors\" list");
			return out;
		}
		std::size_t number = 0;
		for (const auto& item : *list) {
			++number;
			const auto form = item.is_object() ? item.find("form") : item.end();
			if (!item.is_object() || form == item.end() || !form->is_object() || !form->contains("pluginName") || !(*form)["pluginName"].is_string() ||
				!form->contains("formID") || !(*form)["formID"].is_string()) {
				a_problems.push_back("entry " + std::to_string(number) + " needs \"form\": { \"pluginName\", \"formID\" }; skipped");
				continue;
			}
			Entry entry;
			entry.plugin = (*form)["pluginName"].get<std::string>();
			entry.formID = static_cast<std::uint32_t>(std::strtoul((*form)["formID"].get<std::string>().c_str(), nullptr, 16));
			if (const auto it = item.find("name"); it != item.end() && it->is_string()) {
				entry.name = it->get<std::string>();
			}
			if (const auto it = item.find("body"); it != item.end() && it->is_string()) {
				entry.choice.mode = ModeOf(it->get<std::string>());
			}
			if (const auto it = item.find("hide"); it != item.end() && it->is_array()) {
				for (const auto& shape : *it) {
					if (shape.is_string()) {
						entry.choice.hide.insert(shape.get<std::string>());
					}
				}
			}
			if (entry.choice.Any()) {
				out[Key(entry.plugin, entry.formID)] = std::move(entry);
			}
		}
		return out;
	}

	[[nodiscard]] inline nlohmann::json Dump(const Map& a_map)
	{
		static const char* kHex = "0123456789ABCDEF";
		auto               list = nlohmann::json::array();
		for (const auto& [key, entry] : a_map) {
			if (!entry.choice.Any()) {
				continue;
			}
			std::string id;
			for (auto n = entry.formID; n || id.empty(); n >>= 4) {
				id.insert(id.begin(), kHex[n & 0xF]);
			}
			auto item    = nlohmann::json::object();
			item["form"] = { { "pluginName", entry.plugin }, { "formID", id } };
			item["name"] = entry.name;
			if (entry.choice.mode != Mode::kArmour) {
				item["body"] = ModeName(entry.choice.mode);
			}
			if (!entry.choice.hide.empty()) {
				item["hide"] = entry.choice.hide;
			}
			list.push_back(std::move(item));
		}
		return { { "comment", "Written by the Open Mesh Replacer menu (Body page): the built-in bodies of armours." }, { "armors", std::move(list) } };
	}

	// With the whole piece hidden by OMR the body is what is seen: "hidden" then shows the wearer's own, never a hole.
	[[nodiscard]] constexpr Mode Now(Mode a_mode, bool a_pieceHidden) noexcept { return a_pieceHidden && a_mode == Mode::kHidden ? Mode::kMine : a_mode; }

	// biped slots (bit 0 = slot 30) that each stand for one part of the race skin: body 32, hands 33, feet 37
	inline constexpr std::uint32_t kMainSlots = (1u << 2) | (1u << 3) | (1u << 7);

	// Which of the wearer's own parts replace the built-in ones: those the skin shapes lie on, else (no usable partitions)
	// those the item fills.
	[[nodiscard]] constexpr std::uint32_t OwnParts(std::uint32_t a_skinSlots, std::uint32_t a_itemSlots) noexcept
	{
		return (a_skinSlots & kMainSlots) ? (a_skinSlots & kMainSlots) : (a_itemSlots & kMainSlots);
	}

	// What a body shape's name says about whose body it is ("" = nothing). For the menu only; nothing is decided by it.
	[[nodiscard]] inline std::string Family(const std::string& a_shape)
	{
		const auto name = Lower(a_shape);
		if (name.starts_with("3ba") || name.starts_with("3bbb")) {
			return "CBBE 3BA";
		}
		if (name.find("cbbe") != std::string::npos) {
			return "CBBE";
		}
		if (name.starts_with("baseshape")) {
			return "UNP / BHUNP";
		}
		if (name.find("himbo") != std::string::npos) {
			return "HIMBO";
		}
		return "";
	}
}
