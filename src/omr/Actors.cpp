#include "omr/Actors.h"

#include "omr/ArmorFade.h"
#include "omr/BasketSpike.h"
#include "omr/Bodies.h"
#include "omr/Baskets.h"
#include "omr/Claims.h"
#include "omr/Compat.h"
#include "omr/Conditions.h"
#include "omr/Carry.h"
#include "omr/Definitions.h"
#include "omr/Keeper.h"
#include "omr/Drop.h"
#include "omr/Effects.h"
#include "omr/Managed.h"
#include "omr/Real.h"
#include "omr/Menu.h"
#include "omr/Settings.h"
#include "omr/SkinRestore.h"
#include "omr/Target.h"
#include "omr/Timeline.h"
#include "omr/Underlayer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace OMR::Actors
{
	// ── targets (omr/Target.h) ──────────────────────────────────────────────────────────────────────────────────────
	const char* ScopeName(Scope a_scope)
	{
		switch (a_scope) {
		case Scope::kPlayer:
			return "player";
		case Scope::kFollowers:
			return "followers";
		case Scope::kAll:
			return "all";
		default:
			return "npcs";
		}
	}

	Target ParseTarget(const nlohmann::json& a_object, const std::string& a_where)
	{
		Target target;
		target.set    = true;
		target.source = nlohmann::json::array();
		if (!a_object.is_object()) {
			logger::warn("[Actors] {}: not an object {{ \"scope\", \"conditions\" }}; read as scope \"followers\".", a_where);
			target.scope = Scope::kFollowers;
			return target;
		}
		const auto scope = a_object.contains("scope") && a_object["scope"].is_string() ? Claims::Lower(a_object["scope"].get<std::string>()) : std::string();
		if (scope == "player") {
			target.scope = Scope::kPlayer;
		} else if (scope == "followers" || scope == "follower") {
			target.scope = Scope::kFollowers;
		} else if (scope == "npcs" || scope == "npc") {
			target.scope = Scope::kNpcs;
		} else if (scope == "all") {
			target.scope = Scope::kAll;
		} else {
			logger::warn("[Actors] {}: \"scope\" is \"player\", \"followers\", \"npcs\" or \"all\", not \"{}\"; read as \"followers\".", a_where, scope);
			target.scope = Scope::kFollowers;
		}
		if (const auto it = a_object.find("conditions"); it != a_object.end() && it->is_array()) {
			target.source     = *it;
			target.conditions = Conditions::Parse(*it, a_where);
		}
		return target;
	}

	bool InScope(Scope a_scope, RE::Actor* a_actor)
	{
		if (!a_actor) {
			return false;
		}
		switch (a_scope) {
		case Scope::kPlayer:
			return a_actor->IsPlayerRef();
		case Scope::kFollowers:
			return !a_actor->IsPlayerRef() && a_actor->IsPlayerTeammate();
		case Scope::kNpcs:
			return !a_actor->IsPlayerRef();
		default:
			return true;
		}
	}

	bool Matches(const Target& a_target, RE::Actor* a_actor)
	{
		if (!InScope(a_target.scope, a_actor)) {
			return false;
		}
		// (an empty list is true; a list with a condition that could not be read is never true)
		return a_target.conditions.items.empty() ? a_target.conditions.valid : a_target.conditions.Evaluate(a_actor);
	}

	namespace
	{
		using Clock = std::chrono::steady_clock;

		constexpr auto  kRuleFolder   = "Data/SKSE/Plugins/OpenMeshReplacer/Actors";
		constexpr auto  kBasketFolder = "Data/SKSE/Plugins/OpenMeshReplacer/Baskets";
		constexpr int   kScanFrames   = 30;     // frames between two looks at who is near
		constexpr float kEvalSeconds  = 0.2f;   // an actor's rules are evaluated this often (staggered)
		constexpr float kMatchSeconds = 5.0f;   // "does a target match this actor" is asked again this often
		constexpr float kPortalPause  = 0.5f;   // 0.5.0: no second portal of the same art on one actor within this
		constexpr float kPortalOpen   = 0.333f; // when the summon portal is open (its own "PlaceActor" moment)
		constexpr float kPortalReach  = 4000.0f;  // farther away a piece just switches
		constexpr float kDressGap     = 1.2f;   // a dress step without a clip
		constexpr float kStandStill   = 1.5f;   // a clip waits this long for the actor to stand still
		constexpr float kEquipWait    = 5.0f;   // "onEquip": the item's 3D has to be there by then
		constexpr float kNearFor      = 2.0f;   // "onEquip" only for who was here this long (not who dresses while loading in)
		constexpr int   kMenuFrames   = 15;     // frames between two copies of the state for the menu
		constexpr auto  kUserFolder   = "Data/SKSE/Plugins/OpenMeshReplacer/User";
		constexpr auto  kUserFile     = "Data/SKSE/Plugins/OpenMeshReplacer/User/Actors.json";  // the actors managed by hand (omr/Managed.h)
		constexpr std::size_t kNearbyMax   = 40;          // the menu's "who is near" list
		constexpr std::size_t kOwnRules    = static_cast<std::size_t>(-1);  // rule-state key of a managed actor's own rules
		constexpr int         kOwnPriority = 1000000;     // an actor's own rules, over every rule file

		constexpr std::uint32_t Tag(const char (&a_text)[5])
		{
			return (static_cast<std::uint32_t>(a_text[0]) << 24) | (static_cast<std::uint32_t>(a_text[1]) << 16) |
			       (static_cast<std::uint32_t>(a_text[2]) << 8) | static_cast<std::uint32_t>(a_text[3]);
		}
		constexpr std::uint32_t kBookRecord   = Tag("BSK2");
		constexpr std::uint32_t kLedgerRecord = Tag("LEDG");

		std::string Str(const char* a_text) { return a_text ? std::string(a_text) : std::string(); }
		std::string Hex(RE::FormID a_id) { return std::format("{:08X}", a_id); }

		// ── rule files (Actors/*.json) ──────────────────────────────────────────────────────────────────────────
		struct Action
		{
			bool         hide = true;
			Claims::What what;
			Claims::Mode mode = Claims::Mode::kVisual;
		};

		struct Rule
		{
			std::string               id;
			Conditions::ConditionList when;
			nlohmann::json            source;     // "when" as written (the menu)
			float                     delay     = 0.0f;  // seconds "when" must hold before the rule acts
			bool                      exclusive = false;
			std::vector<Action>       actions;
		};

		struct RuleFile
		{
			std::string       file;
			std::string       name;
			std::string       category = "appearance";
			int               priority = 0;
			bool              enabled  = true;
			Target            target;
			std::vector<Rule> rules;
			std::vector<std::string> problems;
		};

		struct LoadedConfig
		{
			Baskets::Config                                  config;
			std::vector<RE::FormID>                          bases;       // "match": { "base" }: empty = any basket
			std::shared_ptr<const Conditions::ConditionList> conditions;  // "match": { "conditions" }, on the activating actor
			bool                                             comments = false;  // the file has comments: writing it from the menu loses them
		};

		// The config that decides for a basket, or the armour's own "basket" profiles.
		struct Decided
		{
			Baskets::Config config;
			bool            armour = false;
		};

		// ── per-actor state ─────────────────────────────────────────────────────────────────────────────────────
		struct RuleState
		{
			float held   = 0.0f;   // seconds "when" has held
			bool  active = false;
		};

		struct Session
		{
			std::string                claimant;       // "basket:<ref>" or "api"
			std::vector<Claims::Claim> claims;
			RE::FormID                 basket = 0;
			Claims::Mode               mode   = Claims::Mode::kVisual;
			bool                       interruptCombat = true;
			bool                       announced       = false;  // OMR_Undressed was sent (after the first apply)
			// 0.5.1: by component, from what is worn (PickClaims); false: "claims" as they are
			bool                                      picks  = false;
			bool                                      armour = false;  // by the armour's own "basket" profiles
			Baskets::Selection                        what;            // else this
			std::map<std::string, Baskets::Selection> profiles;        // definition file -> the profile that applied when the session met it
			// 0.5.4: really unequipped (omr/Real.h). "mode" is what was asked for; Real::NpcHas what was done
			bool                 realByArmour = false;  // only the items of the armours whose own plan says so (realFiles)
			std::set<std::string> realFiles;
			bool                 realCheck    = true;   // look (again) for items to unequip, once the clips have ended
			std::set<std::string> keepUnits;            // 0.5.5: units a "keep" names: they may stay visible without their item
			std::set<RE::FormID> realRefused;           // it stays on, only hidden: said once
			std::set<RE::FormID> released;              // the NPC wears it again in spite of OMR: the session leaves it alone
		};

		struct Tracked
		{
			RE::ObjectRefHandle handle;
			RE::FormID          id = 0;
			std::string         name;
			float               distance = 0.0f;
			float               evalIn   = 0.0f;
			bool                dirty    = true;
			std::uint64_t       worn     = 0;        // which part clones are on it (changes when it puts on / takes off)
			std::map<std::pair<std::size_t, std::size_t>, RuleState> rules;  // (file, rule) -> state
			Claims::Book        book;
			std::unordered_map<RE::BSGeometry*, RE::NiPointer<RE::BSGeometry>> culled;  // shapes this executor culled
			std::string         shown;               // what is hidden now, as last logged
			std::vector<std::string> hidden;         // per hidden piece / component: "<name> (<claimant>)"
			std::set<std::string> realNoted;         // rules whose real mode was said to act visually
			bool                spiked = false;      // its bActorSpikes lines were written
			// 0.5.0 portals and undress clips
			Timeline::Track     track;
			std::map<std::string, Definitions::UndressStep> steps;   // of the armour it wears ("undress"); none: the defaults
			std::vector<int>    places;              // of the basket, taken by this session
			std::set<std::string> ownOff;            // units its own rules hide, whatever the session takes ("<file>/<component>")
			std::set<std::string> sessionOff;        // units the session takes, those its own rules had hidden already included
			std::unordered_map<RE::FormID, float> artCooldown;
			float               sinceApply = 0.0f;
			bool                quick      = false;  // the next Apply plays nothing (a fight)
			bool                redressing = false;  // OMR_Redressed is due when the last dress step has ended
			RE::FormID          redressBasket = 0;
			Claims::Mode        redressMode   = Claims::Mode::kVisual;
		};

		struct Command
		{
			enum class Kind
			{
				kBasket,       // a = basket, b = actor, flag = commanded
				kUseBasket,    // API: a = basket, b = actor
				kUndress,      // API: b = actor, text = mode, parts
				kRedress,      // API: b = actor
				kAssign,       // API: a = basket, b = actor (0: release)
				kDirty,        // b = actor
				kDeath,        // b = actor
				kEquip,        // b = actor, a = item, flag = equipped
				kBasketChoice, // menu: a = basket, text = config id, number = the player's mode (-2: leave)
				kBasketHow,    // menu: a = basket, text = "everyone" / "player" / "npcs", number = mode
				kRealBack,     // menu: every NPC that was really undressed gets dressed
				kBasketName,   // menu: a = basket, text = the player's name for it
				kBasketColour, // menu: a = basket, text = "#rrggbb" or ""
				kBasketGroup,  // menu: a = basket, number = the group it goes into (0: none, -1: a new one)
				kGroupSet,     // menu: number = group, parts = { "name" / "colour" / "config" / "everyone" / "player" / "npcs", value }
				kGroupDelete,  // menu: number = group (its baskets go on as they were)
				kBasketFree,   // menu: a = basket: no longer anchored
				kConfigSave,   // menu: text = { file ("": a new one), config } as JSON, a = the basket or number = the group that uses it from now on (0: none)
				kConfigDelete, // menu: text = the file
				kManage,       // menu: b = actor, flag = manage it by hand (false: no longer)
				kChoice,       // menu: b = actor, text = "part" / "layer" / "component", parts = { definition file, id }, number = 1 shown, 0 hidden, -1 none
				kSelect,       // menu: b = the actor whose details the page shows (0: none)
				kScanNear,     // menu: list who is near
				kReload        // menu: read Actors/*.json, Baskets/*.json and User/Actors.json again
			};
			Kind                     kind = Kind::kDirty;
			RE::FormID               a    = 0;
			RE::FormID               b    = 0;
			bool                     flag = false;
			int                      number = -2;
			std::string              text;
			std::vector<std::string> parts;
		};

		bool                                    s_enabled = false;
		std::vector<RuleFile>                   s_files;
		std::vector<LoadedConfig>               s_configs;
		std::vector<std::string>                s_problems;
		std::set<std::string>                   s_categoriesOff;
		std::unordered_map<RE::FormID, Tracked> s_tracked;
		std::unordered_map<RE::FormID, float>   s_matchAge;    // actor -> seconds until its targets are asked again
		std::unordered_map<RE::FormID, bool>    s_matched;     // actor -> some target matches it
		std::unordered_map<RE::FormID, Session> s_sessions;    // actor -> its undress session (basket or API)
		Baskets::Book                           s_book;
		constexpr RE::FormID                    kPlayer = 0x14;  // its ledger is omr/Real's
		struct PlayerState
		{
			bool       undressed = false;
			bool       real      = false;
			RE::FormID basket    = 0;
		};
		PlayerState                             s_player;      // PlayerUndress, for the script queries
		std::unordered_map<RE::FormID, std::vector<std::string>> s_keywords;  // armour -> its keywords (lower case)
		int                                     s_scanIn = 0;
		float                                   s_sinceScan = 0.0f;
		int                                     s_menuIn = 0;
		std::size_t                             s_stagger = 0;
		double                                  s_costMs  = 0.0;
		std::uint32_t                           s_costTicks = 0;
		std::map<RE::FormID, std::pair<RE::FormID, std::uintptr_t>> s_spikeMaterial;  // armour -> (first actor, its material)

		// the actors managed by hand (the menu), with the user's choices and their own rules
		struct ManagedActor
		{
			Managed::Entry           entry;
			std::vector<Rule>        rules;     // entry.rules, parsed
			std::vector<std::string> problems;
		};
		std::map<RE::FormID, ManagedActor> s_managed;       // by the reference's form id in this session
		std::vector<Managed::Entry>        s_managedAway;   // entries whose plugin is not loaded now: kept for the file
		std::vector<std::string>           s_managedProblems;
		bool                               s_managedBroken = false;  // User/Actors.json is there and could not be parsed
		nlohmann::json                     s_nearby = nlohmann::json::array();  // the last "who is near" list
		RE::FormID                         s_selected = 0;  // the actor the menu shows in detail
		RE::FormID                         s_lookedAt = 0;  // the last actor under the crosshair
		RE::FormID                         s_lookedBasket = 0;  // the last anchored basket under it
		nlohmann::json                     s_configNote = nullptr;  // the answer to the last kConfigSave / kConfigDelete: { n, ok, text, id }
		int                                s_configNotes = 0;

		// 0.5.0 "onEquip" on other actors: put on a moment ago, waiting for the 3D
		struct Equip
		{
			RE::FormID actor = 0;
			RE::FormID item  = 0;
			float      age   = 0.0f;
		};
		std::vector<Equip>                      s_equips;
		std::unordered_map<RE::FormID, float>   s_near;        // actor -> seconds it has been near with its 3D
		std::set<std::string>                   s_clipWarned;  // events already reported as not playable

		std::mutex           s_queueLock;
		std::vector<Command> s_queue;

		// what other threads may ask (the Papyrus natives, the activation hook, the menu)
		struct Mirror
		{
			struct Undressed
			{
				bool       real   = false;
				RE::FormID basket = 0;
			};
			std::mutex                              lock;
			std::unordered_map<RE::FormID, Undressed> actors;
			std::vector<Baskets::Basket>            baskets;
			std::vector<Baskets::Group>             groups;
			nlohmann::json                          menu = nlohmann::json::object();
		} s_mirror;

		void Push(Command a_command)
		{
			const std::scoped_lock lock(s_queueLock);
			s_queue.push_back(std::move(a_command));
		}

		// ── small things ────────────────────────────────────────────────────────────────────────────────────────
		bool IsSkin(RE::BSGeometry* a_geometry)
		{
			auto* effect   = Compat::EffectProperty(a_geometry);
			auto* lighting = effect ? netimmerse_cast<RE::BSLightingShaderProperty*>(effect) : nullptr;
			if (!lighting || !lighting->material) {
				return false;
			}
			const auto feature = lighting->material->GetFeature();
			return feature == RE::BSShaderMaterial::Feature::kFaceGen || feature == RE::BSShaderMaterial::Feature::kFaceGenRGBTint;
		}

		RE::Actor* Find(RE::FormID a_id)
		{
			auto* form = a_id ? RE::TESForm::LookupByID(a_id) : nullptr;
			return form ? form->As<RE::Actor>() : nullptr;
		}

		std::string NameOf(RE::Actor* a_actor)
		{
			const auto name = a_actor ? Str(a_actor->GetDisplayFullName()) : std::string();
			return name.empty() ? std::string("(no name)") : name;
		}

		// an actor this module may act on at all
		bool Usable(RE::Actor* a_actor)
		{
			return a_actor && !a_actor->IsPlayerRef() && a_actor->Is3DLoaded() && !a_actor->IsDead() && !a_actor->IsChild() && !a_actor->IsDisabled();
		}

		const std::vector<std::string>& KeywordsOf(RE::TESObjectARMO* a_armor)
		{
			const auto [it, added] = s_keywords.try_emplace(a_armor->GetFormID());
			if (added) {
				a_armor->ForEachKeyword([&](RE::BGSKeyword* a_keyword) {
					if (a_keyword) {
						it->second.push_back(Claims::Lower(Str(a_keyword->GetFormEditorID())));
					}
					return RE::BSContainer::ForEachResult::kContinue;
				});
			}
			return it->second;
		}

		void SendEvent(const char* a_name, RE::Actor* a_actor, RE::FormID a_basket, Claims::Mode a_mode)
		{
			// sender: the actor. strArg: the basket's form id as 8 hex digits ("" without a basket). numArg: 0 visual, 1 real.
			if (auto* source = SKSE::GetModCallbackEventSource()) {
				SKSE::ModCallbackEvent event;
				event.eventName = a_name;
				event.strArg    = a_basket ? Hex(a_basket).c_str() : "";
				event.numArg    = a_mode == Claims::Mode::kReal ? 1.0f : 0.0f;
				event.sender    = a_actor;
				source->SendEvent(&event);
			}
		}

		// ── loading ─────────────────────────────────────────────────────────────────────────────────────────────
		std::vector<std::filesystem::path> JsonFiles(const char* a_folder)
		{
			std::vector<std::filesystem::path> files;
			std::error_code                    ec;
			if (std::filesystem::is_directory(a_folder, ec)) {
				for (const auto& entry : std::filesystem::directory_iterator(a_folder, ec)) {
					std::error_code ignore;
					if (entry.is_regular_file(ignore) && Claims::Lower(entry.path().extension().string()) == ".json") {
						files.push_back(entry.path());
					}
				}
			}
			std::sort(files.begin(), files.end());
			return files;
		}

		Claims::What ParsePieces(const nlohmann::json& a_pieces, const std::string& a_where, std::vector<std::string>& a_problems)
		{
			Claims::What what;
			if (!a_pieces.is_object()) {
				a_problems.push_back(a_where + ": \"pieces\" is an object { \"all\", \"slots\", \"keywords\", \"forms\", \"parts\" }");
				return what;
			}
			what.all      = a_pieces.value("all", false);
			what.slots    = Baskets::SlotBits(a_pieces.value("slots", nlohmann::json::array()));
			what.keywords = Baskets::Words(a_pieces.value("keywords", nlohmann::json::array()));
			what.parts    = Baskets::Words(a_pieces.value("parts", nlohmann::json::array()));
			if (const auto it = a_pieces.find("forms"); it != a_pieces.end() && it->is_array()) {
				for (const auto& ref : *it) {
					if (auto* form = Conditions::ResolveForm(ref, RE::FormType::Armor)) {
						what.forms.push_back(form->GetFormID());
					} else {
						a_problems.push_back(a_where + ": an armour in \"forms\" was not found: " + ref.dump());
					}
				}
			}
			return what;
		}

		void ParseActions(const nlohmann::json& a_list, const std::string& a_where, Rule& a_rule, std::vector<std::string>& a_problems)
		{
			if (!a_list.is_array()) {
				a_problems.push_back(a_where + ": \"do\" is a list of actions");
				return;
			}
			for (const auto& entry : a_list) {
				const auto name = entry.is_object() && entry.contains("action") && entry["action"].is_string() ? Claims::Lower(entry["action"].get<std::string>()) : std::string();
				const auto mode = entry.is_object() && entry.contains("mode") && entry["mode"].is_string() && Claims::Lower(entry["mode"].get<std::string>()) == "real" ?
				                      Claims::Mode::kReal :
				                      Claims::Mode::kVisual;
				if (name == "hide" || name == "show") {
					Action action;
					action.hide = name == "hide";
					action.mode = mode;
					action.what = ParsePieces(entry.value("pieces", nlohmann::json::object()), a_where + " " + name, a_problems);
					if (action.what.Empty()) {
						a_problems.push_back(a_where + ": \"" + name + "\" names no pieces; it does nothing");
					} else {
						a_rule.actions.push_back(std::move(action));
					}
				} else if (name == "undress") {
					// the sequence, its clips and its order are not in this build: the parts are hidden at once
					Action action;
					action.mode       = mode;
					action.what.parts = Baskets::Words(entry.value("parts", nlohmann::json::array()));
					action.what.all   = action.what.parts.empty();
					a_rule.actions.push_back(std::move(action));
					a_problems.push_back(a_where + ": \"undress\" hides its parts at once in this build (no sequence, no clips)");
				} else if (name == "layers" || name == "components") {
					const auto definition = entry.value("definition", std::string());
					const auto set        = entry.find("set");
					if (definition.empty() || set == entry.end() || !set->is_object()) {
						a_problems.push_back(a_where + ": \"" + name + "\" needs \"definition\" (a file name) and \"set\": { id: true / false }");
						continue;
					}
					for (const auto& [id, shown] : set->items()) {
						Action action;
						action.hide            = !(shown.is_boolean() && shown.get<bool>());
						action.mode            = Claims::Mode::kVisual;
						action.what.definition = definition;
						(name == "layers" ? action.what.layer : action.what.component) = id;
						a_rule.actions.push_back(std::move(action));
					}
				} else {
					a_problems.push_back(std::format("{}: action \"{}\" is not in this build (hide, show, layers, components, undress are)", a_where, name));
				}
			}
		}

		// "rules": [ { "id", "when", "delay", "exclusive", "do" } ], of a rule file or of one managed actor
		std::vector<Rule> ParseRules(const nlohmann::json& a_list, const std::string& a_file, std::vector<std::string>& a_problems)
		{
			std::vector<Rule> rules;
			if (!a_list.is_array()) {
				a_problems.push_back("\"rules\" is a list of rules");
				return rules;
			}
			std::size_t number = 0;
			for (const auto& entry : a_list) {
				++number;
				if (!entry.is_object()) {
					continue;
				}
				Rule rule;
				rule.id         = entry.value("id", std::to_string(number));
				const auto here = std::format("{}: rule {}", a_file, rule.id);
				rule.source     = entry.value("when", nlohmann::json::array());
				rule.when       = Conditions::Parse(rule.source, here);
				rule.exclusive  = entry.value("exclusive", false);
				if (const auto it = entry.find("delay"); it != entry.end()) {
					rule.delay = it->is_number() ? it->get<float>() : it->is_object() ? it->value("seconds", 0.0f) : 0.0f;
				}
				ParseActions(entry.value("do", nlohmann::json::array()), "rule " + rule.id, rule, a_problems);
				if (!rule.when.valid) {
					a_problems.push_back("rule " + rule.id + ": a condition could not be read (the reason is above in this log); the rule never acts");
				}
				rules.push_back(std::move(rule));
			}
			return rules;
		}

		void LoadRules()
		{
			s_files.clear();
			for (const auto& path : JsonFiles(kRuleFolder)) {
				RuleFile file;
				file.file = path.filename().string();
				file.name = file.file;
				try {
					std::ifstream in(path);
					const auto    root = nlohmann::json::parse(in, nullptr, true, true);  // comments allowed
					if (!root.is_object()) {
						s_problems.push_back(file.file + ": not a JSON object; skipped");
						continue;
					}
					file.name     = root.value("name", file.file);
					file.category = Claims::Lower(root.value("category", std::string("appearance")));
					file.priority = root.value("priority", 0);
					file.enabled  = root.value("enabled", true);
					if (const auto it = root.find("target"); it != root.end()) {
						file.target = ParseTarget(*it, file.file + ": target");
					} else {
						file.problems.push_back("no \"target\": it applies to nobody");
						file.enabled = false;
					}
					file.rules = ParseRules(root.value("rules", nlohmann::json::array()), file.file, file.problems);
				} catch (const std::exception& e) {
					s_problems.push_back(std::format("{}: {}; skipped", file.file, e.what()));
					continue;
				}
				logger::info("[Actors] {}: '{}', category {}, priority {}, scope {}, {} rule(s){}.", file.file, file.name, file.category, file.priority,
					ScopeName(file.target.scope), file.rules.size(), file.enabled ? "" : ", switched off");
				for (const auto& problem : file.problems) {
					logger::warn("[Actors] {}: {}", file.file, problem);
				}
				if (file.target.scope == Scope::kPlayer) {
					logger::warn("[Actors] {}: scope \"player\": the player is not on this executor yet (the player's armour is still decided by the armour definitions).", file.file);
				}
				s_files.push_back(std::move(file));
			}
			std::stable_sort(s_files.begin(), s_files.end(), [](const RuleFile& a, const RuleFile& b) { return a.priority > b.priority; });
		}

		void LoadConfigs()
		{
			s_configs.clear();
			std::erase_if(s_problems, [](const std::string& a_problem) { return a_problem.starts_with("basket config "); });
			for (const auto& path : JsonFiles(kBasketFolder)) {
				const auto file = path.filename().string();
				try {
					std::ifstream            in(path);
					const std::string        text{ std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
					const auto               root = nlohmann::json::parse(text, nullptr, true, true);
					std::vector<std::string> problems;
					LoadedConfig             loaded;
					loaded.config   = Baskets::ParseConfig(root, file, problems);
					loaded.comments = !nlohmann::json::accept(text);
					if (const auto base = loaded.config.match.find("base"); base != loaded.config.match.end() && base->is_array()) {
						for (const auto& ref : *base) {
							if (auto* form = Conditions::ResolveForm(ref, RE::FormType::None)) {
								loaded.bases.push_back(form->GetFormID());
							} else {
								problems.push_back(file + ": a form in \"match\": \"base\" was not found: " + ref.dump());
							}
						}
						if (loaded.bases.empty()) {
							loaded.bases.push_back(0);  // every base it named is missing: it matches no basket
						}
					}
					if (const auto conds = loaded.config.match.find("conditions"); conds != loaded.config.match.end() && conds->is_array() && !conds->empty()) {
						loaded.conditions = std::make_shared<Conditions::ConditionList>(Conditions::Parse(*conds, file + ": match"));
					}
					for (auto& problem : problems) {
						logger::warn("[Actors] basket config {}", problem);
						s_problems.push_back("basket config " + problem);
					}
					logger::info("[Actors] basket config '{}' ({}): you {}, NPCs {}, access {}, {}; takes: {}.", loaded.config.id, file,
						loaded.config.how.player == Claims::Mode::kReal ? "real" : "visual", loaded.config.how.npcs == Claims::Mode::kReal ? "real" : "visual", loaded.config.access == Baskets::Access::kOwner ? "owner" : "anyone",
						loaded.config.automatic ? "for every basket without a choice" : "only where it is picked", Baskets::Describe(loaded.config.what));
					s_configs.push_back(std::move(loaded));
				} catch (const std::exception& e) {
					s_problems.push_back(std::format("basket config {}: {}; skipped", file, e.what()));
				}
			}
			std::stable_sort(s_configs.begin(), s_configs.end(), [](const LoadedConfig& a, const LoadedConfig& b) { return a.config.priority > b.config.priority; });
		}

		// ── the actors managed by hand (User/Actors.json, omr/Managed.h) ───────────────────────────────────────────
		// The reference's form id in this load order (0: its plugin is not loaded). The reference itself need not exist
		// yet: a reference that is not persistent only exists while its cell is loaded.
		RE::FormID RefId(const nlohmann::json& a_ref)
		{
			auto* data = RE::TESDataHandler::GetSingleton();
			if (!data || !a_ref.is_object()) {
				return 0;
			}
			try {
				const auto local = static_cast<RE::FormID>(std::stoul(a_ref.value("formID", std::string("0")), nullptr, 16));
				return data->LookupFormID(local & 0x00FFFFFF, a_ref.value("pluginName", std::string()));
			} catch (...) {
				return 0;
			}
		}

		// The way back: the plugin a reference comes from, by its form id. Not GetFile(0): for a placed reference that can be a
		// plugin that only changes it, and the entry then named somebody who does not exist. Null: made at run time.
		nlohmann::json RefOf(RE::FormID a_id)
		{
			auto*       data  = RE::TESDataHandler::GetSingleton();
			const auto  index = a_id >> 24;
			const bool  light = index == 0xFE;
			const auto* file  = !data || index == 0xFF ? nullptr :
			                    light                  ? data->LookupLoadedLightModByIndex(static_cast<std::uint16_t>((a_id >> 12) & 0xFFF)) :
			                                             data->LookupLoadedModByIndex(static_cast<std::uint8_t>(index));
			if (!file) {
				return nullptr;
			}
			return { { "pluginName", std::string(file->fileName) }, { "formID", std::format("{:X}", a_id & (light ? 0xFFFu : 0xFFFFFFu)) } };
		}

		void LoadManaged()
		{
			std::map<RE::FormID, ManagedActor> kept;
			for (auto& [id, managed] : s_managed) {
				if (managed.entry.temporary) {
					kept.emplace(id, std::move(managed));  // not in the file: they last as long as the session
				}
			}
			s_managed = std::move(kept);
			s_managedAway.clear();
			s_managedProblems.clear();
			s_managedBroken = false;
			std::error_code ec;
			if (!std::filesystem::is_regular_file(kUserFile, ec)) {
				return;
			}
			try {
				std::ifstream in(kUserFile);
				const auto    root = nlohmann::json::parse(in, nullptr, true, true);
				for (auto& entry : Managed::Parse(root, s_managedProblems)) {
					const auto id = RefId(entry.ref);
					if (!id) {
						s_managedProblems.push_back(std::format("User/Actors.json: {} ({}): its plugin is not loaded; kept in the file, not managed now", entry.name, entry.ref.dump()));
						s_managedAway.push_back(std::move(entry));
						continue;
					}
					ManagedActor managed;
					managed.entry    = std::move(entry);
					managed.entry.id = id;
					if (!managed.entry.rules.empty()) {
						managed.rules = ParseRules(managed.entry.rules, "User/Actors.json " + managed.entry.name, managed.problems);
					}
					logger::info("[Actors] managed by hand: {} {} ({} choice(s), {} rule(s) of its own){}.", managed.entry.name, Hex(id),
						managed.entry.parts.size() + managed.entry.layers.size() + managed.entry.components.size(), managed.rules.size(), managed.problems.empty() ? "" : "; see the problems below");
					for (const auto& problem : managed.problems) {
						logger::warn("[Actors] User/Actors.json {}: {}", managed.entry.name, problem);
					}
					s_managed[id] = std::move(managed);
				}
			} catch (const std::exception& e) {
				s_managedBroken = true;
				s_managedProblems.push_back(std::format("User/Actors.json: {}; nobody is managed by hand until it is fixed (the menu will not overwrite it)", e.what()));
			}
			for (const auto& problem : s_managedProblems) {
				logger::warn("[Actors] {}", problem);
			}
		}

		void SaveManaged()
		{
			if (s_managedBroken) {  // a file that could not be parsed is the user's to fix: writing over it would lose what is in it
				logger::warn("[Actors] User/Actors.json could not be read at start, so it is not written; the change lasts for this session.");
				return;
			}
			std::vector<Managed::Entry> entries;
			for (const auto& [id, managed] : s_managed) {
				entries.push_back(managed.entry);
			}
			entries.insert(entries.end(), s_managedAway.begin(), s_managedAway.end());
			std::error_code ec;
			std::filesystem::create_directories(kUserFolder, ec);
			std::ofstream out(kUserFile, std::ios::trunc);
			if (out) {
				out << Managed::Dump(entries).dump(2) << "\n";
			}
			if (!out) {
				logger::error("[Actors] {} could not be written; the change lasts for this session.", kUserFile);
			}
		}

		// What decides for a basket and this actor: the player's choice for that reference, else the first config that is for
		// every basket and matches, else the armour's own "basket" profiles.
		Decided ConfigFor(RE::TESObjectREFR* a_basket, RE::Actor* a_actor)
		{
			Decided     own;  // visual, anyone, everything until the armour says otherwise
			const auto* entry  = a_basket ? s_book.Find(a_basket->GetFormID()) : nullptr;
			const auto  choice = entry ? s_book.ChoiceOf(entry->ref) : std::string();  // (its own, or its group's)
			own.armour         = choice != Baskets::kEverything;
			own.config.id = own.config.name = own.armour ? "the armour's own plan" : "everything";
			if (choice == Baskets::kEverything || choice == Baskets::kArmourPlan) {
				return own;
			}
			if (!choice.empty()) {
				for (const auto& loaded : s_configs) {
					if (loaded.config.id == choice) {
						return { loaded.config, false };
					}
				}
				logger::warn("[Actors] basket {}: its config '{}' is not in {} any more; it is decided as without a choice.", Hex(a_basket->GetFormID()), choice, kBasketFolder);
			}
			const auto* base = a_basket ? a_basket->GetBaseObject() : nullptr;
			for (const auto& loaded : s_configs) {
				if (!loaded.config.automatic) {
					continue;
				}
				if (!loaded.bases.empty() && (!base || std::ranges::find(loaded.bases, base->GetFormID()) == loaded.bases.end())) {
					continue;
				}
				if (loaded.conditions && !loaded.conditions->Evaluate(a_actor)) {
					continue;
				}
				return { loaded.config, false };
			}
			return own;
		}

		// ── the worn pieces of an actor (third person) ──────────────────────────────────────────────────────────
		struct Piece
		{
			RE::TESObjectARMO*           armor = nullptr;
			RE::TESObjectARMA*           addon = nullptr;
			RE::NiAVObject*              root  = nullptr;
			std::uint32_t                slots = 0;
			bool                         hasSkin = false;
			std::vector<RE::BSGeometry*> geometries;
		};

		// How an actor undresses into a basket: 1 real, 0 visual, -1 the armour's own plan says it. For the player and for NPCs.
		struct Asked
		{
			int         mode = 0;
			const char* by   = "";
		};
		Asked ModeFor(RE::FormID a_basket, bool a_npc, const Decided& a_decided)
		{
			if (const auto* entry = s_book.Find(a_basket)) {
				if ((a_npc ? entry->npcMode : entry->mode) >= 0) {
					return { a_npc ? entry->npcMode : entry->mode, "the basket's own choice" };
				}
				if (const int mode = s_book.ModeOf(a_basket, a_npc); mode >= 0) {
					return { mode, "its group's choice" };
				}
			}
			if (a_decided.armour) {
				return { -1, "the armour's own plan" };
			}
			return { (a_npc ? a_decided.config.how.npcs : a_decided.config.how.player) == Claims::Mode::kReal ? 1 : 0, "its file" };
		}

		// what was really done to an NPC so far, for scripts
		Claims::Mode Done(RE::FormID a_actor) { return Real::NpcHas(a_actor) ? Claims::Mode::kReal : Claims::Mode::kVisual; }

		std::vector<Piece> Gather(RE::Actor* a_actor, std::uint64_t* a_hash = nullptr)
		{
			std::vector<Piece> pieces;
			std::uint64_t      hash  = 0xCBF29CE484222325ull;
			const auto&        biped = a_actor->GetBiped(false);
			if (!biped) {
				if (a_hash) {
					*a_hash = hash;
				}
				return pieces;
			}
			auto*       skin  = a_actor->GetSkin();
			const auto* race  = a_actor->GetRace();
			auto*       rskin = race ? race->skin : nullptr;
			for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal && slot < 32; ++slot) {
				auto& object = biped->objects[slot];
				auto* root   = object.partClone.get();
				hash         = (hash ^ reinterpret_cast<std::uintptr_t>(root)) * 0x100000001B3ull;
				auto* armor  = object.item ? object.item->As<RE::TESObjectARMO>() : nullptr;
				if (!root || !armor || armor == skin || armor == rskin) {
					continue;
				}
				if (const auto it = std::ranges::find_if(pieces, [&](const Piece& a_piece) { return a_piece.root == root; }); it != pieces.end()) {
					it->slots |= 1u << slot;
					continue;
				}
				Piece piece;
				piece.armor = armor;
				piece.addon = object.addon;
				piece.root  = root;
				piece.slots = 1u << slot;
				RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geometry) {
					piece.geometries.push_back(a_geometry);
					piece.hasSkin = piece.hasSkin || IsSkin(a_geometry);
					return RE::BSVisit::BSVisitControl::kContinue;
				});
				pieces.push_back(std::move(piece));
			}
			if (a_hash) {
				*a_hash = hash;
			}
			return pieces;
		}

		std::uint64_t WornHash(RE::Actor* a_actor)
		{
			std::uint64_t hash  = 0xCBF29CE484222325ull;
			const auto&   biped = a_actor->GetBiped(false);
			if (biped) {
				for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal && slot < 32; ++slot) {
					hash = (hash ^ reinterpret_cast<std::uintptr_t>(biped->objects[slot].partClone.get())) * 0x100000001B3ull;
				}
			}
			return hash;
		}

		// The definition that acts on this actor's armour, or null. A definition acts on everyone who wears its armour
		// unless it says "appliesTo": "player", its management is switched off, or its "actors" target leaves this actor out.
		const Definitions::Definition* DefinitionFor(RE::TESObjectARMO* a_armor, RE::Actor* a_actor)
		{
			const auto* definition = Definitions::For(a_armor);
			if (!definition || definition->appliesTo == Definitions::AppliesTo::kPlayer) {
				return nullptr;
			}
			return !definition->actors.set || Matches(definition->actors, a_actor) ? definition : nullptr;
		}

		// A component's state on this actor, decided as for the player (ArmorFade's ComponentVisible / LayerVisible): the
		// forced choice of the user file, else its rules, else its layer (forced, rules, default), else its default. The
		// rules are evaluated on this actor. Not looked at: what belongs to the player alone (layer hotkeys of this
		// session, the player's basket and redressing).
		bool ComponentShown(const Definitions::Definition& a_definition, const Definitions::Component& a_component, RE::Actor* a_actor)
		{
			if (a_component.forced >= 0) {
				return a_component.forced == 1;
			}
			const auto first = [&](const std::vector<Definitions::Rule>& a_rules) -> const Definitions::Rule* {
				for (const auto& rule : a_rules) {
					if (rule.enabled && rule.conditions.Evaluate(a_actor)) {
						return &rule;
					}
				}
				return nullptr;
			};
			if (const auto* rule = first(a_component.rules)) {
				return !rule->hide;
			}
			if (a_component.followLayer) {
				if (const auto* layer = a_definition.FindLayer(a_component.layer)) {
					if (layer->forced >= 0) {
						return layer->forced == 1;
					}
					const auto* rule = first(layer->rules);
					return rule ? !rule->hide : layer->visible;
				}
			}
			return a_component.visible;
		}

		// ── extra log lines about how the engine treats this actor (bActorSpikes) ───────────────────────
		void Spike(Tracked& a_tracked, RE::Actor* a_actor, const std::vector<Piece>& a_pieces)
		{
			if (a_tracked.spiked || !Settings::Get().actorSpikes) {
				return;
			}
			a_tracked.spiked = true;
			// the base chain of a levelled / templated actor
			auto*       base  = a_actor->GetActorBase();
			const auto* extra = a_actor->extraList.GetByType<RE::ExtraLeveledCreature>();
			logger::info("[Actors][spike S4] {} {}: base {:08X}{}, levelled original {:08X}, template {:08X}, teammate {}, unique {}", a_tracked.name, Hex(a_tracked.id),
				base ? base->GetFormID() : 0, base && base->IsDynamicForm() ? " (made at run time)" : "", extra && extra->originalBase ? extra->originalBase->GetFormID() : 0,
				extra && extra->templateBase ? extra->templateBase->GetFormID() : 0, a_actor->IsPlayerTeammate(), base ? base->IsUnique() : false);
			// do two actors in the same armour share a material / an alpha property?
			for (const auto& piece : a_pieces) {
				for (auto* geometry : piece.geometries) {
					if (IsSkin(geometry)) {
						continue;
					}
					auto*      effect   = Compat::EffectProperty(geometry);
					auto*      lighting = effect ? netimmerse_cast<RE::BSLightingShaderProperty*>(effect) : nullptr;
					const auto material = reinterpret_cast<std::uintptr_t>(lighting ? lighting->material : nullptr);
					const auto alpha    = reinterpret_cast<std::uintptr_t>(Compat::AlphaProperty(geometry));
					const auto [it, added] = s_spikeMaterial.try_emplace(piece.armor->GetFormID(), a_tracked.id, material);
					logger::info("[Actors][spike S1] {} wears '{}' {:08X}: root {:X}, shape '{}' material {:X} alpha property {:X}{}", a_tracked.name, Str(piece.armor->GetName()),
						piece.armor->GetFormID(), reinterpret_cast<std::uintptr_t>(piece.root), Str(geometry->name.c_str()), material, alpha,
						added || it->second.first == a_tracked.id ? std::string() :
						                                             std::format("; actor {} in the same armour had material {:X}: {}", Hex(it->second.first), it->second.second,
																		 it->second.second == material ? "SHARED" : "not shared"));
					break;  // the first shape of the piece is enough
				}
			}
		}

		// ── letting go of an actor ──────────────────────────────────────────────────────────────────────────────
		void GiveBack(Tracked& a_tracked, RE::Actor* a_actor)
		{
			for (auto& [geometry, keep] : a_tracked.culled) {
				keep->SetAppCulled(false);
			}
			a_tracked.culled.clear();
			for (const auto& [key, unit] : a_tracked.track.Units()) {  // what lies in its hand, in the basket or on the floor
				Drop::Shown(Hex(a_tracked.id) + "|" + key);
			}
			if (a_actor && !a_tracked.track.Steps().empty() && !a_actor->IsDead() && Carry::Stop(a_actor)) {
				a_actor->NotifyAnimationGraph("IdleForceDefaultState");  // in the middle of a clip
			}
			a_tracked.track = {};
			if (a_actor && SkinRestore::IsActive(a_tracked.id)) {
				std::vector<SkinRestore::Piece> shown;
				for (const auto& piece : Gather(a_actor)) {
					shown.push_back({ piece.armor, piece.hasSkin, piece.root, false, piece.slots, true });
				}
				SkinRestore::Update(a_actor, shown);
			}
			SkinRestore::Forget(a_tracked.id);
		}

		// components of the piece that are headgear its definition leaves to other mods (omr/Headgear.h)
		std::set<int> LeftAlone(const Definitions::Definition* a_definition, const Piece& a_piece)
		{
			if (!a_definition || Definitions::HeadgearManaged(*a_definition)) {
				return {};
			}
			return Definitions::HeadParts(*a_definition, a_piece.geometries, a_piece.addon, [](RE::BSGeometry* a_geometry) { return IsSkin(a_geometry); });
		}

		// ── 0.5.0: portals, undress and dress clips on other actors (omr/Timeline.h decides when, this does it) ────
		// what an actor's undress session took off, in Drop's list (the player's are "<file>/<component>")
		std::string DropKey(const Tracked& a_tracked, const std::string& a_key) { return Hex(a_tracked.id) + "|" + a_key; }

		// The unit a shape belongs to: a component of the piece's definition, else the item itself. a_index: the component.
		std::string UnitOf(const Piece& a_piece, RE::BSGeometry* a_geometry, const Definitions::Definition* a_definition, int& a_index)
		{
			a_index = a_definition ? a_definition->ComponentFor(a_geometry->name.c_str(), IsSkin(a_geometry), a_piece.addon) : -1;
			return a_index >= 0 ? a_definition->file + "/" + a_definition->components[static_cast<std::size_t>(a_index)].id : "#" + Hex(a_piece.armor->GetFormID());
		}

		bool PlaysClips() { return Settings::Get().actorAnimations; }

		// standing free: a clip can play on it now
		bool CanPlay(RE::Actor* a_actor)
		{
			const auto* state = a_actor->AsActorState();
			return state && !a_actor->IsInCombat() && !a_actor->IsOnMount() && !state->IsWeaponDrawn() && !state->IsSwimming() && !state->IsBleedingOut() &&
			       state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal && !a_actor->IsInRagdollState();
		}

		// one portal per actor at a time, however many components switch together
		void PlayPortal(Tracked& a_tracked, RE::Actor* a_actor, const Definitions::Transition& a_transition, const std::string& a_why)
		{
			if (!Settings::Get().transitions || a_tracked.distance > kPortalReach) {
				return;
			}
			bool art = a_transition.art != nullptr;
			if (art) {
				auto& cooldown = a_tracked.artCooldown[a_transition.art->GetFormID()];
				art            = cooldown <= 0.0f;
				if (art) {
					cooldown = kPortalPause;
				}
			}
			if (!art && a_transition.animEvent.empty()) {
				return;
			}
			logger::info("[Transition] {} {}: {}: art {:08X} ({:.2f}s){}{}", a_tracked.name, Hex(a_tracked.id), a_why, art ? a_transition.art->GetFormID() : 0u, a_transition.artDuration,
				a_transition.animEvent.empty() ? "" : ", event ", a_transition.animEvent);
			Effects::Play(a_actor, a_transition, art);
		}

		// What Timeline::Track::Advance asks of the game.
		struct StepHost
		{
			Tracked&   tracked;
			RE::Actor* actor;

			bool Begin(Timeline::Step& a_step, float a_delta)
			{
				if (a_step.dress) {
					ArmorFade::DressTiming clip;
					a_step.duration = kDressGap;
					// 0.5.6: out of the basket by hand, as it was laid in there
					auto* form   = tracked.redressBasket ? RE::TESForm::LookupByID(tracked.redressBasket) : nullptr;
					auto* basket = form ? form->AsReference() : nullptr;
					if (!tracked.redressing || !Settings::Get().actorAnimations || !OMR::Drop::InBasketOf(basket, tracked.id, a_step.part)) {
						basket = nullptr;
					}
					if (basket && Carry::Come(actor, basket) == Carry::Way::kWalking) {
						actor->StopMoving(a_delta);
						return false;
					}
					if (ArmorFade::DressClipOf(a_step.part, clip)) {
						a_step.event = clip.event;
						a_step.take  = clip.pick;
					}
					if (!Clip(a_step, a_delta)) {
						return false;
					}
					a_step.duration = a_step.animated ? clip.duration : kDressGap;
					a_step.take     = a_step.animated ? clip.pick : 0.0f;
					if (float worn = 0.0f; basket && Carry::Fetch(actor, basket, a_step.part, a_step.animated ? clip.pick : 0.85f, a_step.animated, worn)) {
						a_step.take     = worn;
						a_step.duration = (std::max)(a_step.duration, worn + 0.45f);
					}
				} else {
					// 0.5.6: up to the basket first, when it is to lay its things in there by hand
					if (const auto session = s_sessions.find(tracked.id); session != s_sessions.end() && session->second.basket && Settings::Get().actorAnimations) {
						auto* form = RE::TESForm::LookupByID(session->second.basket);
						if (Carry::Come(actor, form ? form->AsReference() : nullptr) == Carry::Way::kWalking) {
							actor->StopMoving(a_delta);
							return false;
						}
					}
					const auto  found = tracked.steps.find(a_step.part);
					const auto  step  = found != tracked.steps.end() ? found->second : Definitions::DefaultUndressStep(a_step.part);
					a_step.event      = step.event;
					if (!Clip(a_step, a_delta)) {
						return false;
					}
					a_step.take     = step.take;
					a_step.duration = step.duration;
					a_step.drop     = step.drop >= step.take ? step.drop : step.take + 0.45f;
					if (const auto session = s_sessions.find(tracked.id); session != s_sessions.end() && session->second.basket) {
						a_step.basket = session->second.basket;
						a_step.place  = ArmorFade::PickBasketPlace(tracked.places);
						if (!a_step.animated) {
							a_step.drop = a_step.take;  // no clip: from the body straight into the basket
						}
					}
				}
				logger::info("[Undress] {} {}: {} '{}' ({} piece(s)): {}{}", tracked.name, Hex(tracked.id), a_step.dress ? "puts back on" : "takes off", a_step.part, a_step.keys.size(),
					a_step.animated ? a_step.event : std::string("no clip"), a_step.place >= 0 ? std::format(", into the basket (place {})", a_step.place) : std::string());
				return true;
			}

			// false: it still walks, ask again (for a moment)
			bool Clip(Timeline::Step& a_step, float a_delta)
			{
				if (a_step.event.empty() || !Settings::Get().undressAnimations || !CanPlay(actor)) {
					return true;
				}
				if (actor->IsMoving() && a_step.waited < kStandStill) {
					a_step.waited += a_delta;
					actor->StopMoving(a_delta);
					return false;
				}
				a_step.animated = Carry::Play(actor, a_step.event) != Carry::Played::kNo;
				if (!a_step.animated && s_clipWarned.insert(a_step.event).second) {
					logger::info("[Undress] {} {}: '{}' {}. The step goes on without it (said once).", tracked.name, Hex(tracked.id), a_step.event,
						ArmorFade::HasEvent(actor, a_step.event) == 0 ? "is not in its behavior: Pandora has not been run with the OMR animations mod enabled" :
						                                                "is in its behavior, but could not play now");
				}
				return true;
			}

			void Playing(const Timeline::Step&, float a_delta)
			{
				if (actor->IsMoving()) {
					actor->StopMoving(a_delta);  // its AI may want to follow the player: not in the middle of a clip
				}
			}

			int Take(Timeline::Step& a_step)
			{
				const auto& settings = Settings::Get();
				if (a_step.basket ? a_step.place < 0 : (!a_step.animated || !settings.undressDrops)) {
					return -1;  // the basket is full, or nothing for the floor: the pieces just go
				}
				const auto in = [&](const std::string& a_key) { return std::ranges::find(a_step.keys, a_key) != a_step.keys.end(); };
				OMR::Drop::TakeRequest request;
				request.part     = a_step.part;
				request.toBasket = a_step.basket != 0;
				for (const auto& key : a_step.keys) {
					request.keys.push_back(DropKey(tracked, key));
				}
				const auto model = [&](const std::string& a_path) {
					if (!a_path.empty() && std::ranges::find(request.models, a_path) == request.models.end()) {
						request.models.push_back(a_path);
					}
				};
				const auto pieces = Gather(actor);
				// an item whose every shape is in this step, or off already, comes off as its ground model
				std::map<RE::FormID, bool> whole;
				int                        index = -1;
				for (const auto& piece : pieces) {
					const auto* definition = DefinitionFor(piece.armor, actor);
					auto&       all        = whole.try_emplace(piece.armor->GetFormID(), true).first->second;
					for (auto* geometry : piece.geometries) {
						if (!IsSkin(geometry)) {
							const auto key = UnitOf(piece, geometry, definition, index);
							all            = all && (in(key) || tracked.track.Hidden(key));
						}
					}
				}
				for (const auto& piece : pieces) {
					const auto* definition = DefinitionFor(piece.armor, actor);
					const auto  ground     = whole[piece.armor->GetFormID()] ? ArmorFade::GroundModelOf(piece.armor, actor) : std::string();
					for (auto* geometry : piece.geometries) {
						if (IsSkin(geometry) || !in(UnitOf(piece, geometry, definition, index))) {
							continue;
						}
						if (index >= 0 && request.file.empty()) {
							request.file = definition->file;  // (pieces of two armours in one step: the first one's size)
						}
						if (index >= 0 && !definition->components[static_cast<std::size_t>(index)].groundModel.empty()) {
							model(definition->components[static_cast<std::size_t>(index)].groundModel);
						} else if (!ground.empty()) {
							model(ground);
						} else if (settings.undressFrozenCopies || a_step.basket) {
							request.freeze.push_back(geometry);
						}
					}
				}
				const int id = request.freeze.empty() && request.models.empty() ? -1 : OMR::Drop::Take(actor, request);
				if (auto* form = id >= 0 && a_step.basket ? RE::TESForm::LookupByID(a_step.basket) : nullptr) {
					float let = 0.0f, next = 0.0f;
					if (Carry::Begin(actor, id, form->AsReference(), a_step.part, let, next)) {
						a_step.drop     = a_step.t + let;
						a_step.duration = (std::max)(a_step.duration, a_step.t + next);
					}
				}
				return id;
			}

			void Drop(const Timeline::Step& a_step)
			{
				auto* form   = a_step.basket ? RE::TESForm::LookupByID(a_step.basket) : nullptr;
				auto* basket = form ? form->AsReference() : nullptr;
				if (basket) {
					OMR::Drop::DropInto(actor, a_step.dropId, basket);
					Carry::LetGo(actor);
				} else {
					OMR::Drop::Drop(actor, a_step.dropId);
				}
			}

			void Shown(const std::string& a_key) { OMR::Drop::Shown(DropKey(tracked, a_key)); }
			void Idle()
			{
				if (Carry::EndPremade(actor)) {  // a play-once FNIS clip holds its last state
					actor->NotifyAnimationGraph("IdleForceDefaultState");
				}
			}
		};

		// ── the executor: claims -> wanted -> applied (visual) ──────────────────────────────────────────────────
		// a_seconds: since the last call. a_instant: no portal, no clip (a menu pauses the game, a fight, bActorAnimations = 0).
		void Apply(Tracked& a_tracked, RE::Actor* a_actor, float a_seconds, bool a_instant)
		{
			const auto wornBefore = a_tracked.worn;
			const auto pieces     = Gather(a_actor, &a_tracked.worn);
			struct Shape
			{
				RE::BSGeometry* geometry;
				std::string     unit;     // "": never hidden
				bool            counts;   // for "is the whole piece hidden"
			};
			struct Info
			{
				const Definitions::Definition* definition = nullptr;
				const Definitions::Component*  component  = nullptr;
				std::vector<RE::BSGeometry*>   geometries;
				std::set<RE::FormID>           armors;
				std::uint32_t                  slots = 0;
				bool                           click = false;  // the user's own choice in the menu: no wait
			};
			std::vector<std::vector<Shape>>       shapes(pieces.size());
			std::map<std::string, Timeline::Want> wants;
			std::map<std::string, Info>           infos;
			std::vector<std::string>              hidden;
			Spike(a_tracked, a_actor, pieces);
			const auto session = s_sessions.find(a_tracked.id);
			if (session != s_sessions.end() && a_tracked.worn != wornBefore) {
				session->second.realCheck = true;  // it wears something else than before
			}
			const auto real = [&](const Claims::Decision& a_decision) {
				if (a_decision.hide && a_decision.mode == Claims::Mode::kReal && (session == s_sessions.end() || a_decision.claimant != session->second.claimant) &&
					a_tracked.realNoted.insert(a_decision.claimant).second) {
					logger::info("[Actors] {} {}: {} asks for \"real\". Only baskets and scripts unequip NPCs; a rule hides.", a_tracked.name, Hex(a_tracked.id), a_decision.claimant);
				}
			};
			const Definitions::Definition* undressBy = nullptr;  // whose "undress" block times and orders the steps
			for (std::size_t p = 0; p < pieces.size(); ++p) {
				const auto&   piece = pieces[p];
				Claims::Piece facts;
				facts.form     = piece.armor->GetFormID();
				facts.slots    = piece.slots;
				facts.keywords = KeywordsOf(piece.armor);
				facts.part     = Claims::PartOf(piece.slots);
				const auto  whole      = a_tracked.book.For(facts);
				// 0.5.0 bManageHeadgear = 0: whatever asks for it, a helmet is another mod's
				const bool  leftAlone  = !Settings::Get().manageHeadgear && Definitions::IsHeadgear(piece.armor);
				const bool  wholeOff   = whole.decided && whole.hide && !leftAlone;
				const bool  bySession  = wholeOff && session != s_sessions.end() && whole.claimant == session->second.claimant;
				const auto* definition = DefinitionFor(piece.armor, a_actor);
				const auto  left       = LeftAlone(definition, piece);  // the hood of an outfit in one item
				undressBy              = undressBy ? undressBy : definition && definition->undress.set ? definition : nullptr;
				struct ComponentOff
				{
					bool hide    = false;
					bool session = false;  // because the undress session takes it
				};
				std::map<int, ComponentOff> componentOff;  // by component index
				real(whole);
				for (auto* geometry : piece.geometries) {
					const bool skin  = IsSkin(geometry);
					int        index = -1;
					const auto unit  = UnitOf(piece, geometry, definition, index);
					const bool alone = index >= 0 && left.contains(index);
					bool       off = false, own = false, taken = false;
					if (index >= 0 && !alone) {
						const auto [it, added] = componentOff.try_emplace(index);
						if (added) {
							const auto& component = definition->components[static_cast<std::size_t>(index)];
							const auto  decision  = a_tracked.book.For(Claims::Component{ definition->file, component.id, component.layer });
							it->second.hide       = decision.decided && decision.hide;
							it->second.session    = it->second.hide && session != s_sessions.end() && decision.claimant == session->second.claimant;
							infos[unit].click     = infos[unit].click || decision.claimant == "user";
							real(decision);
							if (it->second.hide && !wholeOff) {
								hidden.push_back(std::format("{} / {} ({})", definition->file, component.id, decision.claimant));
							}
						}
						off   = it->second.hide;
						taken = it->second.session;
						own   = off && (!taken || a_tracked.ownOff.contains(unit));
					}
					// skin shapes inside a piece that is off as a whole are SkinRestore's; skin of no component is never hidden
					const bool never = skin && (wholeOff || index < 0);
					shapes[p].push_back({ geometry, never ? std::string() : unit, !skin && (wholeOff || !alone) });
					if (skin && index < 0) {
						continue;
					}
					auto& info      = infos[unit];
					info.definition = index >= 0 ? definition : nullptr;
					info.component  = index >= 0 ? &definition->components[static_cast<std::size_t>(index)] : nullptr;
					info.slots     |= piece.slots;
					info.armors.insert(piece.armor->GetFormID());
					if (!skin) {
						info.geometries.push_back(geometry);
					}
					auto& want   = wants[unit];  // several pieces can share a component: hidden only where each of them says so
					const bool f = want.part.empty();
					want.part    = "?";
					want.hide    = (f || want.hide) && (wholeOff || off);
					want.own     = (f || want.own) && own;
					want.session = want.session || bySession || taken;
				}
				if (wholeOff) {
					hidden.push_back(std::format("{} ({})", Str(piece.armor->GetName()), whole.claimant));
				}
			}
			// how each one switches: looked up only for those that do now
			const auto& settings = Settings::Get();
			a_tracked.sessionOff.clear();
			for (auto& [key, want] : wants) {
				const auto& info = infos[key];
				const auto* unit = a_tracked.track.Find(key);
				want.session     = want.session && want.hide;
				if (want.session) {
					a_tracked.sessionOff.insert(key);
				}
				if (a_instant || (unit && unit->target == want.hide) || (!unit && !want.session)) {
					want.part = unit && !unit->part.empty() ? unit->part : "none";
					continue;
				}
				want.part = info.component ? ArmorFade::PartOf(*info.component, info.geometries, info.slots) : std::string(Claims::PartOf(info.slots));
				if (!info.definition || !info.component || (unit && unit->off)) {
					continue;
				}
				if (!want.session && !info.click) {
					const auto* delay = info.definition->DelayFor(*info.component, !want.hide, a_actor);
					want.wait         = delay ? (std::max)(delay->seconds, settings.switchDelay) : settings.switchDelay;
				}
				const auto& undress = info.definition->undress;
				want.undress        = want.hide && !info.click && settings.undress && undress.set && undress.On() &&
				               (undress.conditions.items.empty() ? undress.conditions.valid : undress.conditions.Evaluate(a_actor));
				if (const auto* t = settings.transitions ? info.definition->TransitionFor(*info.component, !want.hide) : nullptr) {
					want.transition = true;
					// no fade on NPCs: a piece goes when the portal is open, too
					want.delay = want.hide && t->art ? (std::max)(t->Delay(false), kPortalOpen) : t->Delay(!want.hide);
				}
			}
			// 0.5.4: put on again by the NPC while it lies in the basket: gone at once, without another clip (omr/Real unequips it)
			if (session != s_sessions.end() && Real::NpcHas(a_tracked.id)) {
				for (auto& [key, want] : wants) {
					if (want.hide && std::ranges::any_of(infos[key].armors, [&](RE::FormID a_item) { return Real::NpcHolds(a_tracked.id, a_item); })) {
						want.part       = "none";
						want.wait       = 0.0f;
						want.transition = false;
						want.undress    = false;
					}
				}
			}
			if (undressBy) {
				a_tracked.steps = undressBy->undress.steps;
			} else {
				a_tracked.steps.clear();
			}
			static const std::vector<std::string> kOrder{ "head", "hands", "feet", "top", "bottom" };
			const auto outcome = a_tracked.track.Apply(wants, a_seconds, a_instant, undressBy && !undressBy->undress.order.empty() ? undressBy->undress.order : kOrder);
			if (outcome.stop && Carry::Stop(a_actor)) {
				a_actor->NotifyAnimationGraph("IdleForceDefaultState");
			}
			for (const auto& key : outcome.gone) {
				if (const auto drop = DropKey(a_tracked, key); !Real::NpcKeeps(a_tracked.id, drop)) {  // (unequipped: nothing of it is worn, but it lies in the basket)
					Drop::Shown(drop);
				}
			}
			for (const auto& [key, shown] : outcome.transitions) {
				const auto& info = infos[key];
				if (const auto* t = info.definition ? info.definition->TransitionFor(*info.component, shown) : nullptr) {
					PlayPortal(a_tracked, a_actor, *t, std::format("{} {}", key, shown ? "shown" : "hidden"));
				}
			}
			// "onEquip": once the item's 3D is there, its shown components wait for the portal (kept while a menu pauses the game)
			for (auto it = s_equips.begin(); it != s_equips.end() && !a_instant;) {
				if (it->actor != a_tracked.id) {
					++it;
					continue;
				}
				std::vector<std::string>       keys;
				const Definitions::Definition* definition = nullptr;
				for (const auto& [key, info] : infos) {
					if (info.definition && info.armors.contains(it->item)) {
						definition = info.definition;
						keys.push_back(key);
					}
				}
				if (keys.empty()) {
					++it;  // not there yet
					continue;
				}
				const auto& t = definition->transitions.onEquip;
				if (t.set && !t.none && settings.transitions && session == s_sessions.end() && a_tracked.track.Equip(keys, t.Delay(true))) {
					PlayPortal(a_tracked, a_actor, t, definition->file + " equipped");
				}
				it = s_equips.erase(it);
			}

			// draw it: what the track says is hidden now
			std::set<RE::BSGeometry*>       off, seen;
			std::vector<SkinRestore::Piece> skinPieces;
			bool                            anyHidden = false, anyBody = false;  // (anyBody: a choice for a built-in body, omr/BodyChoice.h)
			for (std::size_t p = 0; p < pieces.size(); ++p) {
				const auto&                    piece      = pieces[p];
				const Definitions::Definition* definition = nullptr;
				std::size_t                    count = 0, gone = 0, sheer = 0;
				for (const auto& shape : shapes[p]) {
					seen.insert(shape.geometry);
					const bool hide = !shape.unit.empty() && a_tracked.track.Hidden(shape.unit);
					if (hide) {
						off.insert(shape.geometry);
					}
					const auto it = infos.find(shape.unit);
					if (shape.counts) {
						++count;
						gone += hide ? 1 : 0;
						sheer += !hide && it != infos.end() && it->second.component && ArmorFade::IsSheer(*it->second.component, shape.geometry) ? 1 : 0;
					}
					if (it != infos.end() && it->second.definition) {
						definition = it->second.definition;
					}
				}
				// 0.5.1: as for the player, the lace cuffs of a glove that came off do not hide the hand: without this the hand was
				// missing. Only for items without skin of their own; one that brings its own body keeps showing that.
				const bool pieceHidden = count > 0 && (gone == count || (gone > 0 && gone + sheer == count && !piece.hasSkin));
				anyHidden              = anyHidden || pieceHidden;
				skinPieces.push_back({ piece.armor, piece.hasSkin, piece.root, pieceHidden, piece.slots, definition ? definition->replaceArmorSkin && !definition->managesSkin : true, Bodies::For(piece.armor) });
				anyBody = anyBody || (piece.hasSkin && skinPieces.back().choice.Any());
			}
			// cull what is off, show again what this executor culled and is on again
			for (auto* geometry : off) {
				if (!a_tracked.culled.contains(geometry) && !geometry->GetAppCulled()) {  // (culled by its NIF or another mod: not ours)
					geometry->SetAppCulled(true);
					a_tracked.culled.emplace(geometry, RE::NiPointer<RE::BSGeometry>(geometry));
				}
			}
			for (auto it = a_tracked.culled.begin(); it != a_tracked.culled.end();) {
				if (!seen.contains(it->first)) {
					it = a_tracked.culled.erase(it);  // its piece is gone
				} else if (!off.contains(it->first)) {
					it->second->SetAppCulled(false);
					it = a_tracked.culled.erase(it);
				} else {
					++it;
				}
			}
			if (anyHidden || anyBody || SkinRestore::IsActive(a_tracked.id)) {
				SkinRestore::Update(a_actor, skinPieces);
				if (!anyHidden && !anyBody && !SkinRestore::IsActive(a_tracked.id)) {
					SkinRestore::Forget(a_tracked.id);
				}
			}
			std::string text;
			for (const auto& line : hidden) {
				text += (text.empty() ? "" : "; ") + line;
			}
			if (text != a_tracked.shown) {
				a_tracked.shown = text;
				logger::info("[Actors] {} {}: {}", a_tracked.name, Hex(a_tracked.id), text.empty() ? std::string("nothing hidden any more") : "hidden: " + text);
			}
			a_tracked.hidden = std::move(hidden);
		}

		// What a basket session takes off when it is not simply everything: worked out from what the actor wears, by component,
		// as the player's basket does it (ArmorFade). a_own: the actor's book without the session.
		std::vector<Claims::Claim> PickClaims(Tracked& a_tracked, RE::Actor* a_actor, Session& a_session, const Claims::Book& a_own)
		{
			struct Found
			{
				const Definitions::Definition* definition;
				const Definitions::Component*  component;
				std::vector<RE::BSGeometry*>   geometries;
				std::uint32_t                  slots = 0;
			};
			const auto                   pieces = Gather(a_actor);
			std::map<std::string, Found> units;
			bool                         limited = !a_session.armour;  // some armour's plan leaves something on
			// the keep list (omr/Keep.h) names single components, layers or parts: "everything" is no longer one claim
			const bool                   keepUnits = Keeper::HasUnits(false);
			for (const auto& piece : pieces) {
				const auto* definition = DefinitionFor(piece.armor, a_actor);
				if (!definition) {
					continue;
				}
				if (!Keeper::Item(piece.armor, false).empty()) {
					continue;  // the keep list: this whole item stays on, with every component
				}
				if (a_session.armour) {
					const auto [profile, added] = a_session.profiles.try_emplace(definition->file);
					if (added) {  // decided when the session meets the armour, and kept: walking on changes nothing
						const auto* found = definition->BasketProfileFor(a_actor);
						const auto  pick  = [](const Definitions::BasketPick& a_from) {
							Baskets::Pick to;
							to.set        = a_from.set;
							to.parts      = a_from.parts;
							to.layers     = a_from.layers;
							to.components = a_from.components;
							return to;
						};
						if (found) {
							profile->second = { pick(found->take), pick(found->keep) };
							if (a_session.realByArmour && found->realNpcs && Settings::Get().realUndressNpcs) {
								a_session.realFiles.insert(definition->file);
								a_session.mode = Claims::Mode::kReal;
							}
						}
						logger::info("[Actors] {} {}: {}: {}: comes off: {}.", a_tracked.name, Hex(a_tracked.id), definition->file,
							found ? std::format("basket profile '{}' ({})", found->id, found->name) : std::string("no basket profile applies"), Baskets::Describe(profile->second));
					}
					limited = limited || !profile->second.Everything();
				}
				const auto left = LeftAlone(definition, piece);
				for (auto* geometry : piece.geometries) {
					int        index = -1;
					const auto key   = UnitOf(piece, geometry, definition, index);
					if (index < 0 || left.contains(index)) {
						continue;
					}
					auto& unit      = units[key];
					unit.definition = definition;
					unit.component  = &definition->components[static_cast<std::size_t>(index)];
					unit.slots     |= piece.slots;
					if (!IsSkin(geometry)) {
						unit.geometries.push_back(geometry);
					}
				}
			}
			Claims::Claim claim;
			claim.tier = Claims::Tier::kBasket;
			claim.mode = a_session.mode;
			if (!limited && !keepUnits) {  // no armour it wears has a plan of its own here: everything
				claim.what.all = true;
				return { claim };
			}
			std::vector<Claims::Claim> claims;
			for (const auto& [key, unit] : units) {
				const auto& component = *unit.component;
				if (a_own.For(Claims::Component{ unit.definition->file, component.id, component.layer }).hide) {
					a_tracked.ownOff.insert(key);
				}
				const auto part = ArmorFade::PartOf(component, unit.geometries, unit.slots);
				const auto& what = a_session.armour ? a_session.profiles[unit.definition->file] : a_session.what;
				if (what.keep.Names(component.layer, component.id, part, unit.slots) || (keepUnits && !Keeper::Unit(component.layer, component.id, part, false).empty())) {
					a_session.keepUnits.insert(key);
				}
				if (part == "none" || component.forced >= 0 || !what.Takes(component.layer, component.id, part, unit.slots)) {
					continue;  // never comes off, the player's Always show / hide for this armour, or not asked for
				}
				if (keepUnits && !Keeper::Unit(component.layer, component.id, part, false).empty()) {
					continue;  // the keep list: this component, its layer or its part stays on
				}
				claim.what            = {};
				claim.what.definition = unit.definition->file;
				claim.what.component  = component.id;
				claims.push_back(claim);
			}
			// items without a definition go as a whole, by part or slot. An armour's own plan says nothing about them: with
			// such a plan they stay on, and when no plan applied (everything) they go, as before the keep list made this a list
			if (!a_session.armour || !limited) {
				for (const auto& piece : pieces) {
					if (!DefinitionFor(piece.armor, a_actor) && (a_session.armour || a_session.what.Takes({}, {}, Claims::PartOf(piece.slots), piece.slots))) {
						claim.what       = {};
						claim.what.forms = { piece.armor->GetFormID() };
						claims.push_back(claim);  // (a kept one is shown again by the keep claim, Evaluate)
					}
				}
			}
			return claims;
		}

		// ── claims of one actor, from everything that asks ──────────────────────────────────────────────────────
		void Evaluate(Tracked& a_tracked, RE::Actor* a_actor, float a_seconds)
		{
			Claims::Book book;
			// a_key: the rule-state key of the list (a file's index, or kOwnRules); a_name: the claimant's prefix
			const auto run = [&](const std::vector<Rule>& a_rules, std::size_t a_key, int a_priority, const std::string& a_category, const std::string& a_name) {
				for (std::size_t r = 0; r < a_rules.size(); ++r) {
					const auto& rule  = a_rules[r];
					auto&       state = a_tracked.rules[{ a_key, r }];
					if (rule.when.Evaluate(a_actor)) {
						state.held  += a_seconds;
						state.active = state.active || state.held >= rule.delay;
					} else {
						state = {};
					}
					if (!state.active) {
						continue;
					}
					std::vector<Claims::Claim> claims;
					for (const auto& action : rule.actions) {
						Claims::Claim claim;
						claim.tier      = Claims::Tier::kRule;
						claim.priority  = a_priority;
						claim.order     = (a_key == kOwnRules ? 0 : a_key * 1000) + r;
						claim.what      = action.what;
						claim.hide      = action.hide;
						claim.mode      = action.mode;
						claim.category  = a_category;
						claim.exclusive = rule.exclusive;
						claims.push_back(std::move(claim));
					}
					book.Set(a_name + "#" + rule.id, std::move(claims));
				}
			};
			for (std::size_t f = 0; f < s_files.size(); ++f) {
				const auto& file = s_files[f];
				if (!file.enabled || s_categoriesOff.contains(file.category) || !Matches(file.target, a_actor)) {
					continue;
				}
				run(file.rules, f, file.priority, file.category, "rule:" + file.file);
			}
			// managed by hand: its own rules (over every rule file), and the user's choices for it (over everything)
			if (const auto managed = s_managed.find(a_tracked.id); managed != s_managed.end()) {
				run(managed->second.rules, kOwnRules, kOwnPriority, "own", "own");
				if (auto claims = Managed::ChoiceClaims(managed->second.entry); !claims.empty()) {
					book.Set("user", std::move(claims));
				}
			}
			// the armour definitions of what it wears: each component's own state, the lowest tier
			std::set<const Definitions::Definition*> done;
			if (const auto& biped = a_actor->GetBiped(false); biped) {
				for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal && slot < 32; ++slot) {
					auto*       armor      = biped->objects[slot].item ? biped->objects[slot].item->As<RE::TESObjectARMO>() : nullptr;
					const auto* definition = armor && biped->objects[slot].partClone ? DefinitionFor(armor, a_actor) : nullptr;
					if (!definition || !done.insert(definition).second) {
						continue;
					}
					std::vector<Claims::Claim> claims;
					for (std::size_t c = 0; c < definition->components.size(); ++c) {
						const auto&   component = definition->components[c];
						Claims::Claim claim;
						claim.tier           = Claims::Tier::kDefinition;
						claim.priority       = definition->priority;
						claim.order          = c;
						claim.what.definition = definition->file;
						claim.what.component  = component.id;
						claim.hide           = !ComponentShown(*definition, component, a_actor);
						claims.push_back(std::move(claim));
					}
					book.Set("def:" + definition->file, std::move(claims));
				}
			}
			a_tracked.ownOff.clear();
			if (const auto it = s_sessions.find(a_tracked.id); it != s_sessions.end()) {
				auto claims = it->second.picks ? PickClaims(a_tracked, a_actor, it->second, book) : it->second.claims;
				// the keep list (omr/Keep.h): what it names stays on, whatever the session takes. One claim over the
				// session's own: the worn items it keeps as a whole, and, of the items without a definition, its parts.
				// (Its layers and components are left out in PickClaims. A script's Undress takes whole items and so
				// does not look at those two lists.)
				Claims::Claim keep;
				keep.tier     = Claims::Tier::kBasket;
				keep.priority = 2;  // above the take (0) and a basket config's own "keep" (1)
				keep.hide     = false;
				const auto keptParts = Keeper::Parts(false);
				if (const auto& biped = a_actor->GetBiped(false); biped) {
					for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal && slot < 32; ++slot) {
						auto* armor = biped->objects[slot].item ? biped->objects[slot].item->As<RE::TESObjectARMO>() : nullptr;
						if (!armor || !biped->objects[slot].partClone || std::ranges::find(keep.what.forms, armor->GetFormID()) != keep.what.forms.end()) {
							continue;
						}
						bool kept = !Keeper::Item(armor, false).empty() || it->second.released.contains(armor->GetFormID());
						if (!kept && !keptParts.empty() && !DefinitionFor(armor, a_actor)) {
							std::uint32_t slots = 0;  // every slot this item fills on the actor
							for (std::uint32_t other = 0; other < RE::BIPED_OBJECTS::kTotal && other < 32; ++other) {
								if (biped->objects[other].item == biped->objects[slot].item && biped->objects[other].partClone) {
									slots |= 1u << other;
								}
							}
							kept = std::ranges::find(keptParts, std::string(Claims::PartOf(slots))) != keptParts.end();
						}
						if (kept) {
							keep.what.forms.push_back(armor->GetFormID());
						}
					}
				}
				if (!keep.what.forms.empty()) {
					claims.push_back(std::move(keep));
				}
				book.Set(it->second.claimant, std::move(claims));
			}
			a_tracked.book = std::move(book);
		}

		// ── sessions (a basket, or the API) ─────────────────────────────────────────────────────────────────────
		void UpdateMirror()
		{
			const std::scoped_lock lock(s_mirror.lock);
			s_mirror.actors.clear();
			for (const auto& [id, session] : s_sessions) {
				s_mirror.actors[id] = { Real::NpcHas(id), session.basket };  // (what was done, not what was asked for)
			}
			if (s_player.undressed) {
				s_mirror.actors[kPlayer] = { s_player.real, s_player.basket };
			}
			s_mirror.baskets = s_book.List();
			s_mirror.groups  = s_book.Groups();
		}

		// a_play: it dresses with its clips; else (a fight, its end) at once
		void EndSession(RE::FormID a_actor, const char* a_why, bool a_play = false)
		{
			const auto it = s_sessions.find(a_actor);
			if (it == s_sessions.end()) {
				return;
			}
			const auto session = it->second;
			const auto done    = Done(a_actor);
			s_sessions.erase(it);
			if (session.basket) {
				s_book.Apply(Baskets::Verdict::kRedress, session.basket, a_actor);
			}
			auto* actor = Find(a_actor);
			logger::info("[Actors] {} {}: dressed again ({}){}.", NameOf(actor), Hex(a_actor), a_why, session.basket ? ", basket " + Hex(session.basket) + " is free" : std::string());
			if (actor) {
				SendEvent("OMR_RedressStart", actor, session.basket, done);
			}
			Real::NpcBack(a_actor, a_why);  // 0.5.4: from here on omr/Real sees to it, also when the NPC is not there
			if (const auto tracked = s_tracked.find(a_actor); tracked != s_tracked.end()) {
				tracked->second.dirty = true;
				tracked->second.quick = !a_play;
				tracked->second.places.clear();
				if (actor) {  // OMR_Redressed: when the last step has ended
					Carry::Anew(actor);
					tracked->second.redressing    = true;
					tracked->second.redressBasket = session.basket;
					tracked->second.redressMode   = done;
				}
				if (a_play && actor && PlaysClips()) {  // each item at the "pick" of its part's dress clip; without: at once
					std::map<std::string, std::vector<std::string>> parts;
					for (const auto& item : Real::NpcItems(a_actor)) {
						if (!item.part.empty()) {
							parts[item.part].push_back(item.key);
						}
					}
					tracked->second.track.Dress(std::move(parts), { "head", "hands", "feet", "top", "bottom" });
				}
			} else if (actor) {
				SendEvent("OMR_Redressed", actor, session.basket, done);
			}
			UpdateMirror();
		}

		// 0.5.4: the clips have ended. Every worn item of which nothing is left to see, and which this session took, is unequipped.
		// One with a piece still on stays equipped: its pieces are only hidden.
		void UnequipHidden(Tracked& a_tracked, RE::Actor* a_actor, Session& a_session)
		{
			struct Item
			{
				RE::TESObjectARMO*    armor = nullptr;
				std::string           on;             // a piece of it that is to be seen, or ""
				bool                  taken = false;  // the session took something of it
				std::string           part, file;
				std::uint32_t         slots = 0;
				std::set<std::string> keys;
				std::set<std::string> kept;           // 0.5.5: components to be seen that a "keep" names
			};
			std::map<RE::FormID, Item> items;
			for (const auto& piece : Gather(a_actor)) {
				const auto* definition = DefinitionFor(piece.armor, a_actor);
				auto&       item       = items[piece.armor->GetFormID()];
				item.armor             = piece.armor;
				item.slots            |= piece.slots;
				item.file              = definition ? definition->file : std::string();
				for (auto* geometry : piece.geometries) {
					if (IsSkin(geometry)) {
						continue;
					}
					int         index = -1;
					const auto  key   = UnitOf(piece, geometry, definition, index);
					const auto* unit  = a_tracked.track.Find(key);
					if ((!unit || !unit->hidden) && index >= 0 && a_session.keepUnits.contains(key) && Settings::Get().realKeepPieces) {
						item.kept.insert(definition->components[static_cast<std::size_t>(index)].id);
						continue;
					}
					if (!unit || !unit->hidden) {
						item.on = index >= 0 ? definition->components[static_cast<std::size_t>(index)].id : Str(geometry->name.c_str());
						item.on = item.on.empty() ? "a piece" : item.on;
						continue;
					}
					item.taken = item.taken || a_tracked.sessionOff.contains(key);  // (a hood its own rule hides anyway comes off too)
					if (unit->off) {
						item.keys.insert(DropKey(a_tracked, key));
						if (unit->part != "none" && (item.part.empty() || unit->part == "top")) {
							item.part = unit->part;
						}
					}
				}
			}
			for (auto& [id, item] : items) {
				if (!item.taken || a_session.realRefused.contains(id) || a_session.released.contains(id) || Real::NpcHolds(a_tracked.id, id) ||
					(a_session.realByArmour && !a_session.realFiles.contains(item.file))) {
					continue;
				}
				std::string              why = item.on.empty() ? std::string() : std::format("'{}' of it stays on", item.on);
				std::vector<std::string> kept(item.kept.begin(), item.kept.end());
				if (std::string no; why.empty() && !kept.empty() && !Underlayer::CanKeep(a_actor, item.armor, kept, no)) {
					why = std::format("'{}' of it stays on ({})", kept.front(), no);
				}
				// (no part: nothing of it was seen coming off, so it goes back on without a clip)
				if (!why.empty() || !Real::NpcTakeOff(a_actor, item.armor, a_session.claimant, item.keys.empty() ? std::string() : item.part.empty() ? std::string(Claims::PartOf(item.slots)) : item.part,
										{ item.keys.begin(), item.keys.end() }, kept, why)) {
					a_session.realRefused.insert(id);
					logger::info("[Real] {} {}: '{}' {} stays equipped, what came off is only hidden: {}.", a_tracked.name, Hex(a_tracked.id), Str(item.armor->GetName()), Hex(id), why);
					RE::DebugNotification(std::format("OMR: {}: {} stays equipped, {}.", a_tracked.name, Str(item.armor->GetName()), why).c_str());
				}
			}
			UpdateMirror();
		}

		// 0.5.4: what became of the items NPCs took off for real, or get back.
		void UpdateReal(float a_delta)
		{
			const auto news = Real::NpcUpdate(a_delta, [](RE::FormID a_actor, const std::string& a_key) {
				const auto tracked = s_tracked.find(a_actor);
				return tracked != s_tracked.end() && tracked->second.track.Holds(a_key);
			});
			for (const auto& entry : news) {
				using What         = Real::NpcNews::What;
				const auto session = s_sessions.find(entry.actor);
				const auto tracked = s_tracked.find(entry.actor);
				if (entry.what == What::kNotOff) {
					if (session != s_sessions.end()) {
						session->second.realRefused.insert(entry.item);  // hidden, and its copy lies in the basket: as with "visual"
					}
				} else if (entry.what != What::kOff) {
					for (const auto& key : entry.keys) {
						Drop::Shown(key);
					}
				}
				if (entry.what == What::kKeeps) {
					if (session != s_sessions.end()) {
						session->second.released.insert(entry.item);
					}
					const auto* item = RE::TESForm::LookupByID(entry.item);
					RE::DebugNotification(std::format("OMR: {} keeps putting {} back on. It stays on.", NameOf(Find(entry.actor)), item ? Str(item->GetName()) : "it").c_str());
				}
				if (tracked != s_tracked.end()) {
					tracked->second.dirty = true;
				}
			}
			if (!news.empty()) {
				UpdateMirror();
			}
		}

		void StartSession(RE::Actor* a_actor, Session a_session)
		{
			const auto id = a_actor->GetFormID();
			EndSession(id, "a new session starts", true);
			logger::info("[Actors] {} {}: undresses ({}, {}{}): {}", NameOf(a_actor), Hex(id), a_session.claimant, a_session.mode == Claims::Mode::kReal ? "real" : "visual",
				a_session.basket ? ", into basket " + Hex(a_session.basket) : std::string(), a_session.picks ? (a_session.armour ? std::string("as the armour's own basket plan says") : Baskets::Describe(a_session.what)) :
				a_session.claims.empty()                                                                                                                      ? std::string("nothing") :
																																								Claims::Describe(a_session.claims.front().what));
			SendEvent("OMR_UndressStart", a_actor, a_session.basket, a_session.mode);
			s_sessions[id] = std::move(a_session);
			s_scanIn       = 0;  // tracked on this tick
			if (const auto tracked = s_tracked.find(id); tracked != s_tracked.end()) {
				tracked->second.dirty      = true;
				tracked->second.quick      = false;
				tracked->second.redressing = false;
				Carry::Anew(a_actor);
			}
			UpdateMirror();
		}

		void OnBasket(RE::FormID a_basket, RE::FormID a_actor, bool a_commanded, bool a_api)
		{
			auto* actor  = Find(a_actor);
			auto* form   = RE::TESForm::LookupByID(a_basket);
			auto* basket = form ? form->AsReference() : nullptr;
			if (!basket || !BasketSpike::Anchored(a_basket)) {
				logger::info("[Actors] basket {}: not an anchored OMR basket; nothing done ({}).", Hex(a_basket), a_api ? "API" : "activation");
				return;
			}
			if (!Usable(actor)) {
				logger::info("[Actors] basket {}: actor {} cannot use it (no 3D, dead, a child, or the player: the player's own basket path is ArmorFade's).", Hex(a_basket), Hex(a_actor));
				return;
			}
			if (Real::NpcDressing(a_actor)) {
				logger::info("[Actors] basket {}: {} {} is still getting its things back on; nothing done.", Hex(a_basket), NameOf(actor), Hex(a_actor));
				return;
			}
			const auto decided = ConfigFor(basket, actor);
			const auto& config = decided.config;
			const auto verdict = s_book.Decide(a_basket, a_actor, a_commanded, config.access, ArmorFade::BasketHolds(a_basket));
			logger::info("[Actors] basket {} activated by {} {}{}: config '{}' -> {}.", Hex(a_basket), NameOf(actor), Hex(a_actor), a_commanded ? " (the player's command)" : a_api ? " (API)" : "",
				config.id, Baskets::VerdictName(verdict));
			switch (verdict) {
			case Baskets::Verdict::kAssignUndress:
			case Baskets::Verdict::kUndress:
				if (Real::NpcHas(a_actor)) {  // a script undressed it for real: what it wore comes back first
					EndSession(a_actor, "it was sent to a basket: it gets dressed first", true);
					break;
				}
				{
					s_book.Apply(verdict, a_basket, a_actor);
					const auto  asked = ModeFor(a_basket, true, decided);
					const bool  may   = Settings::Get().realUndressNpcs;
					Session     session;
					session.claimant        = "basket:" + Hex(a_basket);
					session.basket          = a_basket;
					session.mode            = asked.mode == 1 && may ? Claims::Mode::kReal : Claims::Mode::kVisual;
					session.realByArmour    = asked.mode < 0;
					logger::info("[Actors] basket {}: how NPCs undress: {} ({}){}.", Hex(a_basket), asked.mode < 0 ? "as each armour says" : asked.mode ? "real" : "visual", asked.by,
						asked.mode && !may ? "; bRealUndressNpcs = 0: visual" : "");
					session.armour          = decided.armour;
					session.what            = config.what;
					// by component when the config or an armour's plan picks, or when the keep list names single components,
					// layers or parts (taking "everything" as whole items would take those too)
					session.picks           = decided.armour || !config.what.Everything() || Keeper::HasUnits(false);
					session.claims          = Baskets::SessionClaims(config.what, session.mode);
					session.interruptCombat = config.interruptCombat;
					if (verdict == Baskets::Verdict::kAssignUndress) {
						SendEvent("OMR_BasketAssigned", actor, a_basket, session.mode);
						RE::DebugNotification(std::format("OMR: this basket is {}'s now.", NameOf(actor)).c_str());
					}
					StartSession(actor, std::move(session));
				}
				break;
			case Baskets::Verdict::kRedress:
				EndSession(a_actor, "its basket was used again", true);
				break;
			default:
				SendEvent("OMR_BasketBusy", actor, a_basket, Claims::Mode::kVisual);
				break;
			}
		}

		// ── the menu: who is near, and managing one by hand ─────────────────────────────────────────────────────
		void ScanNear(RE::PlayerCharacter* a_player)
		{
			struct Found
			{
				RE::Actor* actor;
				float      distance;
				bool       looked;
			};
			std::vector<Found> found;
			const auto         here = a_player->GetPosition();
			const auto         add  = [&](RE::Actor* a_actor) {
				if (!Usable(a_actor) || std::ranges::any_of(found, [&](const Found& a_found) { return a_found.actor == a_actor; })) {
					return;
				}
				found.push_back({ a_actor, here.GetDistance(a_actor->GetPosition()), a_actor->GetFormID() == s_lookedAt });
			};
			add(Find(s_lookedAt));  // the one under the crosshair first, also when it is not in the list below
			if (auto* lists = RE::ProcessLists::GetSingleton()) {
				for (auto& handle : lists->highActorHandles) {
					const auto pointer = handle.get();
					add(pointer.get());
				}
			}
			std::ranges::sort(found, [](const Found& a, const Found& b) { return a.looked != b.looked ? a.looked : a.distance < b.distance; });
			const auto total = found.size();
			if (found.size() > kNearbyMax) {
				found.resize(kNearbyMax);
			}
			s_nearby = nlohmann::json::array();
			for (const auto& entry : found) {
				const auto id = entry.actor->GetFormID();
				s_nearby.push_back({ { "id", Hex(id) }, { "name", NameOf(entry.actor) }, { "distance", static_cast<int>(entry.distance) }, { "looked", entry.looked },
					{ "managed", s_managed.contains(id) }, { "tracked", s_tracked.contains(id) }, { "temporary", entry.actor->IsDynamicForm() },
					{ "follower", entry.actor->IsPlayerTeammate() } });
			}
			logger::info("[Actors] who is near (the menu): {} actor(s) with 3D, {} listed{}.", total, found.size(), s_lookedAt && !found.empty() && found.front().looked ? ", the one under the crosshair first" : "");
		}

		void Manage(RE::FormID a_id, bool a_on)
		{
			if (a_on) {
				auto* actor = Find(a_id);
				if (!Usable(actor)) {
					logger::info("[Actors] manage {}: not possible (no 3D, dead, a child, or the player).", Hex(a_id));
					return;
				}
				if (s_managed.contains(a_id)) {
					return;
				}
				ManagedActor managed;
				managed.entry.id   = a_id;
				managed.entry.name = NameOf(actor);
				managed.entry.ref  = RefOf(a_id);
				if (managed.entry.ref.is_null()) {
					managed.entry.temporary = true;  // made by the game at run time: its id does not outlive the session
				}
				logger::info("[Actors] managed by hand now: {} {}{}.", managed.entry.name, Hex(a_id),
					managed.entry.temporary ? " (made by the game at run time: until the game closes, not written to User/Actors.json)" : "");
				const bool write = !managed.entry.temporary;
				s_managed[a_id]  = std::move(managed);
				if (write) {
					SaveManaged();
				}
			} else {
				const auto it = s_managed.find(a_id);
				if (it == s_managed.end()) {
					return;
				}
				const bool write = !it->second.entry.temporary;
				logger::info("[Actors] no longer managed by hand: {} {} (its choices and own rules are dropped).", it->second.entry.name, Hex(a_id));
				s_managed.erase(it);
				if (write) {
					SaveManaged();
				}
			}
			s_matchAge.erase(a_id);
			s_scanIn = 0;
			if (const auto it = s_tracked.find(a_id); it != s_tracked.end()) {
				it->second.dirty = true;
			}
		}

		// ── the menu: basket configs (Baskets/*.json) ───────────────────────────────────────────────────────────
		void ConfigNote(bool a_ok, const std::string& a_text, const std::string& a_id = {})
		{
			s_configNote = { { "n", ++s_configNotes }, { "ok", a_ok }, { "text", a_text }, { "id", a_id } };
			if (a_ok) {
				logger::info("[Actors] {} (the menu)", a_text);
			} else {
				logger::warn("[Actors] {} (the menu)", a_text);
			}
		}

		void ReadConfigsAgain()
		{
			LoadConfigs();
			Drop::Rearrange();  // "size" may have changed: seen at once in a basket that is in use
			for (const auto& problem : s_problems) {
				if (problem.starts_with("basket config ")) {
					logger::warn("[Actors] {}", problem);
				}
			}
		}

		void SaveConfig(const Command& a_command)
		{
			try {
				const auto     request = nlohmann::json::parse(a_command.text);
				const auto     edit    = request.value("config", nlohmann::json::object());
				auto           file    = request.value("file", std::string());
				nlohmann::json root    = nlohmann::json::object();
				std::error_code ec;
				std::filesystem::create_directories(kBasketFolder, ec);
				const std::filesystem::path folder(kBasketFolder);
				if (file.empty()) {  // a new one: never over a file that is there
					const auto stem = Baskets::FileStem(edit.value("name", std::string()));
					const auto taken = [&](const std::string& a_stem) {
						return std::filesystem::exists(folder / (a_stem + ".json"), ec) ||
						       std::ranges::any_of(s_configs, [&](const LoadedConfig& a_loaded) { return Claims::Lower(a_loaded.config.id) == Claims::Lower(a_stem); });
					};
					file = stem;
					for (int n = 2; taken(file); ++n) {
						file = std::format("{} {}", stem, n);
					}
					file += ".json";
				} else {
					const auto known = std::ranges::find_if(s_configs, [&](const LoadedConfig& a_loaded) { return a_loaded.config.file == file; });
					if (known == s_configs.end()) {
						ConfigNote(false, std::format("{} is not among the basket configs that were read; not saved", file));
						return;
					}
					std::ifstream in(folder / file);
					root = nlohmann::json::parse(in, nullptr, true, true);
					if (known->comments) {  // writing loses them: the file as it was stays next to it
						std::filesystem::copy_file(folder / file, folder / (file + ".bak"), std::filesystem::copy_options::skip_existing, ec);
					}
				}
				root = Baskets::EditConfig(std::move(root), edit);
				{
					std::ofstream out(folder / file, std::ios::trunc);
					if (out) {
						out << root.dump(2) << "\n";
						out.flush();
					}
					if (!out) {
						ConfigNote(false, std::format("{}/{} could not be written", kBasketFolder, file));
						return;
					}
				}
				ReadConfigsAgain();
				const auto made = std::ranges::find_if(s_configs, [&](const LoadedConfig& a_loaded) { return a_loaded.config.file == file; });
				if (made == s_configs.end()) {
					ConfigNote(false, std::format("{} was written but could not be read again", file));
					return;
				}
				if (BasketSpike::Anchored(a_command.a)) {
					s_book.Ensure(a_command.a).config = made->config.id;
					UpdateMirror();
				} else if (auto* group = a_command.number > 0 ? s_book.FindGroup(static_cast<std::uint32_t>(a_command.number)) : nullptr) {
					group->config = made->config.id;
					UpdateMirror();
				}
				ConfigNote(true, std::format("basket config {} saved: comes off: {}{}", file, Baskets::Describe(made->config.what),
									 made->config.size == 1.0f ? std::string() : std::format("; pieces {:.2f} times as big", made->config.size)), made->config.id);
			} catch (const std::exception& e) {
				ConfigNote(false, std::format("the basket config was not saved: {}", e.what()));
			}
		}

		void DeleteConfig(const std::string& a_file)
		{
			const auto known = std::ranges::find_if(s_configs, [&](const LoadedConfig& a_loaded) { return a_loaded.config.file == a_file; });
			if (known == s_configs.end()) {
				ConfigNote(false, std::format("{} is not among the basket configs that were read; not deleted", a_file));
				return;
			}
			const auto      id = known->config.id;
			std::error_code ec;
			if (!std::filesystem::remove(std::filesystem::path(kBasketFolder) / a_file, ec)) {
				ConfigNote(false, std::format("{} could not be deleted{}", a_file, ec ? ": " + ec.message() : std::string()));
				return;
			}
			ReadConfigsAgain();
			std::vector<RE::FormID> used;
			const bool              gone = std::ranges::none_of(s_configs, [&](const LoadedConfig& a_loaded) { return a_loaded.config.id == id; });  // (two files can share an id)
			for (const auto& basket : s_book.List()) {
				if (gone && s_book.ChoiceOf(basket.ref) == id) {
					used.push_back(basket.ref);
				}
			}
			for (const auto ref : used) {
				if (auto& entry = s_book.Ensure(ref); entry.config == id) {
					entry.config = Baskets::kAutomatic;
				}
			}
			for (const auto& group : s_book.Groups()) {
				if (gone && group.config == id) {
					s_book.FindGroup(group.id)->config = Baskets::kAutomatic;
				}
			}
			UpdateMirror();
			ConfigNote(true, std::format("basket config {} deleted{}", a_file, used.empty() ? std::string() : std::format("; {} basket(s) are on Automatic again", used.size())));
		}

		// a_who: "everyone", "player" or "npcs"; for a basket or a group
		template <class T>
		void SetHow(T& a_entry, const std::string& a_who, int a_mode)
		{
			if (a_who == "everyone" || a_who == "player") {
				a_entry.mode = static_cast<std::int8_t>(a_mode);
			}
			if (a_who == "everyone" || a_who == "npcs") {
				a_entry.npcMode = static_cast<std::int8_t>(a_mode);
			}
		}

		void Drain(RE::PlayerCharacter* a_player)
		{
			std::vector<Command> commands;
			{
				const std::scoped_lock lock(s_queueLock);
				commands.swap(s_queue);
			}
			for (auto& command : commands) {
				switch (command.kind) {
				case Command::Kind::kBasket:
					OnBasket(command.a, command.b, command.flag, false);
					break;
				case Command::Kind::kUseBasket:
					OnBasket(command.a, command.b, false, true);
					break;
				case Command::Kind::kUndress:
					if (auto* actor = Find(command.b); Usable(actor) && Real::NpcHas(command.b)) {
						EndSession(command.b, "a script undresses it anew: it gets dressed first", true);
						Push(std::move(command));  // asked again until that is done
					} else if (Usable(actor)) {
						Baskets::Selection what;
						what.take.parts = command.parts;
						what.take.set   = !command.parts.empty();
						Session session;
						session.claimant = "api";
						session.mode     = Claims::Lower(command.text) == "real" && Settings::Get().realUndressNpcs ? Claims::Mode::kReal : Claims::Mode::kVisual;
						session.claims   = Baskets::SessionClaims(what, session.mode);
						session.interruptCombat = false;  // the caller decides when it ends
						StartSession(actor, std::move(session));
					} else {
						logger::info("[Actors] API Undress: actor {} cannot be undressed (no 3D, dead, a child, or the player).", Hex(command.b));
					}
					break;
				case Command::Kind::kRedress:
					EndSession(command.b, "API Redress", true);
					break;
				case Command::Kind::kAssign:
					if (BasketSpike::Anchored(command.a)) {
						auto&      entry = s_book.Ensure(command.a);
						const auto old   = entry.owner;
						if (command.b) {
							for (const auto& other : s_book.List()) {
								if (other.owner == command.b && other.ref != command.a) {
									s_book.Ensure(other.ref).owner = 0;
								}
							}
						}
						s_book.Ensure(command.a).owner = command.b;
						logger::info("[Actors] basket {}: owner {} -> {} (API / menu).", Hex(command.a), Hex(old), Hex(command.b));
						if (auto* actor = Find(command.b)) {
							SendEvent("OMR_BasketAssigned", actor, command.a, Claims::Mode::kVisual);
						}
						UpdateMirror();
					}
					break;
				case Command::Kind::kBasketChoice:
					if (BasketSpike::Anchored(command.a)) {
						auto& entry = s_book.Ensure(command.a);
						if (command.text != "\x01") {
							entry.config = command.text;
						}
						if (command.number >= -1 && command.number <= 1) {
							entry.mode = static_cast<std::int8_t>(command.number);
						}
						logger::info("[Actors] basket {}: config '{}', mode {} (the menu). Kept in the save.", Hex(command.a), entry.config.empty() ? "(automatic)" : entry.config,
							entry.mode < 0 ? "the config's" : entry.mode == 1 ? "real" : "visual");
						Drop::Rearrange();
						UpdateMirror();
					}
					break;
				case Command::Kind::kBasketHow:
					if (BasketSpike::Anchored(command.a) && command.number >= -1 && command.number <= 1) {
						auto& entry = s_book.Ensure(command.a);
						SetHow(entry, command.text, command.number);
						logger::info("[Actors] basket {}: how you undress {}, NPCs {} (the menu; -1 its group or file, 0 visual, 1 real). Kept in the save.", Hex(command.a), entry.mode, entry.npcMode);
						UpdateMirror();
					}
					break;
				case Command::Kind::kRealBack:
					for (const auto id : Real::NpcActors()) {
						if (s_sessions.contains(id)) {
							EndSession(id, "everyone gets dressed (the menu)", true);
						} else {
							Real::NpcBack(id, "everyone gets dressed (the menu)");
						}
					}
					break;
				case Command::Kind::kBasketColour:
					if (BasketSpike::Anchored(command.a)) {
						s_book.Ensure(command.a).colour = Baskets::Colour(command.text);
						UpdateMirror();
					}
					break;
				case Command::Kind::kBasketGroup:
					if (BasketSpike::Anchored(command.a)) {
						const auto group = command.number == -1 ? s_book.AddGroup().id : static_cast<std::uint32_t>((std::max)(0, command.number));
						if (command.number == -1) {  // a new group starts with what this basket does
							auto* made    = s_book.FindGroup(group);
							made->config  = s_book.ChoiceOf(command.a);
							made->mode    = s_book.ModeOf(command.a, false);
							made->npcMode = s_book.ModeOf(command.a, true);
						}
						s_book.Join(command.a, group);
						const auto* in = s_book.FindGroup(group);
						logger::info("[Actors] basket {}: {} (the menu). Kept in the save.", Hex(command.a), in ? std::format("in the group '{}' now", in->name) : std::string("in no group now"));
						Drop::Rearrange();
						UpdateMirror();
					}
					break;
				case Command::Kind::kGroupSet:
					if (auto* group = s_book.FindGroup(static_cast<std::uint32_t>((std::max)(0, command.number))); group && command.parts.size() == 2) {
						const auto& value = command.parts[1];
						if (command.parts[0] == "name" && !value.empty()) {
							group->name = value;
						} else if (command.parts[0] == "colour") {
							group->colour = Baskets::Colour(value);
						} else if (command.parts[0] == "config" && value != Baskets::kAsGroup) {
							group->config = value;
							logger::info("[Actors] basket group '{}': config '{}' (the menu). Kept in the save.", group->name, value.empty() ? "(automatic)" : value);
							Drop::Rearrange();
						} else if (value == "-1" || value == "0" || value == "1") {
							SetHow(*group, command.parts[0], value == "1" ? 1 : value == "0" ? 0 : -1);
							logger::info("[Actors] basket group '{}': how you undress {}, NPCs {} (the menu). Kept in the save.", group->name, group->mode, group->npcMode);
						}
						UpdateMirror();
					}
					break;
				case Command::Kind::kGroupDelete:
					if (const auto* group = s_book.FindGroup(static_cast<std::uint32_t>((std::max)(0, command.number)))) {
						logger::info("[Actors] basket group '{}' deleted (the menu): its baskets go on as they were, each on its own.", group->name);
						s_book.RemoveGroup(group->id);
						UpdateMirror();
					}
					break;
				case Command::Kind::kBasketName:
					if (BasketSpike::Anchored(command.a)) {
						s_book.Ensure(command.a).name = command.text;
						logger::info("[Actors] basket {} is called '{}' now (the menu). Kept in the save.", Hex(command.a), command.text);
						UpdateMirror();
					}
					break;
				case Command::Kind::kBasketFree:
					if (!BasketSpike::Anchored(command.a)) {
						break;
					}
					if (ArmorFade::BasketHolds(command.a)) {
						RE::DebugNotification("OMR: your clothes are in that basket. Get dressed from it first.");
						break;
					}
					if (const auto* entry = s_book.Find(command.a); entry && entry->occupant) {
						EndSession(entry->occupant, "its basket was released in the menu", true);
					}
					BasketSpike::Release(command.a, "released in the menu");
					s_book.Remove(command.a);
					UpdateMirror();
					break;
				case Command::Kind::kConfigSave:
					SaveConfig(command);
					break;
				case Command::Kind::kConfigDelete:
					DeleteConfig(command.text);
					break;
				case Command::Kind::kDeath:
					EndSession(command.b, "it died");
					if (s_book.Forget(command.b)) {
						logger::info("[Actors] {} died: it owns no basket any more.", Hex(command.b));
						UpdateMirror();
					}
					{  // nothing is put back on a corpse: its things are in its inventory
						std::vector<std::string> keys;
						Real::NpcForget(command.b, &keys);
						for (const auto& key : keys) {
							Drop::Shown(key);
						}
					}
					if (const auto it = s_tracked.find(command.b); it != s_tracked.end()) {
						GiveBack(it->second, Find(command.b));
						Underlayer::Forget(command.b);
						s_tracked.erase(it);
					}
					break;
				case Command::Kind::kManage:
					Manage(command.b, command.flag);
					break;
				case Command::Kind::kChoice:
					if (const auto it = s_managed.find(command.b); it != s_managed.end() && command.parts.size() == 2) {
						if (Managed::SetChoice(it->second.entry, command.text, command.parts[0], command.parts[1], command.number)) {
							logger::info("[Actors] {} {}: {} {}{} -> {} (the menu).", it->second.entry.name, Hex(command.b), command.text, command.parts[0].empty() ? "" : command.parts[0] + " / ",
								command.parts[1], command.number < 0 ? "no choice" : command.number ? "always shown" : "always hidden");
							if (!it->second.entry.temporary) {
								SaveManaged();
							}
							if (const auto tracked = s_tracked.find(command.b); tracked != s_tracked.end()) {
								tracked->second.dirty = true;
							}
						}
					}
					break;
				case Command::Kind::kSelect:
					s_selected = command.b;
					break;
				case Command::Kind::kScanNear:
					ScanNear(a_player);
					break;
				case Command::Kind::kReload:
					s_problems.clear();
					Keeper::Load();
					LoadRules();
					LoadConfigs();
					LoadManaged();
					Drop::Rearrange();
					for (const auto& problem : s_problems) {
						logger::warn("[Actors] {}", problem);
					}
					for (auto& [id, tracked] : s_tracked) {
						tracked.rules.clear();  // the rules are new: none has held for any time
						tracked.dirty = true;
					}
					s_matchAge.clear();
					s_matched.clear();
					s_scanIn = 0;
					logger::info("[Actors] read again (the menu): {} rule file(s), {} basket config(s), {} actor(s) managed by hand.", s_files.size(), s_configs.size(), s_managed.size());
					break;
				case Command::Kind::kEquip:
					s_matchAge.erase(command.b);  // what it wears changed: ask again whether an armour definition is for it
					if (PlaysClips() && !s_sessions.contains(command.b) && !Real::Ours(command.b, command.a)) {  // (0.5.4: the basket's own doing: no portal)
						auto*       form       = RE::TESForm::LookupByID(command.a);
						auto*       armor      = form ? form->As<RE::TESObjectARMO>() : nullptr;
						auto*       actor      = armor ? Find(command.b) : nullptr;
						const auto  present    = s_near.find(command.b);
						const auto* definition = Usable(actor) && present != s_near.end() && present->second >= kNearFor ? DefinitionFor(armor, actor) : nullptr;
						if (definition && command.flag) {
							if (definition->transitions.onEquip.set && !definition->transitions.onEquip.none) {
								s_equips.push_back({ command.b, command.a, 0.0f });
							}
						} else if (const auto it = s_tracked.find(command.b); definition && it != s_tracked.end()) {
							std::erase_if(s_equips, [&](const Equip& a_equip) { return a_equip.actor == command.b && a_equip.item == command.a; });
							if (const auto& t = definition->transitions.onUnequip; t.set && !t.none) {
								PlayPortal(it->second, actor, t, definition->file + " unequipped");  // its 3D is gone already
							}
						}
					}
					if (const auto it = s_tracked.find(command.b); it != s_tracked.end()) {
						it->second.dirty = true;
						if (Settings::Get().actorSpikes) {
							auto* item = RE::TESForm::LookupByID(command.a);
							logger::info("[Actors][spike R1] {} {}: {} '{}' {:08X}{}", it->second.name, Hex(command.b), command.flag ? "equipped" : "unequipped", item ? Str(item->GetName()) : "?",
								command.a, s_sessions.contains(command.b) ? " (while undressed by OMR)" : "");
						}
					}
					break;
				default:
					if (const auto it = s_tracked.find(command.b); it != s_tracked.end()) {
						it->second.dirty = true;
					}
					break;
				}
			}
			if (!commands.empty()) {
				s_menuIn = 0;  // the menu's copy is made again at once
			}
		}

		// ── who is tracked ──────────────────────────────────────────────────────────────────────────────────────
		bool Wanted(RE::Actor* a_actor, float a_seconds)
		{
			const auto id = a_actor->GetFormID();
			if (s_sessions.contains(id) || s_managed.contains(id)) {
				return true;
			}
			auto& age = s_matchAge[id];
			age      -= a_seconds;
			if (age > 0.0f && std::ranges::none_of(s_equips, [&](const Equip& a_equip) { return a_equip.actor == id; })) {
				return s_matched[id];
			}
			age          = kMatchSeconds;
			bool matched = false;
			for (const auto& file : s_files) {
				if (file.enabled && !s_categoriesOff.contains(file.category) && Matches(file.target, a_actor)) {
					matched = true;
					break;
				}
			}
			if (!matched) {  // it wears an armour whose definition is for it
				if (const auto& biped = a_actor->GetBiped(false); biped) {
					for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal && slot < 32 && !matched; ++slot) {
						auto* armor = biped->objects[slot].item ? biped->objects[slot].item->As<RE::TESObjectARMO>() : nullptr;
						matched     = armor && biped->objects[slot].partClone && (DefinitionFor(armor, a_actor) || Bodies::For(armor).Any());
					}
				}
			}
			s_matched[id] = matched;
			return matched;
		}

		// Until 0.5.4 an entry could be saved under the wrong plugin (RefOf). It is this actor's when nobody has the id it names,
		// and the rest of the id and the name are the same: it is moved over, with its choices and rules.
		void RepairManaged(RE::Actor* a_actor)
		{
			const auto id = a_actor->GetFormID();
			if (id >= 0xFE000000 || s_managed.contains(id)) {
				return;
			}
			const auto it = std::ranges::find_if(s_managed, [&](const auto& a_entry) {
				return !a_entry.second.entry.temporary && a_entry.first < 0xFE000000 && ((a_entry.first ^ id) & 0xFFFFFF) == 0 && !RE::TESForm::LookupByID(a_entry.first) &&
				       a_entry.second.entry.name == NameOf(a_actor);
			});
			if (it == s_managed.end()) {
				return;
			}
			auto ref = RefOf(id);
			if (ref.is_null()) {
				return;
			}
			logger::info("[Actors] managed by hand: {} was saved as {}, but is {}: corrected.", it->second.entry.name, Hex(it->first), Hex(id));
			auto managed      = std::move(it->second);
			s_managed.erase(it);
			managed.entry.id  = id;
			managed.entry.ref = std::move(ref);
			s_managed[id]     = std::move(managed);
			SaveManaged();
			if (const auto tracked = s_tracked.find(id); tracked != s_tracked.end()) {
				tracked->second.dirty = true;
			}
		}

		void Scan(RE::PlayerCharacter* a_player, float a_seconds)
		{
			auto* lists = RE::ProcessLists::GetSingleton();
			if (!lists) {
				return;
			}
			struct Candidate
			{
				RE::Actor* actor;
				float      distance;
				bool       must;
			};
			std::vector<Candidate> candidates;
			std::set<RE::FormID>   present;
			const auto             here = a_player->GetPosition();
			for (auto& handle : lists->highActorHandles) {
				const auto pointer = handle.get();
				auto*      actor   = pointer.get();
				if (!Usable(actor)) {
					continue;
				}
				present.insert(actor->GetFormID());
				RepairManaged(actor);
				s_near[actor->GetFormID()] += a_seconds;
				const auto known = s_tracked.find(actor->GetFormID());
				const bool must  = s_sessions.contains(actor->GetFormID()) || s_managed.contains(actor->GetFormID()) ||
				                  (known != s_tracked.end() && (known->second.track.Busy() || known->second.redressing)) || Real::NpcHas(actor->GetFormID());  // it is still getting dressed
				if (must || Wanted(actor, a_seconds)) {
					candidates.push_back({ actor, here.GetDistance(actor->GetPosition()), must });
				}
			}
			std::ranges::sort(candidates, [](const Candidate& a, const Candidate& b) { return a.must != b.must ? a.must : a.distance < b.distance; });
			const int limit = Settings::Get().actorLimit;  // 0: everyone something applies to (the default)
			std::set<RE::FormID> keep;
			for (std::size_t i = 0; i < candidates.size(); ++i) {
				const auto& candidate = candidates[i];
				if (limit > 0 && !candidate.must && i >= static_cast<std::size_t>(limit)) {
					break;
				}
				const auto id = candidate.actor->GetFormID();
				keep.insert(id);
				auto [it, added] = s_tracked.try_emplace(id);
				it->second.distance = candidate.distance;
				if (added) {
					it->second.handle = candidate.actor->GetHandle();
					it->second.id     = id;
					it->second.name   = NameOf(candidate.actor);
					it->second.evalIn = kEvalSeconds * static_cast<float>(s_stagger++ % 5) / 5.0f;
					logger::info("[Actors] tracking {} {} ({:.0f} units away{}).", it->second.name, Hex(id), candidate.distance, candidate.actor->IsPlayerTeammate() ? ", follower" : "");
				}
			}
			for (auto it = s_tracked.begin(); it != s_tracked.end();) {
				if (keep.contains(it->first)) {
					++it;
					continue;
				}
				auto* actor = Find(it->first);
				const bool there = actor && actor->Is3DLoaded();
				logger::info("[Actors] no longer tracking {} {} ({}).", it->second.name, Hex(it->first),
					!there ? "its 3D is gone" : actor->IsDead() ? "dead" : "nothing applies to it any more");
				if (there) {
					GiveBack(it->second, actor);
				} else {
					SkinRestore::Forget(it->first);  // nothing to restore: the 3D it was applied to no longer exists
				}
				if (!there || (actor && actor->IsDead())) {
					EndSession(it->first, !there ? "its 3D was unloaded" : "it died");
				}
				Underlayer::Forget(it->first);  // an armour definition's own underlayers on it
				it = s_tracked.erase(it);
			}
			// a session whose actor is not even in the high-process list any more
			std::vector<RE::FormID> gone;
			for (const auto& [id, session] : s_sessions) {
				if (!keep.contains(id)) {
					gone.push_back(id);
				}
			}
			std::erase_if(s_near, [&](const auto& a_entry) { return !present.contains(a_entry.first); });
			for (auto it = s_matchAge.begin(); it != s_matchAge.end();) {  // everyone in every cell passes through here: keep only who is near
				if (!present.contains(it->first)) {
					s_matched.erase(it->first);
					it = s_matchAge.erase(it);
				} else {
					++it;
				}
			}
			for (const auto id : gone) {
				EndSession(id, "it is no longer near");
			}
			// a basket that is gone or released: its entry and its session go with it
			std::vector<RE::FormID> lost;
			for (const auto& basket : s_book.List()) {
				if (!BasketSpike::Anchored(basket.ref)) {
					lost.push_back(basket.ref);
				}
			}
			for (const auto ref : lost) {
				if (const auto* basket = s_book.Find(ref); basket && basket->occupant) {
					EndSession(basket->occupant, "its basket is gone");
				}
				logger::info("[Actors] basket {} is no longer anchored: its owner and choices are dropped.", Hex(ref));
				s_book.Remove(ref);
				UpdateMirror();
			}
			// where each one stands, while it can be asked (the menu names it also when it is not loaded)
			for (const auto ref : BasketSpike::AnchoredRefs()) {
				auto*       basket = BasketSpike::RefOf(ref);
				const auto* cell   = basket ? basket->GetParentCell() : nullptr;
				if (!cell) {
					continue;
				}
				const auto* location = basket->GetCurrentLocation();
				const auto* world    = cell->IsInteriorCell() ? nullptr : basket->GetWorldspace();
				auto        place    = Str(cell->GetName());
				for (const auto* name : { location ? location->GetName() : nullptr, world ? world->GetName() : nullptr }) {
					place = place.empty() ? Str(name) : place;
				}
				if (auto& entry = s_book.Ensure(ref); !place.empty() && entry.place != place) {
					entry.place = place;
				}
			}
		}

		// ── the menu's copy ─────────────────────────────────────────────────────────────────────────────────────
		void BuildMenu(RE::PlayerCharacter* a_player)
		{
			auto out        = nlohmann::json::object();
			out["on"]       = true;
			out["limit"]    = Settings::Get().actorLimit;
			out["folder"]   = kRuleFolder;
			out["userFile"] = kUserFile;
			auto problems   = s_problems;
			problems.insert(problems.end(), s_managedProblems.begin(), s_managedProblems.end());
			out["problems"] = problems;
			auto& files     = out["files"] = nlohmann::json::array();
			for (const auto& file : s_files) {
				auto j = nlohmann::json::object();
				j["file"]     = file.file;
				j["name"]     = file.name;
				j["category"] = file.category;
				j["priority"] = file.priority;
				j["enabled"]  = file.enabled && !s_categoriesOff.contains(file.category);
				j["scope"]    = ScopeName(file.target.scope);
				j["rules"]    = file.rules.size();
				j["problems"] = file.problems;
				files.push_back(std::move(j));
			}
			// everyone something applies to now (one line each), then who is managed by hand and not here
			auto& actors = out["actors"] = nlohmann::json::array();
			for (const auto& [id, tracked] : s_tracked) {
				const auto managed = s_managed.find(id);
				actors.push_back({ { "id", Hex(id) }, { "name", tracked.name }, { "distance", static_cast<int>(tracked.distance) }, { "hidden", tracked.hidden.size() },
					{ "managed", managed != s_managed.end() }, { "temporary", managed != s_managed.end() && managed->second.entry.temporary }, { "undressed", s_sessions.contains(id) },
					{ "here", true } });
			}
			for (const auto& [id, managed] : s_managed) {
				if (!s_tracked.contains(id)) {
					actors.push_back({ { "id", Hex(id) }, { "name", managed.entry.name }, { "distance", -1 }, { "hidden", 0 }, { "managed", true }, { "temporary", managed.entry.temporary },
						{ "undressed", false }, { "here", false } });
				}
			}
			// the one the page shows in detail
			out["selected"] = nullptr;
			const auto managed = s_managed.find(s_selected);
			if (const auto it = s_tracked.find(s_selected); it != s_tracked.end() || managed != s_managed.end()) {
				auto j         = nlohmann::json::object();
				j["id"]        = Hex(s_selected);
				j["name"]      = it != s_tracked.end() ? it->second.name : managed->second.entry.name;
				j["here"]      = it != s_tracked.end();
				j["managed"]   = managed != s_managed.end();
				j["temporary"] = managed != s_managed.end() && managed->second.entry.temporary;
				const auto choice = [&](const auto& a_map, const auto& a_key) {
					if (managed == s_managed.end()) {
						return -1;
					}
					const auto& map   = managed->second.entry.*a_map;
					const auto  found = map.find(a_key);
					return found == map.end() ? -1 : found->second ? 1 : 0;
				};
				auto& parts = j["parts"] = nlohmann::json::object();
				for (const char* part : { "head", "hands", "feet", "top", "bottom" }) {
					parts[part] = choice(&Managed::Entry::parts, std::string(part));
				}
				j["ownRules"]    = managed != s_managed.end() ? managed->second.rules.size() : static_cast<std::size_t>(0);
				j["ownProblems"] = managed != s_managed.end() ? managed->second.problems : std::vector<std::string>();
				auto& pieces      = j["pieces"] = nlohmann::json::array();
				auto& definitions = j["definitions"] = nlohmann::json::array();
				auto& claims      = j["claims"] = nlohmann::json::array();
				j["hidden"]       = it != s_tracked.end() ? it->second.hidden : std::vector<std::string>();
				auto* actor       = it != s_tracked.end() ? Find(s_selected) : nullptr;
				if (Usable(actor)) {
					std::set<const Definitions::Definition*> done;
					for (const auto& piece : Gather(actor)) {
						const auto* definition = DefinitionFor(piece.armor, actor);
						pieces.push_back({ { "name", Str(piece.armor->GetName()) }, { "part", Claims::PartOf(piece.slots) }, { "file", definition ? definition->file : std::string() } });
						if (!definition || !done.insert(definition).second) {
							continue;
						}
						auto d      = nlohmann::json::object();
						d["file"]   = definition->file;
						d["name"]   = definition->name;
						auto& layers = d["layers"] = nlohmann::json::array();
						for (const auto& layer : definition->layers) {
							layers.push_back({ { "id", layer.id }, { "name", layer.name.empty() ? layer.id : layer.name }, { "choice", choice(&Managed::Entry::layers, Managed::Key{ definition->file, layer.id }) } });
						}
						auto& components = d["components"] = nlohmann::json::array();
						const auto left = LeftAlone(definition, piece);
						for (std::size_t ci = 0; ci < definition->components.size(); ++ci) {
							const auto& component = definition->components[ci];
							const auto  decision  = it->second.book.For(Claims::Component{ definition->file, component.id, component.layer });
							components.push_back({ { "id", component.id }, { "layer", component.layer }, { "shown", !(decision.decided && decision.hide) || left.contains(static_cast<int>(ci)) },
								{ "by", decision.decided ? decision.claimant : std::string() }, { "choice", choice(&Managed::Entry::components, Managed::Key{ definition->file, component.id }) } });
						}
						definitions.push_back(std::move(d));
					}
				}
				if (it != s_tracked.end()) {
					if (const auto session = s_sessions.find(s_selected); session != s_sessions.end()) {
						j["session"] = { { "claimant", session->second.claimant }, { "basket", session->second.basket ? Hex(session->second.basket) : std::string() },
							{ "mode", Real::NpcHas(s_selected) ? "real" : "visual" } };
					}
					const auto& all = it->second.book.All();
					std::string last;
					for (std::size_t i = 0; i < all.size(); ++i) {
						const auto& claim = all[i];
						if (claim.tier == Claims::Tier::kDefinition) {
							if (claim.claimant != last) {  // one line per definition, not per component
								last = claim.claimant;
								claims.push_back({ { "claimant", claim.claimant }, { "tier", Claims::TierName(claim.tier) }, { "what", "its components, by its own rules" }, { "hide", false }, { "off", false } });
							}
							continue;
						}
						claims.push_back({ { "claimant", claim.claimant }, { "tier", Claims::TierName(claim.tier) }, { "what", Claims::Describe(claim.what) }, { "hide", claim.hide },
							{ "mode", claim.mode == Claims::Mode::kReal ? "real" : "visual" }, { "off", it->second.book.Suppressed(i) } });
					}
				}
				out["selected"] = std::move(j);
			}
			out["nearby"] = s_nearby;
			// the Baskets page
			auto& baskets = out["baskets"] = nlohmann::json::array();
			for (const auto ref : BasketSpike::AnchoredRefs()) {
				const auto* entry  = s_book.Find(ref);
				const auto  basket = entry ? *entry : Baskets::Basket{ ref };
				auto*       object = BasketSpike::RefOf(ref);
				auto*       owner  = Find(basket.owner);
				auto*       user   = Find(basket.occupant);
				const bool  here   = object && object->Get3D();
				baskets.push_back({ { "ref", Hex(ref) }, { "name", basket.name }, { "place", basket.place }, { "loaded", object != nullptr }, { "looked", ref == s_lookedBasket },
					{ "distance", here ? static_cast<int>(a_player->GetPosition().GetDistance(object->GetPosition())) : -1 }, { "config", basket.config }, { "mode", static_cast<int>(basket.mode) },
					{ "npcMode", static_cast<int>(basket.npcMode) }, { "colour", basket.colour }, { "group", basket.group },
					{ "owner", basket.owner ? NameOf(owner) : std::string() },
					{ "occupant", basket.occupant ? NameOf(user) : ArmorFade::BasketHolds(ref) ? NameOf(a_player) : std::string() }, { "yours", ArmorFade::BasketHolds(ref) } });
			}
			auto& groups = out["groups"] = nlohmann::json::array();
			for (const auto& group : s_book.Groups()) {
				groups.push_back({ { "id", group.id }, { "name", group.name }, { "colour", group.colour }, { "config", group.config }, { "mode", static_cast<int>(group.mode) },
					{ "npcMode", static_cast<int>(group.npcMode) } });
			}
			// 0.5.4: what NPCs really took off
			auto& off = out["real"] = nlohmann::json::array();
			for (const auto id : Real::NpcActors()) {
				for (const auto& item : Real::NpcItems(id)) {
					const auto* form = RE::TESForm::LookupByID(item.item);
					off.push_back({ { "who", NameOf(Find(id)) }, { "id", Hex(id) }, { "name", form ? Str(form->GetName()) : Hex(item.item) }, { "back", item.back } });
				}
			}
			out["basketFolder"] = kBasketFolder;
			out["configNote"]   = s_configNote;
			auto& configs       = out["configs"] = nlohmann::json::array();
			for (const auto& loaded : s_configs) {
				const auto& config = loaded.config;
				const auto  pick   = [](const Baskets::Pick& a_pick) {
					auto slots = nlohmann::json::array();
					for (int bit = 0; bit < 32; ++bit) {
						if (a_pick.slots & (1u << bit)) {
							slots.push_back(bit + 30);
						}
					}
					return nlohmann::json{ { "parts", a_pick.parts }, { "layers", a_pick.layers }, { "components", a_pick.components }, { "slots", slots } };
				};
				configs.push_back({ { "id", config.id }, { "name", config.name }, { "file", config.file }, { "mode", config.how.player == Claims::Mode::kReal ? "real" : "visual" },
					{ "npcMode", config.how.npcs == Claims::Mode::kReal ? "real" : "visual" }, { "access", config.access == Baskets::Access::kOwner ? "owner" : "anyone" }, { "auto", config.automatic }, { "combat", config.interruptCombat }, { "size", config.size }, { "take", pick(config.what.take) },
					{ "keep", pick(config.what.keep) }, { "match", config.match.is_object() && !config.match.empty() }, { "comments", loaded.comments } });
			}
			const std::scoped_lock lock(s_mirror.lock);
			s_mirror.menu = std::move(out);
		}

		// ── event sinks: hints only, through the queue ──────────────────────────────────────────────────────────
		struct EquipSink final : RE::BSTEventSink<RE::TESEquipEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent* a_event, RE::BSTEventSource<RE::TESEquipEvent>*) override
			{
				if (a_event && a_event->actor && !a_event->actor->IsPlayerRef()) {
					Command command;
					command.kind = Command::Kind::kEquip;
					command.a    = a_event->baseObject;
					command.b    = a_event->actor->GetFormID();
					command.flag = a_event->equipped;
					Push(std::move(command));
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		struct DeathSink final : RE::BSTEventSink<RE::TESDeathEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESDeathEvent* a_event, RE::BSTEventSource<RE::TESDeathEvent>*) override
			{
				if (a_event && a_event->actorDying && !a_event->actorDying->IsPlayerRef()) {
					Command command;
					command.kind = Command::Kind::kDeath;
					command.b    = a_event->actorDying->GetFormID();
					Push(std::move(command));
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		struct CombatSink final : RE::BSTEventSink<RE::TESCombatEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESCombatEvent* a_event, RE::BSTEventSource<RE::TESCombatEvent>*) override
			{
				if (a_event && a_event->actor) {
					Command command;
					command.kind = Command::Kind::kDirty;
					command.b    = a_event->actor->GetFormID();
					Push(std::move(command));
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		EquipSink  s_equipSink;
		DeathSink  s_deathSink;
		CombatSink s_combatSink;

		// ── Papyrus (script OMR): the natives only queue, the queries read the copy ─────────────────────────────
		namespace Papyrus
		{
			bool UseBasket(RE::StaticFunctionTag*, RE::TESObjectREFR* a_basket, RE::Actor* a_who)
			{
				if (!a_basket || !a_who) {
					return false;
				}
				Command command;
				command.kind = Command::Kind::kUseBasket;
				command.a    = a_basket->GetFormID();
				command.b    = a_who->GetFormID();
				Push(std::move(command));
				return true;
			}

			void Undress(RE::StaticFunctionTag*, RE::Actor* a_who, RE::BSFixedString a_mode, std::vector<RE::BSFixedString> a_parts)
			{
				if (!a_who) {
					return;
				}
				Command command;
				command.kind = Command::Kind::kUndress;
				command.b    = a_who->GetFormID();
				command.text = Str(a_mode.c_str());
				for (const auto& part : a_parts) {
					if (const auto word = Claims::Lower(Str(part.c_str())); !word.empty()) {
						command.parts.push_back(word);
					}
				}
				Push(std::move(command));
			}

			void Redress(RE::StaticFunctionTag*, RE::Actor* a_who)
			{
				if (a_who) {
					Command command;
					command.kind = Command::Kind::kRedress;
					command.b    = a_who->GetFormID();
					Push(std::move(command));
				}
			}

			bool IsUndressed(RE::StaticFunctionTag*, RE::Actor* a_who)
			{
				const std::scoped_lock lock(s_mirror.lock);
				return a_who && s_mirror.actors.contains(a_who->GetFormID());
			}

			RE::BSFixedString GetUndressMode(RE::StaticFunctionTag*, RE::Actor* a_who)
			{
				const std::scoped_lock lock(s_mirror.lock);
				const auto             it = a_who ? s_mirror.actors.find(a_who->GetFormID()) : s_mirror.actors.end();
				return it == s_mirror.actors.end() ? "" : it->second.real ? "real" : "visual";
			}

			bool AssignBasket(RE::StaticFunctionTag*, RE::TESObjectREFR* a_basket, RE::Actor* a_who)
			{
				if (!a_basket) {
					return false;
				}
				Command command;
				command.kind = Command::Kind::kAssign;
				command.a    = a_basket->GetFormID();
				command.b    = a_who ? a_who->GetFormID() : 0;  // None: the basket has no owner any more
				Push(std::move(command));
				return true;
			}

			RE::TESObjectREFR* GetAssignedBasket(RE::StaticFunctionTag*, RE::Actor* a_who)
			{
				RE::FormID ref = 0;
				{
					const std::scoped_lock lock(s_mirror.lock);
					for (const auto& basket : s_mirror.baskets) {
						if (a_who && basket.owner == a_who->GetFormID()) {
							ref = basket.ref;
						}
					}
				}
				auto* form = ref ? RE::TESForm::LookupByID(ref) : nullptr;
				return form ? form->AsReference() : nullptr;
			}

			RE::Actor* GetBasketOccupant(RE::StaticFunctionTag*, RE::TESObjectREFR* a_basket)
			{
				return a_basket ? Find(BasketOccupant(a_basket->GetFormID())) : nullptr;
			}

			bool Register(RE::BSScript::IVirtualMachine* a_vm)
			{
				a_vm->RegisterFunction("UseBasket", "OMR", UseBasket);
				a_vm->RegisterFunction("Undress", "OMR", Undress);
				a_vm->RegisterFunction("Redress", "OMR", Redress);
				a_vm->RegisterFunction("IsUndressed", "OMR", IsUndressed);
				a_vm->RegisterFunction("GetUndressMode", "OMR", GetUndressMode);
				a_vm->RegisterFunction("AssignBasket", "OMR", AssignBasket);
				a_vm->RegisterFunction("GetAssignedBasket", "OMR", GetAssignedBasket);
				a_vm->RegisterFunction("GetBasketOccupant", "OMR", GetBasketOccupant);
				logger::info("[Actors] Papyrus: 8 native functions registered on script OMR (they need Data/Scripts/OMR.pex, compiled from papyrus/OMR.psc).");
				return true;
			}
		}
	}

	// ── public ──────────────────────────────────────────────────────────────────────────────────────────────────
	bool Enabled()
	{
		return s_enabled;
	}

	void RegisterPapyrus()
	{
		if (!Settings::Get().actors) {
			return;
		}
		if (const auto* papyrus = SKSE::GetPapyrusInterface(); !papyrus || !papyrus->Register(Papyrus::Register)) {
			logger::warn("[Actors] the Papyrus functions could not be registered (no SKSE Papyrus interface).");
		}
	}

	void Install()
	{
		const auto& settings = Settings::Get();
		if (!settings.actors) {
			logger::info("[Actors] off (bActors = 0): only the player is managed, as in 0.4.4.");
			return;
		}
		s_problems.clear();
		s_categoriesOff.clear();
		std::string word;
		for (const char c : settings.actorCategoriesOff + ",") {
			if (c == ',' || c == ';' || c == ' ') {
				if (!word.empty()) {
					s_categoriesOff.insert(Claims::Lower(word));
				}
				word.clear();
			} else {
				word += c;
			}
		}
		LoadRules();
		LoadConfigs();
		LoadManaged();
		for (const auto& problem : s_problems) {
			logger::warn("[Actors] {}", problem);
		}
		std::size_t forAll = 0, playerOnly = 0, npcOnly = 0;
		for (const auto& definition : Definitions::All()) {
			(definition.appliesTo == Definitions::AppliesTo::kPlayer ? playerOnly : definition.appliesTo == Definitions::AppliesTo::kNpcs ? npcOnly : forAll) += 1;
		}
		if (auto* events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESEquipEvent>(&s_equipSink);
			events->AddEventSink<RE::TESDeathEvent>(&s_deathSink);
			events->AddEventSink<RE::TESCombatEvent>(&s_combatSink);
		}
		s_enabled = true;
		logger::info("[Actors] ON. Armour definitions: {} for everyone who wears the armour, {} for the player only, {} for other actors only. {} rule file(s) in '{}', "
					 "{} basket config(s) in '{}', {} actor(s) managed by hand ({}). Actors at once: {}; children never. "
					 "Backend: visual, {} (no fades, no texture sets, no physics files; a definition's own underlayers are worn). Real undressing of NPCs where a basket or script asks for it: {}. Spike lines: {}.",
			forAll, playerOnly, npcOnly, s_files.size(), kRuleFolder, s_configs.size(), kBasketFolder, s_managed.size(), kUserFile,
			settings.actorLimit > 0 ? std::format("the nearest {}", settings.actorLimit) : std::string("no limit"), settings.actorAnimations ? "with portals and undress clips" : "at once (bActorAnimations = 0)", settings.realUndressNpcs ? "on" : "off (bRealUndressNpcs = 0)", settings.actorSpikes ? "on" : "off");
		if (!settings.basketSpike) {
			logger::info("[Actors] baskets: bBasketSpike = 0, so no basket can be anchored; NPC baskets need it on.");
		}
	}

	void Tick(RE::PlayerCharacter* a_player, float a_delta, bool a_paused)
	{
		if (!s_enabled || !a_player) {
			return;
		}
		const auto  start = Clock::now();
		const float delta = a_paused ? 0.0f : std::clamp(a_delta, 0.0f, 0.1f);
		if (!a_paused) {
			auto* looked = BasketSpike::LookedAt();
			if (auto* actor = looked ? looked->As<RE::Actor>() : nullptr; actor && !actor->IsPlayerRef()) {
				s_lookedAt = actor->GetFormID();  // kept while nothing else is looked at: the menu asks after the fact
			} else if (looked && BasketSpike::Anchored(looked->GetFormID())) {
				s_lookedBasket = looked->GetFormID();
			}
		}
		Drain(a_player);
		std::erase_if(s_equips, [](const Equip& a_equip) { return a_equip.age > kEquipWait; });
		for (auto& equip : s_equips) {
			equip.age += delta;
		}
		s_sinceScan += delta;
		if (!s_equips.empty() && !a_paused) {
			s_scanIn = (std::min)(s_scanIn, 3);  // whoever put it on may not be tracked yet
		}
		if (--s_scanIn <= 0) {
			s_scanIn = kScanFrames;
			Scan(a_player, s_sinceScan);
			s_sinceScan = 0.0f;
		}
		const bool playerFights = a_player->IsInCombat();
		for (auto& [id, tracked] : s_tracked) {
			const auto pointer = tracked.handle.get();
			auto*      actor   = pointer ? pointer->As<RE::Actor>() : nullptr;
			if (!Usable(actor)) {
				s_scanIn = 0;  // the next scan lets go of it
				continue;
			}
			// safety: a session ends when its actor (or, for a follower, the player) fights, or it goes down
			if (const auto session = s_sessions.find(id); !a_paused && session != s_sessions.end() && session->second.interruptCombat) {
				const bool down = actor->AsActorState()->IsBleedingOut();
				if (down || actor->IsInCombat() || (playerFights && actor->IsPlayerTeammate())) {
					EndSession(id, down ? "it went down" : "combat");
				}
			}
			tracked.evalIn     -= delta;
			tracked.sinceApply += delta;
			for (auto& [art, cooldown] : tracked.artCooldown) {
				cooldown -= delta;
			}
			if (!tracked.dirty && WornHash(actor) != tracked.worn) {
				tracked.dirty = true;  // it put something on or took something off
			}
			// the portals and steps that run: every frame, before the rules are asked again
			bool moved = false;
			if (!a_paused && tracked.track.Busy()) {
				StepHost host{ tracked, actor };
				moved = tracked.track.Advance(delta, host);
			}
			if (tracked.dirty || tracked.evalIn <= 0.0f || moved) {
				if (tracked.dirty || tracked.evalIn <= 0.0f) {
					const float waited = (std::max)(0.0f, kEvalSeconds - tracked.evalIn);
					tracked.evalIn     = kEvalSeconds;
					tracked.dirty      = false;
					Evaluate(tracked, actor, waited);
				}
				Apply(tracked, actor, tracked.sinceApply, a_paused || tracked.quick || !PlaysClips());
				tracked.sinceApply = 0.0f;
				tracked.quick      = false;
			}
			if (tracked.track.Steps().empty()) {  // applied, and the last clip has ended: scenes may go on
				if (const auto session = s_sessions.find(id); session != s_sessions.end()) {
					if (!a_paused && session->second.mode == Claims::Mode::kReal && std::exchange(session->second.realCheck, false)) {
						UnequipHidden(tracked, actor, session->second);
					}
					if (!session->second.announced && !Real::NpcWaiting(id)) {
						session->second.announced = true;
						SendEvent("OMR_Undressed", actor, session->second.basket, Done(id));
					}
				} else if (tracked.redressing && !Real::NpcHas(id)) {
					tracked.redressing = false;
					SendEvent("OMR_Redressed", actor, tracked.redressBasket, tracked.redressMode);
				}
			}
		}
		if (!a_paused) {
			UpdateReal(delta);
		}
		// an armour definition's own underlayers, for everyone managed (after what is hidden has been applied: they
		// follow what is drawn)
		for (auto& [id, tracked] : s_tracked) {
			const auto pointer = tracked.handle.get();
			if (auto* actor = pointer ? pointer->As<RE::Actor>() : nullptr; Usable(actor)) {
				Underlayer::TickActor(actor);
			}
		}
		if (Menu::IsOpen() && --s_menuIn <= 0) {
			s_menuIn = kMenuFrames;
			BuildMenu(a_player);
		}
		if (a_paused) {
			return;  // (the cost line counts running frames only)
		}
		s_costMs += std::chrono::duration<double, std::milli>(Clock::now() - start).count();
		if (++s_costTicks >= 1800) {
			if (Settings::Get().actorSpikes) {
				logger::info("[Actors][spike cost] {} tracked actor(s): {:.3f} ms per frame on average over {} frames.", s_tracked.size(), s_costMs / s_costTicks, s_costTicks);
			}
			s_costMs    = 0.0;
			s_costTicks = 0;
		}
	}

	void OnGameLoaded()
	{
		// every 3D is new: nothing to give back (SkinRestore::Reset has dropped its side already)
		for (auto& [id, tracked] : s_tracked) {
			tracked.culled.clear();
		}
		Underlayer::ForgetOthers("a save was loaded");
		s_tracked.clear();
		s_sessions.clear();
		s_matchAge.clear();
		s_matched.clear();
		s_near.clear();
		s_equips.clear();
		s_clipWarned.clear();
		s_sinceScan = 0.0f;
		s_spikeMaterial.clear();
		s_nearby   = nlohmann::json::array();
		s_selected = 0;
		s_lookedAt = 0;
		s_lookedBasket = 0;
		for (auto it = s_managed.begin(); it != s_managed.end();) {
			it = it->second.entry.temporary ? s_managed.erase(it) : std::next(it);  // run-time ids mean someone else in another save
		}
		s_scanIn = 0;
		for (const auto& basket : s_book.List()) {
			s_book.Ensure(basket.ref).occupant = 0;  // visual sessions are not kept across a load
		}
		{
			const std::scoped_lock lock(s_queueLock);
			s_queue.clear();
		}
		if (s_enabled) {
			UpdateMirror();
		}
	}

	void Save(SKSE::SerializationInterface* a_intf)
	{
		if (!a_intf) {
			return;
		}
		// the ledger first, and with bActors = 0 too: 0.5.3, what the player really took off (omr/Real)
		auto       ledger = Real::NpcLedger();
		const auto npcs   = ledger.size();
		if (auto own = Real::Ledger(); !own.empty()) {
			ledger[kPlayer] = std::move(own);
		}
		if (!ledger.empty()) {
			const auto bytes = Baskets::EncodeLedger(ledger);
			const bool ok    = a_intf->OpenRecord(kLedgerRecord, Baskets::kLedgerVersion) && a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()));
			const auto mine  = ledger.find(kPlayer);
			logger::info("[Actors] save: the ledger (LEDG): {} item(s) of the player in baskets, {} NPC(s) with items off -> {}", mine != ledger.end() ? mine->second.size() : 0, npcs, ok);
		}
		if (!s_enabled) {
			return;
		}
		if (!s_book.List().empty() || !s_book.Groups().empty()) {
			const auto bytes = Baskets::EncodeBook(s_book.List(), {}, s_book.Groups());  // no occupant is written: after a load every NPC gets dressed, a really undressed one from the ledger
			const bool ok    = a_intf->OpenRecord(kBookRecord, Baskets::kBookVersion) && a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()));
			logger::info("[Actors] save: {} basket(s) with their config, mode and owner, {} group(s), written to the co-save (BSK2) -> {}", s_book.List().size(), s_book.Groups().size(), ok);
		}
	}

	bool LoadRecord(SKSE::SerializationInterface* a_intf, std::uint32_t a_type, std::uint32_t a_version, std::uint32_t a_length)
	{
		if (a_type != kBookRecord && a_type != kLedgerRecord) {
			return false;
		}
		std::vector<std::uint8_t> bytes(a_length);
		if (a_length && a_intf->ReadRecordData(bytes.data(), a_length) != a_length) {
			logger::error("[Actors] load: co-save record {:08X} could not be read whole; ignored.", a_type);
			return true;
		}
		const auto resolve = [&](RE::FormID a_saved) {
			RE::FormID now = 0;
			return a_saved && a_intf->ResolveFormID(a_saved, now) ? now : 0u;
		};
		if (a_type == kBookRecord) {
			std::vector<Baskets::Basket> list;
			std::vector<Baskets::Group>  groups;
			if (!Baskets::DecodeBook(bytes.data(), bytes.size(), a_version, list, &groups)) {
				logger::error("[Actors] load: the basket record (BSK2 v{}) is damaged or from a newer OMR; baskets start without owners and choices.", a_version);
				return true;
			}
			std::vector<Baskets::Basket> kept;
			for (auto& basket : list) {
				basket.ref      = resolve(basket.ref);
				basket.owner    = resolve(basket.owner);
				basket.occupant = 0;
				if (basket.ref) {
					kept.push_back(std::move(basket));
				}
			}
			logger::info("[Actors] load: {} basket(s) with their config, mode and owner, {} group(s), read from the co-save ({} could not be resolved).", kept.size(), groups.size(), list.size() - kept.size());
			s_book.Set(std::move(kept), std::move(groups));
		} else {
			Baskets::Ledger ledger;
			if (!Baskets::DecodeLedger(bytes.data(), bytes.size(), a_version, ledger)) {
				logger::error("[Actors] load: the ledger record (LEDG v{}) is damaged or from a newer OMR; ignored.", a_version);
				return true;
			}
			Baskets::Ledger resolved;
			for (auto& [actor, entries] : ledger) {
				const auto now = resolve(actor);
				for (auto& entry : entries) {
					entry.item    = resolve(entry.item);
					entry.enchant = entry.enchant ? resolve(entry.enchant) : 0;
					if (const auto basket = Baskets::BasketOf(entry.claimant)) {
						entry.claimant = std::format("basket:{:08X}", resolve(basket));
					}
				}
				std::erase_if(entries, [](const Baskets::LedgerEntry& a_entry) { return a_entry.item == 0; });
				if (now && !entries.empty()) {
					resolved[now] = std::move(entries);
				}
			}
			std::vector<Baskets::LedgerEntry> own;
			if (const auto mine = resolved.find(kPlayer); mine != resolved.end()) {
				own = std::move(mine->second);
				resolved.erase(mine);
			}
			logger::info("[Actors] load: the ledger (LEDG): {} item(s) the player took off for real; {} NPC(s) that get dressed as soon as they are there.", own.size(), resolved.size());
			Real::SetLedger(std::move(own));
			Real::SetNpcLedger(resolved);
		}
		if (s_enabled) {
			UpdateMirror();
		}
		return true;
	}

	void Revert()
	{
		s_book.Clear();
		Real::Clear();
		s_player = {};
		s_sessions.clear();
		if (s_enabled) {
			UpdateMirror();
		}
	}

	void BasketActivated(RE::FormID a_basket, RE::FormID a_actor, bool a_commanded)
	{
		Command command;
		command.kind = Command::Kind::kBasket;
		command.a    = a_basket;
		command.b    = a_actor;
		command.flag = a_commanded;
		Push(std::move(command));
	}

	std::optional<BasketTakes> TakesFor(RE::TESObjectREFR* a_basket, RE::Actor* a_actor)
	{
		if (!s_enabled || !a_basket) {
			return std::nullopt;
		}
		const auto decided = ConfigFor(a_basket, a_actor);
		if (decided.armour) {
			return std::nullopt;
		}
		return BasketTakes{ decided.config.name, decided.config.what };
	}

	int PlayerMode(RE::TESObjectREFR* a_basket, RE::Actor* a_player)
	{
		if (!s_enabled || !a_basket) {
			return -1;
		}
		return ModeFor(a_basket->GetFormID(), false, ConfigFor(a_basket, a_player)).mode;
	}

	void PlayerUndress(const char* a_event, bool a_undressed, RE::FormID a_basket, bool a_real)
	{
		if (!s_enabled) {
			return;
		}
		s_player = { a_undressed, a_real, a_basket };
		UpdateMirror();
		if (a_event) {
			SendEvent(a_event, RE::PlayerCharacter::GetSingleton(), a_basket, a_real ? Claims::Mode::kReal : Claims::Mode::kVisual);
		}
	}

	float BasketSize(RE::TESObjectREFR* a_basket, RE::Actor* a_who)
	{
		return s_enabled && a_basket && a_who ? ConfigFor(a_basket, a_who).config.size : 1.0f;
	}

	std::string BasketLabel(RE::FormID a_basket)
	{
		const std::scoped_lock lock(s_mirror.lock);
		const auto             it = std::ranges::find_if(s_mirror.baskets, [&](const Baskets::Basket& a_entry) { return a_entry.ref == a_basket; });
		if (it == s_mirror.baskets.end() || !it->name.empty()) {
			return it == s_mirror.baskets.end() ? std::string() : it->name;
		}
		const auto group = std::ranges::find_if(s_mirror.groups, [&](const Baskets::Group& a_entry) { return it->group && a_entry.id == it->group; });
		return group == s_mirror.groups.end() ? std::string() : group->name;
	}

	RE::FormID BasketOccupant(RE::FormID a_basket)
	{
		const std::scoped_lock lock(s_mirror.lock);
		for (const auto& basket : s_mirror.baskets) {
			if (basket.ref == a_basket) {
				return basket.occupant;
			}
		}
		return 0;
	}

	nlohmann::json MenuState()
	{
		if (!s_enabled) {
			return { { "on", false } };
		}
		const std::scoped_lock lock(s_mirror.lock);
		return s_mirror.menu.is_object() && s_mirror.menu.contains("on") ? s_mirror.menu : nlohmann::json{ { "on", true }, { "waiting", true } };
	}

	bool MenuCommand(const nlohmann::json& a_command, nlohmann::json& a_replies)
	{
		const auto cmd = a_command.value("cmd", std::string());
		if (!cmd.starts_with("actor")) {
			return false;
		}
		if (!s_enabled) {
			return true;
		}
		const auto hex = [&](const char* a_key) -> RE::FormID {
			try {
				const auto it = a_command.find(a_key);
				return it != a_command.end() && it->is_string() ? static_cast<RE::FormID>(std::stoul(it->get<std::string>(), nullptr, 16)) : 0;
			} catch (...) {
				return 0;
			}
		};
		const auto text = [&](const char* a_key) {
			const auto it = a_command.find(a_key);
			return it != a_command.end() && it->is_string() ? it->get<std::string>() : std::string();
		};
		const auto number = [&](const char* a_key, int a_else) {
			const auto it = a_command.find(a_key);
			return it != a_command.end() && it->is_number_integer() ? it->get<int>() : a_else;
		};
		Command command;
		command.a = hex("basket");
		command.b = hex("id");
		if (cmd == "actorBasketMode" || cmd == "actorBasketConfig") {
			command.kind   = Command::Kind::kBasketChoice;
			command.text   = cmd == "actorBasketConfig" ? a_command.value("config", std::string()) : std::string("\x01");  // \x01: leave the config
			command.number = cmd == "actorBasketMode" ? a_command.value("mode", -1) : -2;
		} else if (cmd == "actorBasketUndress") {  // 0.5.4 (a name of its own: an older OMR ignores it, and does not take "npcs" for the player)
			command.kind   = Command::Kind::kBasketHow;
			command.text   = text("who");
			command.number = number("mode", -2);
		} else if (cmd == "actorRealBack") {
			command.kind = Command::Kind::kRealBack;
		} else if (cmd == "actorBasketName") {
			command.kind = Command::Kind::kBasketName;
			command.text = Baskets::Clip(text("name"), 120);
		} else if (cmd == "actorBasketColour") {
			command.kind = Command::Kind::kBasketColour;
			command.text = text("colour");
		} else if (cmd == "actorBasketGroup") {
			command.kind   = Command::Kind::kBasketGroup;
			command.number = number("group", 0);
		} else if (cmd == "actorGroupSet") {
			command.kind   = Command::Kind::kGroupSet;
			command.number = number("group", 0);
			command.parts  = { text("field"), Baskets::Clip(text("value"), 120) };
		} else if (cmd == "actorGroupDelete") {
			command.kind   = Command::Kind::kGroupDelete;
			command.number = number("group", 0);
		} else if (cmd == "actorBasketFree") {
			command.kind = Command::Kind::kBasketFree;
		} else if (cmd == "actorConfigSave") {
			command.kind   = Command::Kind::kConfigSave;
			command.number = number("group", 0);
			command.text = nlohmann::json{ { "file", text("file") }, { "config", a_command.value("config", nlohmann::json::object()) } }.dump();
		} else if (cmd == "actorConfigDelete") {
			command.kind = Command::Kind::kConfigDelete;
			command.text = text("file");
		} else if (cmd == "actorBasketRelease") {
			command.kind = Command::Kind::kAssign;  // owner 0
			command.b    = 0;
		} else if (cmd == "actorScan") {
			command.kind = Command::Kind::kScanNear;
		} else if (cmd == "actorSelect") {
			command.kind = Command::Kind::kSelect;
		} else if (cmd == "actorManage" && command.b) {
			command.kind = Command::Kind::kManage;
			const auto on = a_command.find("on");
			command.flag  = on == a_command.end() || !on->is_boolean() || on->get<bool>();
		} else if (cmd == "actorChoice" && command.b) {
			command.kind   = Command::Kind::kChoice;
			command.text   = text("kind");
			command.parts  = { text("file"), text("key") };
			const auto it  = a_command.find("value");
			command.number = it != a_command.end() && it->is_number_integer() ? std::clamp(it->get<int>(), -1, 1) : -1;
		} else if (cmd == "actorReload") {
			command.kind = Command::Kind::kReload;
		} else {
			return true;  // an "actor..." command this build does not know
		}
		Push(std::move(command));
		a_replies.push_back({ { "type", "actorChanged" }, { "what", cmd }, { "basket", text("basket") }, { "id", text("id") } });
		return true;
	}
}
