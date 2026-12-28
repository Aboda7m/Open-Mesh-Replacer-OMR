#pragma once

#include "omr/Conditions.h"

#include <string>

#include <nlohmann/json.hpp>

// 0.4.5 targeting: which actors a rule file (Actors/*.json "target") or an armour definition ("actors") is for.
//
//   "target": { "scope": "followers", "conditions": [ { "condition": "IsFemale" } ] }
//
// "scope" is a cheap pre-filter, so that an install with only follower rules never evaluates a condition for a city
// crowd: "player", "followers" (the player's teammates), "npcs" (everyone but the player), "all". The conditions are
// OMR's ordinary conditions (omr/Conditions.h), evaluated on the actor. A follower is a scope, not a code path.
namespace OMR::Actors
{
	enum class Scope
	{
		kPlayer,
		kFollowers,
		kNpcs,
		kAll
	};

	struct Target
	{
		bool                      set   = false;  // the block was written
		Scope                     scope = Scope::kNpcs;
		Conditions::ConditionList conditions;     // empty: everyone in the scope
		nlohmann::json            source;         // "conditions" as written (the menu)
	};

	[[nodiscard]] const char* ScopeName(Scope a_scope);
	// a_where: for log lines ("Town.json: target"). A scope it cannot read is logged and read as "followers" (the narrow one).
	[[nodiscard]] Target ParseTarget(const nlohmann::json& a_object, const std::string& a_where);
	[[nodiscard]] bool   InScope(Scope a_scope, RE::Actor* a_actor);
	// in scope and its conditions hold
	[[nodiscard]] bool   Matches(const Target& a_target, RE::Actor* a_actor);
}
