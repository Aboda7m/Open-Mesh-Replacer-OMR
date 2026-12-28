#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

// Helmets, hoods and circlets left to other mods (0.5.0): what counts as headgear, and who decides.
//
//   OpenMeshReplacer.ini  [Definitions] bManageHeadgear = 0   for every armour, on everyone
//   a definition          "manageHeadgear": false             the author's choice for that file
//   its user file         "manageHeadgear": true / false      the player's (menu: "Helmets and hoods"), over the author's
//
// Left alone means: not hidden, not faded, no portal, no undress step, no texture set or physics file, and the hair is the
// game's. No game types in here.
namespace OMR::Headgear
{
	// biped slots (bit 0 = slot 30): 30 head, 31 hair, 41 long hair, 42 circlet
	inline constexpr std::uint32_t kSlots    = (1u << 0) | (1u << 1) | (1u << 11) | (1u << 12);
	inline constexpr std::uint32_t kBodySlot = 1u << 2;  // 32

	// INI first: off there is off for all. Then the player's choice for the file (-1: none), then the author's.
	[[nodiscard]] constexpr bool Managed(bool a_ini, bool a_author, int a_user) noexcept
	{
		return a_ini && (a_user >= 0 ? a_user == 1 : a_author);
	}

	// A worn item that is headgear. An outfit with a hood in one item (it also holds the body slot) is not: only its hood is.
	[[nodiscard]] constexpr bool IsItem(std::uint32_t a_slots) noexcept
	{
		return (a_slots & kSlots) != 0 && (a_slots & kBodySlot) == 0;
	}

	// A partition as meshes write it: 30, 31, 41, 42, also 130, 131, 141, 142 and 230
	[[nodiscard]] constexpr bool IsHeadPartition(int a_partition) noexcept
	{
		const int slot = a_partition % 100;
		return slot == 30 || slot == 31 || slot == 41 || slot == 42;
	}

	// A component inside an outfit that is its hood: the author says so ("coversHair": true, "undress": "head"), or a shape
	// of it lies on head partitions only.
	[[nodiscard]] inline bool IsPart(int a_coversHair, std::string_view a_undressPart, const std::vector<int>& a_partitions)
	{
		if (a_coversHair == 1 || a_undressPart == "head") {
			return true;
		}
		for (const int partition : a_partitions) {
			if (!IsHeadPartition(partition)) {
				return false;
			}
		}
		return !a_partitions.empty();
	}
}
