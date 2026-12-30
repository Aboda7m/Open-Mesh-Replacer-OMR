#pragma once

#include "omr/wear/Filter.h"

#include <string_view>

// 0.5.7: what an armour's author says of its wear, in Data/SKSE/Plugins/OpenMeshReplacer/Wear/*.json (the guide, "Wear"). No armour definition is needed.
//
//   { "armors": [ { "pluginName": "MyArmor.esp", "formID": "800" } ],
//     "wear":   [ { "shapes": [ "skirt*" ], "material": "cloth", "colour": "#6B5A48", "strength": 0.6, "tearColour": "#C8B070", "tears": true } ] }
//
// Every key of an entry may be left out. The first entry that fits a shape counts, files in the order of their names. An enchanted copy counts as its template.
namespace OMR::WearRules
{
	void Load();                       // with the armour definitions
	[[nodiscard]] int Version();       // another number after each Load
	[[nodiscard]] Wear::Guide Of(const RE::TESObjectARMO* a_armor, std::string_view a_shape);
}
