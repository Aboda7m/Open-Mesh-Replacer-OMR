#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>

// 0.5.7: which armour gets a tempering recipe from OMR, and what it costs. No game types in here, so it can be tested outside the game.
namespace OMR::WearRecipes::Recipe
{
	enum Weight { kLight, kHeavy, kClothing };
	struct Item
	{
		std::string   name, plugin, keywords;  // keywords: their editor ids
		std::uint32_t slots    = 0;            // bit 0 = slot 30
		Weight        weight   = kClothing;
		bool          playable = true;
	};

	// The durability mod only looks at head, hair, body, hands, feet and shield: rings, amulets, capes and the like would get a recipe for nothing.
	inline constexpr std::uint32_t kSlots = 1u << 0 | 1u << 1 | 1u << 2 | 1u << 3 | 1u << 7 | 1u << 9;

	inline std::string Lower(std::string_view a_text)
	{
		std::string out(a_text);
		std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return out;
	}

	// The game's own items are left as they are: what cannot be tempered there is so on purpose.
	inline bool Wants(const Item& a_item, bool a_clothes)
	{
		const auto plugin = Lower(a_item.plugin);
		for (const std::string_view own : { "skyrim.esm", "update.esm", "dawnguard.esm", "hearthfires.esm", "dragonborn.esm" }) {
			if (plugin == own) {
				return false;
			}
		}
		return a_item.playable && !a_item.name.empty() && !plugin.empty() && (a_item.slots & kSlots) != 0 && (a_clothes || a_item.weight != kClothing);
	}

	inline constexpr std::uint32_t kSteelIngot = 0x5ACE5, kLeather = 0xDB5D2, kLinen = 0x34CD6;
	struct Material
	{
		std::string_view word;
		std::uint32_t    form;
	};
	// By its material keyword, else by its name, else by its weight.
	inline Material MaterialOf(const Item& a_item)
	{
		static constexpr Material kAll[] = { { "daedric", 0x5AD9D }, { "ebony", 0x5AD9D }, { "dwarven", 0xDB8A2 }, { "orcish", 0x5AD99 }, { "elven", 0x5AD9F }, { "glass", 0x5ADA1 }, { "silver", 0x5ACE3 },
			{ "steel", kSteelIngot }, { "iron", 0x5ACE4 }, { "leather", kLeather }, { "hide", kLeather }, { "scaled", kLeather }, { "studded", kLeather } };
		const auto keywords = Lower(a_item.keywords), name = Lower(a_item.name);
		for (const auto& material : kAll) {
			if (keywords.contains(std::string("armormaterial") + std::string(material.word))) {
				return material;
			}
		}
		for (const auto& material : kAll) {
			if (name.contains(material.word) && a_item.weight != kClothing) {
				return material;
			}
		}
		return a_item.weight == kHeavy ? Material{ "steel", kSteelIngot } : a_item.weight == kLight ? Material{ "leather", kLeather } : Material{ "linen", kLinen };
	}
}
