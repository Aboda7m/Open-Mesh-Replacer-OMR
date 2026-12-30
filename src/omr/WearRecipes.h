#pragma once

// 0.5.7: Equipment Durability System NG only wears out what can be tempered: an armour, or the one it is an enchanted copy of, that a recipe at the armour
// workbench creates. Much modded armour has no such recipe. While that mod is installed OMR adds the missing ones when the game starts: in memory only, no plugin
// is written and nothing goes into the save. They are real recipes: the armour can be improved, and so repaired, at the workbench.
namespace OMR::WearRecipes
{
	// kDataLoaded, once. The durability mod reads the recipes a moment later, on purpose, for plugins that add some.
	// a_what: 1 armour, 2 clothes as well (0: none).
	void Add(int a_what);
	// Can it be tempered (and so wears out)? a_added: by a recipe of ours.
	[[nodiscard]] bool Tempers(const RE::TESObjectARMO* a_armor, bool* a_added = nullptr);
}
