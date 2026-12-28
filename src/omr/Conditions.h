#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

// Conditions, evaluated by OMR itself (no OAR dependency; OAR's API cannot evaluate its conditions for other plugins).
//
// 1. OAR conditions, same names and the same JSON as OAR's config.json:
//      { "condition": "IsSneaking", "requiredVersion": "1.0.0.0", "negated": false, "disabled": false }
//      { "condition": "HasKeyword", "Keyword": { "editorID": "ActorTypeNPC" } }
//      { "condition": "IsRace", "Race": { "pluginName": "Skyrim.esm", "formID": "13746" } }
//      { "condition": "Level", "Comparison": ">=", "Numeric value": { "value": 20 } }
//      { "condition": "OR", "Conditions": [ ... ] }      AND, XOR, PLAYER (children run on the player)
//    The full list with each condition's fields: Generated/OMRConditions.json (written at every start).
//
// 2. Every vanilla condition function (the CK's condition list), run by the game itself:
//      { "condition": "GameCondition", "function": "GetInCurrentLocType", "params": [ { "editorID": "LocTypeDwelling" } ],
//        "Comparison": "==", "Numeric value": { "value": 1 } }
//      { "condition": "GameCondition", "text": "GetInCurrentLocType LocTypeDwelling == 1" }
//    Params: a number, an editor id string, or { "editorID" } / { "pluginName", "formID" }; actor values by name
//    ("Health"), sex as "Male" / "Female". Comparison / value default to "== 1". Runs on the actor ("runOn": "Subject").
//    Every function with its parameters: Generated/GameConditions.json (written at every start).
//
// 3. OMR's own state (after 0.4.4): a layer of an armor definition is drawn on the actor (not what its rules say:
//    what is on screen). Without "Layer": any piece of the definition. Since 0.4.5 for any actor, not only the player.
//      { "condition": "IsLayerShown", "Definition": "Blackthorn.json", "Layer": "plates" }
//
// A list of conditions is AND-ed. Anything that cannot be parsed disables the whole list (logged): a rule never fires
// on a condition OMR does not understand.
namespace OMR::Conditions
{
	struct ConditionList;

	class Condition
	{
	public:
		virtual ~Condition() = default;
		[[nodiscard]] bool Evaluate(RE::Actor* a_actor) const { return disabled || (EvaluateImpl(a_actor) != negated); }

		// 0.3.9, for the menu's true / false mark per condition: the children of AND / OR / XOR / PLAYER (null for a
		// single condition), and the actor they run on (PLAYER: the player).
		[[nodiscard]] virtual const ConditionList* Children() const { return nullptr; }
		[[nodiscard]] virtual RE::Actor*           ChildActor(RE::Actor* a_actor) const { return a_actor; }

		bool negated  = false;
		bool disabled = false;  // disabled conditions count as true (OAR: a disabled condition is skipped)

	protected:
		[[nodiscard]] virtual bool EvaluateImpl(RE::Actor* a_actor) const = 0;
	};

	using ConditionPtr = std::unique_ptr<Condition>;

	struct ConditionList
	{
		std::vector<ConditionPtr> items;
		bool                      valid = true;  // false: something could not be parsed; the owner never matches

		// Move-only, said explicitly: std::vector<unique_ptr> claims to be copyable, so without this a container of
		// structs holding a ConditionList (with a member whose move is not noexcept, e.g. MSVC's std::map) would pick
		// the copy path and fail to compile.
		ConditionList()                                    = default;
		ConditionList(const ConditionList&)                = delete;
		ConditionList& operator=(const ConditionList&)     = delete;
		ConditionList(ConditionList&&) noexcept            = default;
		ConditionList& operator=(ConditionList&&) noexcept = default;

		[[nodiscard]] bool Evaluate(RE::Actor* a_actor) const;

		// 0.3.9, menu only: each condition's own result now, in the order of the list: true / false (after "negated"),
		// null for a disabled one, { "v": result, "c": [ its children ] } for AND / OR / XOR / PLAYER. Every condition is
		// evaluated (no early out). Empty when the list is not valid.
		[[nodiscard]] nlohmann::json Truth(RE::Actor* a_actor) const;
	};

	// a_where is used in log messages ("Blackthorn.json: component boots")
	ConditionList Parse(const nlohmann::json& a_array, const std::string& a_where);

	// {"editorID"} or {"pluginName","formID"} (or a plain editor id string); nullptr if not found or of another type
	// (a_type = FormType::None accepts any type)
	RE::TESForm* ResolveForm(const nlohmann::json& a_ref, RE::FormType a_type);

	// Generated/OMRConditions.json and Generated/GameConditions.json
	void WriteCatalogues();
	// For the menu's editor: { "conditions": { name: [ "Field: type", ... ] }, "functions": [ game condition function names ] }
	[[nodiscard]] nlohmann::json Catalogue();
}
