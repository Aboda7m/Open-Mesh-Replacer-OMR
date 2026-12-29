#include "omr/Definitions.h"
#include "omr/Compat.h"
#include "omr/BasketFit.h"
#include "omr/Baskets.h"
#include "omr/Headgear.h"
#include "omr/Settings.h"
#include "omr/UserFile.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <set>
#include <unordered_map>

namespace OMR::Definitions
{
	namespace
	{
		constexpr auto kFolder    = "Data/SKSE/Plugins/OpenMeshReplacer";
		constexpr auto kGenerated = "Data/SKSE/Plugins/OpenMeshReplacer/Generated";
		constexpr auto kUser      = "Data/SKSE/Plugins/OpenMeshReplacer/User";

		std::vector<Definition>                                    s_definitions;
		std::unordered_map<const RE::TESObjectARMO*, std::size_t> s_byArmor;     // managed definitions only
		std::unordered_map<const RE::TESObjectARMO*, std::size_t> s_offByArmor;  // definitions with management off

		// "managed" of a definition's user file, readable before the definition itself is (bundles)
		bool UserManaged(const std::string& a_file)
		{
			std::error_code ec;
			const auto      path = std::filesystem::path(kUser) / a_file;
			if (!std::filesystem::exists(path, ec)) {
				return true;
			}
			try {
				std::ifstream in(path);
				return UserFile::Managed(nlohmann::json::parse(in, nullptr, true, true));
			} catch (const std::exception&) {
				return true;  // reported when the user file is applied
			}
		}

