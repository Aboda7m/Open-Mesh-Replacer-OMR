#pragma once

#include <string>

// Test-build settings: Data/SKSE/Plugins/OpenMeshReplacer.ini (written with defaults when missing).
namespace OMR
{
	struct Settings
	{
		bool  hideWhenSheathed = true;   // weapon sheathed -> armor hidden
		bool  hideWhenSneaking = true;   // sneaking -> armor hidden, even with the weapon drawn
		bool  fade             = true;   // fade the material alpha before hiding; false = hide / show at once
		bool  firstPerson      = true;   // also the first-person armor (gauntlets in first person)
		float fadeOutSeconds   = 1.0f;
		float fadeInSeconds    = 0.5f;
		float sneakDelay       = 0.15f;  // sneak must hold this long before it counts
		bool  replaceArmorSkin = true;   // while hidden: race skin body instead of the armor's own body shape (no seams)

		// 0.2
		bool          testHideAll    = false;  // 1 = the 0.1 test (every worn armor, sheathed / sneaking); 0 = JSON definitions
		bool          writeTemplates = true;   // write Generated/<plugin>_<id>.json for worn armor without a definition
		float         switchDelay    = 0.15f;  // a component's new state must hold this long before it fades
		bool          transitions    = true;   // bTransitions: JSON "transitions" (portal art + delayed fade / dissolve)
		float         effectScale    = 0.6f;   // fEffectScale (0.5.0): size of the transitions' art objects (portal); 1 = as the game has it
		bool          textureSets    = true;   // bTextureSets: runtime texture set swaps ("textureSets", menu choices)
		bool          bundles        = true;   // bBundles: "bundle" blocks merge armors into one carrier (at data load)
		bool          undress        = true;   // bUndress: "undress" sequences
		bool          undressAnimations = true;  // bUndressAnimations: undress steps send their animation events
		bool          undressDrops      = true;  // bUndressDrops: animated steps leave the piece in the hand / on the floor
		bool          undressFrozenCopies = true;  // bUndressFrozenCopies: frozen folded copies when no ground model
		bool          doorWarning    = false;  // bDoorWarning (0.4.0, off by default): an exit door asks first while undressed pieces lie in a pile
		std::uint32_t layerKeys[10]  = { 0, 0x47, 0x48, 0x49, 0, 0, 0, 0, 0, 0 };  // [order] = DX scan code (Num7 Num8 Num9)
		std::uint32_t resetKey       = 0x4B;   // Num4: layer hotkey overrides off (back to the JSON rules)
		bool          physics        = true;   // [Physics] bEnabled: per-component SMP physics files
		bool          layerHotkeys   = false;  // bLayerHotkeys: the layer / reset keys work at all (off: fully automatic)
		std::uint32_t menuKey        = 0x4C;   // Num5: PrismaUI menu (only when PrismaUI is installed)

		// 0.4.1 the anchored basket (omr/BasketSpike.h)
		bool  basketSpike = false;  // [BasketSpike] bBasketSpike: off = nothing hooked, baskets are vanilla
		float basketScale = 1.5f;   // fBasketScale: scale of an anchored basket
		bool  realUndress   = true;  // bRealUndress (0.5.3): a basket set to "real" also unequips what you take off (omr/Real.h); off: always visual
		bool  realUndressNpcs = true;  // bRealUndressNpcs (0.5.4): the same for NPCs, where a basket or a script asks for it; off: always visual
		bool  realKeepPieces = true;   // bRealKeepPieces (0.5.5): an item is unequipped although pieces a "keep" names stay on: those are worn without it; off: it stays equipped
		bool  realBlockWear = true;  // bRealBlockWear (0.5.3): what lies in such a basket cannot be worn from the inventory; off: wearing it takes it out

		// underlayers, first milestone: attach and inspect (omr/Underlayer.h)
		bool          underlayers           = true;   // [Underlayer] bUnderlayers: off = Underlayers/*.json is not read, nothing attached
		std::uint32_t overlapReportKey      = 0x4D;   // iOverlapReportKey: Num6 writes an overlap report; 0 = no key
		bool          overlapReportOnChange = false;  // bOverlapReportOnChange: also a report after the worn equipment changed

		// 0.4.5 NPC support (omr/Actors.h)
		bool          actors             = true;   // [Actors] bActors: armour definitions, rule files and baskets act on other actors too
		int           actorLimit         = 0;      // iActorLimit: 0 = everyone something applies to; else the nearest so many
		                                           // (managed by hand and undressed actors always count)
		bool          actorAnimations    = true;   // bActorAnimations (0.5.0): portals and undress clips on them too; off: they switch at once
		bool          actorSpikes        = false;  // bActorSpikes: extra log lines that answer the open engine questions
		std::string   actorCategoriesOff;          // sActorCategoriesOff: rule categories switched off, comma separated

		// after 0.4.4
		bool          manageHeadgear        = true;   // [Definitions] bManageHeadgear: off = helmets, hoods, circlets are left to other mods (omr/Headgear.h)
		bool          whilePaused           = true;   // [Definitions] bWhilePaused: act on newly equipped armor while a menu pauses the game

		// after 0.5.1: the keep list (omr/Keep.h) and undressing armour that has no definition
		bool          keepFiles             = true;   // [Keep] bKeepFiles: Keep/*.json name what undressing never takes off
		bool          keepKeywords          = true;   // [Keep] bKeepKeywords: their "keywords" lists are asked (SexLabNoStrip...)
		bool          undressUndefined      = true;   // [Definitions] bUndressUndefined: your basket also takes worn items without a definition, as whole items

		static Settings& Get();
		void             Load();
		// 0.4.1 menu: writes "a_iniKey = a_value" into the INI (the key's own line, its comment kept; added at the end
		// when missing), then reads the INI again. False: the file could not be read or written.
		bool             Write(const std::string& a_iniKey, const std::string& a_value);
	};
}
