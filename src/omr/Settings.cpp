#include "omr/Settings.h"
#include "omr/wear/Filter.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace OMR
{
	namespace
	{
		constexpr auto kPath = "Data/SKSE/Plugins/OpenMeshReplacer.ini";

		constexpr auto kDefaultIni =
			"; Open Mesh Replacer\n"
			"; Hides every worn armor piece of the player (the armor stays equipped: armor rating, enchantments and perks\n"
			"; still apply). Body skin shapes inside the armor are kept, so the body shows under it.\n"
			"\n"
			"[Test]\n"
			"; 1 = hide the armor while the weapon is sheathed\n"
			"bHideWhenSheathed = 1\n"
			"; 1 = hide the armor while sneaking, even with the weapon drawn\n"
			"bHideWhenSneaking = 1\n"
			"; 1 = fade the armor's material alpha before / after hiding; 0 = hide and show at once\n"
			"bFade = 1\n"
			"; 1 = also the first-person armor\n"
			"bFirstPerson = 1\n"
			"fFadeOutSeconds = 1.0\n"
			"fFadeInSeconds = 0.5\n"
			"; seconds sneak must be held before it counts\n"
			"fSneakDelay = 0.15\n"
			"; 1 = while hidden, show the race skin body (same as naked, no seams) instead of the body shape inside the armor\n"
			"bReplaceArmorSkin = 1\n"
			"\n"
			"[Definitions]\n"
			"; 1 = old 0.1 test: hide EVERY worn armor while sheathed / sneaking. 0 = only armor with a JSON definition in\n"
			"; Data/SKSE/Plugins/OpenMeshReplacer/*.json, per layer / component\n"
			"bTestHideAll = 0\n"
			"; 1 = write Data/SKSE/Plugins/OpenMeshReplacer/Generated/<plugin>_<id>.json for worn armor without a definition\n"
			"bWriteTemplates = 1\n"
			"; seconds a component's new state must hold before it fades (no flashing on quick changes)\n"
			"fSwitchDelay = 0.15\n"
			"; 1 = also while a menu pauses the game (inventory, favourites): hidden components of armor you put on are hidden\n"
			"; before you see them, and underlayers are put on or taken off behind the menu. 0 = only when the game runs again\n"
			"bWhilePaused = 1\n"
			"; 0 = OMR leaves every helmet, hood and circlet alone (yours and NPCs'), and the hair with them: for another mod that\n"
			"; manages helmets. One armour only: the menu's \"Helmets and hoods\" switch, or \"manageHeadgear\": false in its JSON\n"
			"bManageHeadgear = 1\n"
			"; 1 = play the definitions' \"transitions\" (conjuration portal art object + delayed fade / dissolve of the armor)\n"
			"bTransitions = 1\n"
			"; size of that portal: 1 = as the game made it (for a whole summoned creature), 0.6 = a bit over half. 0.1 to 3\n"
			"fEffectScale = 0.6\n"
			"; 1 = components' \"textureSets\" change their shapes' textures at runtime (and the menu's texture choices)\n"
			"bTextureSets = 1\n"
			"; 1 = \"bundle\" blocks merge several armors into one worn item (form edits at game start; restart after changes)\n"
			"bBundles = 1\n"
			"; 1 = definitions' \"undress\" blocks take pieces off one part after another (head, hands, feet, top, bottom)\n"
			"bUndress = 1\n"
			"; 1 = each undress step also sends its animation event (the optional OMR animations, need a Pandora run);\n"
			"; without them, or with 0, the steps fade only\n"
			"bUndressAnimations = 1\n"
			"; which motions (0.5.6). 0 = automatic: the premade animations when Pandora has them, else procedural ones; 1 = premade\n"
			"; only; 2 = procedural: the same motions worked out in the game, no Pandora needed (Skyrim 1.6.1170, 1.7.99 and later)\n"
			"iUndressMotion = 0\n"
			"; 1 = when a step's animation played, the piece is held in the hand and dropped on the floor (visual only):\n"
			"; its \"groundModel\", else the item's ground model when the step takes the whole item, else a frozen copy\n"
			"bUndressDrops = 1\n"
			"; 1 = pieces with no ground model get a frozen, folded copy of the worn mesh (0 = no drop for them)\n"
			"bUndressFrozenCopies = 1\n"
			"; 1 = your basket also takes worn items that have no OMR definition: each as a whole item, by its body slots (what\n"
			"; is on the head first, then the hands, then the feet, the body, the legs). 0 = only armour with a definition comes\n"
			"; off, as up to 0.5.1. NPCs undress such items either way. The [Keep] files say what always stays on\n"
			"bUndressUndefined = 1\n"
			"; 1 = (0.4.0, Skyrim 1.6) activating an exit door while pieces you took off still lie in their pile asks\n"
			"; first: get dressed (walk back to the pile and stand still), leave anyway, or stay.\n"
			"; 0 (default) = doors open as usual and are not hooked at all\n"
			"bDoorWarning = 0\n"
			"\n"
			"[Hotkeys]\n"
			"; 0 (default) = fully automatic: the JSON rules alone decide, the layer keys below do nothing.\n"
			"; 1 = iLayerKey<N> / iResetKey work (manual testing).\n"
			"bLayerHotkeys = 0\n"
			"; DX scan codes, 0 = off. iLayerKey<N> toggles the layer with \"order\": N on every worn OMR armor\n"
			"; (overrides its rules until iResetKey). Defaults: Num7 Num8 Num9, reset Num4\n"
			"iLayerKey1 = 71\n"
			"iLayerKey2 = 72\n"
			"iLayerKey3 = 73\n"
			"iResetKey = 75\n"
			"; PrismaUI menu (only if PrismaUI is installed). Default Num5\n"
			"iMenuKey = 76\n"
			"\n"
			"[Physics]\n"
			"; 1 = components with \"physics\" switch the SMP physics file of their mesh (needs Faster HDT-SMP with DynamicHDT)\n"
			"bEnabled = 1\n"
			"\n"
			"[BasketSpike]\n"
			"; TEST ONLY (0.4.1): 1 = the Flower Basket test. Sneak and activate a dropped Flower Basket to anchor it where it\n"
			"; stands (Skyrim 1.6: a small box asks; 1.7: at once). Activate the anchored basket to undress into it, again to get\n"
		"; dressed (visual only, until you leave the cell). See docs/user-guide.md. 0 (default) = nothing is hooked, baskets are vanilla\n"
			"bBasketSpike = 0\n"
			"; scale of an anchored basket (1.0 = vanilla size; 0.5 to 3.0)\n"
			"fBasketScale = 1.5\n"
			"; (0.5.6) both hands carry each piece to the basket and lay it down; you (or an NPC) step up to it first if need be. Works with\n"
			"; and without the Pandora animations. Skyrim 1.6.1170 and 1.7.99 or later, third person. 0 = pieces fly into the basket, as before\n"
			"; (switching it on needs a restart)\n"
			"bBasketCarry = 1\n"
			"; (0.5.3) a basket can undress you for real (menu, Baskets: \"How they undress\"; or \"undressMode\" in a JSON): what came off\n"
			"; completely is also unequipped, so other mods see you undressed. It stays in your inventory and off, also after leaving\n"
			"; the cell or loading, until you get dressed from that basket. 0 = for you every basket is visual only\n"
			"bRealUndress = 1\n"
			"; (0.5.4) the same for NPCs, only where you set a basket to it (or a script asks for it). WARNING: this changes what NPCs\n"
			"; wear. Mods that manage outfits or followers, and the game's own AI, may dress them again or get confused. Try it on a\n"
			"; save you can go back to. Nothing ever leaves an NPC's inventory. 0 = for NPCs every basket is visual only\n"
			"bRealUndressNpcs = 1\n"
			"; (0.5.5) pieces you chose to keep on (\"Stays on\", \"keep\", the keep list) no longer hold their item: it is unequipped, and OMR\n"
			"; shows those pieces without it, moving with the body. 0 = an item with a kept piece stays equipped\n"
			"bRealKeepPieces = 1\n"
			"; 1 = what lies in such a basket cannot be worn from the inventory (a message says where it is); 0 = wearing it takes it\n"
			"; out of the basket\n"
			"bRealBlockWear = 1\n"
			"\n"
			"[Underlayer]\n"
			"; TEST (first milestone: attach and inspect, nothing is fitted). 1 = the underlayers in\n"
			"; Data/SKSE/Plugins/OpenMeshReplacer/Underlayers/*.json are attached to the player, and (0.4.5) the \"underlayers\" of\n"
			"; an armour definition to everyone who wears that armour. 0 = neither is read\n"
			"bUnderlayers = 1\n"
			"; DX scan code of the key that writes an overlap report to SKSE/OpenMeshReplacerOverlap.log (77 = Num6); 0 = no key\n"
			"iOverlapReportKey = 77\n"
			"; 1 = also write a report about half a second after the worn equipment changed\n"
			"bOverlapReportOnChange = 0\n"
			"\n"
			"[Actors]\n"
			"; 0.4.5 NPC support. 1 (default) = an armour definition acts on everyone who wears the armour, not only on you\n"
			"; (unless the definition says \"appliesTo\": \"player\"); the rule files in Data/SKSE/Plugins/OpenMeshReplacer/Actors/*.json,\n"
			"; the actors you manage by hand in the menu, and the anchored basket act on NPCs as well. On NPCs everything is visual\n"
			"; (with bActorAnimations their portals and undress animations, never fades). Children are never touched. 0 = only you, as before 0.4.5. Restart after a change\n"
			"bActors = 1\n"
			"; 0 (default) = every NPC near you that something applies to. A number = only the nearest so many (an NPC you manage\n"
			"; by hand, or one undressed by a basket, always counts)\n"
			"iActorLimit = 0\n"
			"; 1 = NPCs play the portal of an armour's \"transitions\" and the undress / dress animations (baskets, \"undress\") as you\n"
			"; do; no fades: a piece switches inside the portal. 0 = they switch at once, as in 0.4.5\n"
			"bActorAnimations = 1\n"
			"; 1 = extra [Actors][spike ...] log lines (materials shared between NPCs, base forms, equip events, cost per frame)\n"
			"bActorSpikes = 0\n"
			"; rule categories that are switched off, comma separated (a rule file's \"category\", e.g. follower,appearance)\n"
			"sActorCategoriesOff =\n"
			"\n"
			"[Keep]\n"
			"; The keep list: the files in Data/SKSE/Plugins/OpenMeshReplacer/Keep/*.json name worn items that undressing (a basket,\n"
			"; the script functions) never takes off: a wig, ears, a piercing, an effect item. For you and for NPCs, for armour with\n"
			"; and without a definition. 0 = no keep file is read\n"
			"bKeepFiles = 1\n"
			"; 1 = the \"keywords\" lists of those files are asked (SexLabNoStrip and others; tag items with Keyword Item Distributor).\n"
			"; 0 = keywords are ignored, the other lists still count\n"
			"bKeepKeywords = 1\n"
			"\n"
			"[Wear]\n"
			"; 0.5.7: your armour shows how worn it is. OMR wears nothing out itself, another mod does.\n"
			"; 0 = armour always looks new, whatever another mod says\n"
			"bWear = 1\n"
			"; 0 = full: rust, dents, scuffs, stains, tears. 1 = simple, for slower systems: only the colour changes, and none of the\n"
			"; settings about tears count\n"
			"iWearStyle = 0\n"
			"; simple: the colour armour moves towards: auto (what its author says, else by its material), or a colour code like 6B5A48\n"
			"sWearSimpleColour = auto\n"
			"; 1 = with Equipment Durability System NG installed: ask it, once a second, and show it. 0 = do not ask it\n"
			"bWearDurability = 1\n"
			"; that mod only wears out what can be improved at the armour workbench. Modded armour without such a recipe gets one when the\n"
			"; game starts (in memory only; it can then be improved and repaired there): 0 = no, 1 = armour, 2 = clothes as well\n"
			"iWearRecipes = 1\n"
			"; 1 = other mods may send OMR how worn an item is (scripts, mod events, OMR_API.h). 0 = what they send is not shown\n"
			"bWearMods = 1\n"
			"; 1 = tears in cloth and leather are real openings: the skin or the layer below shows. 0 = they are only drawn\n"
			"bWearHoles = 1\n"
			"; the colour of drawn tears and of all torn edges: auto (as the material asks for), or a colour code like C8B070\n"
			"sWearTearColour = auto\n"
			"; 1 = never where the chest or the hips would come to show (the last layer over them stays whole). 0 = there too\n"
			"bWearKeepCovered = 1\n"
			"; how large the worn textures may be: 512, 1024 or 2048 (2048: four times the video memory of 1024)\n"
			"iWearTextureSize = 1024\n";

		std::string Lower(std::string a_text)
		{
			std::ranges::transform(a_text, a_text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return a_text;
		}

		std::string Trim(const std::string& a_text)
		{
			const auto first = a_text.find_first_not_of(" \t\r\n");
			if (first == std::string::npos) {
				return {};
			}
			const auto last = a_text.find_last_not_of(" \t\r\n");
			return a_text.substr(first, last - first + 1);
		}
	}

	namespace
	{
		// Adds every key of kDefaultIni that the user's file lacks, with its default value and the comment lines above it,
		// at the end of its section (a missing section is added at the end). Existing lines and values are never changed.
		void Upgrade()
		{
			std::vector<std::string> lines;
			{
				std::ifstream in(kPath);
				for (std::string line; std::getline(in, line);) {
					if (!line.empty() && line.back() == '\r') {
						line.pop_back();
					}
					lines.push_back(line);
				}
			}
			// what the user's file has: section -> keys, section -> index after its last non-empty line
			std::map<std::string, std::set<std::string>> have;
			std::map<std::string, std::size_t>           sectionEnd;
			std::string                                  section;
			for (std::size_t i = 0; i < lines.size(); ++i) {
				const auto t = Trim(lines[i]);
				if (t.empty()) {
					continue;
				}
				if (t.front() == '[' && t.back() == ']') {
					section = Lower(t.substr(1, t.size() - 2));
					sectionEnd[section] = i + 1;
					continue;
				}
				sectionEnd[section] = i + 1;
				if (t[0] == ';' || t[0] == '#') {
					continue;
				}
				if (const auto eq = t.find('='); eq != std::string::npos) {
					have[section].insert(Lower(Trim(t.substr(0, eq))));
				}
			}

			// what is missing, per section, in the template's order (with the template's comments above each key)
			struct Missing
			{
				std::string              header;  // section as written in the template, e.g. "[Physics]"
				std::vector<std::string> text;
			};
			std::map<std::string, Missing> missing;
			std::vector<std::string>       missingOrder;
			std::vector<std::string>       comments;
			std::string                    header;
			std::istringstream             tpl(kDefaultIni);
			section.clear();
			std::size_t added = 0;
			for (std::string line; std::getline(tpl, line);) {
				const auto t = Trim(line);
				if (t.empty()) {
					comments.clear();
					continue;
				}
				if (t.front() == '[' && t.back() == ']') {
					section = Lower(t.substr(1, t.size() - 2));
					header  = t;
					comments.clear();
					continue;
				}
				if (t[0] == ';') {
					comments.push_back(line);
					continue;
				}
				const auto eq = t.find('=');
				if (eq == std::string::npos || have[section].contains(Lower(Trim(t.substr(0, eq))))) {
					comments.clear();
					continue;
				}
				auto& m = missing[section];
				if (m.header.empty()) {
					m.header = header;
					missingOrder.push_back(section);
				}
				m.text.insert(m.text.end(), comments.begin(), comments.end());
				m.text.push_back(line);
				comments.clear();
				++added;
			}
			if (!added) {
				return;
			}

			// insert from the bottom up so earlier indices stay valid; new sections go at the end
			std::vector<std::pair<std::size_t, std::vector<std::string>>> inserts;
			std::vector<std::string>                                      tail;
			for (const auto& name : missingOrder) {
				const auto& m = missing[name];
				if (const auto it = sectionEnd.find(name); it != sectionEnd.end()) {
					inserts.emplace_back(it->second, m.text);
				} else {
					tail.push_back("");
					tail.push_back(m.header);
					tail.insert(tail.end(), m.text.begin(), m.text.end());
				}
			}
			std::ranges::sort(inserts, [](const auto& a, const auto& b) { return a.first > b.first; });
			for (const auto& [at, text] : inserts) {
				lines.insert(lines.begin() + static_cast<std::ptrdiff_t>((std::min)(at, lines.size())), text.begin(), text.end());
			}
			lines.insert(lines.end(), tail.begin(), tail.end());

			std::ofstream out(kPath, std::ios::trunc);
			if (!out) {
				logger::warn("[Settings] {} lacks {} new setting(s) but could not be updated; their defaults are used.", kPath,
					added);
				return;
			}
			for (const auto& line : lines) {
				out << line << '\n';
			}
			logger::info("[Settings] {}: {} new setting(s) added with their defaults.", kPath, added);
		}
	}

	bool Settings::Write(const std::string& a_iniKey, const std::string& a_value)
	{
		std::vector<std::string> lines;
		{
			std::ifstream in(kPath);
			if (!in) {
				logger::warn("[Settings] {} could not be read; {} not written.", kPath, a_iniKey);
				return false;
			}
			for (std::string line; std::getline(in, line);) {
				if (!line.empty() && line.back() == '\r') {
					line.pop_back();
				}
				lines.push_back(std::move(line));
			}
		}
		const auto wanted = Lower(a_iniKey);
		bool       found  = false;
		for (auto& line : lines) {
			const auto trimmed = Trim(line);
			if (trimmed.empty() || trimmed[0] == ';' || trimmed[0] == '#' || trimmed[0] == '[') {
				continue;
			}
			const auto eq = trimmed.find('=');
			if (eq == std::string::npos || Lower(Trim(trimmed.substr(0, eq))) != wanted) {
				continue;
			}
			const auto  rest    = trimmed.substr(eq + 1);
			const auto  comment = rest.find(';');
			std::string updated = Trim(trimmed.substr(0, eq)) + " = " + a_value;
			if (comment != std::string::npos) {
				updated += " " + rest.substr(comment);
			}
			line  = std::move(updated);
			found = true;
			break;
		}
		if (!found) {
			lines.push_back(a_iniKey + " = " + a_value);
		}
		{
			std::ofstream out(kPath, std::ios::trunc);
			if (!out) {
				logger::warn("[Settings] {} could not be written; {} not changed.", kPath, a_iniKey);
				return false;
			}
			for (const auto& line : lines) {
				out << line << '\n';
			}
		}
		logger::info("[Settings] menu: {} = {} written to {}{}", a_iniKey, a_value, kPath, found ? "" : " (added at the end)");
		Load();
		return true;
	}

	Settings::OwnColour* Settings::ColourOf(const std::string& a_iniKey)
	{
		const auto key = Lower(a_iniKey);
		return key == "sweartearcolour" ? &wearTear : key == "swearsimplecolour" ? &wearTowards : nullptr;
	}

	bool Settings::OwnColour::Set(const std::string& a_text)
	{
		if (Lower(a_text) == "auto" || a_text.empty()) {
			own = false;
			return true;
		}
		float colour[3]{};
		if (!Wear::Colour(a_text, colour)) {
			return false;
		}
		std::ranges::copy(colour, rgb);
		own = true;
		return true;
	}

	std::string Settings::OwnColour::Text() const
	{
		const auto part = [this](int i) { return static_cast<int>(std::lround(rgb[i] * 255.0f)); };
		return own ? std::format("{:02X}{:02X}{:02X}", part(0), part(1), part(2)) : "auto";
	}

	Settings& Settings::Get()
	{
		static Settings settings;
		return settings;
	}

	void Settings::Load()
	{
		if (std::ifstream probe(kPath); probe) {
			probe.close();
			Upgrade();
		}
		std::ifstream in(kPath);
		if (!in) {
			std::ofstream out(kPath);
			if (out) {
				out << kDefaultIni;
				logger::info("[Settings] {} not found; written with defaults.", kPath);
			} else {
				logger::warn("[Settings] {} not found and could not be written; using defaults.", kPath);
			}
		} else {
			std::string line;
			while (std::getline(in, line)) {
				line = Trim(line);
				if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') {
					continue;
				}
				const auto eq = line.find('=');
				if (eq == std::string::npos) {
					continue;
				}
				const auto key   = Lower(Trim(line.substr(0, eq)));
				auto       value = Trim(line.substr(eq + 1));
				if (const auto comment = value.find(';'); comment != std::string::npos) {
					value = Trim(value.substr(0, comment));
				}
				const auto asBool  = [&]() { return value == "1" || Lower(value) == "true"; };
				const auto asFloat = [&](float a_fallback) {
					try {
						return std::stof(value);
					} catch (...) {
						return a_fallback;
					}
				};
				if (key == "bhidewhensheathed") {
					hideWhenSheathed = asBool();
				} else if (key == "bhidewhensneaking") {
					hideWhenSneaking = asBool();
				} else if (key == "bfade") {
					fade = asBool();
				} else if (key == "bfirstperson") {
					firstPerson = asBool();
				} else if (key == "ffadeoutseconds") {
					fadeOutSeconds = (std::max)(0.0f, asFloat(fadeOutSeconds));
				} else if (key == "ffadeinseconds") {
					fadeInSeconds = (std::max)(0.0f, asFloat(fadeInSeconds));
				} else if (key == "btesthideall") {
					testHideAll = asBool();
				} else if (key == "bwritetemplates") {
					writeTemplates = asBool();
				} else if (key == "bundress") {
					undress = asBool();
				} else if (key == "bundressanimations") {
					undressAnimations = asBool();
				} else if (key == "iundressmotion") {
					undressMotion = std::clamp(static_cast<int>(asFloat(0.0f)), 0, 2);
				} else if (key == "bundressdrops") {
					undressDrops = asBool();
				} else if (key == "bundressfrozencopies") {
					undressFrozenCopies = asBool();
				} else if (key == "bwear") {
					wear = asBool();
				} else if (key == "iwearstyle") {
					wearSimple = asFloat(0.0f) >= 1.0f;
				} else if (auto* colour = ColourOf(key)) {
					if (!colour->Set(value)) {
						logger::warn("[Settings] {} = {}: auto, or a colour code like C8B070.", key, value);
					}
				} else if (key == "bweardurability") {
					wearDurability = asBool();
				} else if (key == "iwearrecipes") {
					wearRecipes = std::clamp(static_cast<int>(asFloat(1.0f)), 0, 2);
				} else if (key == "bwearmods") {
					wearMods = asBool();
				} else if (key == "iweartexturesize") {
					const int size  = static_cast<int>(asFloat(1024.0f));
					wearTextureSize = size >= 2048 ? 2048 : size >= 1024 ? 1024 : 512;
				} else if (key == "bwearholes") {
					wearHoles = asBool();
				} else if (key == "bwearkeepcovered") {
					wearKeepCovered = asBool();
				} else if (key == "bdoorwarning") {
					doorWarning = asBool();
				} else if (key == "bbundles") {
					bundles = asBool();
				} else if (key == "btexturesets") {
					textureSets = asBool();
				} else if (key == "btransitions") {
					transitions = asBool();
				} else if (key == "bactors") {
					actors = asBool();
				} else if (key == "iactorlimit") {  // (iMaxActors of an earlier 0.4.5 build is no longer read)
					actorLimit = (std::clamp)(static_cast<int>(asFloat(0.0f)), 0, 512);
				} else if (key == "bactoranimations") {
					actorAnimations = asBool();
				} else if (key == "feffectscale") {
					effectScale = (std::clamp)(asFloat(effectScale), 0.1f, 3.0f);
				} else if (key == "bactorspikes") {
					actorSpikes = asBool();
				} else if (key == "sactorcategoriesoff") {
					actorCategoriesOff = value;
				} else if (key == "bmanageheadgear") {
					manageHeadgear = asBool();
				} else if (key == "bwhilepaused") {
					whilePaused = asBool();
				} else if (key == "bkeepfiles") {
					keepFiles = asBool();
				} else if (key == "bkeepkeywords") {
					keepKeywords = asBool();
				} else if (key == "bundressundefined") {
					undressUndefined = asBool();
				} else if (key == "fswitchdelay") {
					switchDelay = (std::max)(0.0f, asFloat(switchDelay));
				} else if (key.starts_with("ilayerkey") && key.size() == 10 && std::isdigit(static_cast<unsigned char>(key[9]))) {
					layerKeys[key[9] - '0'] = static_cast<std::uint32_t>(asFloat(0.0f));
				} else if (key == "imenukey") {
					menuKey = static_cast<std::uint32_t>(asFloat(0.0f));
				} else if (key == "benabled") {  // [Physics]
					physics = asBool();
				} else if (key == "blayerhotkeys") {
					layerHotkeys = asBool();
				} else if (key == "iresetkey") {
					resetKey = static_cast<std::uint32_t>(asFloat(0.0f));
				} else if (key == "breplacearmorskin") {
					replaceArmorSkin = asBool();
				} else if (key == "fsneakdelay") {
					sneakDelay = (std::max)(0.0f, asFloat(sneakDelay));
				} else if (key == "bbasketspike") {
					basketSpike = asBool();
				} else if (key == "bbasketcarry") {
					basketCarry = asBool();
				} else if (key == "brealundress") {
					realUndress = asBool();
				} else if (key == "brealundressnpcs") {
					realUndressNpcs = asBool();
				} else if (key == "brealkeeppieces") {
					realKeepPieces = asBool();
				} else if (key == "brealblockwear") {
					realBlockWear = asBool();
				} else if (key == "fbasketscale") {
					basketScale = (std::clamp)(asFloat(basketScale), 0.5f, 3.0f);
				} else if (key == "bunderlayers") {
					underlayers = asBool();
				} else if (key == "ioverlapreportkey") {
					overlapReportKey = static_cast<std::uint32_t>(asFloat(0.0f));
				} else if (key == "boverlapreportonchange") {
					overlapReportOnChange = asBool();
				}
			}
		}
		logger::info("[Settings] testHideAll={} writeTemplates={} switchDelay={:.2f}s transitions={} textureSets={} layer hotkeys {} (keys {} {} {} reset {})",
			testHideAll, writeTemplates, switchDelay, transitions, textureSets, layerHotkeys ? "on" : "off (automatic)", layerKeys[1], layerKeys[2],
			layerKeys[3], resetKey);
		logger::info("[Settings] hideWhenSheathed={} hideWhenSneaking={} fade={} firstPerson={} fadeOut={:.2f}s fadeIn={:.2f}s "
					 "sneakDelay={:.2f}s replaceArmorSkin={}",
			hideWhenSheathed, hideWhenSneaking, fade, firstPerson, fadeOutSeconds, fadeInSeconds, sneakDelay, replaceArmorSkin);
		if (!manageHeadgear) {
			logger::info("[Settings] bManageHeadgear = 0: helmets, hoods and circlets are left to other mods.");
		}
	}
}
