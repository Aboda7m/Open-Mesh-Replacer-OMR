#include "omr/Conditions.h"

#include "omr/ArmorFade.h"  // IsLayerShown

#include <algorithm>
#include <bit>
#include <cctype>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <sstream>
#include <string_view>
#include <unordered_map>

namespace OMR::Conditions
{
	namespace
	{
		using json = nlohmann::json;

		// ── small helpers ───────────────────────────────────────────────────────────────────────────────────────────
		std::string Lower(std::string a_text)
		{
			std::ranges::transform(a_text, a_text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return a_text;
		}

		bool WeaponDrawn(RE::Actor* a_actor)
		{
			const auto* state = a_actor->AsActorState();
			if (!state) {
				return false;
			}
			const auto weapon = state->GetWeaponState();
			return weapon == RE::WEAPON_STATE::kWantToDraw || weapon == RE::WEAPON_STATE::kDrawing ||
			       weapon == RE::WEAPON_STATE::kDrawn;
		}

		RE::BGSKeyword* KeywordByEditorID(const std::string& a_editorID)
		{
			static std::unordered_map<std::string, RE::BGSKeyword*> cache;
			const auto key = Lower(a_editorID);
			if (const auto it = cache.find(key); it != cache.end()) {
				return it->second;
			}
			RE::BGSKeyword* found = nullptr;
			if (auto* data = RE::TESDataHandler::GetSingleton()) {
				for (auto* keyword : data->GetFormArray<RE::BGSKeyword>()) {
					if (keyword && _stricmp(keyword->formEditorID.c_str(), a_editorID.c_str()) == 0) {
						found = keyword;
						break;
					}
				}
			}
			cache.emplace(key, found);
			return found;
		}

		// Comparison component: "Comparison": "==" | "!=" | ">" | ">=" | "<" | "<="
		enum class Op
		{
			kEq,
			kNe,
			kGt,
			kGe,
			kLt,
			kLe
		};

		Op ParseOp(const json& a_object, const char* a_key = "Comparison")
		{
			const auto s = a_object.is_object() ? a_object.value(a_key, std::string("==")) : std::string("==");
			if (s == "!=") {
				return Op::kNe;
			}
			if (s == ">") {
				return Op::kGt;
			}
			if (s == ">=") {
				return Op::kGe;
			}
			if (s == "<") {
				return Op::kLt;
			}
			if (s == "<=") {
				return Op::kLe;
			}
			return Op::kEq;
		}

		bool Compare(float a_left, Op a_op, float a_right)
		{
			switch (a_op) {
			case Op::kNe:
				return a_left != a_right;
			case Op::kGt:
				return a_left > a_right;
			case Op::kGe:
				return a_left >= a_right;
			case Op::kLt:
				return a_left < a_right;
			case Op::kLe:
				return a_left <= a_right;
			default:
				return a_left == a_right;
			}
		}

		// Numeric component, OAR format: { "value": 5 } | { "form": <global> } | { "actorValue": 24, "actorValueType": ... }
		struct Numeric
		{
			float          value       = 0.0f;
			RE::TESGlobal* global      = nullptr;
			int            actorValue  = -1;
			std::string    actorValueType;

			float Get(RE::Actor* a_actor) const
			{
				if (global) {
					return global->value;
				}
				if (actorValue >= 0 && a_actor) {
					auto*      owner = a_actor->AsActorValueOwner();
					const auto av    = static_cast<RE::ActorValue>(actorValue);
					if (actorValueType == "Base") {
						return owner->GetBaseActorValue(av);
					}
					if (actorValueType == "Max") {
						return owner->GetPermanentActorValue(av);
					}
					if (actorValueType == "Percentage") {
						const float max = owner->GetPermanentActorValue(av);
						return max != 0.0f ? owner->GetActorValue(av) / max * 100.0f : 0.0f;
					}
					return owner->GetActorValue(av);
				}
				return value;
			}
		};

		Numeric ParseNumeric(const json& a_object, const char* a_key, float a_default = 0.0f)
		{
			Numeric n;
			n.value = a_default;
			if (!a_object.is_object() || !a_object.contains(a_key)) {
				return n;
			}
			const auto& v = a_object[a_key];
			if (v.is_number()) {
				n.value = v.get<float>();
			} else if (v.is_object()) {
				if (v.contains("value") && v["value"].is_number()) {
					n.value = v["value"].get<float>();
				} else if (v.contains("form")) {
					n.global = static_cast<RE::TESGlobal*>(ResolveForm(v["form"], RE::FormType::Global));
				} else if (v.contains("actorValue") && v["actorValue"].is_number()) {
					n.actorValue     = v["actorValue"].get<int>();
					n.actorValueType = v.value("actorValueType", std::string());
				}
			}
			return n;
		}

		bool ParseBool(const json& a_object, const char* a_key, bool a_default = false)
		{
			return a_object.is_object() && a_object.contains(a_key) && a_object[a_key].is_boolean() ? a_object[a_key].get<bool>() :
			                                                                                           a_default;
		}

		RE::BGSKeyword* ParseKeyword(const json& a_object, const char* a_key)
		{
			if (!a_object.is_object() || !a_object.contains(a_key)) {
				return nullptr;
			}
			const auto& k = a_object[a_key];
			if (k.is_string()) {
				return KeywordByEditorID(k.get<std::string>());
			}
			if (k.is_object() && k.contains("editorID") && k["editorID"].is_string()) {
				return KeywordByEditorID(k["editorID"].get<std::string>());
			}
			return static_cast<RE::BGSKeyword*>(ResolveForm(k, RE::FormType::Keyword));
		}

		RE::TESForm* ParseForm(const json& a_object, const char* a_key, RE::FormType a_type)
		{
			if (!a_object.is_object() || !a_object.contains(a_key)) {
				return nullptr;
			}
			return ResolveForm(a_object[a_key], a_type);
		}

		// ── condition types ─────────────────────────────────────────────────────────────────────────────────────────
		struct LambdaCondition final : Condition
		{
			std::function<bool(RE::Actor*)> fn;
			bool                            EvaluateImpl(RE::Actor* a_actor) const override { return fn(a_actor); }
		};

		struct MultiCondition final : Condition
		{
			enum class Kind
			{
				kAnd,
				kOr,
				kXor,
				kPlayer
			};
			Kind          kind = Kind::kAnd;
			ConditionList children;

			const ConditionList* Children() const override { return &children; }
			RE::Actor*           ChildActor(RE::Actor* a_actor) const override
			{
				return kind == Kind::kPlayer ? RE::PlayerCharacter::GetSingleton() : a_actor;
			}

			bool EvaluateImpl(RE::Actor* a_actor) const override
			{
				switch (kind) {
				case Kind::kOr:
					for (const auto& child : children.items) {
						if (!child->disabled && child->Evaluate(a_actor)) {
							return true;
						}
					}
					return false;
				case Kind::kXor:
					{
						int count = 0;
						for (const auto& child : children.items) {
							if (!child->disabled && child->Evaluate(a_actor)) {
								++count;
							}
						}
						return count == 1;
					}
				case Kind::kPlayer:
					return children.Evaluate(RE::PlayerCharacter::GetSingleton());
				default:
					return children.Evaluate(a_actor);
				}
			}
		};

		// A vanilla condition function, run by the game (TESConditionItem::IsTrue).
		struct GameCondition final : Condition
		{
			RE::TESConditionItem* item = nullptr;  // never freed: lives as long as the definitions
			bool                  EvaluateImpl(RE::Actor* a_actor) const override
			{
				RE::ConditionCheckParams params(a_actor, a_actor);
				return item->IsTrue(params);
			}
		};

		using Builder = std::function<ConditionPtr(const json&, const std::string&, bool&)>;

		struct Entry
		{
			Builder                  build;
			std::vector<std::string> fields;  // "Name: type" for the catalogue
		};

		ConditionPtr Make(std::function<bool(RE::Actor*)> a_fn)
		{
			auto c = std::make_unique<LambdaCondition>();
			c->fn  = std::move(a_fn);
			return c;
		}

		bool Fail(bool& a_ok, const std::string& a_where, const std::string& a_message)
		{
			logger::warn("[Conditions] {}: {}; the rule is disabled.", a_where, a_message);
			a_ok = false;
			return false;
		}

		// helpers that build the common OAR shapes
		Entry Simple(bool (*a_fn)(RE::Actor*))
		{
			return { [a_fn](const json&, const std::string&, bool&) { return Make(a_fn); }, {} };
		}

		template <class T>
		Entry WithForm(const char* a_key, RE::FormType a_type, bool (*a_fn)(RE::Actor*, T*))
		{
			std::string key = a_key;
			return { [=](const json& o, const std::string& where, bool& ok) -> ConditionPtr {
						auto* form = static_cast<T*>(ParseForm(o, key.c_str(), a_type));
						if (!form) {
							Fail(ok, where, std::format("\"{}\" missing or not found", key));
							return nullptr;
						}
						return Make([=](RE::Actor* a) { return a_fn(a, form); });
					},
				{ key + ": form" } };
		}

		Entry WithKeyword(const char* a_key, bool (*a_fn)(RE::Actor*, RE::BGSKeyword*))
		{
			std::string key = a_key;
			return { [=](const json& o, const std::string& where, bool& ok) -> ConditionPtr {
						auto* keyword = ParseKeyword(o, key.c_str());
						if (!keyword) {
							Fail(ok, where, std::format("\"{}\" missing or not found", key));
							return nullptr;
						}
						return Make([=](RE::Actor* a) { return a_fn(a, keyword); });
					},
				{ key + ": keyword" } };
		}

		Entry WithNumber(float (*a_fn)(RE::Actor*))
		{
			return { [=](const json& o, const std::string&, bool&) -> ConditionPtr {
						const auto op = ParseOp(o);
						const auto n  = ParseNumeric(o, "Numeric value");
						return Make([=](RE::Actor* a) { return Compare(a_fn(a), op, n.Get(a)); });
					},
				{ "Comparison: == != > >= < <=", "Numeric value: {value} | {form: global} | {actorValue, actorValueType}" } };
		}

		template <class T>
		Entry WithFormAndNumber(const char* a_key, RE::FormType a_type, float (*a_fn)(RE::Actor*, T*))
		{
			std::string key = a_key;
			return { [=](const json& o, const std::string& where, bool& ok) -> ConditionPtr {
						auto* form = static_cast<T*>(ParseForm(o, key.c_str(), a_type));
						if (!form) {
							Fail(ok, where, std::format("\"{}\" missing or not found", key));
							return nullptr;
						}
						const auto op = ParseOp(o);
						const auto n  = ParseNumeric(o, "Numeric value");
						return Make([=](RE::Actor* a) { return Compare(a_fn(a, form), op, n.Get(a)); });
					},
				{ key + ": form", "Comparison: == != > >= < <=", "Numeric value: {value}" } };
		}

		RE::TESNPC* Base(RE::Actor* a)
		{
			return a->GetActorBase();
		}

		bool WornHasKeyword(RE::Actor* a_actor, RE::BGSKeyword* a_keyword)
		{
			const auto& biped = a_actor->GetBiped(false);
			if (!biped) {
				return false;
			}
			for (auto& object : biped->objects) {
				if (auto* armor = object.item ? object.item->As<RE::TESObjectARMO>() : nullptr; armor && armor->HasKeyword(a_keyword)) {
					return true;
				}
			}
			return false;
		}

		bool LocationHas(RE::Actor* a_actor, RE::BGSKeyword* a_keyword, bool a_tree)
		{
			for (auto* location = a_actor->GetCurrentLocation(); location; location = location->parentLoc) {
				if (location->HasKeyword(a_keyword)) {
					return true;
				}
				if (!a_tree) {
					break;
				}
			}
			return false;
		}

		std::map<std::string, Entry>& Registry();

		// ── GameCondition: vanilla condition functions ──────────────────────────────────────────────────────────────
		using PT = RE::SCRIPT_PARAM_TYPE;

		bool IsNumericParam(PT a_type)
		{
			switch (a_type) {
			case PT::kChar:
			case PT::kInt:
			case PT::kFloat:
			case PT::kActorValue:
			case PT::kAxis:
			case PT::kSex:
			case PT::kStage:
			case PT::kCrimeType:
			case PT::kFormType:
			case PT::kAnimGroup:
			case PT::kVATSValue:
			case PT::kVATSValueData:
			case PT::kMiscStat:
			case PT::kAlignment:
			case PT::kCritStage:
			case PT::kCastingSource:
			case PT::kWardState:
			case PT::kFurnitureAnimType:
			case PT::kRelationshipRank:
			case PT::kPackageDataNumeric:
			case PT::kEventFunction:
			case PT::kEventFunctionMember:
			case PT::kEventFunctionData:
				return true;
			default:
				return false;
			}
		}

		// one parameter as the void* the condition function expects; false if it cannot be resolved
		bool ParseParam(const json& a_value, PT a_type, void*& a_out, std::string& a_error)
		{
			a_out = nullptr;
			if (IsNumericParam(a_type)) {
				if (a_type == PT::kFloat) {
					const float f = a_value.is_number() ? a_value.get<float>() : 0.0f;
					a_out         = reinterpret_cast<void*>(static_cast<std::uintptr_t>(std::bit_cast<std::uint32_t>(f)));
					return a_value.is_number();
				}
				std::int64_t i = 0;
				if (a_value.is_number()) {
					i = a_value.get<std::int64_t>();
				} else if (a_value.is_string()) {
					const auto s = a_value.get<std::string>();
					if (a_type == PT::kActorValue) {
						auto* list = RE::ActorValueList::GetSingleton();
						const auto av = list ? list->LookupActorValueByName(s.c_str()) : RE::ActorValue::kNone;
						if (av == RE::ActorValue::kNone) {
							a_error = std::format("unknown actor value '{}'", s);
							return false;
						}
						i = static_cast<std::int64_t>(av);
					} else if (a_type == PT::kSex) {
						i = Lower(s) == "female" ? 1 : 0;
					} else if (a_type == PT::kAxis && !s.empty()) {
						i = static_cast<unsigned char>(std::toupper(static_cast<unsigned char>(s[0])));
					} else {
						try {
							i = std::stoll(s, nullptr, 0);
						} catch (...) {
							a_error = std::format("'{}' is not a number", s);
							return false;
						}
					}
				} else {
					a_error = "a number was expected";
					return false;
				}
				a_out = reinterpret_cast<void*>(static_cast<std::uintptr_t>(static_cast<std::uint32_t>(i)));
				return true;
			}
			// a form parameter: editor id string or form reference; keywords by editor id too
			RE::TESForm* form = nullptr;
			if (a_value.is_string()) {
				form = RE::TESForm::LookupByEditorID(a_value.get<std::string>());
				if (!form) {
					form = KeywordByEditorID(a_value.get<std::string>());
				}
			} else if (a_value.is_object()) {
				form = ResolveForm(a_value, RE::FormType::None);
				if (!form && a_value.contains("editorID") && a_value["editorID"].is_string()) {
					form = KeywordByEditorID(a_value["editorID"].get<std::string>());
				}
			}
			if (!form) {
				a_error = std::format("form {} not found", a_value.dump());
				return false;
			}
			a_out = form;
			return true;
		}

		ConditionPtr BuildGameCondition(const json& a_object, const std::string& a_where, bool& a_ok)
		{
			std::string function;
			json        params    = json::array();
			std::string opText    = "==";
			json        valueJson = json::object();
			valueJson["value"]    = 1;

			if (a_object.contains("text") && a_object["text"].is_string()) {
				// "GetInCurrentLocType LocTypeDwelling == 1"
				std::istringstream       in(a_object["text"].get<std::string>());
				std::vector<std::string> tokens;
				for (std::string t; in >> t;) {
					tokens.push_back(t);
				}
				const auto opIt = std::ranges::find_if(tokens, [](const std::string& t) {
					return t == "==" || t == "!=" || t == ">" || t == ">=" || t == "<" || t == "<=";
				});
				if (tokens.empty()) {
					Fail(a_ok, a_where, "GameCondition: empty \"text\"");
					return nullptr;
				}
				function = tokens[0];
				for (auto it = tokens.begin() + 1; it != opIt && it != tokens.end(); ++it) {
					try {
						std::size_t used = 0;
						const double d   = std::stod(*it, &used);
						if (used == it->size()) {
							params.push_back(d);
							continue;
						}
					} catch (...) {
					}
					params.push_back(*it);
				}
				if (opIt != tokens.end()) {
					opText = *opIt;
					if (opIt + 1 != tokens.end()) {
						try {
							valueJson["value"] = std::stod(*(opIt + 1));
						} catch (...) {
							Fail(a_ok, a_where, std::format("GameCondition: '{}' is not a number", *(opIt + 1)));
							return nullptr;
						}
					}
				}
			} else {
				function = a_object.value("function", std::string());
				params   = a_object.value("params", json::array());
				opText   = a_object.value("Comparison", std::string("=="));
				if (a_object.contains("Numeric value")) {
					valueJson = a_object["Numeric value"];
				}
			}

			auto* command = RE::SCRIPT_FUNCTION::LocateScriptCommand(function);
			if (!command || !command->conditionFunction) {
				Fail(a_ok, a_where, std::format("GameCondition: '{}' is not a condition function (see Generated/GameConditions.json)",
										function));
				return nullptr;
			}

			auto* item = new RE::TESConditionItem();
			item->next = nullptr;
			auto& data = item->data;
			data.functionData.function = static_cast<RE::FUNCTION_DATA::FunctionID>(
				static_cast<std::uint32_t>(command->output) - RE::SCRIPT_FUNCTION::Commands::kScriptOpBase);
			data.object = RE::CONDITIONITEMOBJECT::kSelf;

			const auto count = (std::min)(static_cast<std::size_t>(command->numParams), std::size_t{ 2 });
			for (std::size_t i = 0; i < count; ++i) {
				const auto& p = command->params[i];
				if (!params.is_array() || i >= params.size()) {
					if (!p.optional) {
						Fail(a_ok, a_where, std::format("GameCondition {}: parameter {} ('{}') missing", function, i + 1,
												p.paramName ? p.paramName : ""));
						delete item;
						return nullptr;
					}
					continue;
				}
				std::string error;
				if (!ParseParam(params[i], p.paramType.get(), data.functionData.params[i], error)) {
					Fail(a_ok, a_where, std::format("GameCondition {}: parameter {}: {}", function, i + 1, error));
					delete item;
					return nullptr;
				}
			}

			json opHolder         = json::object();
			opHolder["Comparison"] = opText;
			switch (ParseOp(opHolder)) {
			case Op::kNe:
				data.flags.opCode = RE::CONDITION_ITEM_DATA::OpCode::kNotEqualTo;
				break;
			case Op::kGt:
				data.flags.opCode = RE::CONDITION_ITEM_DATA::OpCode::kGreaterThan;
				break;
			case Op::kGe:
				data.flags.opCode = RE::CONDITION_ITEM_DATA::OpCode::kGreaterThanOrEqualTo;
				break;
			case Op::kLt:
				data.flags.opCode = RE::CONDITION_ITEM_DATA::OpCode::kLessThan;
				break;
			case Op::kLe:
				data.flags.opCode = RE::CONDITION_ITEM_DATA::OpCode::kLessThanOrEqualTo;
				break;
			default:
				data.flags.opCode = RE::CONDITION_ITEM_DATA::OpCode::kEqualTo;
				break;
			}
			if (valueJson.is_object() && valueJson.contains("form")) {
				auto* global = static_cast<RE::TESGlobal*>(ResolveForm(valueJson["form"], RE::FormType::Global));
				if (!global) {
					Fail(a_ok, a_where, "GameCondition: the global in \"Numeric value\" was not found");
					delete item;
					return nullptr;
				}
				data.flags.global       = true;
				data.comparisonValue.g = global;
			} else {
				data.comparisonValue.f = valueJson.is_number() ? valueJson.get<float>() : valueJson.value("value", 1.0f);
			}

			auto c  = std::make_unique<GameCondition>();
			c->item = item;
			return c;
		}

		// ── the OAR condition set ───────────────────────────────────────────────────────────────────────────────────
		std::map<std::string, Entry>& Registry()
		{
			using FT = RE::FormType;
			static std::map<std::string, Entry> registry = [] {
				std::map<std::string, Entry> r;

				// actor state
				r["IsWeaponDrawn"]    = Simple(&WeaponDrawn);
				r["IsSneaking"]       = Simple([](RE::Actor* a) { return a->IsSneaking(); });
				r["IsInCombat"]       = Simple([](RE::Actor* a) { return a->IsInCombat(); });
				r["IsRunning"]        = Simple([](RE::Actor* a) { return a->IsRunning(); });
				r["IsSprinting"]      = Simple([](RE::Actor* a) { return a->AsActorState()->IsSprinting(); });
				r["IsSwimming"]       = Simple([](RE::Actor* a) { return a->AsActorState()->IsSwimming(); });
				r["IsInAir"]          = Simple([](RE::Actor* a) { return a->IsInMidair(); });
				r["IsAttacking"]      = Simple([](RE::Actor* a) { return a->IsAttacking(); });
				r["IsBlocking"]       = Simple([](RE::Actor* a) { return a->IsBlocking(); });
				r["IsOnMount"]        = Simple([](RE::Actor* a) { return a->IsOnMount(); });
				r["IsBeingRidden"]    = Simple([](RE::Actor* a) { return a->IsBeingRidden(); });
				r["IsOverEncumbered"] = Simple([](RE::Actor* a) { return a->IsOverEncumbered(); });
				r["IsTrespassing"]    = Simple([](RE::Actor* a) { return a->IsTrespassing(); });
				r["IsGhost"]          = Simple([](RE::Actor* a) { return a->IsGhost(); });
				r["IsSummoned"]       = Simple([](RE::Actor* a) { return a->IsSummoned(); });
				r["IsGuard"]          = Simple([](RE::Actor* a) { return a->IsGuard(); });
				r["IsPlayerTeammate"] = Simple([](RE::Actor* a) { return a->IsPlayerTeammate(); });
				r["IsChild"]          = Simple([](RE::Actor* a) { return a->IsChild(); });
				r["IsFemale"]         = Simple([](RE::Actor* a) {
                    auto* b = Base(a);
                    return b && b->IsFemale();
                });
				r["IsUnique"] = Simple([](RE::Actor* a) {
					auto* b = Base(a);
					return b && b->IsUnique();
				});
				r["IsInInterior"] = Simple([](RE::Actor* a) {
					const auto* cell = a->GetParentCell();
					return cell && cell->IsInteriorCell();
				});

				// forms
				r["IsForm"]      = WithForm<RE::TESForm>("Form", FT::None, [](RE::Actor* a, RE::TESForm* f) { return a == f; });
				r["IsActorBase"] = WithForm<RE::TESNPC>("Actor base", FT::NPC, [](RE::Actor* a, RE::TESNPC* f) { return Base(a) == f; });
				r["IsRace"]      = WithForm<RE::TESRace>("Race", FT::Race, [](RE::Actor* a, RE::TESRace* f) { return a->GetRace() == f; });
				r["IsClass"]     = WithForm<RE::TESClass>("Class", FT::Class, [](RE::Actor* a, RE::TESClass* f) {
                    auto* b = Base(a);
                    return b && b->npcClass == f;
                });
				r["IsVoiceType"] = WithForm<RE::BGSVoiceType>("Voice type", FT::VoiceType, [](RE::Actor* a, RE::BGSVoiceType* f) {
					auto* b = Base(a);
					return b && b->GetVoiceType() == f;
				});
				r["IsInFaction"] = WithForm<RE::TESFaction>("Faction", FT::Faction, [](RE::Actor* a, RE::TESFaction* f) { return a->IsInFaction(f); });
				r["HasPerk"]     = WithForm<RE::BGSPerk>("Perk", FT::Perk, [](RE::Actor* a, RE::BGSPerk* f) { return a->HasPerk(f); });
				r["HasSpell"]    = WithForm<RE::SpellItem>("Spell", FT::Spell, [](RE::Actor* a, RE::SpellItem* f) { return a->HasSpell(f); });
				r["HasMagicEffect"] = WithForm<RE::EffectSetting>("Magic effect", FT::MagicEffect, [](RE::Actor* a, RE::EffectSetting* f) {
					auto* target = a->AsMagicTarget();
					return target && target->HasMagicEffect(f);
				});
				r["IsWorn"] = WithForm<RE::TESObjectARMO>("Form", FT::Armor, [](RE::Actor* a, RE::TESObjectARMO* f) {
					return a->GetWornArmor(f->GetFormID()) != nullptr;
				});
				r["IsEquipped"] = { [](const json& o, const std::string& where, bool& ok) -> ConditionPtr {
									   auto* form = ParseForm(o, "Form", RE::FormType::None);
									   if (!form) {
										   Fail(ok, where, "\"Form\" missing or not found");
										   return nullptr;
									   }
									   const bool left = ParseBool(o, "Left hand");
									   return Make([=](RE::Actor* a) { return a->GetEquippedObject(left) == form; });
								   },
					{ "Form: form", "Left hand: bool" } };
				r["IsInLocation"] = WithForm<RE::BGSLocation>("Location", FT::Location, [](RE::Actor* a, RE::BGSLocation* f) {
					for (auto* l = a->GetCurrentLocation(); l; l = l->parentLoc) {
						if (l == f) {
							return true;
						}
					}
					return false;
				});
				r["IsParentCell"]   = WithForm<RE::TESObjectCELL>("Cell", FT::Cell, [](RE::Actor* a, RE::TESObjectCELL* f) { return a->GetParentCell() == f; });
				r["IsWorldSpace"]   = WithForm<RE::TESWorldSpace>("Worldspace", FT::WorldSpace, [](RE::Actor* a, RE::TESWorldSpace* f) { return a->GetWorldspace() == f; });
				r["CurrentWeather"] = WithForm<RE::TESWeather>("Weather", FT::Weather, [](RE::Actor*, RE::TESWeather* f) {
					auto* sky = RE::Sky::GetSingleton();
					return sky && sky->currentWeather == f;
				});

				// keywords
				r["HasKeyword"]         = WithKeyword("Keyword", [](RE::Actor* a, RE::BGSKeyword* k) { return a->HasKeyword(k); });
				r["IsWornHasKeyword"]   = WithKeyword("Keyword", &WornHasKeyword);
				r["LocationHasKeyword"] = WithKeyword("Keyword", [](RE::Actor* a, RE::BGSKeyword* k) { return LocationHas(a, k, false); });
				r["LocationTreeHasKeyword"] = WithKeyword("Keyword", [](RE::Actor* a, RE::BGSKeyword* k) { return LocationHas(a, k, true); });  // OMR
				r["HasMagicEffectWithKeyword"] = WithKeyword("Keyword", [](RE::Actor* a, RE::BGSKeyword* k) {
					auto* target = a->AsMagicTarget();
					return target && target->HasMagicEffectWithKeyword(k, 0);
				});
				r["IsEquippedHasKeyword"] = { [](const json& o, const std::string& where, bool& ok) -> ConditionPtr {
												 auto* keyword = ParseKeyword(o, "Keyword");
												 if (!keyword) {
													 Fail(ok, where, "\"Keyword\" missing or not found");
													 return nullptr;
												 }
												 const bool left = ParseBool(o, "Left hand");
												 return Make([=](RE::Actor* a) {
													 auto* form = a->GetEquippedObject(left);
													 auto* kf   = form ? form->As<RE::BGSKeywordForm>() : nullptr;
													 return kf && kf->HasKeyword(keyword);
												 });
											 },
					{ "Keyword: keyword", "Left hand: bool" } };

				// numbers
				r["Level"]           = WithNumber([](RE::Actor* a) { return static_cast<float>(a->GetLevel()); });
				r["Scale"]           = WithNumber([](RE::Actor* a) { return a->GetScale(); });
				r["Height"]          = WithNumber([](RE::Actor* a) { return a->GetHeight(); });
				r["Weight"]          = WithNumber([](RE::Actor* a) { return a->GetWeight(); });
				r["CurrentGameTime"] = WithNumber([](RE::Actor*) {
					auto* calendar = RE::Calendar::GetSingleton();
					return calendar && calendar->gameHour ? calendar->gameHour->value : 0.0f;
				});
				r["FactionRank"] = WithFormAndNumber<RE::TESFaction>("Faction", FT::Faction, [](RE::Actor* a, RE::TESFaction* f) {
					return static_cast<float>(a->GetFactionRank(f, a == RE::PlayerCharacter::GetSingleton()));
				});
				r["InventoryCount"] = WithFormAndNumber<RE::TESBoundObject>("Form", FT::None, [](RE::Actor* a, RE::TESBoundObject* f) {
					const auto counts = a->GetInventoryCounts([f](RE::TESBoundObject& o) { return &o == f; });
					const auto it     = counts.find(f);
					return it != counts.end() ? static_cast<float>(it->second) : 0.0f;
				});
				r["LifeState"] = { [](const json& o, const std::string&, bool&) -> ConditionPtr {
									  const auto op = ParseOp(o);
									  const auto n  = ParseNumeric(o, "Life state");
									  return Make([=](RE::Actor* a) {
										  return Compare(static_cast<float>(static_cast<std::uint32_t>(a->AsActorState()->GetLifeState())), op, n.Get(a));
									  });
								  },
					{ "Comparison", "Life state: {value} 0 alive, 1 dying, 2 dead, 3 unconscious, 4 reanimate, 6 restrained, 7 essential down, 8 bleedout" } };
				r["SitSleepState"] = { [](const json& o, const std::string&, bool&) -> ConditionPtr {
										  const auto op = ParseOp(o);
										  const auto n  = ParseNumeric(o, "Sit/Sleep state");
										  return Make([=](RE::Actor* a) {
											  return Compare(static_cast<float>(static_cast<std::uint32_t>(a->AsActorState()->GetSitSleepState())), op, n.Get(a));
										  });
									  },
					{ "Comparison", "Sit/Sleep state: {value} (SIT_SLEEP_STATE)" } };
				r["IsWornInSlot"] = { [](const json& o, const std::string&, bool&) -> ConditionPtr {
										 const auto n = ParseNumeric(o, "Slot");
										 return Make([=](RE::Actor* a) {
											 const auto bit = static_cast<std::uint32_t>(n.Get(a));
											 return bit < 32 && a->GetWornArmor(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(1u << bit), true) != nullptr;
										 });
									 },
					{ "Slot: {value} 0 = slot 30 (head) ... 31 = slot 61" } };
				r["IsMenuOpen"] = { [](const json& o, const std::string& where, bool& ok) -> ConditionPtr {
									   const auto menu = o.value("Menu name", std::string());
									   if (menu.empty()) {
										   Fail(ok, where, "\"Menu name\" missing");
										   return nullptr;
									   }
									   return Make([=](RE::Actor*) {
										   auto* ui = RE::UI::GetSingleton();
										   return ui && ui->IsMenuOpen(menu);
									   });
								   },
					{ "Menu name: text" } };

				// OMR's own state (after 0.4.4): a shape of a definition's layer is drawn on the player now
				r["IsLayerShown"] = { [](const json& o, const std::string& where, bool& ok) -> ConditionPtr {
										 const auto file  = o.value("Definition", std::string());
										 const auto layer = o.value("Layer", std::string());
										 if (file.empty()) {
											 Fail(ok, where, "\"Definition\" missing: the file name of an armor definition, e.g. \"Blackthorn.json\"");
											 return nullptr;
										 }
										 return Make([=](RE::Actor* a) { return ArmorFade::LayerShown(a, file, layer); });
									 },
					{ "Definition: text (file name of the armor definition, e.g. Blackthorn.json)", "Layer: text (a layer id; empty = any piece of the definition)" } };

				// everything else the game knows
				r["GameCondition"] = { &BuildGameCondition,
					{ "function: name (Generated/GameConditions.json)", "params: [ number | editorID | {editorID} | {pluginName, formID} ]",
						"Comparison: == != > >= < <= (default ==)", "Numeric value: {value} (default 1) | {form: global}",
						"or text: \"GetInCurrentLocType LocTypeDwelling == 1\"" } };
				return r;
			}();
			return registry;
		}

		ConditionPtr ParseOne(const json& a_object, const std::string& a_where, bool& a_ok)
		{
			if (!a_object.is_object() || !a_object.contains("condition") || !a_object["condition"].is_string()) {
				Fail(a_ok, a_where, "a condition without a \"condition\" name");
				return nullptr;
			}
			const auto   name = a_object["condition"].get<std::string>();
			ConditionPtr result;

			if (name == "AND" || name == "OR" || name == "XOR" || name == "PLAYER") {
				auto c      = std::make_unique<MultiCondition>();
				c->kind     = name == "OR" ? MultiCondition::Kind::kOr :
				              name == "XOR" ? MultiCondition::Kind::kXor :
				              name == "PLAYER" ? MultiCondition::Kind::kPlayer : MultiCondition::Kind::kAnd;
				c->children = Parse(a_object.value("Conditions", json::array()), a_where + " > " + name);
				a_ok        = a_ok && c->children.valid;
				result      = std::move(c);
			} else {
				auto& registry = Registry();
				const auto it  = registry.find(name);
				if (it == registry.end()) {
					Fail(a_ok, a_where, std::format("condition \"{}\" is not supported by this OMR version (list: Generated/OMRConditions.json; "
													"vanilla functions: use GameCondition)",
											name));
					return nullptr;
				}
				result = it->second.build(a_object, a_where + " > " + name, a_ok);
				if (!result) {
					return nullptr;
				}
			}
			result->negated  = a_object.value("negated", false);
			result->disabled = a_object.value("disabled", false);
			return result;
		}

		const char* ParamTypeName(PT a_type)
		{
			static const std::map<PT, const char*> names{ { PT::kChar, "char" }, { PT::kInt, "int" }, { PT::kFloat, "float" },
				{ PT::kInventoryObject, "inventory object" }, { PT::kObjectRef, "object reference" }, { PT::kActorValue, "actor value" },
				{ PT::kActor, "actor" }, { PT::kSpellItem, "spell" }, { PT::kAxis, "axis" }, { PT::kCell, "cell" },
				{ PT::kMagicItem, "magic item" }, { PT::kSound, "sound" }, { PT::kTopic, "topic" }, { PT::kQuest, "quest" },
				{ PT::kRace, "race" }, { PT::kClass, "class" }, { PT::kFaction, "faction" }, { PT::kSex, "sex" },
				{ PT::kGlobal, "global" }, { PT::kFurnitureOrFormList, "furniture or form list" }, { PT::kObject, "object" },
				{ PT::kStage, "stage" }, { PT::kActorBase, "actor base" }, { PT::kContainerRef, "container ref" },
				{ PT::kWorldOrList, "worldspace or list" }, { PT::kCrimeType, "crime type" }, { PT::kPackage, "package" },
				{ PT::kCombatStyle, "combat style" }, { PT::kMagicEffect, "magic effect" }, { PT::kFormType, "form type" },
				{ PT::kWeather, "weather" }, { PT::kNPC, "npc" }, { PT::kOwner, "owner" }, { PT::kShaderEffect, "effect shader" },
				{ PT::kFormList, "form list" }, { PT::kPerk, "perk" }, { PT::kMiscStat, "misc stat" },
				{ PT::kImagespaceMod, "imagespace modifier" }, { PT::kVoiceType, "voice type" }, { PT::kEncounterZone, "encounter zone" },
				{ PT::kIdleForm, "idle" }, { PT::kMessage, "message" }, { PT::kInvObjectOrFormList, "inventory object or list" },
				{ PT::kAlignment, "alignment" }, { PT::kEquipType, "equip slot" }, { PT::kObjectOrFormList, "object or list" },
				{ PT::kMusic, "music" }, { PT::kCritStage, "crit stage" }, { PT::kKeyword, "keyword" }, { PT::kRefType, "location ref type" },
				{ PT::kLocation, "location" }, { PT::kForm, "form" }, { PT::kAlias, "alias" }, { PT::kShout, "shout" },
				{ PT::kWordOfPower, "word of power" }, { PT::kRelationshipRank, "relationship rank" }, { PT::kBGSScene, "scene" },
				{ PT::kCastingSource, "casting source" }, { PT::kAssociationType, "association type" }, { PT::kWardState, "ward state" },
				{ PT::kFurnitureAnimType, "furniture anim type" } };
			const auto it = names.find(a_type);
			return it != names.end() ? it->second : "other";
		}
	}