		std::string Lower(std::string a_text)
		{
			std::ranges::transform(a_text, a_text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return a_text;
		}

		// '*' any run, '?' one character; both strings lower-case
		bool Glob(std::string_view a_pattern, std::string_view a_text)
		{
			std::size_t p = 0, t = 0, star = std::string_view::npos, mark = 0;
			while (t < a_text.size()) {
				if (p < a_pattern.size() && (a_pattern[p] == '?' || a_pattern[p] == a_text[t])) {
					++p;
					++t;
				} else if (p < a_pattern.size() && a_pattern[p] == '*') {
					star = p++;
					mark = t;
				} else if (star != std::string_view::npos) {
					p = star + 1;
					t = ++mark;
				} else {
					return false;
				}
			}
			while (p < a_pattern.size() && a_pattern[p] == '*') {
				++p;
			}
			return p == a_pattern.size();
		}

		std::vector<std::string> Strings(const nlohmann::json& a_value)
		{
			std::vector<std::string> out;
			if (a_value.is_string()) {
				out.push_back(Lower(a_value.get<std::string>()));
			} else if (a_value.is_array()) {
				for (const auto& v : a_value) {
					if (v.is_string()) {
						out.push_back(Lower(v.get<std::string>()));
					}
				}
			}
			return out;
		}

		Rule ParseRule(const nlohmann::json& a_rule, std::size_t a_order, const std::string& a_where, const std::string& a_id)
		{
			Rule rule;
			rule.id         = a_id;
			rule.comment    = a_rule.value("comment", std::string());
			rule.hide       = Lower(a_rule.value("effect", std::string("hidden"))) != "visible";
			rule.priority   = a_rule.value("priority", 0);
			rule.order      = a_order;
			rule.conditions = Conditions::Parse(a_rule.value("conditions", nlohmann::json::array()), a_where);
			rule.source     = a_rule.value("conditions", nlohmann::json::array());
			return rule;
		}

		void SortRules(std::vector<Rule>& a_rules)
		{
			std::ranges::stable_sort(a_rules, [](const Rule& a, const Rule& b) { return a.priority > b.priority; });
		}

		bool Fill(const nlohmann::json& root, const std::string& file, Definition& a_out);

		// ── bundles (0.3.4): one worn armor (the carrier) that carries other armors' addons ─────────────────────────
		// Each armor's own addons from before any bundle changed it, and the carriers already merged this session (the
		// form edits are made once; a JSON reload cannot undo or redo them).
		std::unordered_map<const RE::TESObjectARMO*, std::vector<RE::TESObjectARMA*>> s_originalAddons;
		std::set<const RE::TESObjectARMO*>                                            s_merged;

		const std::vector<RE::TESObjectARMA*>& OriginalAddons(const RE::TESObjectARMO* a_armor)
		{
			auto it = s_originalAddons.find(a_armor);
			if (it == s_originalAddons.end()) {
				std::vector<RE::TESObjectARMA*> list;
				for (auto* addon : a_armor->armorAddons) {
					if (addon) {
						list.push_back(addon);
					}
				}
				it = s_originalAddons.emplace(a_armor, std::move(list)).first;
			}
			return it->second;
		}

		std::string SlotList(std::uint32_t a_mask)
		{
			std::string out;
			for (int bit = 0; bit < 32; ++bit) {
				if (a_mask & (1u << bit)) {
					out += std::format("{}{}", out.empty() ? "" : " ", bit + 30);
				}
			}
			return out;
		}

		// The carrier gets every member's own addons (the engine attaches all of an armor's addons that fit the race, each
		// in its own biped slots) and their slots. Stats: "carrier" (default) keeps the carrier's, "sum" adds the members'.
		void MergeBundle(RE::TESObjectARMO* a_carrier, const std::vector<RE::TESObjectARMO*>& a_members,
			const nlohmann::json& a_stats, const std::string& a_file)
		{
			for (auto* member : a_members) {
				(void)OriginalAddons(member);  // before anything changes
			}
			(void)OriginalAddons(a_carrier);
			if (!s_merged.insert(a_carrier).second) {
				logger::info("[Bundles] {}: '{}' already carries its bundle (changes to a bundle need a game restart).", a_file,
					a_carrier->GetName());
				return;
			}
			const auto sum = [&](const char* a_key) { return Lower(a_stats.value(a_key, std::string("carrier"))) == "sum"; };
			const bool keywords = Lower(a_stats.value("keywords", std::string("carrier"))) == "merge";
			std::uint32_t mask  = Compat::SlotMask(a_carrier);
			std::size_t   added = 0;
			for (auto* member : a_members) {
				if (!member || member == a_carrier) {
					continue;
				}
				const auto memberMask = Compat::SlotMask(member);
				if (const auto overlap = memberMask & mask) {
					logger::warn("[Bundles] {}: '{}' uses slot(s) {} that the bundle already has; one of the two meshes may not "
								 "show.",
						a_file, member->GetName(), SlotList(overlap));
				}
				mask |= memberMask;
				for (auto* addon : OriginalAddons(member)) {
					if (std::ranges::find(a_carrier->armorAddons, addon) == a_carrier->armorAddons.end()) {
						a_carrier->armorAddons.push_back(addon);
						++added;
					}
				}
				if (sum("armorRating")) {
					a_carrier->armorRating += member->armorRating;
				}
				if (sum("weight")) {
					a_carrier->weight += member->weight;
				}
				if (sum("value")) {
					a_carrier->value += member->value;
				}
				if (keywords) {
					for (std::uint32_t k = 0; k < member->numKeywords; ++k) {
						if (auto* keyword = member->keywords[k]; keyword && !a_carrier->HasKeyword(keyword)) {
							a_carrier->AddKeyword(keyword);
						}
					}
				}
			}
			a_carrier->SetSlotMask(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(mask));
			logger::info("[Bundles] {}: '{}' {:08X} now carries {} member(s), {} addon(s) added, slots {}.", a_file,
				a_carrier->GetName(), a_carrier->GetFormID(), a_members.size(), added, SlotList(mask));
		}

		// a form reference written directly, or as { "form": ... }
		const nlohmann::json& FormRef(const nlohmann::json& a_value)
		{
			return (a_value.is_object() && a_value.contains("form")) ? a_value["form"] : a_value;
		}

		// One "textureSets" entry (also a user file's picked candidate).
		TextureSet ParseTextureSet(const nlohmann::json& a_value, std::size_t a_order, const std::string& a_where,
			const std::string& a_fallbackId)
		{
			TextureSet set;
			set.id     = a_value.value("id", a_fallbackId);
			set.name   = a_value.value("name", set.id);
			set.order  = a_order;
			set.source = a_value;
			if (const auto it = a_value.find("txst"); it != a_value.end() && !it->is_null()) {
				set.txst = static_cast<RE::BGSTextureSet*>(Conditions::ResolveForm(*it, RE::FormType::TextureSet));
				if (!set.txst) {
					logger::warn("[Definitions] {}: texture set {}: txst {} not found (or not a TXST).", a_where, set.id, it->dump());
				}
			}
			if (const auto it = a_value.find("textures"); it != a_value.end() && it->is_object()) {
				for (const auto& [slotName, path] : it->items()) {
					const int slot = TextureSlot(slotName);
					if (slot < 0 || !path.is_string()) {
						logger::warn("[Definitions] {}: texture set {}: unknown slot '{}' (diffuse, normal, glow, height, "
									 "environment, envMask, multilayer, specular or 0-7); ignored.",
							a_where, set.id, slotName);
						continue;
					}
					set.paths[slot] = NormalizeTexturePath(path.get<std::string>());
					set.has[slot]   = true;
				}
			}
			set.variant   = Lower(a_value.value("variant", std::string()));
			set.shapes    = Strings(a_value.value("shapes", nlohmann::json::array()));
			set.isDefault = a_value.value("default", false);
			set.priority  = a_value.value("priority", 0);
			if (const auto it = a_value.find("conditions"); it != a_value.end()) {
				set.automatic        = true;
				set.conditions       = Conditions::Parse(*it, std::format("{}: texture set {}", a_where, set.id));
				set.conditionsSource = *it;
			}
			if (!set.txst && set.variant.empty() && std::ranges::none_of(set.has, [](bool b) { return b; })) {
				logger::warn("[Definitions] {}: texture set {} has no usable \"txst\", \"textures\" or \"variant\".", a_where, set.id);
			}
			return set;
		}

		std::vector<std::string> Ids(const nlohmann::json& a_value)
		{
			std::vector<std::string> out;
			if (a_value.is_string()) {
				out.push_back(a_value.get<std::string>());
			} else if (a_value.is_array()) {
				for (const auto& v : a_value) {
					if (v.is_string()) {
						out.push_back(v.get<std::string>());
					}
				}
			}
			return out;
		}

		// "delay": 5  or  { "seconds": 5, "when": "hide", "conditions": [ ... ], "layers": [...], "components": [...] }
		// a_layer / a_component: the owner when written on a layer / component (its filter).
		bool ParseDelay(const nlohmann::json& a_value, const std::string& a_where, const std::string& a_layer,
			const std::string& a_component, Delay& a_out)
		{
			if (a_value.is_number()) {
				a_out.seconds = a_value.get<float>();
			} else if (a_value.is_object()) {
				a_out.seconds = a_value.value("seconds", a_value.value("delay", 0.0f));
				const auto when = Lower(a_value.value("when", std::string("both")));
				a_out.when      = when == "show" ? 0 : when == "hide" ? 1 : 2;
				a_out.layers     = Ids(a_value.value("layers", nlohmann::json::array()));
				a_out.components = Ids(a_value.value("components", nlohmann::json::array()));
				a_out.comment    = a_value.value("comment", std::string());
				a_out.undressOnly = a_value.value("onlyWhenUndressing", false);
				if (const auto it = a_value.find("conditions"); it != a_value.end()) {
					a_out.conditions = Conditions::Parse(*it, a_where + " delay");
				}
			} else {
				logger::warn("[Definitions] {}: \"delay\" must be a number of seconds or an object; ignored.", a_where);
				return false;
			}
			a_out.seconds = (std::max)(0.0f, a_out.seconds);
			if (!a_layer.empty()) {
				a_out.layers = { a_layer };
			}
			if (!a_component.empty()) {
				a_out.components = { a_component };
			}
			return true;
		}

		void SortTextureSets(std::vector<TextureSet>& a_sets)
		{
			std::ranges::stable_sort(a_sets, [](const TextureSet& a, const TextureSet& b) { return a.priority > b.priority; });
		}

		// One transition ("onShow": { ... } or "onShow": false). a_show: delay key "revealAt", else "hideAt".
		Transition ParseTransition(const nlohmann::json& a_value, bool a_show, const std::string& a_where)
		{
			Transition t;
			if (a_value.is_boolean() && !a_value.get<bool>()) {
				t.set  = true;
				t.none = true;
				return t;
			}
			if (!a_value.is_object()) {
				logger::warn("[Definitions] {}: a transition must be an object or false; ignored.", a_where);
				return t;
			}
			t.set = true;
			if (const auto it = a_value.find("art"); it != a_value.end() && !it->is_null()) {
				t.art = static_cast<RE::BGSArtObject*>(Conditions::ResolveForm(*it, RE::FormType::ArtObject));
				if (!t.art) {
					logger::warn("[Definitions] {}: art {} not found (or not an art object); no art.", a_where, it->dump());
				}
			}
			t.artDuration = a_value.value("duration", t.artDuration);
			t.artScale    = std::clamp(a_value.value("scale", 1.0f), 0.05f, 5.0f);
			t.attachNode  = a_value.value("attachNode", std::string());
			t.animEvent   = a_value.value("event", std::string());
			t.delay       = a_value.value(a_show ? "revealAt" : "hideAt", a_value.value("delay", -1.0f));
			if (const auto it = a_value.find("dissolve"); it != a_value.end() && it->is_object()) {
				t.dissolve    = Lower(it->value("mode", std::string("fade"))) == "dissolve";
				t.fadeSeconds = it->value("duration", -1.0f);
			}
			return t;
		}

		// "transitions": { ... } on a definition, layer or component; a_top: onEquip / onUnequip allowed
		Transitions ParseTransitions(const nlohmann::json& a_owner, bool a_top, const std::string& a_where)
		{
			Transitions out;
			const auto  it = a_owner.find("transitions");
			if (it == a_owner.end() || !it->is_object()) {
				return out;
			}
			const auto& j   = *it;
			const auto  get = [&](std::initializer_list<const char*> a_names, bool a_show, Transition& a_into) {
				for (const auto* name : a_names) {
					if (const auto t = j.find(name); t != j.end()) {
						a_into = ParseTransition(*t, a_show, std::format("{} transition {}", a_where, name));
						return;
					}
				}
			};
			get({ "onShow", "onLayerOn" }, true, out.onShow);
			get({ "onHide", "onLayerOff" }, false, out.onHide);
			if (a_top) {
				get({ "onEquip" }, true, out.onEquip);
				get({ "onUnequip" }, false, out.onUnequip);
			} else if (j.contains("onEquip") || j.contains("onUnequip")) {
				logger::warn("[Definitions] {}: onEquip / onUnequip belong in the top-level \"transitions\"; ignored here.", a_where);
			}
			return out;
		}

		bool LoadFile(const std::filesystem::path& a_path, Definition& a_out)
		{
			const auto     file = a_path.filename().string();
			nlohmann::json root;
			try {
				std::ifstream in(a_path);
				root = nlohmann::json::parse(in, nullptr, true, true);  // comments allowed
			} catch (const std::exception& e) {
				logger::error("[Definitions] {}: not valid JSON ({}); skipped.", file, e.what());
				return false;
			}
			if (!root.is_object()) {
				logger::error("[Definitions] {}: the top level must be an object {{ ... }}; skipped.", file);
				return false;
			}
			try {
				return Fill(root, file, a_out);
			} catch (const std::exception& e) {
				logger::error("[Definitions] {}: {} (a field has the wrong type?); skipped.", file, e.what());
				return false;
			}
		}

		bool Fill(const nlohmann::json& root, const std::string& file, Definition& a_out)
		{
			auto* data = RE::TESDataHandler::GetSingleton();
			for (const auto& plugin : Strings(root.value("requires", nlohmann::json::array()))) {
				bool found = false;
				for (auto* mod : data->files) {
					if (mod && _stricmp(mod->fileName, plugin.c_str()) == 0) {
						found = true;
						break;
					}
				}
				if (!found) {
					logger::info("[Definitions] {}: requires {}, which is not loaded; skipped.", file, plugin);
					return false;
				}
			}

			a_out.file     = file;
			a_out.name     = root.value("name", file);
			a_out.priority = root.value("priority", 0);
			a_out.replaceArmorSkin = root.value("replaceArmorSkin", true);
			if (const auto it = root.find("manageHeadgear"); it != root.end() && it->is_boolean()) {
				a_out.headgear = it->get<bool>();
			}
			if (const auto it = root.find("basketSize"); it != root.end()) {  // 0.5.1
				if (it->is_number() && it->get<float>() > 0.0f) {
					a_out.basketSize = std::clamp(it->get<float>(), BasketFit::kSizeMin, BasketFit::kSizeMax);
				} else {
					logger::warn("[Definitions] {}: \"basketSize\" is a number over 0 (1 = as it fits); ignored.", file);
				}
			}
			a_out.transitions      = ParseTransitions(root, true, file);
			a_out.detectTextures   = root.value("detectTextures", true);
			a_out.editorMade       = root.contains("editor");
			if (const auto it = root.find("appliesTo"); it != root.end()) {  // 0.4.5: "all" (default), "player", "npcs"
				std::string who = it->is_string() ? it->get<std::string>() : std::string();
				std::transform(who.begin(), who.end(), who.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				if (who == "player") {
					a_out.appliesTo = AppliesTo::kPlayer;
				} else if (who == "npcs" || who == "npc") {
					a_out.appliesTo = AppliesTo::kNpcs;
				} else if (who != "all" && who != "both") {
					logger::warn("[Definitions] {}: \"appliesTo\" is \"all\", \"player\" or \"npcs\"; read as \"all\".", file);
				}
				if (a_out.appliesTo != AppliesTo::kAll) {
					logger::info("[Definitions] {}: \"appliesTo\": {} only.", file, a_out.appliesTo == AppliesTo::kPlayer ? "the player" : "other actors");
				}
			}
			if (const auto it = root.find("underlayers"); it != root.end()) {  // 0.4.5: read by omr/Underlayer
				if (it->is_array()) {
					a_out.underlayers = *it;
					if (const auto sources = root.find("sources"); sources != root.end() && sources->is_array()) {
						a_out.underlayerSources = *sources;
					}
				} else {
					logger::warn("[Definitions] {}: \"underlayers\" is a list of entries (\"nif\", \"shapes\", ...); not read.", file);
				}
			}
			if (const auto it = root.find("actors"); it != root.end()) {  // 0.4.5: which other actors (not written: all)
				a_out.actors = Actors::ParseTarget(*it, file + ": actors");
				logger::info("[Definitions] {}: other actors narrowed by \"actors\" (scope {}, {} condition(s)){}.", file, Actors::ScopeName(a_out.actors.scope),
					a_out.actors.conditions.items.size(), a_out.actors.conditions.valid ? "" : "; a condition could not be read: it matches nobody");
			}

			for (const auto& armor : root.value("armors", nlohmann::json::array())) {
				auto* form = static_cast<RE::TESObjectARMO*>(Conditions::ResolveForm(armor.value("form", nlohmann::json::object()), RE::FormType::Armor));
				if (form) {
					a_out.armors.push_back(form);
				} else {
					logger::warn("[Definitions] {}: armor {} not found (or not an armor).", file, armor.dump());
				}
			}

			// "bundle": one worn armor that shows several armors' meshes
			std::vector<std::pair<std::string, std::pair<std::string, RE::TESObjectARMO*>>> memberComponents;  // id -> layer, armor
			if (const auto it = root.find("bundle"); it != root.end() && it->is_object() && !Settings::Get().bundles) {
				logger::info("[Bundles] {}: bBundles = 0; bundle not merged.", file);
			} else if (it != root.end() && it->is_object()) {
				const auto& b       = *it;
				auto*       carrier = b.contains("carrier") ?
				                          static_cast<RE::TESObjectARMO*>(Conditions::ResolveForm(FormRef(b["carrier"]), RE::FormType::Armor)) :
				                          (a_out.armors.empty() ? nullptr : a_out.armors.front());
				std::vector<RE::TESObjectARMO*> members;
				for (const auto& m : b.value("members", nlohmann::json::array())) {
					auto* armor = static_cast<RE::TESObjectARMO*>(Conditions::ResolveForm(FormRef(m), RE::FormType::Armor));
					if (!armor) {
						logger::warn("[Bundles] {}: member {} not found (or not an armor); skipped.", file, m.dump());
						continue;
					}
					members.push_back(armor);
					if (m.is_object() && m.contains("component") && m["component"].is_string()) {
						memberComponents.push_back({ m["component"].get<std::string>(), { m.value("layer", std::string()), armor } });
					}
				}
				if (!carrier) {
					logger::error("[Bundles] {}: no carrier (\"carrier\" or the first of \"armors\"); bundle skipped.", file);
				} else {
					if (std::ranges::find(a_out.armors, carrier) == a_out.armors.end()) {
						a_out.armors.push_back(carrier);
					}
					a_out.bundleCarrier = carrier;
					a_out.bundleMembers = members;
					a_out.bundleStats   = b.value("stats", nlohmann::json::object());
					if (UserManaged(file)) {
						MergeBundle(carrier, members, a_out.bundleStats, file);
					} else if (s_merged.contains(carrier)) {
						logger::info("[Bundles] {}: management is off, but '{}' was merged earlier in this session; it stays "
									 "merged until the game restarts.", file, carrier->GetName());
					} else {
						logger::info("[Bundles] {}: management is switched off for this armor (user file): '{}' is not merged "
									 "and stays the plain item.", file, carrier->GetName());
					}
				}
			}

			std::size_t order = 0;
			for (const auto& l : root.value("layers", nlohmann::json::array())) {
				Layer layer;
				layer.id      = l.value("id", std::string());
				layer.name    = l.value("name", layer.id);
				layer.order   = l.value("order", static_cast<int>(a_out.layers.size()) + 1);
				layer.visible = l.value("visible", true);
				layer.transitions = ParseTransitions(l, false, std::format("{}: layer {}", file, layer.id));
				for (const auto& r : l.value("rules", nlohmann::json::array())) {
					layer.rules.push_back(ParseRule(r, order++, std::format("{}: layer {}", file, layer.id),
						std::format("layer:{}#{}", layer.id, layer.rules.size() + 1)));
				}
				a_out.layers.push_back(std::move(layer));
			}
			for (const auto& r : root.value("layerRules", nlohmann::json::array())) {
				const auto id = r.value("layer", std::string());
				auto it = std::ranges::find_if(a_out.layers, [&](const Layer& l) { return l.id == id; });
				if (it == a_out.layers.end()) {
					logger::warn("[Definitions] {}: layerRules names unknown layer '{}'.", file, id);
					continue;
				}
				it->rules.push_back(ParseRule(r, order++, std::format("{}: layer {}", file, id),
					std::format("layer:{}#{}", id, it->rules.size() + 1)));
			}
			for (auto& layer : a_out.layers) {
				SortRules(layer.rules);
			}

			for (const auto& c : root.value("components", nlohmann::json::array())) {
				Component component;
				component.id          = c.value("id", std::string());
				component.layer       = c.value("layer", std::string());
				component.followLayer = c.value("followLayer", !component.layer.empty());
				component.visible     = c.value("visible", true);
				component.shapes      = Strings(c.value("shapes", nlohmann::json::array()));
				component.manageSkin  = c.value("manageSkin", false);
				component.groundModel = c.value("groundModel", std::string());
				const auto addArmor = [&](const nlohmann::json& a_ref) {
					if (auto* armor = static_cast<RE::TESObjectARMO*>(Conditions::ResolveForm(FormRef(a_ref), RE::FormType::Armor))) {
						for (auto* addon : OriginalAddons(armor)) {
							component.addons.push_back(addon);
						}
					} else {
						logger::warn("[Definitions] {}: component {}: fromArmor {} not found.", file, component.id, a_ref.dump());
					}
				};
				if (const auto it = c.find("fromArmor"); it != c.end()) {
					if (it->is_array()) {
						for (const auto& r : *it) {
							addArmor(r);
						}
					} else {
						addArmor(*it);
					}
				}
				for (const auto& r : c.value("addons", nlohmann::json::array())) {
					if (auto* addon = static_cast<RE::TESObjectARMA*>(Conditions::ResolveForm(FormRef(r), RE::FormType::Armature))) {
						component.addons.push_back(addon);
					} else {
						logger::warn("[Definitions] {}: component {}: addon {} not found.", file, component.id, r.dump());
					}
				}
				component.transitions = ParseTransitions(c, false, std::format("{}: component {}", file, component.id));
				for (const auto& t : c.value("textureSets", nlohmann::json::array())) {
					component.textureSets.push_back(ParseTextureSet(t, component.textureSets.size(),
						std::format("{}: component {}", file, component.id),
						std::format("set{}", component.textureSets.size() + 1)));
				}
				SortTextureSets(component.textureSets);
				// the author's own texture sets replace detection for this component, unless it asks for both
				component.detectTextures = c.value("detectTextures", a_out.detectTextures && component.textureSets.empty());
				if (const auto it = c.find("physics"); it != c.end() && it->is_object()) {
					component.physicsFile     = it->value("file", std::string());
					component.physicsPriority = it->value("priority", 0);
				}
				if (const auto it = c.find("bonePose"); it != c.end() && it->is_object()) {
					auto& p   = component.bonePose;
					p.set     = true;
					p.chain   = it->value("chain", p.chain);
					p.side    = it->value("side", 0.0f);
					p.up      = it->value("up", 0.0f);
					p.bones   = std::clamp(it->value("bones", 4), 1, 32);
					p.priority = it->value("priority", 0);
					p.only    = Ids(it->value("only", nlohmann::json::array()));
					const auto perBone = it->value("perBone", nlohmann::json::object());  // kept: items() refers to it
					for (const auto& [bone, a] : perBone.items()) {
						if (a.is_object()) {
							p.perBone.emplace_back(bone, BoneAngle{ a.value("side", 0.0f), a.value("up", 0.0f) });
						}
					}
					const auto axis = [&](const char* a_key, std::array<float, 3>& a_out) {
						const auto axes = it->value("axes", nlohmann::json::object());
						if (const auto v = axes.find(a_key); v != axes.end() && v->is_array() && v->size() == 3) {
							std::array<float, 3> in{ (*v)[0].get<float>(), (*v)[1].get<float>(), (*v)[2].get<float>() };
							const float len = std::sqrt(in[0] * in[0] + in[1] * in[1] + in[2] * in[2]);
							if (len > 1e-4f) {
								a_out = { in[0] / len, in[1] / len, in[2] / len };
							} else {
								logger::warn("[Definitions] {}: component {}: bonePose axis \"{}\" is zero; the default is used.", file,
									component.id, a_key);
							}
						}
					};
					axis("side", p.sideAxis);
					axis("up", p.upAxis);
					if (p.chain.empty()) {
						p.set = false;
						logger::warn("[Definitions] {}: component {}: bonePose \"chain\" is empty; ignored.", file, component.id);
					}
				}
				if (c.contains("coversBody") && c["coversBody"].is_boolean()) {
					component.coversBody = c["coversBody"].get<bool>() ? 1 : 0;
				}
				if (c.contains("coversHair") && c["coversHair"].is_boolean()) {
					component.coversHair = c["coversHair"].get<bool>() ? 1 : 0;
				} else if (c.value("hidesHair", false)) {  // 0.2.4 name
					component.coversHair = 1;
				}
				a_out.managesSkin     = a_out.managesSkin || component.manageSkin;
				for (const auto& r : c.value("rules", nlohmann::json::array())) {
					component.rules.push_back(ParseRule(r, order++, std::format("{}: component {}", file, component.id),
						std::format("{}#{}", component.id, component.rules.size() + 1)));
				}
				SortRules(component.rules);
				if (!component.layer.empty() && !a_out.FindLayer(component.layer)) {
					logger::warn("[Definitions] {}: component {} names unknown layer '{}'.", file, component.id, component.layer);
				}
				a_out.components.push_back(std::move(component));
			}
			// bundle members with "component": a component covering all of that member's meshes, unless one is written
			for (const auto& [id, rest] : memberComponents) {
				const auto& [layer, armor] = rest;
				if (std::ranges::any_of(a_out.components, [&](const Component& c) { return c.id == id; })) {
					continue;
				}
				Component component;
				component.id          = id;
				component.layer       = layer;
				component.followLayer = !layer.empty();
				for (auto* addon : OriginalAddons(armor)) {
					component.addons.push_back(addon);
				}
				component.detectTextures = a_out.detectTextures;
				if (!layer.empty() && !a_out.FindLayer(layer)) {
					logger::warn("[Definitions] {}: bundle member component {} names unknown layer '{}'.", file, id, layer);
				}
				a_out.components.push_back(std::move(component));
			}

			// "undress": the sequence block, and each component's part
			if (const auto it = root.find("undress"); it != root.end() && it->is_object()) {
				auto& u = a_out.undress;
				u.set   = true;
				u.enabled = it->value("enabled", true);  // 0.4.1: the author can ship the sequence switched off
				if (const auto cond = it->find("conditions"); cond != it->end()) {
					u.conditions = Conditions::Parse(*cond, file + ": undress");
				}
				u.order = Ids(it->value("order", nlohmann::json::array()));
				if (u.order.empty()) {
					u.order = { "head", "hands", "feet", "top", "bottom" };
				}
				for (const char* part : { "head", "hands", "feet", "top", "bottom" }) {
					u.steps[part] = DefaultUndressStep(part);
				}
				const auto steps = it->value("steps", nlohmann::json::object());  // named: items() must not outlive it
				for (const auto& [part, s] : steps.items()) {
					auto& step = u.steps[part];  // a custom part starts from no event and the default timing
					if (s.is_object()) {
						step.event    = s.value("event", step.event);
						step.take     = (std::max)(0.0f, s.value("take", step.take));
						step.duration = (std::max)(step.take, s.value("duration", step.duration));
						step.fade     = (std::max)(0.0f, s.value("fade", step.fade));
						step.drop     = s.value("drop", step.drop);
					}
					if (std::ranges::find(u.order, part) == u.order.end()) {
						u.order.push_back(part);
					}
				}
			}
			// "basket" (0.4.1): profiles for undressing into the anchored basket, first match wins
			if (const auto it = root.find("basket"); it != root.end()) {
				const auto list = it->is_array() ? *it : nlohmann::json::array({ *it });  // one profile may be written alone
				for (const auto& p : list) {
					if (!p.is_object()) {
						continue;
					}
					BasketProfile b;
					b.id   = p.value("id", std::format("basket{}", a_out.basket.size() + 1));
					b.name = p.value("name", b.id);
					if (const auto cond = p.find("conditions"); cond != p.end()) {
						b.conditions = Conditions::Parse(*cond, file + ": basket " + b.id);
					}
					const auto pick = [&](const char* a_key, BasketPick& a_pick) {
						if (const auto f = p.find(a_key); f != p.end() && f->is_object()) {
							a_pick.set        = true;
							a_pick.layers     = Ids(f->value("layers", nlohmann::json::array()));
							a_pick.components = Ids(f->value("components", nlohmann::json::array()));
							a_pick.parts      = Ids(f->value("parts", nlohmann::json::array()));
						}
					};
					pick("take", b.take);
					pick("keep", b.keep);
					if (const auto mode = p.find("undressMode"); mode != p.end()) {
						Baskets::How how;
						if (!Baskets::ReadHow(*mode, how)) {
							logger::warn("[Definitions] {}: basket profile '{}': \"undressMode\" cannot be read whole; what cannot be read is visual.", file, b.id);
						}
						b.real     = how.player == Baskets::Mode::kReal;
						b.realNpcs = how.npcs == Baskets::Mode::kReal;
					}
					a_out.basket.push_back(std::move(b));
				}
				logger::info("[Definitions] {}: {} basket profile(s)", file, a_out.basket.size());
			}
			{
				std::size_t ci = 0;
				for (const auto& c : root.value("components", nlohmann::json::array())) {
					if (ci >= a_out.components.size()) {
						break;
					}
					if (const auto it = c.find("undress"); it != c.end()) {
						a_out.components[ci].undressPart = it->is_boolean() ? (it->get<bool>() ? "" : "none") :
						                                   it->is_string()  ? Lower(it->get<std::string>()) :
						                                                      std::string();
					}
					++ci;
				}
			}

			// delays: component "delay", layer "delay", then top-level "delays" (first match wins)
			for (const auto& c : root.value("components", nlohmann::json::array())) {
				if (const auto it = c.find("delay"); it != c.end()) {
					const auto id = c.value("id", std::string());
					if (Delay delay; ParseDelay(*it, std::format("{}: component {}", file, id), {}, id, delay)) {
						a_out.delays.push_back(std::move(delay));
					}
				}
			}
			for (const auto& l : root.value("layers", nlohmann::json::array())) {
				if (const auto it = l.find("delay"); it != l.end()) {
					const auto id = l.value("id", std::string());
					if (Delay delay; ParseDelay(*it, std::format("{}: layer {}", file, id), id, {}, delay)) {
						a_out.delays.push_back(std::move(delay));
					}
				}
			}
			for (const auto& d : root.value("delays", nlohmann::json::array())) {
				if (Delay delay; ParseDelay(d, std::format("{}: delays", file), {}, {}, delay)) {
					a_out.delays.push_back(std::move(delay));
				}
			}
			return !a_out.armors.empty();
		}
	}

	namespace
	{
		std::filesystem::path UserPath(const std::string& a_file)
		{
			return std::filesystem::path(kUser) / a_file;
		}

		void ApplyUserFile(Definition& a_definition)
		{
			std::error_code ec;
			const auto      path = UserPath(a_definition.file);
			if (!std::filesystem::exists(path, ec)) {
				return;
			}
			try {
				std::ifstream in(path);
				const auto    j = nlohmann::json::parse(in, nullptr, true, true);
				for (auto& layer : a_definition.layers) {
					if (j.contains("layers") && j["layers"].contains(layer.id) && j["layers"][layer.id].is_boolean()) {
						layer.forced = j["layers"][layer.id].get<bool>() ? 1 : 0;
					}
				}
				for (auto& component : a_definition.components) {
					if (j.contains("components") && j["components"].contains(component.id) && j["components"][component.id].is_boolean()) {
						component.forced = j["components"][component.id].get<bool>() ? 1 : 0;
					}
					// picked candidates, then the forced texture set
					if (j.contains("userTextureSets") && j["userTextureSets"].contains(component.id) &&
						j["userTextureSets"][component.id].is_array()) {
						for (const auto& t : j["userTextureSets"][component.id]) {
							auto set = ParseTextureSet(t, component.textureSets.size(),
								std::format("{} (user): component {}", a_definition.file, component.id),
								std::format("user{}", component.textureSets.size() + 1));
							set.user      = true;
							set.automatic = false;  // only by choice
							component.textureSets.push_back(std::move(set));
						}
					}
					if (j.contains("textures") && j["textures"].contains(component.id) && j["textures"][component.id].is_string()) {
						component.textureForced = j["textures"][component.id].get<std::string>();
					}
				}
				a_definition.managed = UserFile::Managed(j);
				if (const auto au = j.find("autoUndress"); au != j.end() && au->is_boolean()) {
					a_definition.undress.userEnabled = au->get<bool>() ? 1 : 0;
				}
				if (const auto hg = j.find("manageHeadgear"); hg != j.end() && hg->is_boolean()) {
					a_definition.headgearUser = hg->get<bool>() ? 1 : 0;
				}
				if (const auto bs = j.find("basketSize"); bs != j.end() && bs->is_number() && bs->get<float>() > 0.0f) {
					a_definition.basketSizeUser = std::clamp(bs->get<float>(), BasketFit::kSizeMin, BasketFit::kSizeMax);
				}
				std::set<std::string> off;
				for (const auto& id : j.value("disabledRules", nlohmann::json::array())) {
					if (id.is_string()) {
						off.insert(id.get<std::string>());
					}
				}
				for (auto& layer : a_definition.layers) {
					for (auto& rule : layer.rules) {
						rule.enabled = !off.contains(rule.id);
					}
				}
				for (auto& component : a_definition.components) {
					for (auto& rule : component.rules) {
						rule.enabled = !off.contains(rule.id);
					}
				}
				logger::info("[Definitions] {}: user settings applied from {}{}", a_definition.file, path.string(),
					a_definition.managed ? "" : " (management switched off: OMR leaves this armor alone)");
			} catch (const std::exception& e) {
				logger::error("[Definitions] user file {}: {}; ignored.", path.string(), e.what());
			}
		}

		// Only what the definition has now is changed in the file: the rest of it (choices for layers / components / rules
		// that are not in the definition at the moment, keys of another OMR version) is written back as it was.
		void SaveUserFile(const Definition& a_definition)
		{
			UserFile::Values values;
			values.comment = "Written by the Open Mesh Replacer menu: your settings on top of the author's " + a_definition.file +
			                 ". Delete this file to go back to the author's defaults.";
			values.managed = a_definition.managed;
			values.autoUndress = a_definition.undress.userEnabled;
			values.manageHeadgear = a_definition.headgearUser;
			values.basketSize     = a_definition.basketSizeUser;
			for (const auto& layer : a_definition.layers) {
				values.layers.emplace_back(layer.id, layer.forced);
				for (const auto& rule : layer.rules) {
					values.rules.emplace_back(rule.id, rule.enabled);
				}
			}
			for (const auto& component : a_definition.components) {
				values.components.emplace_back(component.id, component.forced);
				values.textures.emplace_back(component.id, component.textureForced);
				auto sets = nlohmann::json::array();
				for (const auto& set : component.textureSets) {
					if (set.user) {
						sets.push_back(set.source);
					}
				}
				values.userTextureSets.emplace_back(component.id, std::move(sets));
				for (const auto& rule : component.rules) {
					values.rules.emplace_back(rule.id, rule.enabled);
				}
			}

			const auto      path     = UserPath(a_definition.file);
			nlohmann::json  existing = nlohmann::json::object();
			std::error_code ec;
			if (std::filesystem::exists(path, ec)) {
				try {
					std::ifstream in(path);
					existing = nlohmann::json::parse(in, nullptr, true, true);
				} catch (const std::exception& e) {
					// never written over unseen: a copy stays next to it
					auto kept = path;
					kept += ".unreadable";
					std::filesystem::copy_file(path, kept, std::filesystem::copy_options::skip_existing, ec);
					logger::error("[Definitions] user file {} could not be read ({}); a copy was kept as {} and a new file is "
								  "written.", path.string(), e.what(), kept.string());
					existing = nlohmann::json::object();
				}
			}
			std::filesystem::create_directories(kUser, ec);
			if (std::ofstream out(path); out) {
				out << UserFile::Merge(std::move(existing), values).dump(2);
			} else {
				logger::error("[Definitions] could not write {}", path.string());
			}
		}

		// Which definition manages each armor: the highest priority of those with management on. An armor whose only
		// definitions are switched off is in s_offByArmor instead; so is headgear that its definition leaves to other mods.
		void Reindex(bool a_log)
		{
			s_byArmor.clear();
			s_offByArmor.clear();
			for (std::size_t i = 0; i < s_definitions.size(); ++i) {
				const auto& d     = s_definitions[i];
				const bool  head  = HeadgearManaged(d);
				for (auto* armor : d.armors) {
					auto& index = d.managed && (head || !IsHeadgear(armor)) ? s_byArmor : s_offByArmor;
					if (const auto it = index.find(armor); it != index.end()) {
						const auto& other = s_definitions[it->second];
						if (a_log) {
							logger::warn("[Definitions] armor {:08X} is in {} and {}; using the higher priority ({}).",
								armor->GetFormID(), other.file, d.file, d.priority > other.priority ? d.file : other.file);
						}
						if (d.priority <= other.priority) {
							continue;
						}
					}
					index[armor] = i;
				}
			}
		}

		Definition* ByFile(const std::string& a_file)
		{
			const auto it = std::ranges::find_if(s_definitions, [&](const Definition& d) { return d.file == a_file; });
			return it != s_definitions.end() ? &*it : nullptr;
		}
	}

	void SetLayerForced(const std::string& a_file, const std::string& a_layer, int a_forced)
	{
		if (auto* d = ByFile(a_file)) {
			for (auto& layer : d->layers) {
				if (layer.id == a_layer) {
					layer.forced = a_forced;
				}
			}
			SaveUserFile(*d);
		}
	}

	void SetComponentForced(const std::string& a_file, const std::string& a_component, int a_forced)
	{
		if (auto* d = ByFile(a_file)) {
			for (auto& component : d->components) {
				if (component.id == a_component) {
					component.forced = a_forced;
				}
			}
			SaveUserFile(*d);
		}
	}

	void SetRuleEnabled(const std::string& a_file, const std::string& a_rule, bool a_enabled)
	{
		if (auto* d = ByFile(a_file)) {
			for (auto& layer : d->layers) {
				for (auto& rule : layer.rules) {
					if (rule.id == a_rule) {
						rule.enabled = a_enabled;
					}
				}
			}
			for (auto& component : d->components) {
				for (auto& rule : component.rules) {
					if (rule.id == a_rule) {
						rule.enabled = a_enabled;
					}
				}
			}
			SaveUserFile(*d);
		}
	}

	std::string SetManaged(const std::string& a_file, bool a_managed)
	{
		auto* d = ByFile(a_file);
		if (!d || d->managed == a_managed) {
			return {};
		}
		d->managed = a_managed;
		SaveUserFile(*d);
		Reindex(false);
		std::string note;
		if (d->bundleCarrier && a_managed && !s_merged.contains(d->bundleCarrier)) {
			// not merged at game start (management was off): merged now, like a bundle added by "Reload JSON files"
			MergeBundle(d->bundleCarrier, d->bundleMembers, d->bundleStats, d->file);
			note = "Its bundle is merged now: unequip and equip the armor to see all of its pieces.";
		} else if (d->bundleCarrier && !a_managed && s_merged.contains(d->bundleCarrier)) {
			note = "This armor is a bundle: its pieces stay attached (all shown) until the game restarts.";
		}
		logger::info("[Managed] {}: management switched {} by the player.{}{}", d->file, a_managed ? "on" : "off",
			note.empty() ? "" : " ", note);
		return note;
	}

	bool HeadgearManaged(const Definition& a_definition)
	{
		return Headgear::Managed(Settings::Get().manageHeadgear, a_definition.headgear, a_definition.headgearUser);
	}

	bool IsHeadgear(const RE::TESObjectARMO* a_armor)
	{
		return Headgear::IsItem(Compat::SlotMask(a_armor));
	}

	std::set<int> HeadParts(const Definition& a_definition, const std::vector<RE::BSGeometry*>& a_geometries,
		const RE::TESObjectARMA* a_addon, bool (*a_isSkin)(RE::BSGeometry*))
	{
		std::set<int> parts;
		for (auto* geometry : a_geometries) {
			const int index = a_definition.ComponentFor(geometry->name.c_str(), a_isSkin(geometry), a_addon);
			if (index < 0 || parts.contains(index)) {
				continue;
			}
			std::vector<int> partitions;
			auto*            skin = geometry->GetGeometryRuntimeData().skinInstance.get();
			if (auto* dismember = skin ? netimmerse_cast<RE::BSDismemberSkinInstance*>(skin) : nullptr) {
				auto& rd = dismember->GetRuntimeData();
				for (std::int32_t i = 0; rd.partitions && i < rd.numPartitions && i < 256; ++i) {
					partitions.push_back(rd.partitions[i].slot);
				}
			}
			const auto& component = a_definition.components[static_cast<std::size_t>(index)];
			if (Headgear::IsPart(component.coversHair, component.undressPart, partitions)) {
				parts.insert(index);
			}
		}
		return parts;
	}

	void SetHeadgear(const std::string& a_file, int a_value)
	{
		auto* d = ByFile(a_file);
		if (!d) {
			return;
		}
		// the author's own value is no choice: the key is not kept, so a later change of the file counts
		const int value = a_value >= 0 && (a_value == 1) == d->headgear ? -1 : a_value;
		if (value == d->headgearUser) {
			return;
		}
		d->headgearUser = value;
		SaveUserFile(*d);
		Reindex(false);
		logger::info("[Headgear] {}: helmets and hoods {}{}.", d->file, HeadgearManaged(*d) ? "managed" : "left to other mods",
			value < 0 ? " (the author's choice)" : " (the player's choice)");
	}

	float BasketSize(const std::string& a_file)
	{
		const auto* d = a_file.empty() ? nullptr : ByFile(a_file);
		return !d ? 0.0f : d->basketSizeUser > 0.0f ? d->basketSizeUser : d->basketSize;
	}

	void SetBasketSize(const std::string& a_file, float a_value)
	{
		auto*       d     = ByFile(a_file);
		const float value = a_value > 0.0f ? std::clamp(a_value, BasketFit::kSizeMin, BasketFit::kSizeMax) : 0.0f;
		if (!d || std::abs(d->basketSizeUser - value) < 0.001f) {
			return;
		}
		d->basketSizeUser = value;
		SaveUserFile(*d);
		logger::info("[Basket] {}: size in a basket {}.", d->file, value > 0.0f ? std::format("{:.2f} (the player's choice)", value) : std::string("as the author or the basket says"));
	}

	void HeadgearSettingChanged()
	{
		Reindex(false);
		logger::info("[Headgear] helmets, hoods and circlets {}.", Settings::Get().manageHeadgear ? "are managed again" : "are left to other mods, for every armour");
	}

	void SetAutoUndress(const std::string& a_file, int a_value)
	{
		auto* d = ByFile(a_file);
		if (!d || d->undress.userEnabled == a_value) {
			return;
		}
		d->undress.userEnabled = a_value;
		SaveUserFile(*d);
		logger::info("[Undress] {}: automatic undress {} by the player (author: {}); now {}", d->file,
			a_value < 0 ? "back to the author's choice" : a_value ? "switched on" : "switched off", d->undress.enabled ? "on" : "off",
			d->undress.On() ? "on" : "off");
	}

	const BasketProfile* Definition::BasketProfileFor(RE::Actor* a_actor) const
	{
		for (const auto& b : basket) {
			if (b.conditions.items.empty() ? b.conditions.valid : b.conditions.Evaluate(a_actor)) {
				return &b;
			}
		}
		return nullptr;
	}

	const Layer* Definition::FindLayer(const std::string& a_id) const
	{
		const auto it = std::ranges::find_if(layers, [&](const Layer& l) { return l.id == a_id; });
		return it != layers.end() ? &*it : nullptr;
	}

	const Definition* ByFileName(const std::string& a_file)
	{
		return ByFile(a_file);
	}

	void SetTextureForced(const std::string& a_file, const std::string& a_component, const std::string& a_value)
	{
		if (auto* d = ByFile(a_file)) {
			for (auto& component : d->components) {
				if (component.id == a_component) {
					component.textureForced = a_value == "auto" ? std::string() : a_value;
				}
			}
			SaveUserFile(*d);
		}
	}

	void PickTextureCandidate(const std::string& a_file, const std::string& a_component, const nlohmann::json& a_candidate)
	{
		auto* d = ByFile(a_file);
		if (!d || !a_candidate.is_object()) {
			return;
		}
		for (auto& component : d->components) {
			if (component.id != a_component) {
				continue;
			}
			nlohmann::json entry = nlohmann::json::object();
			entry["name"]        = a_candidate.value("name", std::string("picked"));
			for (const char* key : { "txst", "textures", "variant" }) {
				if (a_candidate.contains(key)) {
					entry[key] = a_candidate[key];
				}
			}
			auto set = ParseTextureSet(entry, component.textureSets.size(), a_file + " (menu): component " + a_component, "");
			// the same textures picked again: reuse that set
			const auto key = set.Key();
			auto       it  = std::ranges::find_if(component.textureSets, [&](const TextureSet& s) { return s.Key() == key; });
			if (it == component.textureSets.end()) {
				int n = 1;
				while (std::ranges::any_of(component.textureSets, [&](const TextureSet& s) { return s.id == std::format("user{}", n); })) {
					++n;
				}
				set.id          = std::format("user{}", n);
				entry["id"]     = set.id;
				set.source      = entry;
				set.user        = true;
				set.automatic   = false;
				component.textureSets.push_back(std::move(set));
				it = std::prev(component.textureSets.end());
			}
			component.textureForced = it->id;
			logger::info("[Definitions] {}: component {} uses texture set {} ('{}') from the menu", a_file, a_component, it->id,
				it->name);
		}
		SaveUserFile(*d);
	}

	bool ShapeMatches(const std::vector<std::string>& a_patterns, std::string_view a_shapeName)
	{
		const auto name = Lower(std::string(a_shapeName));
		return std::ranges::any_of(a_patterns, [&](const std::string& p) { return Glob(p, name); });
	}

	std::string NormalizeTexturePath(std::string_view a_path)
	{
		std::string p = Lower(std::string(a_path));
		std::ranges::replace(p, '/', '\\');
		while (!p.empty() && (p.front() == '\\' || p.front() == ' ')) {
			p.erase(p.begin());
		}
		if (p.starts_with("data\\")) {
			p.erase(0, 5);
		}
		if (!p.empty() && !p.starts_with("textures\\")) {
			p = "textures\\" + p;
		}
		return p;
	}

	int TextureSlot(std::string_view a_name)
	{
		const auto n = Lower(std::string(a_name));
		if (n.size() == 1 && n[0] >= '0' && n[0] <= '7') {
			return n[0] - '0';
		}
		static const std::pair<const char*, int> kNames[] = {
			{ "diffuse", 0 }, { "color", 0 }, { "normal", 1 }, { "glow", 2 }, { "subsurface", 2 }, { "skin", 2 },
			{ "height", 3 }, { "parallax", 3 }, { "environment", 4 }, { "cubemap", 4 }, { "env", 4 }, { "envmask", 5 },
			{ "environmentmask", 5 }, { "multilayer", 6 }, { "inner", 6 }, { "specular", 7 }, { "backlight", 7 },
		};
		for (const auto& [name, slot] : kNames) {
			if (n == name) {
				return slot;
			}
		}
		return -1;
	}

	const char* TextureSlotName(int a_slot)
	{
		static const char* kNames[] = { "diffuse", "normal", "glow", "height", "environment", "envMask", "multilayer", "specular" };
		return a_slot >= 0 && a_slot < 8 ? kNames[a_slot] : "?";
	}

	std::string TextureSet::Key() const
	{
		if (txst) {
			return std::format("txst:{:08X}", txst->GetFormID());
		}
		if (!variant.empty()) {
			return "variant:" + variant;
		}
		std::string key = "paths";
		for (int i = 0; i < 8; ++i) {
			if (has[i]) {
				key += std::format("|{}={}", i, paths[i]);
			}
		}
		return key;
	}

	const TextureSet* Component::ForShape(const TextureSet* a_chosen, std::string_view a_shapeName) const
	{
		if (!a_chosen) {
			return nullptr;
		}
		if (a_chosen->shapes.empty() || ShapeMatches(a_chosen->shapes, a_shapeName)) {
			return a_chosen;
		}
		for (const auto& set : textureSets) {
			if (&set != a_chosen && set.id == a_chosen->id && (set.shapes.empty() || ShapeMatches(set.shapes, a_shapeName))) {
				return &set;
			}
		}
		return nullptr;
	}

	const TextureSet* Component::TextureSetFor(RE::Actor* a_actor) const
	{
		if (textureForced == "original") {
			return nullptr;
		}
		if (!textureForced.empty()) {
			const auto it = std::ranges::find_if(textureSets, [&](const TextureSet& s) { return s.id == textureForced; });
			if (it != textureSets.end()) {
				return &*it;
			}
		}
		for (const auto& set : textureSets) {  // sorted: highest priority first
			if (set.automatic && set.conditions.Evaluate(a_actor)) {
				return &set;
			}
		}
		const auto it = std::ranges::find_if(textureSets, [](const TextureSet& s) { return s.isDefault; });
		return it != textureSets.end() ? &*it : nullptr;
	}

	const Delay* Definition::DelayFor(const Component& a_component, bool a_show, RE::Actor* a_actor) const
	{
		for (const auto& delay : delays) {
			if (delay.when != 2 && delay.when != (a_show ? 0 : 1)) {
				continue;
			}
			if (!delay.components.empty() && std::ranges::find(delay.components, a_component.id) == delay.components.end()) {
				continue;
			}
			if (!delay.layers.empty() && std::ranges::find(delay.layers, a_component.layer) == delay.layers.end()) {
				continue;
			}
			// "onlyWhenUndressing": a wait before the automatic undress, not before ordinary switches. Skipped while it would
			// not run: no "undress" block, switched off (menu / bUndress), its conditions false, or a part "undress": false
			if (delay.undressOnly &&
				(a_show || !undress.set || !undress.On() || !Settings::Get().undress || a_component.undressPart == "none" ||
					!(undress.conditions.items.empty() ? undress.conditions.valid : undress.conditions.Evaluate(a_actor)))) {
				continue;
			}
			if (delay.conditions.items.empty() ? delay.conditions.valid : delay.conditions.Evaluate(a_actor)) {
				return &delay;
			}
		}
		return nullptr;
	}

	const Transition* Definition::TransitionFor(const Component& a_component, bool a_show) const
	{
		const auto pick = [&](const Transitions& a_t) -> const Transition& { return a_show ? a_t.onShow : a_t.onHide; };
		const Transition* found = &pick(a_component.transitions);
		if (!found->set && !a_component.layer.empty()) {
			if (const auto* layer = FindLayer(a_component.layer)) {
				found = &pick(layer->transitions);
			}
		}
		if (!found->set) {
			found = &pick(transitions);
		}
		return (found->set && !found->none) ? found : nullptr;
	}

	int Definition::ComponentFor(std::string_view a_shapeName, bool a_skin, const RE::TESObjectARMA* a_addon) const
	{
		const auto name = Lower(std::string(a_shapeName));
		for (std::size_t i = 0; i < components.size(); ++i) {
			if (a_skin && !components[i].manageSkin) {
				continue;
			}
			if (a_addon && std::ranges::find(components[i].addons, a_addon) != components[i].addons.end()) {
				return static_cast<int>(i);
			}
			for (const auto& pattern : components[i].shapes) {
				if (Glob(pattern, name)) {
					return static_cast<int>(i);
				}
			}
		}
		return -1;
	}

	void Load()
	{
		s_definitions.clear();
		s_byArmor.clear();
		s_offByArmor.clear();
		std::error_code ec;
		if (!std::filesystem::is_directory(kFolder, ec)) {
			logger::info("[Definitions] no folder {}; no armor definitions.", kFolder);
			return;
		}
		std::vector<std::filesystem::path> files;
		for (const auto& entry : std::filesystem::directory_iterator(kFolder, ec)) {  // not recursive: Generated/ is skipped
			if (entry.is_regular_file() && Lower(entry.path().extension().string()) == ".json") {
				files.push_back(entry.path());
			}
		}
		std::ranges::sort(files);
		for (const auto& path : files) {
			Definition definition;
			if (LoadFile(path, definition)) {
				ApplyUserFile(definition);
				s_definitions.push_back(std::move(definition));
			}
		}
		Reindex(true);
		for (std::size_t i = 0; i < s_definitions.size(); ++i) {
			const auto& d = s_definitions[i];
			std::size_t transitions = 0, textureSets = 0;
			for (const auto* t : { &d.transitions.onShow, &d.transitions.onHide, &d.transitions.onEquip, &d.transitions.onUnequip }) {
				transitions += t->set && !t->none;
			}
			for (const auto& l : d.layers) {
				transitions += (l.transitions.onShow.set && !l.transitions.onShow.none) + (l.transitions.onHide.set && !l.transitions.onHide.none);
			}
			for (const auto& c : d.components) {
				transitions += (c.transitions.onShow.set && !c.transitions.onShow.none) + (c.transitions.onHide.set && !c.transitions.onHide.none);
				textureSets += c.textureSets.size();
			}
			logger::info("[Definitions] {}: '{}', {} armor(s), {} layer(s), {} component(s), {} transition(s), {} texture set(s), "
						 "{} delay(s){}.",
				d.file, d.name, d.armors.size(), d.layers.size(), d.components.size(), transitions, textureSets, d.delays.size(),
				d.managed ? "" : "; management switched off by the player");
			if (d.managed && !HeadgearManaged(d) && std::ranges::any_of(d.armors, [](const auto* a_armor) { return IsHeadgear(a_armor); })) {
				logger::info("[Headgear] {}: its helmets and hoods are left to other mods ({}).", d.file,
					!Settings::Get().manageHeadgear ? "bManageHeadgear = 0" : d.headgearUser >= 0 ? "the player's choice" : "\"manageHeadgear\": false");
			}
			if (d.undress.set) {
				std::string order;
				for (const auto& p : d.undress.order) {
					order += (order.empty() ? "" : " > ") + p;
				}
				logger::info("[Definitions] {}: undress sequence {}{}.", d.file, order,
					d.undress.conditions.items.empty() ? " (always)" : " (while its conditions are true)");
			}
			if (!transitions) {
				logger::info("[Definitions] {}: no \"transitions\" block: no portal / conjuration effect for this armor.", d.file);
			}
		}
	}

	namespace
	{
		// "<name>.json" with only letters, digits, space, _ - . ; empty when nothing usable is left
		std::string CleanFileName(const std::string& a_file)
		{
			auto name = std::filesystem::path(a_file).filename().string();
			if (Lower(std::filesystem::path(name).extension().string()) == ".json") {
				name = name.substr(0, name.size() - 5);
			}
			std::string clean;
			for (const char c : name) {
				const auto u = static_cast<unsigned char>(c);
				if (std::isalnum(u) || c == ' ' || c == '_' || c == '-' || c == '.') {
					clean += c;
				}
			}
			while (!clean.empty() && (clean.back() == ' ' || clean.back() == '.')) {
				clean.pop_back();
			}
			while (!clean.empty() && (clean.front() == ' ' || clean.front() == '.')) {
				clean.erase(clean.begin());
			}
			return clean.empty() ? std::string() : clean + ".json";
		}
	}

	bool ReadRaw(const std::string& a_file, nlohmann::json& a_out, std::string& a_error)
	{
		const auto file = CleanFileName(a_file);
		if (file.empty()) {
			a_error = "no file name";
			return false;
		}
		try {
			std::ifstream in(std::filesystem::path(kFolder) / file);
			if (!in) {
				a_error = file + " could not be opened";
				return false;
			}
			a_out = nlohmann::json::parse(in, nullptr, true, true);
		} catch (const std::exception& e) {
			a_error = std::format("{} is not valid JSON ({})", file, e.what());
			return false;
		}
		if (!a_out.is_object()) {
			a_error = file + ": the top level is not an object";
			return false;
		}
		return true;
	}

	bool SaveAuthored(std::string& a_file, const nlohmann::json& a_doc, std::string& a_error)
	{
		const auto file = CleanFileName(a_file);
		if (file.empty()) {
			a_error = "The file name needs letters or digits.";
			return false;
		}
		if (!a_doc.is_object()) {
			a_error = "Nothing to save.";
			return false;
		}
		std::error_code ec;
		std::filesystem::create_directories(kFolder, ec);
		const auto path = std::filesystem::path(kFolder) / file;
		if (std::filesystem::exists(path, ec)) {
			nlohmann::json old;
			std::string    error;
			if (!ReadRaw(file, old, error) || !old.contains("editor")) {
				a_error = file + " already exists and was not made by this editor. Choose another file name.";
				return false;
			}
		}
		std::ofstream out(path, std::ios::trunc);
		if (!out) {
			a_error = file + " could not be written.";
			return false;
		}
		out << a_doc.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
		out.close();
		if (!out) {
			a_error = file + " could not be written.";
			return false;
		}
		a_file = file;
		logger::info("[Definitions] editor: {} written.", path.string());
		return true;
	}

	std::vector<std::string> InvalidRules(const std::string& a_file)
	{
		std::vector<std::string> ids;
		if (const auto* d = ByFileName(a_file)) {
			for (const auto& layer : d->layers) {
				for (const auto& rule : layer.rules) {
					if (!rule.conditions.valid) {
						ids.push_back(rule.id);
					}
				}
			}
			for (const auto& component : d->components) {
				for (const auto& rule : component.rules) {
					if (!rule.conditions.valid) {
						ids.push_back(rule.id);
					}
				}
			}
		}
		return ids;
	}

	const Definition* For(const RE::TESObjectARMO* a_armor)
	{
		const auto it = s_byArmor.find(a_armor);
		return it != s_byArmor.end() ? &s_definitions[it->second] : nullptr;
	}

	const Definition* Unmanaged(const RE::TESObjectARMO* a_armor)
	{
		if (s_byArmor.contains(a_armor)) {
			return nullptr;
		}
		const auto it = s_offByArmor.find(a_armor);
		return it != s_offByArmor.end() ? &s_definitions[it->second] : nullptr;
	}

	int BundleState(const Definition& a_definition)
	{
		return !a_definition.bundleCarrier ? 0 : s_merged.contains(a_definition.bundleCarrier) ? 1 : 2;
	}

	const std::vector<Definition>& All()
	{
		return s_definitions;
	}

	void WriteTemplate(const RE::TESObjectARMO* a_armor, const std::vector<TemplateShape>& a_shapes)
	{
		static std::set<RE::FormID> s_done;
		if (!a_armor || !s_done.insert(a_armor->GetFormID()).second) {
			return;
		}
		const auto* file   = a_armor->GetFile(0);
		const auto  plugin = file ? std::string(file->fileName) : std::string("Unknown.esp");
		const auto  local  = a_armor->GetLocalFormID();
		std::error_code ec;
		std::filesystem::create_directories(kGenerated, ec);
		const auto stem = std::filesystem::path(plugin).stem().string();
		const auto path = std::filesystem::path(kGenerated) / std::format("{}_{:X}.json", stem, local);
		if (std::filesystem::exists(path, ec)) {
			return;
		}
		nlohmann::json j;
		j["omrVersion"] = 1;
		j["name"]       = a_armor->GetName();
		j["comment"]    = "Generated by OMR from the armor's 3D on the player. Sort the components into layers, then move "
		                  "this file up into Data/SKSE/Plugins/OpenMeshReplacer/ to use it.";
		j["requires"]   = nlohmann::json::array();
		j["requires"].push_back(plugin);
		nlohmann::json form = nlohmann::json::object();
		form["pluginName"]  = plugin;
		form["formID"]      = std::format("{:X}", local);
		nlohmann::json armor = nlohmann::json::object();
		armor["form"]        = form;
		armor["comment"]     = std::string(a_armor->GetName());
		j["armors"]          = nlohmann::json::array();
		j["armors"].push_back(armor);
		nlohmann::json layer = nlohmann::json::object();
		layer["id"]          = "layer1";
		layer["name"]        = "Layer 1";
		layer["order"]       = 1;
		j["layers"]          = nlohmann::json::array();
		j["layers"].push_back(layer);
		auto comps      = nlohmann::json::array();
		for (const auto& shape : a_shapes) {
			if (shape.skin) {
				continue;  // body skin shapes are never managed
			}
			nlohmann::json component = nlohmann::json::object();
			component["id"]          = shape.name;
			component["layer"]       = "layer1";
			component["shapes"]      = nlohmann::json::array();
			component["shapes"].push_back(shape.name);
			// its textures now, as a starting point for "textureSets" (not read by OMR from here)
			nlohmann::json textures = nlohmann::json::object();
			for (int i = 0; i < 8; ++i) {
				if (!shape.textures[i].empty()) {
					textures[TextureSlotName(i)] = shape.textures[i];
				}
			}
			if (!textures.empty()) {
				component["currentTextures"] = textures;
			}
			comps.push_back(component);
		}
		j["components"] = comps;
		auto skin       = nlohmann::json::array();
		for (const auto& shape : a_shapes) {
			if (shape.skin) {
				skin.push_back(shape.name);
			}
		}
		j["skinShapesNotManaged"] = skin;
		std::ofstream out(path);
		if (out) {
			out << j.dump(2);
			logger::info("[Definitions] template written: {}", path.string());
		}
	}

	UndressStep DefaultUndressStep(const std::string& a_part)
	{
		static const std::pair<const char*, UndressStep> kDefaults[] = {
			{ "head", { "OMR_UndressHead", 0.8f, 1.6f, 0.25f, 1.25f } },  // drop: when the clip's hands let go
			{ "hands", { "OMR_UndressHands", 0.9f, 1.8f, 0.25f, 1.2f } },
			{ "feet", { "OMR_UndressFeet", 1.0f, 2.0f, 0.25f, 1.35f } },
			{ "top", { "OMR_UndressTop", 1.2f, 2.6f, 0.2f, 1.6f } },
			{ "bottom", { "OMR_UndressBottom", 1.4f, 2.8f, 0.2f, 1.9f } },
		};
		for (const auto& [part, step] : kDefaults) {
			if (a_part == part) {
				return step;
			}
		}
		return {};
	}
}
