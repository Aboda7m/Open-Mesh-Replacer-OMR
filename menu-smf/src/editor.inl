// Part of main.cpp (included there, inside namespace OMRMenu): text fields, the conditions editor and the Workbench.
// Nothing here decides anything about armour: a document is edited as JSON and handed to OMR ("editorSave"), which
// checks, writes and loads it, exactly as for its own page.

	// ── text fields ───────────────────────────────────────────────────────────────────────────────────────────────
	std::string Trim(std::string a_text)
	{
		const auto first = a_text.find_first_not_of(" \t\r\n");
		if (first == std::string::npos) {
			return {};
		}
		return a_text.substr(first, a_text.find_last_not_of(" \t\r\n") - first + 1);
	}
	// removes the items of a JSON list a_test says yes to
	template <class P>
	void EraseWhere(json& a_list, P a_test)
	{
		if (a_list.is_array()) {
			std::erase_if(a_list.get_ref<json::array_t&>(), a_test);
		}
	}
	std::string Lower(std::string a_text)
	{
		for (auto& c : a_text) {
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
		return a_text;
	}

	// One line of text. True while it changes.
	bool InputStr(const char* a_label, std::string& a_value, const char* a_hint = nullptr, std::size_t a_room = 512)
	{
		std::vector<char> buffer((std::max)(a_room, a_value.size() + 256));
		std::memcpy(buffer.data(), a_value.c_str(), a_value.size() + 1);
		const bool changed = a_hint ? ui::InputTextWithHint(a_label, a_hint, buffer.data(), buffer.size()) : ui::InputText(a_label, buffer.data(), buffer.size());
		if (changed) {
			a_value = buffer.data();
		}
		return changed;
	}
	// Several lines (JSON). True while it changes.
	bool InputLines(const char* a_label, std::string& a_value, float a_lines, bool a_readOnly = false)
	{
		static std::vector<char> buffer;
		buffer.resize((std::max)(static_cast<std::size_t>(65536), a_value.size() * 2 + 4096));
		std::memcpy(buffer.data(), a_value.c_str(), a_value.size() + 1);
		const bool changed = ui::InputTextMultiline(a_label, buffer.data(), buffer.size(), ui::ImVec2{ -FLT_MIN, ui::GetTextLineHeight() * a_lines },
			a_readOnly ? ui::ImGuiInputTextFlags_ReadOnly : 0);
		if (changed && !a_readOnly) {
			a_value = buffer.data();
		}
		return changed;
	}
	std::string Dump(const json& a_value, int a_indent = 1)
	{
		return a_value.dump(a_indent, ' ', false, json::error_handler_t::replace);
	}
	void Hint(const char* a_text)
	{
		ui::PushStyleColor(ui::ImGuiCol_Text, kDim);
		ui::TextWrapped("%s", a_text);
		ui::PopStyleColor();
	}
	// A button that must be pressed twice (remove, delete). True on the second press.
	bool SureButton(const char* a_label, const std::string& a_key)
	{
		static std::string  sure;
		static std::uint64_t until = 0;
		const bool          armed = sure == a_key && GetTickCount64() < until;
		const auto          label = std::string(armed ? "Really?" : a_label) + "##" + a_key;
		if (ui::SmallButton(label.c_str())) {
			if (armed) {
				sure.clear();
				return true;
			}
			sure  = a_key;
			until = GetTickCount64() + 4000;
		}
		return false;
	}

	// ── conditions (the Workbench's rules and an underlayer's conditions) ─────────────────────────────────────────
	json          s_catalog;         // "editorCatalog": { conditions: { name: ["Field: type"] }, functions: [..] }
	std::uint64_t s_catalogAsked = 0;

	void NeedCatalog()
	{
		if (!s_catalog.is_object() && GetTickCount64() > s_catalogAsked + 3000) {
			s_catalogAsked = GetTickCount64();
			Send({ { "cmd", "editorCatalog" } });
		}
	}
	bool IsGroup(const std::string& a_name)
	{
		return a_name == "AND" || a_name == "OR" || a_name == "XOR" || a_name == "PLAYER";
	}
	// "0x00012EB7" / 77495 -> "12EB7" (as OMR's page writes form IDs)
	std::string HexId(const json& a_value)
	{
		if (a_value.is_number()) {
			return std::format("{:X}", a_value.get<std::uint64_t>());
		}
		auto text = Trim(a_value.is_string() ? a_value.get<std::string>() : std::string());
		if (text.size() > 1 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
			text = text.substr(2);
		}
		while (text.size() > 1 && text[0] == '0') {
			text.erase(0, 1);
		}
		for (auto& c : text) {
			c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
		}
		return text;
	}
	std::string FormText(const json& a_value)
	{
		if (a_value.is_null()) {
			return {};
		}
		if (!a_value.is_object()) {
			return a_value.is_string() ? a_value.get<std::string>() : Dump(a_value, -1);
		}
		if (a_value.contains("editorID") && a_value["editorID"].is_string()) {
			return a_value["editorID"].get<std::string>();
		}
		if (a_value.contains("pluginName") || a_value.contains("formID")) {
			return Str(a_value, "pluginName") + "|" + HexId(At(a_value, "formID"));
		}
		return Dump(a_value, -1);
	}
	std::string NumberText(const json& a_value)
	{
		if (a_value.is_null()) {
			return {};
		}
		if (a_value.is_number()) {
			return std::format("{}", a_value.get<double>());
		}
		if (a_value.is_object() && a_value.size() == 1 && a_value.contains("value") && a_value["value"].is_number()) {
			return std::format("{}", a_value["value"].get<double>());
		}
		return a_value.is_string() ? a_value.get<std::string>() : Dump(a_value, -1);
	}
	const std::vector<std::pair<const char*, json>>& Presets()
	{
		static const std::vector<std::pair<const char*, json>> presets = [] {
			const auto P = [](const char* a_text) { return json::parse(a_text, nullptr, false); };
			return std::vector<std::pair<const char*, json>>{
				{ "Weapon sheathed", P(R"({"condition":"IsWeaponDrawn","negated":true})") },
				{ "Weapon drawn", P(R"({"condition":"IsWeaponDrawn"})") },
				{ "Sneaking", P(R"({"condition":"IsSneaking"})") },
				{ "In combat", P(R"({"condition":"IsInCombat"})") },
				{ "Not in combat", P(R"({"condition":"IsInCombat","negated":true})") },
				{ "In a city or town (with its houses)", P(R"({"condition":"OR","Conditions":[{"condition":"LocationTreeHasKeyword","Keyword":{"editorID":"LocTypeCity"}},{"condition":"LocationTreeHasKeyword","Keyword":{"editorID":"LocTypeTown"}}]})") },
				{ "At home (player house)", P(R"({"condition":"LocationHasKeyword","Keyword":{"editorID":"LocTypePlayerHouse"}})") },
				{ "Inside a house, inn or dwelling", P(R"({"condition":"OR","Conditions":[{"condition":"GameCondition","text":"GetInCurrentLocType LocTypeDwelling == 1"},{"condition":"GameCondition","text":"GetInCurrentLocType LocTypeHouse == 1"},{"condition":"GameCondition","text":"GetInCurrentLocType LocTypeInn == 1"}]})") },
				{ "Indoors (any interior)", P(R"({"condition":"IsInInterior"})") },
				{ "Swimming", P(R"({"condition":"IsSwimming"})") },
				{ "On a mount", P(R"({"condition":"IsOnMount"})") },
				{ "At night (20:00 to 06:00)", P(R"({"condition":"OR","Conditions":[{"condition":"CurrentGameTime","Comparison":">=","Numeric value":{"value":20}},{"condition":"CurrentGameTime","Comparison":"<","Numeric value":{"value":6}}]})") },
			};
		}();
		return presets;
	}

	std::map<unsigned int, std::string> s_rawCondition;  // a condition being edited as JSON, by its ImGui id

	bool ConditionList(json& a_list);

	// The two "add" lists under a list of conditions. True: one was added.
	bool ConditionAdd(json& a_list)
	{
		bool changed = false;
		if (!a_list.is_array()) {
			a_list = json::array();
		}
		ui::SetNextItemWidth(ui::GetFontSize() * 16.0f);
		if (ui::BeginCombo("##preset", "Add a ready-made condition")) {
			for (const auto& [name, condition] : Presets()) {
				if (ui::Selectable(name)) {
					a_list.push_back(condition);
					changed = true;
				}
			}
			ui::EndCombo();
		}
		ui::SameLine();
		const auto& names = At(s_catalog, "conditions");
		if (!names.is_object()) {
			ui::TextColored(kDim, "loading the condition list...");
			return changed;
		}
		static std::string filter;
		ui::SetNextItemWidth(ui::GetFontSize() * 14.0f);
		if (ui::BeginCombo("##any", "Add any condition")) {
			InputStr("##filter", filter, "type to filter");
			const auto wanted = Lower(filter);
			for (const auto& [name, fields] : names.items()) {
				if (!wanted.empty() && Lower(name).find(wanted) == std::string::npos) {
					continue;
				}
				if (ui::Selectable(name.c_str())) {
					json condition = { { "condition", name } };
					if (IsGroup(name)) {
						condition["Conditions"] = json::array();
					}
					a_list.push_back(std::move(condition));
					changed = true;
				}
			}
			ui::EndCombo();
		}
		return changed;
	}

	// One condition's line(s). a_remove: the player asked to remove it.
	bool ConditionRow(json& a_condition, bool& a_remove)
	{
		bool changed = false;
		if (!a_condition.is_object()) {
			ui::TextColored(kOff, "%s", Dump(a_condition, -1).c_str());
			ui::SameLine();
			a_remove = ui::SmallButton("x");
			return false;
		}
		const auto name = Str(a_condition, "condition", "?");
		bool       negated = Bool(a_condition, "negated");
		if (ui::Checkbox("NOT", &negated)) {
			if (negated) {
				a_condition["negated"] = true;
			} else {
				a_condition.erase("negated");
			}
			changed = true;
		}
		ui::SameLine();
		ui::TextColored(kGood, "%s", name.c_str());
		const auto rawId = ui::GetID("raw");
		const auto raw   = s_rawCondition.find(rawId);
		ui::SameLine();
		if (raw == s_rawCondition.end()) {
			if (ui::SmallButton("{ }")) {
				s_rawCondition[rawId] = Dump(a_condition);
			}
			ui::SetItemTooltip("Edit this condition as JSON");
		} else {
			if (ui::SmallButton("apply")) {
				auto parsed = json::parse(raw->second, nullptr, false, true);
				if (parsed.is_object()) {
					a_condition = std::move(parsed);
					s_rawCondition.erase(rawId);
					return true;
				}
				Note("That is not a JSON object: nothing was changed.");
			}
			ui::SameLine();
			if (ui::SmallButton("cancel")) {
				s_rawCondition.erase(rawId);
				return false;
			}
		}
		ui::SameLine();
		a_remove = ui::SmallButton("remove");
		if (const auto editing = s_rawCondition.find(rawId); editing != s_rawCondition.end()) {
			InputLines("##rawtext", editing->second, 8.0f);
			return changed;
		}
		ui::Indent();
		if (name == "GameCondition") {
			if (a_condition.contains("function")) {
				Hint(Dump(a_condition, -1).c_str());
			} else {
				auto text = Str(a_condition, "text");
				ui::SetNextItemWidth(ui::GetFontSize() * 26.0f);
				if (InputStr("##text", text, "GetInCurrentLocType LocTypeInn == 1")) {
					a_condition["text"] = text;
					changed             = true;
				}
				const auto& functions = Items(s_catalog, "functions");
				if (!functions.empty()) {
					static std::string filter;
					ui::SameLine();
					ui::SetNextItemWidth(ui::GetFontSize() * 8.0f);
					if (ui::BeginCombo("##fn", "function")) {
						InputStr("##fnfilter", filter, "type to filter");
						const auto wanted = Lower(filter);
						int        shown  = 0;
						for (const auto& function : functions) {
							if (!function.is_string()) {
								continue;
							}
							const auto& fn = function.get_ref<const std::string&>();
							if ((!wanted.empty() && Lower(fn).find(wanted) == std::string::npos) || ++shown > 200) {
								continue;
							}
							if (ui::Selectable(fn.c_str())) {
								a_condition["text"] = fn + " == 1";
								changed             = true;
							}
						}
						ui::EndCombo();
					}
				}
			}
		} else if (IsGroup(name)) {
			auto& inner = a_condition["Conditions"];
			changed     = ConditionList(inner) || changed;
		} else {
			std::set<std::string> known;
			for (const auto& spec : Items(At(s_catalog, "conditions"), name.c_str())) {
				if (!spec.is_string()) {
					continue;
				}
				const auto& text  = spec.get_ref<const std::string&>();
				const auto  colon = text.find(':');
				if (colon == std::string::npos || colon == 0) {
					continue;
				}
				const auto key  = text.substr(0, colon);
				const auto type = Lower(Trim(text.substr(colon + 1)));
				known.insert(key);
				ui::PushID(key.c_str());
				ui::AlignTextToFramePadding();
				ui::TextColored(kDim, "%s", key.c_str());
				ui::SameLine();
				if (type.starts_with("bool")) {
					bool on = Bool(a_condition, key.c_str());
					if (ui::Checkbox("##b", &on)) {
						if (on) {
							a_condition[key] = true;
						} else {
							a_condition.erase(key);
						}
						changed = true;
					}
				} else if (key == "Comparison") {
					static const char* const kOps[] = { "==", "!=", ">", ">=", "<", "<=" };
					const auto              now    = Str(a_condition, "Comparison", "==");
					ui::SetNextItemWidth(ui::GetFontSize() * 4.0f);
					if (ui::BeginCombo("##cmp", now.c_str())) {
						for (const auto* op : kOps) {
							if (ui::Selectable(op, now == op)) {
								a_condition["Comparison"] = op;
								changed                   = true;
							}
						}
						ui::EndCombo();
					}
				} else if (key == "Numeric value" || type.starts_with("{value}")) {
					auto value = NumberText(At(a_condition, key.c_str()));
					ui::SetNextItemWidth(ui::GetFontSize() * 8.0f);
					if (InputStr("##n", value, "number")) {
						value = Trim(value);
						if (value.empty()) {
							a_condition.erase(key);
						} else if (value[0] == '{') {
							if (auto parsed = json::parse(value, nullptr, false); parsed.is_object()) {
								a_condition[key] = std::move(parsed);
							}
						} else {
							char*        end    = nullptr;
							const double number = std::strtod(value.c_str(), &end);
							if (end != value.c_str()) {
								a_condition[key] = { { "value", number } };
							}
						}
						changed = true;
					}
				} else if (type.starts_with("form") || type.starts_with("keyword")) {
					auto value = FormText(At(a_condition, key.c_str()));
					ui::SetNextItemWidth(ui::GetFontSize() * 20.0f);
					if (InputStr("##f", value, "EditorID or Plugin.esp|FormID")) {
						value = Trim(value);
						if (value.empty()) {
							a_condition.erase(key);
						} else if (const auto bar = value.find('|'); bar != std::string::npos && bar > 0) {
							a_condition[key] = { { "pluginName", Trim(value.substr(0, bar)) }, { "formID", HexId(json(value.substr(bar + 1))) } };
						} else {
							a_condition[key] = { { "editorID", value } };
						}
						changed = true;
					}
				} else {
					const auto& now   = At(a_condition, key.c_str());
					auto        value = now.is_string() ? now.get<std::string>() : now.is_null() ? std::string() : Dump(now, -1);
					ui::SetNextItemWidth(ui::GetFontSize() * 20.0f);
					if (InputStr("##t", value, type.c_str())) {
						if (Trim(value).empty()) {
							a_condition.erase(key);
						} else {
							a_condition[key] = value;
						}
						changed = true;
					}
				}
				ui::PopID();
			}
			static const std::set<std::string> kSkip = { "condition", "requiredVersion", "negated", "disabled", "comment", "Conditions", "Comparison", "Numeric value", "text", "function", "params" };
			for (const auto& [key, value] : a_condition.items()) {
				if (!kSkip.contains(key) && !known.contains(key)) {
					ui::TextColored(kDim, "%s: %s", key.c_str(), FormText(value).c_str());
				}
			}
		}
		ui::Unindent();
		return changed;
	}

	// A list of conditions with its "add" lists. True: something changed.
	bool ConditionList(json& a_list)
	{
		NeedCatalog();
		if (!a_list.is_array()) {
			a_list = json::array();
		}
		bool changed = false;
		int  remove  = -1;
		for (std::size_t i = 0; i < a_list.size(); ++i) {
			ui::PushID(static_cast<int>(i));
			bool gone = false;
			changed   = ConditionRow(a_list[i], gone) || changed;
			if (gone) {
				remove = static_cast<int>(i);
			}
			ui::PopID();
		}
		if (remove >= 0) {
			a_list.erase(a_list.begin() + remove);
			s_rawCondition.clear();
			changed = true;
		}
		ui::PushID("add");
		changed = ConditionAdd(a_list) || changed;
		ui::PopID();
		return changed;
	}

	// ── Workbench: make and edit a definition ─────────────────────────────────────────────────────────────────────
	struct Editor
	{
		bool          open = false;
		std::string   file;            // the file it is saved to
		bool          own = false;     // written by a menu: saved over itself
		json          doc;
		std::string   message;
		bool          messageOk = false;
		bool          showJson = false;
		bool          rawOpen = false;  // the whole document as JSON
		std::string   raw;
		std::set<int> picked;           // components ticked (merge)
		std::string   opening;          // a file that was asked for
	};
	Editor                      s_ed;
	std::map<std::string, json> s_pluginArmors;  // "editorPlugin": lower-case plugin -> its armours
	std::uint64_t               s_editorModeAt = 0;

	// OMR lists every worn item's shapes ("editorWorn") only while an editor is open. Said again every second while
	// the Workbench is drawn; OMR forgets it by itself, so its own page's editor is never switched off from here.
	void EditorMode()
	{
		if (GetTickCount64() > s_editorModeAt + 1000) {
			s_editorModeAt = GetTickCount64();
			Send({ { "cmd", "editorMode" }, { "on", true }, { "source", "external" } });
		}
	}
	std::string Slug(const std::string& a_text)
	{
		std::string out;
		for (const char c : Lower(a_text)) {
			if (std::isalnum(static_cast<unsigned char>(c))) {
				out += c;
			} else if (!out.empty() && out.back() != '_') {
				out += '_';
			}
		}
		while (!out.empty() && out.back() == '_') {
			out.pop_back();
		}
		return out.empty() ? "item" : out;
	}
	std::string UniqueId(const std::string& a_base, const json& a_list)
	{
		const auto taken = [&](const std::string& a_id) {
			for (const auto& item : a_list) {
				if (Str(item, "id") == a_id) {
					return true;
				}
			}
			return false;
		};
		auto id = a_base;
		for (int n = 2; taken(id); ++n) {
			id = a_base + "_" + std::to_string(n);
		}
		return id;
	}
	json& EdList(const char* a_key)
	{
		auto& list = s_ed.doc[a_key];
		if (!list.is_array()) {
			list = json::array();
		}
		return list;
	}
	int EdArmorIndex(const std::string& a_plugin, const std::string& a_formID)
	{
		const auto& armors = EdList("armors");
		for (std::size_t i = 0; i < armors.size(); ++i) {
			const auto& form = At(armors[i], "form");
			if (Lower(Str(form, "pluginName")) == Lower(a_plugin) && HexId(At(form, "formID")) == HexId(json(a_formID))) {
				return static_cast<int>(i);
			}
		}
		return -1;
	}
	int EdComponentOfShape(const std::string& a_shape)
	{
		const auto& components = EdList("components");
		for (std::size_t i = 0; i < components.size(); ++i) {
			for (const auto& shape : Items(components[i], "shapes")) {
				if (shape.is_string() && Lower(shape.get<std::string>()) == Lower(a_shape)) {
					return static_cast<int>(i);
				}
			}
		}
		return -1;
	}
	void EdAddShape(const std::string& a_shape)
	{
		if (EdComponentOfShape(a_shape) >= 0) {
			return;
		}
		auto& components = EdList("components");
		json  component  = { { "id", UniqueId(Slug(a_shape), components) }, { "shapes", json::array({ a_shape }) } };
		if (const auto& layers = EdList("layers"); !layers.empty()) {
			component["layer"] = Str(layers[0], "id");
		}
		components.push_back(std::move(component));
	}
	void EdRemoveShape(const std::string& a_shape)
	{
		auto& components = EdList("components");
		if (const int index = EdComponentOfShape(a_shape); index >= 0) {
			auto& shapes = components[index]["shapes"];
			EraseWhere(shapes, [&](const json& a_item) { return a_item.is_string() && Lower(a_item.get<std::string>()) == Lower(a_shape); });
			if (shapes.empty()) {
				components.erase(components.begin() + index);
			}
		}
	}
	void EdAddArmor(const json& a_worn, bool a_withShapes)
	{
		if (EdArmorIndex(Str(a_worn, "plugin"), Str(a_worn, "formID")) < 0) {
			EdList("armors").push_back({ { "form", { { "pluginName", Str(a_worn, "plugin") }, { "formID", HexId(At(a_worn, "formID")) } } }, { "comment", Str(a_worn, "name") } });
		}
		if (a_withShapes) {
			for (const auto& shape : Items(a_worn, "shapes")) {
				if (!Bool(shape, "skin")) {
					EdAddShape(Str(shape, "name"));
				}
			}
		}
	}
	// what OMR's page does to a document it opens: the lists exist, "shapes" is a list, "layerRules" sit in their layer
	void EdNormalize(json& a_doc)
	{
		if (!a_doc.is_object()) {
			a_doc = json::object();
		}
		for (const auto* key : { "layers", "components", "armors" }) {
			if (!a_doc[key].is_array()) {
				a_doc[key] = json::array();
			}
		}
		for (auto& component : a_doc["components"]) {
			if (component.is_object() && component.contains("shapes") && component["shapes"].is_string()) {
				component["shapes"] = json::array({ component["shapes"] });
			}
		}
		if (a_doc.contains("layerRules") && a_doc["layerRules"].is_array()) {
			auto rest = json::array();
			for (auto& rule : a_doc["layerRules"]) {
				bool put = false;
				for (auto& layer : a_doc["layers"]) {
					if (rule.is_object() && layer.is_object() && Str(layer, "id") == Str(rule, "layer") && !Str(rule, "layer").empty()) {
						auto copy = rule;
						copy.erase("layer");
						if (!layer["rules"].is_array()) {
							layer["rules"] = json::array();
						}
						layer["rules"].push_back(std::move(copy));
						put = true;
						break;
					}
				}
				if (!put) {
					rest.push_back(rule);
				}
			}
			if (rest.empty()) {
				a_doc.erase("layerRules");
			} else {
				a_doc["layerRules"] = std::move(rest);
			}
		}
	}
	void EdReset()
	{
		s_ed = Editor{};
		s_rawCondition.clear();
	}
	void EdNew()
	{
		EdReset();
		s_ed.open = true;
		s_ed.doc  = { { "omrVersion", 1 }, { "name", "" }, { "armors", json::array() },
			 { "layers", json::array({ { { "id", "layer1" }, { "name", "Layer 1" }, { "order", 1 } } }) }, { "components", json::array() } };
		for (const auto& worn : Items(s_state, "editorWorn")) {
			if (Str(worn, "file").empty()) {
				EdAddArmor(worn, true);
				if (Str(s_ed.doc, "name").empty()) {
					s_ed.doc["name"] = Str(worn, "name");
				}
			}
		}
	}
	std::string EdDefaultFile()
	{
		auto slug = Slug(Str(s_ed.doc, "name", "armor"));
		std::ranges::replace(slug, '_', '-');
		return slug + ".json";
	}
	// the document as it is written: the same last steps as OMR's page
	json EdBuild()
	{
		auto doc = s_ed.doc;
		if (!doc.contains("omrVersion")) {
			doc["omrVersion"] = 1;
		}
		doc["editor"] = "OMR menu";
		doc["name"]   = Trim(Str(doc, "name")).empty() ? std::string("Unnamed") : Trim(Str(doc, "name"));
		auto                  requires_ = json::array();
		std::set<std::string> seen;
		const auto            add = [&](const std::string& a_plugin) {
			if (!a_plugin.empty() && seen.insert(Lower(a_plugin)).second) {
				requires_.push_back(a_plugin);
			}
		};
		for (const auto& plugin : Items(doc, "requires")) {
			if (plugin.is_string()) {
				add(plugin.get<std::string>());
			}
		}
		for (const auto& armor : Items(doc, "armors")) {
			add(Str(At(armor, "form"), "pluginName"));
		}
		doc["requires"] = std::move(requires_);
		int order = 0;
		for (auto& layer : doc["layers"]) {
			if (layer.is_object()) {
				layer["order"] = ++order;
				if (layer.contains("rules") && layer["rules"].empty()) {
					layer.erase("rules");
				}
			}
		}
		for (auto& component : doc["components"]) {
			if (component.is_object()) {
				if (component.contains("rules") && component["rules"].empty()) {
					component.erase("rules");
				}
				if (Str(component, "layer").empty()) {
					component.erase("layer");
				}
			}
		}
		return doc;
	}
	std::vector<std::string> EdProblems()
	{
		std::vector<std::string> problems;
		if (Trim(Str(s_ed.doc, "name")).empty()) {
			problems.push_back("Give the definition a name.");
		}
		if (EdList("armors").empty()) {
			problems.push_back("No armour is included (Armour and shapes).");
		}
		if (EdList("components").empty()) {
			problems.push_back("No shape is included, so nothing would be managed (Armour and shapes).");
		}
		std::set<std::string> layers, ids;
		for (const auto& layer : EdList("layers")) {
			if (!layers.insert(Str(layer, "id")).second || Str(layer, "id").empty()) {
				problems.push_back("Two layers have the same id, or one has none.");
			}
		}
		for (const auto& component : EdList("components")) {
			const auto id = Str(component, "id");
			if (id.empty() || !ids.insert(id).second) {
				problems.push_back("Two components have the same id, or one has none: " + id);
			}
			if (const auto layer = Str(component, "layer"); !layer.empty() && !layers.contains(layer)) {
				problems.push_back("Component " + id + " is in a layer that does not exist.");
			}
		}
		for (const auto& worn : Items(s_state, "editorWorn")) {
			if (const auto file = Str(worn, "file"); !file.empty() && file != s_ed.file && EdArmorIndex(Str(worn, "plugin"), Str(worn, "formID")) >= 0) {
				problems.push_back(Str(worn, "name") + " is already in " + file + ". The file with the higher priority wins (set it under Save).");
			}
		}
		return problems;
	}

	// a layer's or a component's rules
	void EdRules(json& a_owner)
	{
		auto& rules = a_owner["rules"];
		if (!rules.is_array()) {
			rules = json::array();
		}
		int remove = -1;
		for (std::size_t r = 0; r < rules.size(); ++r) {
			auto& rule = rules[r];
			if (!rule.is_object()) {
				continue;
			}
			ui::PushID(static_cast<int>(r));
			ui::Separator();
			const bool hide = Str(rule, "effect", "hidden") != "visible";
			ui::SetNextItemWidth(ui::GetFontSize() * 7.0f);
			if (ui::BeginCombo("##effect", hide ? "hide it" : "show it")) {
				if (ui::Selectable("hide it", hide)) {
					rule["effect"] = "hidden";
				}
				if (ui::Selectable("show it", !hide)) {
					rule["effect"] = "visible";
				}
				ui::EndCombo();
			}
			ui::SameLine();
			int priority = Int(rule, "priority");
			ui::SetNextItemWidth(ui::GetFontSize() * 7.0f);
			if (ui::InputInt("priority", &priority)) {
				rule["priority"] = priority;
			}
			ui::SameLine();
			auto comment = Str(rule, "comment");
			ui::SetNextItemWidth(ui::GetFontSize() * 16.0f);
			if (InputStr("##note", comment, "a note (shown in the menu)")) {
				rule["comment"] = comment;
			}
			ui::SameLine();
			if (ui::SmallButton("remove rule")) {
				remove = static_cast<int>(r);
			}
			ui::TextColored(kDim, "when all of these are true:");
			ui::Indent();
			ConditionList(rule["conditions"]);
			ui::Unindent();
			ui::PopID();
		}
		if (remove >= 0) {
			rules.erase(rules.begin() + remove);
			s_rawCondition.clear();
		}
		if (ui::Button("Add a rule")) {
			rules.push_back({ { "effect", "hidden" }, { "priority", 0 }, { "comment", "" }, { "conditions", json::array() } });
		}
	}

	void EdStepArmor()
	{
		Hint("Tick the worn items this definition is for, and the shapes it manages. Unticked shapes are always shown. Body skin is never managed.");
		const auto& worn = Items(s_state, "editorWorn");
		if (worn.empty()) {
			Hint("Nothing worn is listed yet (it comes a moment after this page opens), or you wear nothing.");
		}
		std::set<std::string> plugins;
		for (const auto& item : worn) {
			const auto plugin = Str(item, "plugin"), formID = Str(item, "formID");
			plugins.insert(plugin);
			ui::PushID((plugin + "|" + formID).c_str());
			bool in = EdArmorIndex(plugin, formID) >= 0;
			if (ui::Checkbox(Str(item, "name", "(no name)").c_str(), &in)) {
				if (in) {
					EdAddArmor(item, true);
				} else {
					auto& armors = EdList("armors");
					armors.erase(armors.begin() + EdArmorIndex(plugin, formID));
					for (const auto& shape : Items(item, "shapes")) {
						EdRemoveShape(Str(shape, "name"));
					}
				}
			}
			ui::SameLine();
			const auto other = Str(item, "file");
			ui::TextColored(kDim, "%s  slots %s%s%s", plugin.c_str(), Str(item, "slots").c_str(), other.empty() ? "" : "  already in ", other.c_str());
			if (in) {
				ui::Indent();
				for (const auto& shape : Items(item, "shapes")) {
					const auto name = Str(shape, "name");
					if (Bool(shape, "skin")) {
						ui::TextColored(kDim, "%s (body skin)", name.c_str());
						continue;
					}
					bool managed = EdComponentOfShape(name) >= 0;
					if (ui::Checkbox(name.c_str(), &managed)) {
						if (managed) {
							EdAddShape(name);
						} else {
							EdRemoveShape(name);
						}
					}
				}
				ui::Unindent();
			}
			ui::PopID();
		}
		ui::SeparatorText("Armours in this definition");
		auto& armors = EdList("armors");
		int   remove = -1;
		for (std::size_t i = 0; i < armors.size(); ++i) {
			const auto& form = At(armors[i], "form");
			ui::PushID(static_cast<int>(i));
			ui::Text("%s  (%s|%s)", Str(armors[i], "comment", "armour").c_str(), Str(form, "pluginName", Str(form, "editorID").c_str()).c_str(), HexId(At(form, "formID")).c_str());
			ui::SameLine();
			if (ui::SmallButton("remove")) {
				remove = static_cast<int>(i);
			}
			ui::PopID();
			plugins.insert(Str(form, "pluginName"));
		}
		if (remove >= 0) {
			armors.erase(armors.begin() + remove);
		}
		ui::SeparatorText("Variants: other armours of the same plugin");
		Hint("Tick variants that use the same shape names (colours, light / heavy) so they share the definition.");
		for (const auto& plugin : plugins) {
			if (plugin.empty()) {
				continue;
			}
			ui::PushID(plugin.c_str());
			const auto list = s_pluginArmors.find(Lower(plugin));
			if (list == s_pluginArmors.end()) {
				if (ui::Button(("Show the other armours of " + plugin).c_str())) {
					Send({ { "cmd", "editorPlugin" }, { "plugin", plugin } });
				}
			} else if (ui::TreeNode(plugin.c_str(), "%s: %d armour(s)", plugin.c_str(), static_cast<int>(list->second.size()))) {
				for (const auto& armor : list->second) {
					const auto formID = Str(armor, "formID");
					bool       in     = EdArmorIndex(plugin, formID) >= 0;
					const auto label  = Str(armor, "name") + "  (" + formID + ")" + (Str(armor, "file").empty() ? "" : "  in " + Str(armor, "file")) + "##" + formID;
					if (ui::Checkbox(label.c_str(), &in)) {
						if (in) {
							EdAddArmor(json{ { "plugin", plugin }, { "formID", formID }, { "name", Str(armor, "name") } }, false);
						} else {
							armors.erase(armors.begin() + EdArmorIndex(plugin, formID));
						}
					}
				}
				ui::TreePop();
			}
			ui::PopID();
		}
	}

	void EdStepLayers()
	{
		Hint("A layer is a group of pieces that is shown or hidden together. The order is also the hotkey number.");
		auto& layers = EdList("layers");
		int   remove = -1, up = -1;
		for (std::size_t i = 0; i < layers.size(); ++i) {
			auto& layer = layers[i];
			ui::PushID(static_cast<int>(i));
			ui::AlignTextToFramePadding();
			ui::Text("%d.", static_cast<int>(i) + 1);
			ui::SameLine();
			auto name = Str(layer, "name");
			ui::SetNextItemWidth(ui::GetFontSize() * 12.0f);
			if (InputStr("##name", name, "name")) {
				layer["name"] = name;
			}
			ui::SameLine();
			ui::TextColored(kDim, "id %s", Str(layer, "id").c_str());
			ui::SameLine();
			bool visible = Bool(layer, "visible", true);
			if (ui::Checkbox("shown when no rule matches", &visible)) {
				if (visible) {
					layer.erase("visible");
				} else {
					layer["visible"] = false;
				}
			}
			ui::SameLine();
			if (i > 0 && ui::SmallButton("up")) {
				up = static_cast<int>(i);
			}
			ui::SameLine();
			if (i + 1 < layers.size() && ui::SmallButton("down")) {
				up = static_cast<int>(i) + 1;
			}
			ui::SameLine();
			if (ui::SmallButton("delete")) {
				remove = static_cast<int>(i);
			}
			ui::PopID();
		}
		if (up > 0) {
			std::swap(layers[up], layers[up - 1]);
		}
		if (remove >= 0) {
			const auto id = Str(layers[remove], "id");
			for (auto& component : EdList("components")) {
				if (Str(component, "layer") == id) {
					component.erase("layer");
				}
			}
			layers.erase(layers.begin() + remove);
		}
		if (ui::Button("Add a layer")) {
			const auto id = UniqueId("layer" + std::to_string(layers.size() + 1), layers);
			layers.push_back({ { "id", id }, { "name", "Layer " + std::to_string(layers.size() + 1) }, { "order", layers.size() + 1 } });
		}
	}

	void EdStepComponents()
	{
		Hint("One piece per ticked shape to start with. Tick several and merge them into one piece; a merged piece can be split again. "
			 "Shapes are names from the armour's 3D, separated by commas; * and ? are wildcards.");
		auto& components = EdList("components");
		auto& layers     = EdList("layers");
		int   remove = -1, split = -1;
		for (std::size_t i = 0; i < components.size(); ++i) {
			auto& component = components[i];
			ui::PushID(static_cast<int>(i));
			bool picked = s_ed.picked.contains(static_cast<int>(i));
			if (ui::Checkbox("##pick", &picked)) {
				if (picked) {
					s_ed.picked.insert(static_cast<int>(i));
				} else {
					s_ed.picked.erase(static_cast<int>(i));
				}
			}
			ui::SameLine();
			auto id = Str(component, "id");
			ui::SetNextItemWidth(ui::GetFontSize() * 11.0f);
			if (InputStr("##id", id, "id")) {
				component["id"] = Trim(id);
			}
			ui::SameLine();
			const auto  layer = Str(component, "layer");
			std::string label = "no layer";
			for (const auto& l : layers) {
				if (Str(l, "id") == layer) {
					label = Str(l, "name", layer.c_str());
				}
			}
			if (!layer.empty() && label == "no layer") {
				label = layer + " (missing)";
			}
			ui::SetNextItemWidth(ui::GetFontSize() * 9.0f);
			if (ui::BeginCombo("##layer", label.c_str())) {
				if (ui::Selectable("no layer", layer.empty())) {
					component.erase("layer");
				}
				for (const auto& l : layers) {
					const auto lid = Str(l, "id");
					if (ui::Selectable((Str(l, "name", lid.c_str()) + "##" + lid).c_str(), lid == layer)) {
						component["layer"] = lid;
					}
				}
				ui::EndCombo();
			}
			ui::SameLine();
			bool follow = component.contains("followLayer") ? Bool(component, "followLayer") : !layer.empty();
			if (ui::Checkbox("follows its layer", &follow)) {
				if (follow) {
					component.erase("followLayer");
				} else {
					component["followLayer"] = false;
				}
			}
			ui::SameLine();
			if (Items(component, "shapes").size() > 1 && ui::SmallButton("split")) {
				split = static_cast<int>(i);
			}
			ui::SameLine();
			if (ui::SmallButton("remove")) {
				remove = static_cast<int>(i);
			}
			std::string shapes;
			for (const auto& shape : Items(component, "shapes")) {
				if (shape.is_string()) {
					shapes += (shapes.empty() ? "" : ", ") + shape.get<std::string>();
				}
			}
			ui::SetNextItemWidth(-FLT_MIN);
			if (InputStr("##shapes", shapes, "shape names, separated by commas", 2048)) {
				auto list = json::array();
				for (std::size_t from = 0; from <= shapes.size();) {
					const auto comma = (std::min)(shapes.find(',', from), shapes.size());
					if (const auto name = Trim(shapes.substr(from, comma - from)); !name.empty()) {
						list.push_back(name);
					}
					from = comma + 1;
				}
				component["shapes"] = std::move(list);
			}
			ui::PopID();
		}
		if (split >= 0) {
			const auto shapes = components[split]["shapes"];
			const auto layer  = Str(components[split], "layer");
			components[split]["shapes"] = json::array({ shapes[0] });
			for (std::size_t s = 1; s < shapes.size(); ++s) {
				json made = { { "id", UniqueId(Slug(shapes[s].is_string() ? shapes[s].get<std::string>() : "piece"), components) }, { "shapes", json::array({ shapes[s] }) } };
				if (!layer.empty()) {
					made["layer"] = layer;
				}
				components.push_back(std::move(made));
			}
			s_ed.picked.clear();
		}
		if (remove >= 0) {
			components.erase(components.begin() + remove);
			s_ed.picked.clear();
		}
		if (s_ed.picked.size() > 1) {
			if (ui::Button("Merge the ticked pieces into one")) {
				const int first = *s_ed.picked.begin();
				for (auto it = s_ed.picked.rbegin(); it != s_ed.picked.rend(); ++it) {
					if (*it != first && *it < static_cast<int>(components.size())) {
						for (const auto& shape : Items(components[*it], "shapes")) {
							components[first]["shapes"].push_back(shape);
						}
						components.erase(components.begin() + *it);
					}
				}
				s_ed.picked.clear();
			}
		}
		if (ui::Button("Add an empty piece")) {
			components.push_back({ { "id", UniqueId("piece", components) }, { "shapes", json::array() } });
		}
	}

	void EdStepRules()
	{
		Hint("A rule hides or shows its layer or piece while its conditions are true. Of the rules that are true the highest priority wins. "
			 "Forms are typed as an editor ID (LocTypeCity) or Plugin.esp|FormID.");
		ui::SeparatorText("Layers");
		auto& layers = EdList("layers");
		for (std::size_t i = 0; i < layers.size(); ++i) {
			ui::PushID(("L" + std::to_string(i)).c_str());
			const auto count = Items(layers[i], "rules").size();
			if (ui::TreeNode("layer", "%s: %d rule(s)", Str(layers[i], "name", Str(layers[i], "id").c_str()).c_str(), static_cast<int>(count))) {
				EdRules(layers[i]);
				ui::TreePop();
			}
			ui::PopID();
		}
		ui::SeparatorText("Pieces (their own rules come before their layer)");
		auto& components = EdList("components");
		for (std::size_t i = 0; i < components.size(); ++i) {
			ui::PushID(("C" + std::to_string(i)).c_str());
			const auto count = Items(components[i], "rules").size();
			if (ui::TreeNode("piece", "%s: %d rule(s)", Str(components[i], "id").c_str(), static_cast<int>(count))) {
				EdRules(components[i]);
				ui::TreePop();
			}
			ui::PopID();
		}
	}

	void EdStepSave()
	{
		auto name = Str(s_ed.doc, "name");
		if (InputStr("Name", name)) {
			s_ed.doc["name"] = name;
		}
		if (s_ed.own) {
			ui::Text("File: %s (saved over itself)", s_ed.file.c_str());
		} else {
			if (s_ed.file.empty()) {
				s_ed.file = EdDefaultFile();
			}
			InputStr("File name", s_ed.file, "my-armour.json");
			Hint("Written to Data/SKSE/Plugins/OpenMeshReplacer (with Mod Organizer 2: the overwrite folder). An author's file is never changed.");
		}
		int priority = Int(s_ed.doc, "priority");
		ui::SetNextItemWidth(ui::GetFontSize() * 8.0f);
		if (ui::InputInt("Priority (the higher file wins an armour)", &priority)) {
			s_ed.doc["priority"] = priority;
		}
		const auto problems = EdProblems();
		for (const auto& problem : problems) {
			ui::TextColored(kOff, "%s", problem.c_str());
		}
		if (ui::Button("Save and load it now")) {
			const auto file = s_ed.own ? s_ed.file : Trim(s_ed.file.empty() ? EdDefaultFile() : s_ed.file);
			s_ed.message   = "Saving...";
			s_ed.messageOk = false;
			Send({ { "cmd", "editorSave" }, { "file", file }, { "doc", EdBuild() } });
		}
		if (!s_ed.message.empty()) {
			ui::PushStyleColor(ui::ImGuiCol_Text, s_ed.messageOk ? kGood : kOff);
			ui::TextWrapped("%s", s_ed.message.c_str());
			ui::PopStyleColor();
		}
		ui::Checkbox("Show the JSON that is written", &s_ed.showJson);
		if (s_ed.showJson) {
			auto text = Dump(EdBuild(), 2);
			InputLines("##json", text, 18.0f, true);
		}
		ui::SeparatorText("Everything else in the file");
		Hint("Keys this editor has no fields for (transitions, delays, undress, textureSets, physics, bundle, basket...) are kept as they are. "
			 "Here the whole document can be edited as JSON.");
		if (!s_ed.rawOpen) {
			if (ui::Button("Edit the whole document as JSON")) {
				s_ed.raw     = Dump(s_ed.doc, 2);
				s_ed.rawOpen = true;
			}
		} else {
			InputLines("##rawdoc", s_ed.raw, 22.0f);
			if (ui::Button("Use this JSON")) {
				auto parsed = json::parse(s_ed.raw, nullptr, false, true);
				if (parsed.is_object()) {
					EdNormalize(parsed);
					s_ed.doc     = std::move(parsed);
					s_ed.rawOpen = false;
					s_rawCondition.clear();
				} else {
					Note("That is not a JSON object: nothing was changed.");
				}
			}
			ui::SameLine();
			if (ui::Button("Cancel")) {
				s_ed.rawOpen = false;
			}
		}
	}

	void __stdcall RenderWorkbench()
	{
		try {
			if (!Poll()) {
				return;
			}
			EditorMode();
			if (!s_ed.open) {
				Hint("Make a definition for what you wear, or change one. Nothing is written before Save.");
				if (ui::Button("New definition from the armour I am wearing")) {
					EdNew();
				}
				ui::SeparatorText("Definitions");
				for (const auto& armor : Items(s_state, "armors")) {
					const auto file = Str(armor, "file");
					const bool own  = Bool(armor, "editor");
					ui::PushID(file.c_str());
					if (ui::SmallButton(own ? "Edit" : "Copy and edit")) {
						s_ed.opening = file;
						Send({ { "cmd", "editorOpen" }, { "file", file }, { "copy", !own } });
					}
					ui::SameLine();
					ui::Text("%s", Str(armor, "name", file.c_str()).c_str());
					ui::SameLine();
					ui::TextColored(kDim, "%s%s", file.c_str(), Bool(armor, "worn") ? "  (worn)" : "");
					ui::PopID();
				}
				Hint("\"Copy and edit\" opens a copy that is saved under a new name with a higher priority (comments are not copied).");
				return;
			}
			ui::Text("%s", s_ed.own ? ("Editing " + s_ed.file).c_str() : "New definition");
			ui::SameLine();
			if (SureButton("Close without saving", "edclose")) {
				EdReset();
				return;
			}
			if (ui::BeginTabBar("steps")) {
				if (ui::BeginTabItem("1 Armour and shapes")) {
					EdStepArmor();
					ui::EndTabItem();
				}
				if (ui::BeginTabItem("2 Layers")) {
					EdStepLayers();
					ui::EndTabItem();
				}
				if (ui::BeginTabItem("3 Pieces")) {
					EdStepComponents();
					ui::EndTabItem();
				}
				if (ui::BeginTabItem("4 Rules")) {
					EdStepRules();
					ui::EndTabItem();
				}
				if (ui::BeginTabItem("5 Save")) {
					EdStepSave();
					ui::EndTabItem();
				}
				ui::EndTabBar();
			}
		} catch (const std::exception& e) {
			Log("the Workbench page failed to draw: %s", e.what());
		} catch (...) {
			Log("the Workbench page failed to draw");
		}
	}

	// answers that belong to the editor; true: taken
	bool EditorReply(const json& a_reply, const std::string& a_type)
	{
		if (a_type == "catalog") {
			s_catalog = a_reply;
		} else if (a_type == "pluginArmors") {
			s_pluginArmors[Lower(Str(a_reply, "plugin"))] = At(a_reply, "armors").is_array() ? At(a_reply, "armors") : json::array();
		} else if (a_type == "doc") {
			const auto file = Str(a_reply, "file");
			if (!Bool(a_reply, "ok")) {
				Note("Could not open " + file + ": " + Str(a_reply, "error"));
				return true;
			}
			if (file != s_ed.opening) {
				return true;  // asked for by OMR's own menu
			}
			const bool copy = Bool(a_reply, "copy");
			auto       doc  = At(a_reply, "doc");
			EdNormalize(doc);
			EdReset();
			s_ed.open = true;
			s_ed.own  = !copy;
			s_ed.file = file;
			if (copy) {
				doc["priority"] = Int(doc, "priority") + 1;
				doc["name"]     = Str(doc, "name", file.c_str()) + " (my copy)";
				auto stem       = file;
				if (stem.size() > 5 && Lower(stem.substr(stem.size() - 5)) == ".json") {
					stem.resize(stem.size() - 5);
				}
				s_ed.file = stem + "-copy.json";
			}
			s_ed.doc = std::move(doc);
		} else if (a_type == "saved") {
			if (!s_ed.open || s_ed.message != "Saving...") {
				return true;
			}
			if (Bool(a_reply, "ok")) {
				s_ed.file = Str(a_reply, "file");
				s_ed.own  = true;
				const bool loaded = Bool(a_reply, "loaded");
				auto       text   = "Saved " + s_ed.file + (loaded ? " and loaded it." : ". It was NOT loaded: see OpenMeshReplacer.log (a required plugin missing?).");
				const auto& invalid = Items(a_reply, "invalid");
				if (!invalid.empty()) {
					text += " " + std::to_string(invalid.size()) + " rule(s) have a condition OMR could not read and are off:";
					for (const auto& rule : invalid) {
						text += " " + (rule.is_string() ? rule.get<std::string>() : Dump(rule, -1));
					}
					text += " (the log says why).";
				}
				s_ed.message   = text;
				s_ed.messageOk = loaded && invalid.empty();
			} else {
				s_ed.message   = "Not saved: " + Str(a_reply, "error");
				s_ed.messageOk = false;
			}
		} else {
			return false;
		}
		return true;
	}