	bool ConditionList::Evaluate(RE::Actor* a_actor) const
	{
		if (!valid || !a_actor) {
			return false;
		}
		for (const auto& item : items) {
			if (!item->Evaluate(a_actor)) {
				return false;
			}
		}
		return true;
	}

	nlohmann::json ConditionList::Truth(RE::Actor* a_actor) const
	{
		auto out = nlohmann::json::array();
		if (!valid || !a_actor) {
			return out;
		}
		for (const auto& item : items) {
			if (item->disabled) {
				out.push_back(nullptr);  // skipped: counts as true
				continue;
			}
			const bool value = item->Evaluate(a_actor);
			if (const auto* children = item->Children()) {
				nlohmann::json node = nlohmann::json::object();
				node["v"]           = value;
				node["c"]           = children->Truth(item->ChildActor(a_actor));
				out.push_back(std::move(node));
			} else {
				out.push_back(value);
			}
		}
		return out;
	}

	ConditionList Parse(const nlohmann::json& a_array, const std::string& a_where)
	{
		ConditionList list;
		if (!a_array.is_array()) {
			if (!a_array.is_null()) {
				Fail(list.valid, a_where, "\"conditions\" must be a list");
			}
			return list;
		}
		for (const auto& object : a_array) {
			bool ok   = true;
			auto item = ParseOne(object, a_where, ok);
			if (!ok) {
				list.valid = false;
			}
			if (item) {
				list.items.push_back(std::move(item));
			}
		}
		return list;
	}

