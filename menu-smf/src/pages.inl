// Part of main.cpp (included there, inside namespace OMRMenu): the pages Underlayers, Actors, Baskets and Body.
// Every button sends the command OMR's own page sends; what is shown is OMR's state.

	// ── Underlayers ───────────────────────────────────────────────────────────────────────────────────────────────
	struct UnderNew
	{
		json                  plugins;   // "underPlugins"
		std::string           filter;
		std::string           plugin, formID, armour;
		json                  models;    // "underModel"
		std::string           error;
		std::string           nif;
		std::set<std::string> shapes;
		std::string           name;
		bool                  asked = false;
	};
	UnderNew                    s_under;
	std::map<std::string, json> s_underDraft;  // conditions being edited, by file

	void UnderAdd()
	{
		if (!s_under.plugins.is_array()) {
			if (!s_under.asked) {
				s_under.asked = true;
				Send({ { "cmd", "underPlugins" } });
			}
			Hint("Reading the list of mods...");
			return;
		}
		Hint("An underlayer is a mesh taken from any armour and worn under your clothes (stockings, a bodysuit). Pick the mod, the armour, then the shapes.");
		ui::SetNextItemWidth(ui::GetFontSize() * 24.0f);
		if (ui::BeginCombo("Mod", s_under.plugin.empty() ? "choose a mod" : s_under.plugin.c_str())) {
			InputStr("##filter", s_under.filter, "type to filter");
			const auto wanted = Lower(s_under.filter);
			for (const auto& plugin : s_under.plugins) {
				const auto name = Str(plugin, "name");
				if (!wanted.empty() && Lower(name).find(wanted) == std::string::npos) {
					continue;
				}
				if (ui::Selectable((name + "  (" + std::to_string(Int(plugin, "armors")) + ")##" + name).c_str(), name == s_under.plugin)) {
					s_under.plugin = name;
					s_under.formID.clear();
					s_under.models = json();
					s_under.shapes.clear();
					if (!s_pluginArmors.contains(Lower(name))) {
						Send({ { "cmd", "editorPlugin" }, { "plugin", name } });
					}
				}
			}
			ui::EndCombo();
		}
		if (s_under.plugin.empty()) {
			return;
		}
		const auto armours = s_pluginArmors.find(Lower(s_under.plugin));
		if (armours == s_pluginArmors.end()) {
			Hint("Reading its armours...");
			return;
		}
		ui::SetNextItemWidth(ui::GetFontSize() * 24.0f);
		if (ui::BeginCombo("Armour", s_under.formID.empty() ? "choose an armour" : s_under.armour.c_str())) {
			for (const auto& armour : armours->second) {
				const auto formID = Str(armour, "formID");
				if (ui::Selectable((Str(armour, "name") + "  (" + formID + ")##" + formID).c_str(), formID == s_under.formID)) {
					s_under.formID = formID;
					s_under.armour = Str(armour, "name");
					s_under.models = json();
					s_under.error.clear();
					s_under.shapes.clear();
					s_under.nif.clear();
					if (s_under.name.empty()) {
						s_under.name = s_under.armour;
					}
					Send({ { "cmd", "underModel" }, { "plugin", s_under.plugin }, { "formID", formID } });
				}
			}
			ui::EndCombo();
		}
		if (s_under.formID.empty()) {
			return;
		}
		if (!s_under.error.empty()) {
			ui::TextColored(kOff, "%s", s_under.error.c_str());
		}
		if (!s_under.models.is_array()) {
			Hint("Reading its model...");
			return;
		}
		for (const auto& model : s_under.models) {
			const auto nif = Str(model, "nif");
			ui::PushID(nif.c_str());
			ui::TextColored(kDim, "%s", nif.c_str());
			if (!Str(model, "error").empty()) {
				ui::TextColored(kOff, "%s", Str(model, "error").c_str());
			}
			for (const auto& shape : Items(model, "shapes")) {
				const auto name = Str(shape, "name");
				bool       on   = s_under.nif == nif && s_under.shapes.contains(name);
				const auto label = name + "  (" + std::to_string(Int(shape, "vertices")) + " vertices" + (Bool(shape, "body") ? ", body skin" : "") +
				                   (Bool(shape, "skinned") ? "" : ", not skinned") + ")##" + name;
				if (ui::Checkbox(label.c_str(), &on)) {
					if (s_under.nif != nif) {  // one file per underlayer
						s_under.shapes.clear();
						s_under.nif = nif;
					}
					if (on) {
						s_under.shapes.insert(name);
					} else {
						s_under.shapes.erase(name);
					}
				}
			}
			ui::PopID();
		}
		ui::SetNextItemWidth(ui::GetFontSize() * 18.0f);
		InputStr("Name", s_under.name, "Lace stockings");
		ui::BeginDisabled(s_under.shapes.empty());
		if (ui::Button("Add this underlayer")) {
			Send({ { "cmd", "underAdd" }, { "name", s_under.name }, { "nif", s_under.nif }, { "shapes", s_under.shapes } });
		}
		ui::EndDisabled();
	}

	void __stdcall RenderUnderlayers()
	{
		try {
			if (!Poll()) {
				return;
			}
			const auto& under = At(s_state, "underlayers");
			if (!Bool(under, "on", true)) {
				ui::TextWrapped("Underlayers are switched off ([Underlayers] in OpenMeshReplacer.ini).");
			}
			for (const auto& problem : Items(under, "problems")) {
				ui::TextColored(kOff, "%s", problem.is_string() ? problem.get_ref<const std::string&>().c_str() : "a problem");
			}
			ui::TextColored(kDim, "Files: %s", Str(under, "folder").c_str());
			for (const auto& item : Items(under, "list")) {
				const auto file = Str(item, "file");
				const auto id   = Str(item, "id");
				const bool mine = Bool(item, "menuMade");
				ui::PushID((file + "/" + id).c_str());
				const auto header = id + (Bool(item, "attached") ? "  (worn now)" : Bool(item, "enabled", true) ? "" : "  (off)") + "###" + file + "/" + id;
				if (ui::CollapsingHeader(header.c_str())) {
					ui::TextColored(kDim, "%s  %s", file.c_str(), Str(item, "nif").c_str());
					ui::TextWrapped("%s", Str(item, "state").c_str());
					if (const auto definition = Str(item, "definition"); !definition.empty()) {
						Hint(("Part of the armour definition " + definition + ": change it there (Workbench, the whole document as JSON).").c_str());
					} else if (!mine) {
						Hint("This file was not written by a menu: edit or delete the file itself.");
					} else {
						bool enabled = Bool(item, "enabled", true);
						if (ui::Checkbox("Enabled", &enabled)) {
							Send({ { "cmd", "underEnable" }, { "file", file }, { "on", enabled } });
						}
						const bool body = Str(item, "weights", "body") == "body";
						ui::AlignTextToFramePadding();
						ui::Text("Weights:");
						ui::SameLine();
						if (ui::RadioButton("your body's (follows your body shape)", body) && !body) {
							Send({ { "cmd", "underWeights" }, { "file", file }, { "body", true } });
						}
						ui::SameLine();
						if (ui::RadioButton("as authored", !body) && body) {
							Send({ { "cmd", "underWeights" }, { "file", file }, { "body", false } });
						}
						const bool armour = Str(item, "when", "always") == "armour";
						ui::AlignTextToFramePadding();
						ui::Text("Worn:");
						ui::SameLine();
						if (ui::RadioButton("always", !armour) && armour) {
							Send({ { "cmd", "underWhen" }, { "file", file }, { "when", "always" } });
						}
						ui::SameLine();
						if (ui::RadioButton("only while an armour piece is drawn", armour) && !armour) {
							Send({ { "cmd", "underWhen" }, { "file", file }, { "when", "armour" } });
						}
						if (ui::TreeNode("Conditions")) {
							auto draft = s_underDraft.find(file);
							if (draft == s_underDraft.end()) {
								const auto& now = At(item, "conditions");
								draft           = s_underDraft.emplace(file, now.is_array() ? now : json::array()).first;
							}
							Hint("Worn only while all of these are true. None: no condition.");
							ConditionList(draft->second);
							if (ui::Button("Save the conditions")) {
								Send({ { "cmd", "underConditions" }, { "file", file }, { "conditions", draft->second } });
							}
							ui::SameLine();
							if (ui::Button("Undo my changes")) {
								s_underDraft.erase(file);
							}
							ui::TreePop();
						}
						if (SureButton("Remove this underlayer (deletes its file)", "ul:" + file)) {
							Send({ { "cmd", "underRemove" }, { "file", file } });
							s_underDraft.erase(file);
						}
					}
				}
				ui::PopID();
			}
			if (Items(under, "list").empty()) {
				Hint("No underlayer yet.");
			}
			if (ui::CollapsingHeader("Add an underlayer")) {
				UnderAdd();
			}
			ui::Separator();
			if (ui::Button("Write a report now")) {
				Send({ { "cmd", "underReport" } });
			}
			ui::SameLine();
			const auto& report = At(under, "report");
			ui::TextColored(kDim, "%s", report.is_string() && !report.get_ref<const std::string&>().empty() ? ("last: " + report.get<std::string>()).c_str() : "none written in this game session");
		} catch (const std::exception& e) {
			Log("the Underlayers page failed to draw: %s", e.what());
		} catch (...) {
			Log("the Underlayers page failed to draw");
		}
	}

	// ── Actors ────────────────────────────────────────────────────────────────────────────────────────────────────
	// none / shown / hidden for one of an NPC's parts, layers or pieces ("choice": -1, 1, 0)
	void ActorChoice(const std::string& a_actor, const char* a_kind, const std::string& a_file, const std::string& a_key, int a_choice)
	{
		static const struct
		{
			const char* label;
			int         value;
		} kChoices[] = { { "Rules", -1 }, { "Show", 1 }, { "Hide", 0 } };
		for (const auto& choice : kChoices) {
			ui::SameLine();
			if (ui::RadioButton(choice.label, a_choice == choice.value) && a_choice != choice.value) {
				Send({ { "cmd", "actorChoice" }, { "id", a_actor }, { "kind", a_kind }, { "file", a_file }, { "key", a_key }, { "value", choice.value } });
			}
		}
	}

	void __stdcall RenderActors()
	{
		try {
			if (!Poll()) {
				return;
			}
			const auto& actors = At(s_state, "actors");
			if (!Bool(actors, "on")) {
				ui::TextWrapped("NPCs are not managed: the Actors part of Open Mesh Replacer is switched off ([Actors] in OpenMeshReplacer.ini), or no save is loaded.");
				return;
			}
			static std::uint64_t drawn = 0;  // who is near: asked when the page opens, as OMR's own page does
			if (GetTickCount64() > drawn + 3000) {
				Send({ { "cmd", "actorScan" } });
			}
			drawn = GetTickCount64();
			if (ui::Button("Look who is near")) {
				Send({ { "cmd", "actorScan" } });
			}
			ui::SameLine();
			if (ui::Button("Read the rule files again")) {
				Send({ { "cmd", "actorReload" } });
			}
			for (const auto& problem : Items(actors, "problems")) {
				ui::TextColored(kOff, "%s", problem.is_string() ? problem.get_ref<const std::string&>().c_str() : "a problem");
			}
			const auto& selected   = At(actors, "selected");
			const auto  selectedId = Str(selected, "id");
			const auto  row        = [&](const json& a_actor, bool a_near) {
				const auto id = Str(a_actor, "id");
				ui::PushID((std::string(a_near ? "n" : "t") + id).c_str());
				if (ui::RadioButton("##sel", id == selectedId) && id != selectedId) {
					Send({ { "cmd", "actorSelect" }, { "id", id } });
				}
				ui::SameLine();
				bool managed = Bool(a_actor, "managed");
				if (ui::Checkbox("managed", &managed)) {
					Send({ { "cmd", "actorManage" }, { "id", id }, { "on", managed } });
					Send({ { "cmd", "actorScan" } });
					if (managed) {
						Send({ { "cmd", "actorSelect" }, { "id", id } });
					}
				}
				ui::SameLine();
				const int  distance = Int(a_actor, "distance", -1);
				const auto where    = distance < 0 ? std::string("not here") : std::to_string(distance) + " units";
				ui::Text("%s", Str(a_actor, "name", id.c_str()).c_str());
				ui::SameLine();
				ui::TextColored(kDim, "%s%s%s%s%s", where.c_str(), Bool(a_actor, "looked") ? ", you look at them" : "", Bool(a_actor, "follower") ? ", follower" : "",
					Bool(a_actor, "undressed") ? ", undressed" : "", Int(a_actor, "hidden") ? (", " + std::to_string(Int(a_actor, "hidden")) + " hidden").c_str() : "");
				ui::PopID();
			};
			ui::SeparatorText("People near you");
			for (const auto& actor : Items(actors, "nearby")) {
				row(actor, true);
			}
			if (Items(actors, "nearby").empty()) {
				Hint("Nobody is near, or the list is still being made.");
			}
			ui::SeparatorText("Managed and followed by the rules");
			for (const auto& actor : Items(actors, "actors")) {
				row(actor, false);
			}
			Hint("\"managed\": your own choices for that person are kept (OpenMeshReplacer/User/Actors.json). The circle opens them below.");

			if (selected.is_object()) {
				ui::SeparatorText(Str(selected, "name", selectedId.c_str()).c_str());
				if (!Bool(selected, "here")) {
					Hint("Not near you now: what they wear cannot be listed.");
				}
				if (!Bool(selected, "managed")) {
					Hint("Tick \"managed\" above to make choices for this person.");
				}
				ui::BeginDisabled(!Bool(selected, "managed"));
				for (const auto* part : { "head", "hands", "feet", "top", "bottom" }) {
					ui::PushID(part);
					ui::AlignTextToFramePadding();
					ui::Text("%s", part);
					ActorChoice(selectedId, "part", "", part, Int(At(selected, "parts"), part, -1));
					ui::PopID();
				}
				for (const auto& definition : Items(selected, "definitions")) {
					const auto file = Str(definition, "file");
					ui::PushID(file.c_str());
					ui::TextColored(kGood, "%s", Str(definition, "name", file.c_str()).c_str());
					for (const auto& layer : Items(definition, "layers")) {
						const auto id = Str(layer, "id");
						ui::PushID(("L" + id).c_str());
						ui::AlignTextToFramePadding();
						ui::Text("layer %s", Str(layer, "name", id.c_str()).c_str());
						ActorChoice(selectedId, "layer", file, id, Int(layer, "choice", -1));
						ui::PopID();
					}
					for (const auto& component : Items(definition, "components")) {
						const auto id = Str(component, "id");
						ui::PushID(("C" + id).c_str());
						ui::AlignTextToFramePadding();
						ui::Text("%s", id.c_str());
						ActorChoice(selectedId, "component", file, id, Int(component, "choice", -1));
						ui::SameLine();
						ui::TextColored(kDim, "%s%s%s", Bool(component, "shown", true) ? "shown" : "hidden", Str(component, "by").empty() ? "" : " by ", Str(component, "by").c_str());
						ui::PopID();
					}
					ui::PopID();
				}
				ui::EndDisabled();
				if (const auto& session = At(selected, "session"); session.is_object()) {
					ui::Text("Undressed now: %s (%s)", Str(session, "claimant").c_str(), Str(session, "mode").c_str());
				}
				if (ui::TreeNode("What they wear, and who decides")) {
					for (const auto& piece : Items(selected, "pieces")) {
						ui::Text("%s  (%s)%s%s", Str(piece, "name").c_str(), Str(piece, "part").c_str(), Str(piece, "file").empty() ? "" : "  ", Str(piece, "file").c_str());
					}
					for (const auto& hidden : Items(selected, "hidden")) {
						ui::TextColored(kOff, "hidden: %s", hidden.is_string() ? hidden.get_ref<const std::string&>().c_str() : "");
					}
					for (const auto& claim : Items(selected, "claims")) {
						ui::TextColored(Bool(claim, "off") ? kDim : kGood, "%s (%s): %s %s%s", Str(claim, "claimant").c_str(), Str(claim, "tier").c_str(),
							Bool(claim, "hide") ? "hides" : "shows", Str(claim, "what").c_str(), Bool(claim, "off") ? "  - overruled" : "");
					}
					for (const auto& problem : Items(selected, "ownProblems")) {
						ui::TextColored(kOff, "%s", problem.is_string() ? problem.get_ref<const std::string&>().c_str() : "");
					}
					ui::TreePop();
				}
			}
			if (ui::CollapsingHeader("Rule files")) {
				ui::TextColored(kDim, "%s", Str(actors, "folder").c_str());
				for (const auto& file : Items(actors, "files")) {
					ui::Text("%s  %s", Str(file, "name", Str(file, "file").c_str()).c_str(), Bool(file, "enabled", true) ? "" : "(off)");
					ui::SameLine();
					ui::TextColored(kDim, "%s, %s, priority %d, %d rule(s), for %s", Str(file, "file").c_str(), Str(file, "category").c_str(), Int(file, "priority"), Int(file, "rules"),
						Str(file, "scope").c_str());
					for (const auto& problem : Items(file, "problems")) {
						ui::TextColored(kOff, "   %s", problem.is_string() ? problem.get_ref<const std::string&>().c_str() : "");
					}
				}
				Hint("Rule files are JSON files in that folder; they are written by hand (README, \"Underlayers and NPCs\").");
			}
		} catch (const std::exception& e) {
			Log("the Actors page failed to draw: %s", e.what());
		} catch (...) {
			Log("the Actors page failed to draw");
		}
	}

	// ── Baskets ───────────────────────────────────────────────────────────────────────────────────────────────────
	struct ConfigEdit
	{
		bool        open = false;
		std::string file;  // "": a new file
		std::string name, access = "anyone";
		bool        combat = true, automatic = false;
		float       size = 1.0f;
		json        take, keep;  // { parts, layers, components }
		int         mode = 0, npcMode = 0;  // 0.5.4: how you / NPCs undress: 0 visually, 1 really
		bool        split = false, how = false;  // two rows; this OMR knows it
		std::string basket;      // the basket that uses the file from now on, or "" ...
		int         group = 0;   // ... the group, or 0
		std::string user;        // their name, for the text
		std::string slots;       // slots the file names: shown, only changed in the file
		bool        match = false, comments = false;
		std::string error;       // OMR's answer when it did not write the file
	};
	ConfigEdit                         s_config;
	// OMR's answer to the last save or delete is in the state: actors.configNote = { n, ok, text, id }, "n" counts up
	struct ConfigWait
	{
		bool          on     = false;
		bool          saving = false;  // else deleting
		int           before = 0;      // "n" when it was asked
		std::uint64_t since  = 0;
	};
	ConfigWait                         s_configWait;
	std::map<std::string, std::string> s_basketNames;  // a name being typed, by basket / "g<group>"

	json PickCopy(const json& a_pick)
	{
		json out = json::object();
		for (const auto* kind : { "parts", "layers", "components" }) {
			out[kind] = At(a_pick, kind).is_array() ? At(a_pick, kind) : json::array();
		}
		return out;
	}
	std::string SlotList(const json& a_pick)
	{
		std::string out;
		for (const auto& slot : Items(a_pick, "slots")) {
			if (slot.is_number()) {
				out += (out.empty() ? "" : ", ") + std::to_string(slot.get<int>());
			}
		}
		return out;
	}
	void ConfigAsk(bool a_saving)
	{
		s_configWait = { true, a_saving, Int(At(At(s_state, "actors"), "configNote"), "n"), GetTickCount64() };
	}
	// Every frame of the page: the answer that is waited for. The editor closes only when the file is written.
	void ConfigAnswer(const json& a_actors)
	{
		if (!s_configWait.on) {
			return;
		}
		const auto& note = At(a_actors, "configNote");
		if (note.is_object() && Int(note, "n") != s_configWait.before) {
			const bool ok   = Bool(note, "ok");
			const auto text = Str(note, "text");
			if (s_configWait.saving && ok) {
				s_config.open = false;
			} else if (s_configWait.saving) {
				s_config.error = "Not saved: " + text;
			}
			if (ok || !s_configWait.saving) {
				Note((ok ? "" : "Not deleted: ") + text);
			}
			s_configWait.on = false;
		} else if (GetTickCount64() > s_configWait.since + 8000) {
			const std::string text = "Open Mesh Replacer has not answered: look into OpenMeshReplacer.log.";
			if (s_configWait.saving) {
				s_config.error = text;
			} else {
				Note(text);
			}
			s_configWait.on = false;
		}
	}
	// a_config: a basket file, an armour's own plan (its "take" and "keep"), or an empty object
	// 0.5.4: how you and NPCs undress. An older Open Mesh Replacer has one choice, for the player alone.
	bool KnowsNpcs() { return At(At(s_state, "settings"), "realUndressNpcs").is_boolean(); }
	void HowWarning()
	{
		ui::PushStyleColor(ui::ImGuiCol_Text, kOff);
		ui::TextWrapped("WARNING: this changes what NPCs really wear. Outfit managers, follower mods and the game's own AI may dress them again, or get confused. Quests and "
						"scripts that look at their clothes see them undressed. Save first, on a save you can go back to.");
		ui::PopStyleColor();
		Hint("Nothing is ever taken out of their inventory. If someone stays undressed: \"Dress all NPCs\" on this page.");
	}
	// One row for everyone, or one for you and one for NPCs. a_first: the button for "no choice" (null: there is none).
	// a_set(who, mode): "everyone", "player" or "npcs"; -1 no choice, 0 visually, 1 really.
	template <class F>
	void HowRows(int a_mode, int a_npc, bool& a_split, const char* a_first, F a_set)
	{
		const auto row = [&](const char* a_label, const char* a_who, int a_now) {
			ui::PushID(a_who);
			ui::AlignTextToFramePadding();
			ui::Text("%s", a_label);
			const char* const labels[] = { a_first, "visually", "really" };
			for (int i = a_first ? 0 : 1; i < 3; ++i) {
				ui::SameLine();
				if (ui::RadioButton(labels[i], a_now == i - 1) && a_now != i - 1) {
					a_set(a_who, i - 1);
				}
			}
			ui::PopID();
		};
		if (a_split || a_mode != a_npc) {
			row("You undress:", "player", a_mode);
			row("NPCs undress:", "npcs", a_npc);
			if (ui::SmallButton("Same for everyone")) {
				a_split = false;
				if (a_mode != a_npc) {
					a_set("everyone", a_mode);
				}
			}
		} else {
			row("Everyone undresses:", "everyone", a_mode);
			if (ui::SmallButton("Set you and NPCs separately")) {
				a_split = true;
			}
		}
		Hint("Visually: the pieces are hidden, the items stay equipped. Really: the items are unequipped too, so other mods see bare slots. They stay in the inventory. Pieces you "
			 "chose to keep on are shown without their item; an item with any other part still on stays equipped.");
	}
	std::map<std::string, bool> s_howSplit;  // by basket / "g<group>"
	// a_group: the group a basket is in (null: none, or this is a group)
	template <class F>
	void HowBox(const std::string& a_key, const json& a_entry, const json& a_group, F a_set)
	{
		const int mode = Int(a_entry, "mode", -1), npc = Int(a_entry, "npcMode", -1);
		HowRows(mode, npc, s_howSplit[a_key], a_group.is_object() ? "as its group" : "as the file says", a_set);
		const auto& settings = At(s_state, "settings");
		if (!Bool(settings, "realUndress", true)) {
			Hint("You: visually. Real undressing is off in Settings.");
		}
		if (!Bool(settings, "realUndressNpcs", true)) {
			Hint("NPCs: visually. Real undressing of NPCs is off in Settings.");
		} else if ((npc >= 0 ? npc : Int(a_group, "npcMode", -1)) == 1) {
			HowWarning();
		}
	}
	void ConfigOpen(const json& a_config, const std::string& a_basket = {}, int a_group = 0, const std::string& a_user = {})
	{
		s_config           = ConfigEdit{};
		s_config.open      = true;
		s_config.file      = Str(a_config, "file");
		s_config.name      = Str(a_config, "name");
		s_config.access    = Str(a_config, "access", "anyone");
		s_config.combat    = Bool(a_config, "combat", true);
		s_config.automatic = !s_config.file.empty() && Bool(a_config, "auto");
		s_config.size      = static_cast<float>(Num(a_config, "size", 1.0));
		if (s_config.size <= 0.0f) {
			s_config.size = 1.0f;
		}
		s_config.mode    = Str(a_config, "mode") == "real" ? 1 : 0;
		s_config.npcMode = Str(a_config, "npcMode") == "real" ? 1 : 0;
		s_config.split   = s_config.mode != s_config.npcMode;
		s_config.how     = KnowsNpcs();
		s_config.take = PickCopy(At(a_config, "take"));
		s_config.keep = PickCopy(At(a_config, "keep"));
		s_config.basket   = a_basket;
		s_config.group    = a_group;
		s_config.user     = a_user;
		s_config.match    = Bool(a_config, "match");
		s_config.comments = Bool(a_config, "comments");
		const auto off = SlotList(At(a_config, "take")), on = SlotList(At(a_config, "keep"));
		if (!off.empty() || !on.empty()) {
			s_config.slots = "Comes off by slot: " + (off.empty() ? "none" : off) + ". Stays on by slot: " + (on.empty() ? "none" : on) + ". Slots are only changed in the file.";
		}
		s_configWait.on = false;
	}
	// "New basket file" for one basket, one group or none: empty, or started from the plan of an armour you wear
	void ConfigNew(const std::string& a_basket, int a_group, const std::string& a_user)
	{
		ui::SetNextItemWidth(ui::GetFontSize() * 16.0f);
		if (ui::BeginCombo("##newfile", a_user.empty() ? "New basket file" : "New basket file for it")) {
			if (ui::Selectable("empty")) {
				ConfigOpen(json::object(), a_basket, a_group, a_user);
			}
			int index = 0;
			for (const auto& armor : Items(s_state, "armors")) {
				if (!Bool(armor, "worn")) {
					continue;
				}
				for (const auto& plan : Items(armor, "basket")) {
					const auto name = Str(plan, "name", Str(plan, "id", "its plan").c_str());
					if (ui::Selectable(("from " + Str(armor, "name") + ": " + name + "##" + std::to_string(index++)).c_str())) {
						ConfigOpen(json{ { "name", name }, { "take", At(plan, "take") }, { "keep", At(plan, "keep") }, { "mode", Str(plan, "mode") }, { "npcMode", Str(plan, "npcMode") } }, a_basket, a_group, a_user);
					}
				}
			}
			ui::EndCombo();
		}
	}
	// nothing said / comes off / stays on, for one part, layer or piece of a basket file
	void ConfigPick(const char* a_kind, const std::string& a_key, const std::string& a_label)
	{
		const auto has = [&](const json& a_pick) {
			for (const auto& item : Items(a_pick, a_kind)) {
				if (item.is_string() && item.get_ref<const std::string&>() == a_key) {
					return true;
				}
			}
			return false;
		};
		const int  now = has(s_config.take) ? 1 : has(s_config.keep) ? 2 : 0;
		const auto set = [&](int a_to) {
			for (auto* pick : { &s_config.take, &s_config.keep }) {
				EraseWhere((*pick)[a_kind], [&](const json& a_item) { return a_item.is_string() && a_item.get_ref<const std::string&>() == a_key; });
			}
			if (a_to == 1) {
				s_config.take[a_kind].push_back(a_key);
			} else if (a_to == 2) {
				s_config.keep[a_kind].push_back(a_key);
			}
		};
		ui::PushID((std::string(a_kind) + a_key).c_str());
		ui::AlignTextToFramePadding();
		ui::Text("%s", a_label.c_str());
		static const char* const kLabels[] = { "not said", "comes off", "stays on" };
		for (int i = 0; i < 3; ++i) {
			ui::SameLine();
			if (ui::RadioButton(kLabels[i], now == i) && now != i) {
				set(i);
			}
		}
		ui::PopID();
	}
	void ConfigEditor()
	{
		ui::SeparatorText(s_config.file.empty() ? "New basket file" : ("Basket file " + s_config.file).c_str());
		if (!s_config.user.empty()) {
			Hint((s_config.user + " uses it as soon as it is saved.").c_str());
		}
		if (s_config.comments) {
			ui::PushStyleColor(ui::ImGuiCol_Text, kOff);
			ui::TextWrapped("This file has comments. Saving here drops them; the file as it was is kept next to it as %s.bak.", s_config.file.c_str());
			ui::PopStyleColor();
		}
		if (s_config.match) {
			Hint("The file also has a \"match\" block (which baskets and actors it is for). It stays as it is.");
		}
		if (!s_config.slots.empty()) {
			Hint(s_config.slots.c_str());
		}
		InputStr("Name", s_config.name, "Bathhouse");
		ui::AlignTextToFramePadding();
		ui::Text("Which NPCs may use it:");
		ui::SameLine();
		if (ui::RadioButton("anyone", s_config.access != "owner")) {
			s_config.access = "anyone";
		}
		ui::SameLine();
		if (ui::RadioButton("its owner only", s_config.access == "owner")) {
			s_config.access = "owner";
		}
		ui::Checkbox("NPCs dress for a fight", &s_config.combat);
		ui::Checkbox("For every basket that has no choice of its own (automatic)", &s_config.automatic);
		ui::SetNextItemWidth(ui::GetFontSize() * 10.0f);
		ui::SliderFloat("Size of the pieces in the basket", &s_config.size, 0.25f, 4.0f, "%.2f");
		if (s_config.how) {
			ui::SeparatorText("How they undress");
			HowRows(s_config.mode, s_config.npcMode, s_config.split, nullptr, [&](const std::string& a_who, int a_mode) {
				if (a_who != "npcs") {
					s_config.mode = a_mode;
				}
				if (a_who != "player") {
					s_config.npcMode = a_mode;
				}
			});
			Hint("A choice made for a basket or its group wins over the file.");
			if (s_config.npcMode == 1) {
				HowWarning();
			}
		}
		ui::SeparatorText("What comes off");
		Hint("By place on the body, then by layer and piece of the armours you wear now. What is \"not said\" follows the place.");
		for (const auto* part : { "head", "hands", "feet", "top", "bottom" }) {
			ConfigPick("parts", part, part);
		}
		for (const auto& armor : Items(s_state, "armors")) {
			if (!Bool(armor, "worn")) {
				continue;
			}
			if (ui::TreeNode(Str(armor, "file").c_str(), "%s", Str(armor, "name").c_str())) {
				for (const auto& layer : Items(armor, "layers")) {
					ConfigPick("layers", Str(layer, "id"), "layer " + Str(layer, "name", Str(layer, "id").c_str()));
				}
				for (const auto& component : Items(armor, "components")) {
					ConfigPick("components", Str(component, "id"), Str(component, "id"));
				}
				ui::TreePop();
			}
		}
		for (const auto* kind : { "layers", "components" }) {  // named in the file, of armours not worn now
			for (auto* pick : { &s_config.take, &s_config.keep }) {
				for (const auto& item : Items(*pick, kind)) {
					ui::TextColored(kDim, "%s %s: %s", kind, pick == &s_config.take ? "comes off" : "stays on", item.is_string() ? item.get_ref<const std::string&>().c_str() : "");
				}
			}
		}
		if (!s_config.error.empty()) {
			ui::PushStyleColor(ui::ImGuiCol_Text, kOff);
			ui::TextWrapped("%s", s_config.error.c_str());
			ui::PopStyleColor();
		}
		ui::BeginDisabled(s_configWait.on);
		if (ui::Button(s_configWait.on ? "Writing the file...###save" : "Save the basket file###save")) {
			if (Trim(s_config.name).empty()) {
				s_config.error = "Give it a name first.";
			} else {
				s_config.error.clear();
				ConfigAsk(true);
				json config = { { "size", s_config.size }, { "name", Trim(s_config.name) }, { "access", s_config.access }, { "combat", s_config.combat }, { "auto", s_config.automatic },
					{ "take", s_config.take }, { "keep", s_config.keep } };
				if (s_config.how) {
					config["undressMode"] = { { "player", s_config.mode ? "real" : "visual" }, { "npcs", s_config.npcMode ? "real" : "visual" } };
				}
				Send({ { "cmd", "actorConfigSave" }, { "file", s_config.file }, { "basket", s_config.basket }, { "group", s_config.group }, { "config", std::move(config) } });
			}
		}
		ui::EndDisabled();
		ui::SameLine();
		if (ui::Button("Cancel")) {
			s_config.open   = false;
			s_configWait.on = false;
		}
	}
	std::string ConfigLabel(const std::string& a_config, const json& a_configs)
	{
		if (a_config.empty()) {
			return "Automatic";
		}
		if (a_config == "@everything") {
			return "Everything";
		}
		if (a_config == "@armour") {
			return "The armour's own plan";
		}
		if (a_config == "@group") {
			return "As its group";
		}
		for (const auto& config : a_configs) {
			if (Str(config, "id") == a_config) {
				return Str(config, "name", a_config.c_str());
			}
		}
		return a_config + " (missing file)";
	}
	// the list "what comes off"; a_pick is called with the chosen config id
	template <class F>
	void ConfigCombo(const std::string& a_now, const json& a_configs, bool a_group, F a_pick)
	{
		ui::SetNextItemWidth(ui::GetFontSize() * 16.0f);
		if (ui::BeginCombo("What comes off", ConfigLabel(a_now, a_configs).c_str())) {
			const auto option = [&](const std::string& a_id) {
				if (ui::Selectable((ConfigLabel(a_id, a_configs) + "##" + a_id).c_str(), a_now == a_id) && a_now != a_id) {
					a_pick(a_id);
				}
			};
			if (a_group) {
				option("@group");
			}
			option("");
			option("@armour");
			option("@everything");
			for (const auto& config : a_configs) {
				option(Str(config, "id"));
			}
			ui::EndCombo();
		}
	}
	// "#rrggbb" <-> three floats
	void ColourEdit(const std::string& a_now, const std::function<void(const std::string&)>& a_set)
	{
		float rgb[3] = { 0.5f, 0.5f, 0.5f };
		if (a_now.size() == 7 && a_now[0] == '#') {
			for (int i = 0; i < 3; ++i) {
				rgb[i] = static_cast<float>(std::strtoul(a_now.substr(1 + i * 2, 2).c_str(), nullptr, 16)) / 255.0f;
			}
		}
		static float       edited[3];
		static std::string editing;
		const auto         id = std::to_string(ui::GetID("colour"));
		if (editing == id) {
			std::memcpy(rgb, edited, sizeof(rgb));
		}
		if (ui::ColorEdit3("Tag colour", rgb, ui::ImGuiColorEditFlags_NoInputs)) {
			editing = id;
			std::memcpy(edited, rgb, sizeof(rgb));
		}
		if (ui::IsItemDeactivatedAfterEdit() || (editing == id && !ui::IsItemActive() && !ui::IsPopupOpen("", ui::ImGuiPopupFlags_AnyPopupId))) {
			if (editing == id) {
				a_set(std::format("#{:02x}{:02x}{:02x}", static_cast<int>(std::lround(edited[0] * 255.0f)), static_cast<int>(std::lround(edited[1] * 255.0f)),
					static_cast<int>(std::lround(edited[2] * 255.0f))));
				editing.clear();
			}
		}
		if (!a_now.empty()) {
			ui::SameLine();
			if (ui::SmallButton("no colour")) {
				a_set("");
			}
		}
	}

	void __stdcall RenderBaskets()
	{
		try {
			if (!Poll()) {
				return;
			}
			const auto& actors = At(s_state, "actors");
			if (!Bool(At(s_state, "settings"), "basketSpike", true)) {
				ui::TextWrapped("Baskets are switched off (Settings, Basket).");
			}
			if (!Bool(actors, "on")) {
				ui::TextWrapped("Load a save first; the Actors part of Open Mesh Replacer must be on for baskets.");
				return;
			}
			const auto& baskets = Items(actors, "baskets");
			const auto& groups  = Items(actors, "groups");
			const auto& configs = At(actors, "configs").is_array() ? At(actors, "configs") : kNone;
			ConfigAnswer(actors);
			if (s_config.open) {
				ConfigEditor();
				return;
			}
			Hint("A basket is a Flower Basket you dropped and anchored (sneak and activate it). Activate it to undress into it; NPCs sent to it do the same.");
			ui::SeparatorText("Baskets in this save");
			for (const auto& basket : baskets) {
				const auto ref   = Str(basket, "ref");
				const auto name  = Str(basket, "name");
				const auto title = (name.empty() ? "Basket " + ref : name) + (Str(basket, "place").empty() ? "" : "  -  " + Str(basket, "place")) +
				                   (Bool(basket, "looked") ? "  (you look at it)" : "") + "###" + ref;
				ui::PushID(ref.c_str());
				if (ui::CollapsingHeader(title.c_str(), Bool(basket, "looked") ? ui::ImGuiTreeNodeFlags_DefaultOpen : 0)) {
					const int distance = Int(basket, "distance", -1);
					ui::TextColored(kDim, "%s%s%s%s%s%s", distance < 0 ? "not near you" : (std::to_string(distance) + " units away").c_str(),
						Str(basket, "owner").empty() ? "" : ", owner ", Str(basket, "owner").c_str(), Str(basket, "occupant").empty() ? "" : ", holds the clothes of ",
						Str(basket, "occupant").c_str(), Bool(basket, "yours") ? " (yours)" : "");
					auto typed = s_basketNames.find(ref);
					auto text  = typed != s_basketNames.end() ? typed->second : name;
					ui::SetNextItemWidth(ui::GetFontSize() * 16.0f);
					if (InputStr("Name", text, "my room")) {
						s_basketNames[ref] = text;
					}
					if (ui::IsItemDeactivatedAfterEdit() && s_basketNames.contains(ref)) {
						Send({ { "cmd", "actorBasketName" }, { "basket", ref }, { "name", s_basketNames[ref] } });
						s_basketNames.erase(ref);
					}
					ColourEdit(Str(basket, "colour"), [&](const std::string& a_colour) { Send({ { "cmd", "actorBasketColour" }, { "basket", ref }, { "colour", a_colour } }); });
					const int   group = Int(basket, "group");
					std::string label = "none";
					for (const auto& g : groups) {
						if (Int(g, "id") == group) {
							label = Str(g, "name", ("Group " + std::to_string(group)).c_str());
						}
					}
					ui::SetNextItemWidth(ui::GetFontSize() * 16.0f);
					if (ui::BeginCombo("Group", label.c_str())) {
						const auto join = [&](int a_group, const char* a_label) {
							if (ui::Selectable(a_label, a_group == group) && a_group != group) {
								Send({ { "cmd", "actorBasketGroup" }, { "basket", ref }, { "group", a_group } });
							}
						};
						join(0, "none");
						for (const auto& g : groups) {
							join(Int(g, "id"), (Str(g, "name", "group") + "##" + std::to_string(Int(g, "id"))).c_str());
						}
						join(-1, "a new group");
						ui::EndCombo();
					}
					ConfigCombo(Str(basket, "config"), configs, group != 0,
						[&](const std::string& a_id) { Send({ { "cmd", "actorBasketConfig" }, { "basket", ref }, { "config", a_id } }); });
					ConfigNew(ref, 0, name.empty() ? "Basket " + ref : name);
					if (KnowsNpcs()) {
						const json* in = &kNone;
						for (const auto& g : groups) {
							in = group != 0 && Int(g, "id") == group ? &g : in;
						}
						HowBox(ref, basket, *in, [&](const std::string& a_who, int a_mode) { Send({ { "cmd", "actorBasketUndress" }, { "basket", ref }, { "who", a_who }, { "mode", a_mode } }); });
					} else {
						const int mode = Int(basket, "mode", -1);
						ui::AlignTextToFramePadding();
						ui::Text("You undress:");
						static const char* const kModes[] = { "as the file says", "visually", "really" };
						for (int i = 0; i < 3; ++i) {
							ui::SameLine();
							if (ui::RadioButton(kModes[i], mode == i - 1) && mode != i - 1) {
								Send({ { "cmd", "actorBasketMode" }, { "basket", ref }, { "mode", i - 1 } });
							}
						}
						Hint(At(s_state, "real").is_array() ?
								 "Really: what comes off completely is also unequipped until you get dressed from this basket. It stays in your inventory. An item with a part still on "
								 "stays equipped. NPCs are only undressed visually by this Open Mesh Replacer: that needs 0.5.4." :
								 "This Open Mesh Replacer undresses visually only: \"really\" needs 0.5.3.");
					}
					if (!Str(basket, "owner").empty() && ui::SmallButton("It has no owner any more")) {
						Send({ { "cmd", "actorBasketRelease" }, { "basket", ref } });
					}
					if (SureButton("Let go of this basket (it becomes an ordinary one)", "bk:" + ref)) {
						Send({ { "cmd", "actorBasketFree" }, { "basket", ref } });
					}
				}
				ui::PopID();
			}
			if (baskets.empty()) {
				Hint("No anchored basket yet.");
			}
			if (const auto& off = Items(actors, "real"); !off.empty()) {
				ui::SeparatorText("Really taken off by NPCs");
				Hint("Unequipped, but still in their inventory. They get it back from their basket, when you leave the place, in a fight, and after loading.");
				for (const auto& item : off) {
					ui::Text("%s", Str(item, "who").c_str());
					ui::SameLine();
					ui::TextColored(kDim, "%s%s", Str(item, "name").c_str(), Bool(item, "back") ? ", goes back on" : "");
				}
				if (ui::Button("Dress all NPCs")) {
					Send({ { "cmd", "actorRealBack" } });
					Note("They get everything back as soon as the game goes on.");
				}
			}
			if (const auto& off = Items(s_state, "real"); !off.empty()) {
				ui::SeparatorText("Really taken off by you");
				Hint("Unequipped, but still in your inventory, until you get dressed from their basket.");
				for (const auto& item : off) {
					ui::Text("%s", Str(item, "name").c_str());
					ui::SameLine();
					ui::TextColored(kDim, "in %s", Str(item, "label").empty() ? ("basket " + Str(item, "basket")).c_str() : Str(item, "label").c_str());
				}
				if (ui::Button("Get everything back")) {
					Send({ { "cmd", "realBack" } });
					Note("You get everything back as soon as the game goes on.");
				}
			}
			if (!groups.empty()) {
				ui::SeparatorText("Groups");
			}
			for (const auto& group : groups) {
				const int  id  = Int(group, "id");
				const auto key = "g" + std::to_string(id);
				ui::PushID(key.c_str());
				auto typed = s_basketNames.find(key);
				auto text  = typed != s_basketNames.end() ? typed->second : Str(group, "name");
				ui::SetNextItemWidth(ui::GetFontSize() * 16.0f);
				if (InputStr("Group name", text, "Bathhouse")) {
					s_basketNames[key] = text;
				}
				if (ui::IsItemDeactivatedAfterEdit() && s_basketNames.contains(key)) {
					Send({ { "cmd", "actorGroupSet" }, { "group", id }, { "field", "name" }, { "value", s_basketNames[key] } });
					s_basketNames.erase(key);
				}
				ColourEdit(Str(group, "colour"), [&](const std::string& a_colour) { Send({ { "cmd", "actorGroupSet" }, { "group", id }, { "field", "colour" }, { "value", a_colour } }); });
				ConfigCombo(Str(group, "config"), configs, false,
					[&](const std::string& a_id) { Send({ { "cmd", "actorGroupSet" }, { "group", id }, { "field", "config" }, { "value", a_id } }); });
				ConfigNew("", id, Str(group, "name", "The group"));
				if (KnowsNpcs()) {
					HowBox(key, group, kNone,
						[&](const std::string& a_who, int a_mode) { Send({ { "cmd", "actorGroupSet" }, { "group", id }, { "field", a_who }, { "value", std::to_string(a_mode) } }); });
				}
				if (SureButton("Delete this group (its baskets go on as they were)", key)) {
					Send({ { "cmd", "actorGroupDelete" }, { "group", id } });
				}
				ui::Separator();
				ui::PopID();
			}
			ui::SeparatorText("Basket files: what comes off");
			ui::TextColored(kDim, "%s", Str(actors, "basketFolder").c_str());
			for (const auto& config : configs) {
				const auto file = Str(config, "file");
				ui::PushID(file.c_str());
				ui::Text("%s", Str(config, "name", Str(config, "id").c_str()).c_str());
				ui::SameLine();
				ui::TextColored(kDim, "%s, you: %s, NPCs: %s, %s%s", file.c_str(), Str(config, "mode").c_str(), Str(config, "npcMode", "visual").c_str(), Str(config, "access").c_str(), Bool(config, "auto") ? ", automatic" : "");
				ui::SameLine();
				if (ui::SmallButton("Edit")) {
					ConfigOpen(config);
				}
				ui::SameLine();
				if (SureButton("Delete", "cf:" + file)) {
					ConfigAsk(false);
					Send({ { "cmd", "actorConfigDelete" }, { "file", file } });
				}
				ui::PopID();
			}
			ConfigNew("", 0, "");
			ui::SameLine();
			if (ui::Button("Read the files again")) {
				Send({ { "cmd", "actorReload" } });
			}
			Hint("How big an armour's pieces lie in a basket is set per armour: \"Worn armour\" or \"All definitions\", under the armour.");
		} catch (const std::exception& e) {
			Log("the Baskets page failed to draw: %s", e.what());
		} catch (...) {
			Log("the Baskets page failed to draw");
		}
	}

	// ── Body: tails, and the body an armour brings along ──────────────────────────────────────────────────────────
	// One angle of a tail. While it is dragged the value is sent without saving; letting go saves.
	void TailSlider(const std::string& a_key, const char* a_label, const char* a_field, const std::string& a_bone, float a_now, float a_lo, float a_hi, bool a_whole)
	{
		const auto id      = a_key + "/" + a_bone + "/" + a_field;
		const auto pending = s_pending.find(id);
		float      value   = pending != s_pending.end() ? pending->second : a_now;
		ui::PushID(id.c_str());
		ui::SetNextItemWidth(ui::GetFontSize() * 14.0f);
		const auto send = [&](bool a_save) {
			json command = { { "cmd", a_bone.empty() ? "tail" : "tailBone" }, { "key", a_key }, { "field", a_field }, { "value", a_whole ? std::round(value) : value }, { "save", a_save } };
			if (!a_bone.empty()) {
				command["bone"] = a_bone;
			}
			Send(command);
		};
		if (ui::SliderFloat(a_label, &value, a_lo, a_hi, a_whole ? "%.0f" : "%.0f deg")) {
			s_pending[id] = value;
			send(false);
		}
		if (ui::IsItemDeactivatedAfterEdit()) {
			send(true);
			s_pending.erase(id);
		}
		ui::PopID();
	}

	void __stdcall RenderBody()
	{
		try {
			if (!Poll()) {
				return;
			}
			const auto& body = At(s_state, "body");
			ui::SeparatorText("Tails");
			if (const auto off = Str(body, "off"); !off.empty()) {
				ui::TextColored(kOff, "%s", off.c_str());
			}
			const auto& tails   = Items(body, "tails");
			const bool  canHold = Bool(body, "canHold");
			for (const auto& tail : tails) {
				const auto key = Str(tail, "key");
				ui::PushID(key.c_str());
				const auto header = Str(tail, "label", key.c_str()) + (Bool(tail, "saved") ? "  (saved)" : "") + "###" + key;
				if (ui::CollapsingHeader(header.c_str(), tails.size() == 1 ? ui::ImGuiTreeNodeFlags_DefaultOpen : 0)) {
					const auto& chains = Items(tail, "chains");
					const int   bones  = Int(tail, "bones") ? Int(tail, "bones") : (chains.empty() || !chains[0].is_array() ? 0 : static_cast<int>(chains[0].size()));
					TailSlider(key, "Side", "side", "", static_cast<float>(Num(tail, "side")), -180.0f, 180.0f, false);
					TailSlider(key, "Up", "up", "", static_cast<float>(Num(tail, "up")), -180.0f, 180.0f, false);
					TailSlider(key, "Curl sideways", "curlSide", "", static_cast<float>(Num(tail, "curlSide")), -180.0f, 180.0f, false);
					TailSlider(key, "Curl up", "curlUp", "", static_cast<float>(Num(tail, "curlUp")), -180.0f, 180.0f, false);
					if (canHold && bones > 0) {
						TailSlider(key, "Held bones (do not swing)", "hold", "", static_cast<float>((std::min)(Int(tail, "hold", 1), bones)), 0.0f, static_cast<float>(bones), true);
					}
					const auto rebuild = Str(tail, "rebuild");
					Hint(rebuild == "reload" ? "While you drag, the whole tail is held so you see the exact shape. When you let go, its physics is built again around it (a short hitch)." :
						 rebuild == "reset"  ? "A RaceMenu tail has no reload of its own: when you let go of a change to bones that are not held, all of your character's physics is built again, which can hitch for a moment." :
						                       "The change shows at once.");
					if (ui::TreeNode("Single bones")) {
						const auto& perBone = At(tail, "perBone");
						for (const auto& chain : chains) {
							for (const auto& bone : chain.is_array() ? chain.get_ref<const json::array_t&>() : json::array_t{}) {
								if (!bone.is_string()) {
									continue;
								}
								const auto& name = bone.get_ref<const std::string&>();
								const auto& set  = At(perBone, name.c_str());
								ui::TextColored(kDim, "%s", name.c_str());
								TailSlider(key, "side", "side", name, static_cast<float>(Num(set, "side")), -180.0f, 180.0f, false);
								ui::SameLine();
								TailSlider(key, "up", "up", name, static_cast<float>(Num(set, "up")), -180.0f, 180.0f, false);
							}
						}
						ui::TreePop();
					}
					if (ui::Button("Reset this tail")) {
						Send({ { "cmd", "tailReset" }, { "key", key }, { "save", true } });
						std::erase_if(s_pending, [&](const auto& a_item) { return a_item.first.starts_with(key + "/"); });
					}
					ui::TextColored(kDim, "anchor %s, saved in %s", Str(tail, "anchor").c_str(), Str(body, "file", "OpenMeshReplacer/User/Tails.json").c_str());
				}
				ui::PopID();
			}
			if (tails.empty()) {
				Hint("No tail found on your character (a tail's bones must be named as in [Body] of the INI).");
			}

			const auto& bodies = At(s_state, "bodies");
			ui::SeparatorText("Built-in bodies");
			std::string mine;
			for (const auto& family : Items(bodies, "mine")) {
				mine += (mine.empty() ? "" : ", ") + (family.is_string() ? family.get<std::string>() : std::string());
			}
			Hint(("Some armours bring a body mesh of their own. Yours: " + (mine.empty() ? std::string("not recognised") : mine) + ".").c_str());
			for (const auto& item : Items(bodies, "list")) {
				const auto plugin = Str(item, "plugin"), formID = Str(item, "formID"), name = Str(item, "name");
				ui::PushID((plugin + "|" + formID).c_str());
				std::string family;
				for (const auto& f : Items(item, "family")) {
					family += (family.empty() ? "" : ", ") + (f.is_string() ? f.get<std::string>() : std::string());
				}
				ui::Text("%s", name.c_str());
				ui::SameLine();
				ui::TextColored(kDim, "slots %s%s%s", Str(item, "slots").c_str(), family.empty() ? "" : ", its body: ", family.c_str());
				const auto now = Str(item, "body", "armour");
				static const struct
				{
					const char* label;
					const char* value;
				} kModes[] = { { "the armour's body", "armour" }, { "my body", "mine" }, { "no body", "hidden" } };
				for (const auto& mode : kModes) {
					if (ui::RadioButton(mode.label, now == mode.value) && now != mode.value) {
						Send({ { "cmd", "builtIn" }, { "plugin", plugin }, { "formID", formID }, { "name", name }, { "value", mode.value } });
					}
					ui::SameLine();
				}
				ui::NewLine();
				if (ui::TreeNode("Its body meshes, one by one")) {
					for (const auto& shape : Items(item, "shapes")) {
						bool shown = !Bool(shape, "hide");
						if (ui::Checkbox((Str(shape, "name") + (Bool(shape, "drawn", true) ? "" : "  (not drawn now)")).c_str(), &shown)) {
							Send({ { "cmd", "builtInShape" }, { "plugin", plugin }, { "formID", formID }, { "name", name }, { "shape", Str(shape, "name") }, { "hide", !shown } });
						}
					}
					ui::TreePop();
				}
				ui::PopID();
			}
			if (Items(bodies, "list").empty()) {
				Hint("Nothing you wear brings a body of its own.");
			}
		} catch (const std::exception& e) {
			Log("the Body page failed to draw: %s", e.what());
		} catch (...) {
			Log("the Body page failed to draw");
		}
	}

	// answers that belong to these pages; true: taken
	bool PagesReply(const json& a_reply, const std::string& a_type)
	{
		if (a_type == "underPlugins") {
			s_under.plugins = At(a_reply, "plugins").is_array() ? At(a_reply, "plugins") : json::array();
		} else if (a_type == "underModel") {
			if (Str(a_reply, "plugin") == s_under.plugin && Str(a_reply, "formID") == s_under.formID) {
				s_under.models = At(a_reply, "models").is_array() ? At(a_reply, "models") : json::array();
				s_under.error  = Str(a_reply, "error");
			}
		} else if (a_type == "underSaved") {
			if (Bool(a_reply, "ok")) {
				Note("Underlayer written: " + Str(a_reply, "file") + ". It is attached in a moment.");
				s_under.shapes.clear();
				s_under.name.clear();
			} else {
				Note("Not added: " + Str(a_reply, "error"));
			}
		} else if (a_type == "underChanged") {
			Note(Bool(a_reply, "ok") ? Str(a_reply, "file") + ": " + Str(a_reply, "what") : "Not changed: " + Str(a_reply, "error"));
			if (Bool(a_reply, "ok") && Str(a_reply, "cmd") == "underConditions") {
				s_underDraft.erase(Str(a_reply, "file"));
			}
		} else if (a_type == "builtIn") {
			Note(Bool(a_reply, "ok") ? "Built-in body of " + Str(a_reply, "name") + " saved to OpenMeshReplacer/User/Bodies.json." :
			                           "Not saved: " + Str(a_reply, "note", "Bodies.json could not be written, see OpenMeshReplacer.log") + ".");
		} else if (a_type == "tail") {
			if (At(a_reply, "ok").is_boolean() && !Bool(a_reply, "ok")) {
				Note("The tail could not be changed" + (Str(a_reply, "note").empty() ? std::string(".") : ": " + Str(a_reply, "note")));
			}
		} else if (a_type == "actorChanged" || a_type == "headgear" || a_type == "autoUndress") {
			// the next state shows it
		} else {
			return false;
		}
		return true;
	}
