#pragma once

#include "omr/BodyChoice.h"

// User/Bodies.json in the game (omr/BodyChoice.h has the format and the rules).
namespace OMR::Bodies
{
	void                             Load();
	[[nodiscard]] BodyChoice::Choice For(const RE::TESObjectARMO* a_armor);
	// Menu: { "cmd": "builtIn", "plugin", "formID", "name", "value": "armour" / "mine" / "hidden" } or
	//       { "cmd": "builtInShape", "plugin", "formID", "name", "shape", "hide": bool }. Saved at once. Returns the reply.
	[[nodiscard]] nlohmann::json Apply(const nlohmann::json& a_command);
}