	RE::TESForm* ResolveForm(const nlohmann::json& a_ref, RE::FormType a_type)
	{
		RE::TESForm* form = nullptr;
		if (a_ref.is_string()) {
			form = RE::TESForm::LookupByEditorID(a_ref.get<std::string>());
		} else if (a_ref.is_object()) {
			if (a_ref.contains("pluginName") && a_ref.contains("formID") && a_ref["pluginName"].is_string()) {
				RE::FormID id = 0;
				if (a_ref["formID"].is_string()) {
					try {
						id = static_cast<RE::FormID>(std::stoul(a_ref["formID"].get<std::string>(), nullptr, 16));
					} catch (...) {
						return nullptr;
					}
				} else if (a_ref["formID"].is_number_unsigned()) {
					id = a_ref["formID"].get<RE::FormID>();
				}
				if (auto* data = RE::TESDataHandler::GetSingleton()) {
					form = data->LookupForm(id & 0x00FFFFFF, a_ref["pluginName"].get<std::string>());
				}
			} else if (a_ref.contains("editorID") && a_ref["editorID"].is_string()) {
				form = RE::TESForm::LookupByEditorID(a_ref["editorID"].get<std::string>());
			}
		}
		if (!form) {
			return nullptr;
		}
		return (a_type == RE::FormType::None || form->GetFormType() == a_type) ? form : nullptr;
	}

	json Catalogue()
	{
		json out          = json::object();
		auto& conditions  = out["conditions"] = json::object();
		conditions["AND"]    = json::array();
		conditions["OR"]     = json::array();
		conditions["XOR"]    = json::array();
		conditions["PLAYER"] = json::array();
		for (const auto& [name, entry] : Registry()) {
			conditions[name] = entry.fields;
		}
		auto& functions = out["functions"] = json::array();
		if (auto* first = RE::SCRIPT_FUNCTION::GetFirstScriptCommand()) {
			const auto count = RE::SCRIPT_FUNCTION::Commands::kScriptCommandsEnd;
			for (std::uint32_t i = 0; i < count; ++i) {
				if (first[i].conditionFunction && first[i].functionName) {
					functions.push_back(first[i].functionName);
				}
			}
		}
		return out;
	}

	void WriteCatalogues()
	{
		constexpr auto  kFolder = "Data/SKSE/Plugins/OpenMeshReplacer/Generated";
		std::error_code ec;
		std::filesystem::create_directories(kFolder, ec);

		// OAR-style conditions OMR implements
		json omr               = json::object();
		omr["comment"]         = "Conditions OMR evaluates itself. Same names and fields as Open Animation Replacer's config.json. "
		                         "Common fields on every condition: negated (bool), disabled (bool), comment (text).";
		omr["conditions"]      = json::object();
		omr["conditions"]["AND"]    = json::array({ "Conditions: [ ... ]" });
		omr["conditions"]["OR"]     = json::array({ "Conditions: [ ... ]" });
		omr["conditions"]["XOR"]    = json::array({ "Conditions: [ ... ] (exactly one true)" });
		omr["conditions"]["PLAYER"] = json::array({ "Conditions: [ ... ] (evaluated on the player)" });
		for (const auto& [name, entry] : Registry()) {
			omr["conditions"][name] = entry.fields;
		}
		if (std::ofstream out(std::filesystem::path(kFolder) / "OMRConditions.json"); out) {
			out << omr.dump(2);
		}

		// every vanilla condition function with its parameters
		json  game     = json::object();
		game["comment"] = "Every condition function of this game version, for { \"condition\": \"GameCondition\", \"function\": ..., "
		                  "\"params\": [...] }. Written by OMR at every start.";
		auto& list     = game["functions"] = json::array();
		std::size_t total = 0;
		if (auto* first = RE::SCRIPT_FUNCTION::GetFirstScriptCommand()) {
			const auto count = RE::SCRIPT_FUNCTION::Commands::kScriptCommandsEnd;
			for (std::uint32_t i = 0; i < count; ++i) {
				const auto& f = first[i];
				if (!f.conditionFunction || !f.functionName) {
					continue;
				}
				json entry      = json::object();
				entry["name"]   = f.functionName;
				if (f.shortName && *f.shortName) {
					entry["short"] = f.shortName;
				}
				auto& params = entry["params"] = json::array();
				for (std::uint16_t p = 0; p < f.numParams && f.params; ++p) {
					json param        = json::object();
					param["name"]     = f.params[p].paramName ? f.params[p].paramName : "";
					param["type"]     = ParamTypeName(f.params[p].paramType.get());
					param["optional"] = f.params[p].optional;
					params.push_back(param);
				}
				if (f.helpString && *f.helpString) {
					entry["help"] = f.helpString;
				}
				list.push_back(entry);
				++total;
			}
		}
		if (std::ofstream out(std::filesystem::path(kFolder) / "GameConditions.json"); out) {
			out << game.dump(2);
		}
		logger::info("[Conditions] catalogues written: {} OMR conditions, {} game condition functions.", Registry().size() + 4, total);
	}
}
