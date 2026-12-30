// OMR-Menu-SMF: Open Mesh Replacer's menu inside SKSE Menu Framework (Dear ImGui), for players who do not use PrismaUI.
//
// A separate SKSE plugin. It knows two things and nothing of the game:
//   - Open Mesh Replacer's API (../src/OMR_API.h): the menu's state as JSON, commands as JSON;
//   - SKSE Menu Framework's header (include/SKSEMenuFramework.h, LGPL-2.1, see licenses/): pages in its Mod Control
//     Panel, drawn with its ImGui.
// Both are looked up at runtime. Without one of them this DLL does nothing.
//
// It uses no game address and no game structure, and it is not built on CommonLibSSE: the few SKSE structures below
// are the plugin interface every SKSE64 has (checked against CommonLibSSE-NG's SKSE/Impl/Stubs.h and
// SKSE/Interfaces.h). So one DLL loads on every game version SKSE Menu Framework runs on.
//
// What it shows: the worn armour's layers, pieces, rules and texture sets; every definition with its "Enabled"
// switch; the settings. The Workbench (making and editing definitions), Underlayers, Actors, Baskets and Body are
// in OMR's own PrismaUI menu only.
#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <windows.h>

#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace RE
{
	class InputEvent;  // only named by the framework's header (its input callback); never used here
}

#include "SKSEMenuFramework.h"

#include "OMR_API.h"

#include <nlohmann/json.hpp>

#define OMR_MENU_VERSION_MAJOR 1
#define OMR_MENU_VERSION_MINOR 0
#define OMR_MENU_VERSION_PATCH 7

// ── SKSE's plugin interface (the same in every SKSE64) ───────────────────────────────────────────────────────────
// Named, not in the unnamed namespace: SKSEPlugin_Version and the two functions below are exported with these types.
namespace OMRMenu
{
	using PluginHandle = std::uint32_t;

	struct SKSEInterface
	{
		std::uint32_t skseVersion;
		std::uint32_t runtimeVersion;
		std::uint32_t editorVersion;
		std::uint32_t isEditor;
		void* (*QueryInterface)(std::uint32_t a_id);
		PluginHandle (*GetPluginHandle)();
		std::uint32_t (*GetReleaseIndex)();
		const void* (*GetPluginInfo)(const char* a_name);
	};
	struct SKSEMessage
	{
		const char*   sender;
		std::uint32_t type;
		std::uint32_t dataLen;
		void*         data;
	};
	struct SKSEMessagingInterface
	{
		std::uint32_t interfaceVersion;
		bool (*RegisterListener)(PluginHandle a_listener, const char* a_sender, void (*a_handler)(SKSEMessage*));
		bool (*Dispatch)(PluginHandle a_sender, std::uint32_t a_type, void* a_data, std::uint32_t a_length, const char* a_receiver);
		void* (*GetEventDispatcher)(std::uint32_t a_id);
	};
	struct SKSEPluginInfo
	{
		std::uint32_t infoVersion;
		const char*   name;
		std::uint32_t version;
	};
	struct SKSEPluginVersionData
	{
		std::uint32_t dataVersion;            // 1
		std::uint32_t pluginVersion;
		char          name[256];
		char          author[256];
		char          supportEmail[252];
		std::uint32_t versionIndependenceEx;  // 1: no game structures used
		std::uint32_t versionIndependence;    // 2: no address of one game version used
		std::uint32_t compatibleVersions[16];
		std::uint32_t seVersionRequired;
	};
	static_assert(sizeof(SKSEPluginVersionData) == 0x350);
	static_assert(offsetof(SKSEPluginVersionData, author) == 0x108 && offsetof(SKSEPluginVersionData, supportEmail) == 0x208);
}
using namespace OMRMenu;

namespace
{
	using json = nlohmann::json;
	namespace ui = ImGuiMCP;

	constexpr auto kName    = "OMR Menu for SKSE Menu Framework";
	constexpr auto kSection = "Open Mesh Replacer";

	// ── log: Documents/My Games/Skyrim Special Edition[ GOG]/SKSE/OMR-Menu-SMF.log ────────────────────────────────
	std::mutex    s_logLock;
	std::ofstream s_log;

	void OpenLog()
	{
		PWSTR documents = nullptr;
		if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents)) || !documents) {
			return;
		}
		const std::filesystem::path games = std::filesystem::path(documents) / "My Games";
		CoTaskMemFree(documents);
		std::error_code ec;
		// the folder of the game that is running: GOG has its own
		wchar_t exe[MAX_PATH] = {};
		GetModuleFileNameW(nullptr, exe, MAX_PATH);
		const bool gog = std::filesystem::exists(std::filesystem::path(exe).parent_path() / "Galaxy64.dll", ec);
		auto       dir = games / (gog ? "Skyrim Special Edition GOG" : "Skyrim Special Edition") / "SKSE";
		if (!std::filesystem::is_directory(dir, ec)) {
			dir = games / "Skyrim Special Edition" / "SKSE";
		}
		std::filesystem::create_directories(dir, ec);
		s_log.open(dir / "OMR-Menu-SMF.log", std::ios::trunc);
	}

	void Log(const char* a_format, ...)
	{
		char    text[1024];
		va_list args;
		va_start(args, a_format);
		std::vsnprintf(text, sizeof(text), a_format, args);
		va_end(args);
		const std::scoped_lock lock(s_logLock);
		if (s_log) {
			s_log << text << '\n';
			s_log.flush();
		}
	}

	// ── reading the state without ever throwing (a render callback must not) ───────────────────────────────────
	const json kNone;

	const json& At(const json& a_object, const char* a_key)
	{
		if (a_object.is_object()) {
			if (const auto it = a_object.find(a_key); it != a_object.end()) {
				return *it;
			}
		}
		return kNone;
	}
	std::string Str(const json& a_object, const char* a_key, const char* a_default = "")
	{
		const auto& v = At(a_object, a_key);
		return v.is_string() ? v.get<std::string>() : std::string(a_default);
	}
	bool Bool(const json& a_object, const char* a_key, bool a_default = false)
	{
		const auto& v = At(a_object, a_key);
		return v.is_boolean() ? v.get<bool>() : v.is_number() ? v.get<double>() != 0.0 : a_default;
	}
	double Num(const json& a_object, const char* a_key, double a_default = 0.0)
	{
		const auto& v = At(a_object, a_key);
		return v.is_number() ? v.get<double>() : v.is_boolean() ? (v.get<bool>() ? 1.0 : 0.0) : a_default;
	}
	int Int(const json& a_object, const char* a_key, int a_default = 0)
	{
		return static_cast<int>(Num(a_object, a_key, a_default));
	}
	// an array's items, or nothing
	const json::array_t& Items(const json& a_object, const char* a_key)
	{
		static const json::array_t none;
		const auto&                v = At(a_object, a_key);
		return v.is_array() ? v.get_ref<const json::array_t&>() : none;
	}

	// ── Open Mesh Replacer ───────────────────────────────────────────────────────────────────────────────────────
	const OMR_API_V1* s_api = nullptr;
	json              s_state;            // the newest state, parsed
	std::uint64_t     s_serial = 0;       // the serial s_state was read at
	std::string       s_buffer;
	std::string       s_note;             // the last answer worth showing
	std::uint64_t     s_noteUntil = 0;
	// a number being edited: shown instead of the state's value until OMR has answered
	std::map<std::string, float> s_pending;

	void Note(std::string a_text)
	{
		s_note      = std::move(a_text);
		s_noteUntil = GetTickCount64() + 6000;
	}

	void Send(const json& a_command)
	{
		if (!s_api) {
			return;
		}
		const auto text = a_command.dump(-1, ' ', false, json::error_handler_t::replace);
		if (!s_api->SendCommand(text.c_str())) {
			Log("refused by OMR: %s", text.c_str());
			Note("Open Mesh Replacer did not take that.");
		}
	}

	// the newest text of GetState / NextReply, in s_buffer; false: there is none
	template <class F>
	bool Fetch(F a_function)
	{
		auto need = a_function(nullptr, 0);
		if (!need) {
			return false;
		}
		for (int tries = 0; tries < 3; ++tries) {  // (it can grow between the two calls)
			s_buffer.resize(need);
			const auto got = a_function(s_buffer.data(), static_cast<std::uint32_t>(s_buffer.size()));
			if (!got) {
				return false;
			}
			if (got <= s_buffer.size()) {
				s_buffer.resize(got - 1);  // without the terminator
				return true;
			}
			need = got;
		}
		return false;
	}

	bool EditorReply(const json& a_reply, const std::string& a_type);  // editor.inl
	bool PagesReply(const json& a_reply, const std::string& a_type);   // pages.inl

	// Every frame a page is drawn. False: nothing to draw from (said on the page).
	bool Poll()
	{
		if (!s_api) {
			s_api = OMR_API::Request();
			if (s_api) {
				Log("Open Mesh Replacer %u.%u.%u answers (API %u).", (s_api->pluginVersion >> 16) & 0xFF, (s_api->pluginVersion >> 8) & 0xFF,
					s_api->pluginVersion & 0xFF, s_api->apiVersion);
			}
		}
		if (!s_api) {
			ui::TextWrapped("Open Mesh Replacer was not found, or it is older than 0.5.2. Install or update Open Mesh Replacer.");
			return false;
		}
		if (!s_api->Ready()) {
			ui::TextWrapped("Open Mesh Replacer is still loading.");
			return false;
		}
		s_api->KeepAlive();
		if (const auto serial = s_api->StateSerial(); serial != s_serial) {
			if (Fetch([](char* a_buffer, std::uint32_t a_size) { return s_api->GetState(a_buffer, a_size); })) {
				auto parsed = json::parse(s_buffer, nullptr, false);
				if (parsed.is_object()) {
					s_state  = std::move(parsed);
					s_serial = serial;
				}
			}
		}
		while (Fetch([](char* a_buffer, std::uint32_t a_size) { return s_api->NextReply(a_buffer, a_size); })) {
			const auto reply = json::parse(s_buffer, nullptr, false);
			const auto type  = Str(reply, "type");
			if (type == "setting") {
				s_pending.erase(Str(reply, "key"));
				if (!Bool(reply, "ok", true)) {
					Note("Not saved: " + Str(reply, "note", "the INI file could not be written") + ".");
				} else if (Bool(reply, "restart")) {
					Note(Str(reply, "key") + " is saved. It applies after a game restart.");
				}
			} else if (type == "managed") {
				if (!Str(reply, "note").empty()) {
					Note(Str(reply, "note"));
				}
			} else if (!EditorReply(reply, type)) {
				PagesReply(reply, type);
			}
		}
		if (!s_state.is_object() || s_state.empty()) {
			ui::TextWrapped("Waiting for Open Mesh Replacer. Load a save first: there is nothing to show at the main menu.");
			return false;
		}
		if (!s_note.empty() && GetTickCount64() < s_noteUntil) {
			ui::TextColored(ui::ImVec4{ 1.0f, 0.82f, 0.45f, 1.0f }, "%s", s_note.c_str());
			ui::Separator();
		}
		return true;
	}

	// ── pieces of a page ─────────────────────────────────────────────────────────────────────────────────────────
	const ui::ImVec4 kDim{ 0.62f, 0.62f, 0.62f, 1.0f };
	const ui::ImVec4 kGood{ 0.55f, 0.85f, 0.55f, 1.0f };
	const ui::ImVec4 kOff{ 0.90f, 0.55f, 0.45f, 1.0f };

	// Auto / Show / Hide for a layer or a piece ("forced": -1, 1, 0). Sends a_cmd with "value".
	void TriState(const char* a_cmd, const std::string& a_file, const std::string& a_id, int a_forced)
	{
		static const struct
		{
			const char* label;
			int         forced;
			const char* value;
		} kChoices[] = { { "Auto", -1, "auto" }, { "Show", 1, "on" }, { "Hide", 0, "off" } };
		for (const auto& choice : kChoices) {
			ui::SameLine();
			if (ui::RadioButton(choice.label, a_forced == choice.forced) && a_forced != choice.forced) {
				Send({ { "cmd", a_cmd }, { "file", a_file }, { "id", a_id }, { "value", choice.value } });
			}
		}
	}

	// "shown: your choice", "hidden: rule 'in town'"
	std::string Why(bool a_visible, const json& a_reason)
	{
		const auto  kind = Str(a_reason, "kind");
		std::string why  = kind == "choice"    ? "your choice" :
		                   kind == "hotkey"    ? "layer hotkey" :
		                   kind == "basket"    ? "in the basket" :
		                   kind == "redress"   ? "put back on" :
		                   kind == "rule"      ? "rule " + (Str(a_reason, "text").empty() ? Str(a_reason, "rule") : "'" + Str(a_reason, "text") + "'") :
		                   kind == "layer"     ? "its layer " + Str(a_reason, "name") :
		                   kind == "headgear"  ? "left to other mods" :
		                   kind == "unmanaged" ? "OMR is off for this armour" :
		                                         "default";
		return std::string(a_visible ? "shown: " : "hidden: ") + why;
	}

	void Rules(const std::string& a_file, const json& a_owner)
	{
		for (const auto& rule : Items(a_owner, "rules")) {
			const auto id = Str(rule, "id");
			ui::PushID(id.c_str());
			bool enabled = Bool(rule, "enabled", true);
			if (ui::Checkbox("##on", &enabled)) {
				Send({ { "cmd", "rule" }, { "file", a_file }, { "rule", id }, { "enabled", enabled } });
			}
			ui::SameLine();
			const auto text   = Str(rule, "comment").empty() ? id : Str(rule, "comment");
			const auto effect = Str(rule, "effect") == "visible" ? "shows it" : "hides it";
			if (!Bool(rule, "valid", true)) {
				ui::TextColored(kOff, "%s (%s) - a condition could not be read", text.c_str(), effect);
			} else if (Bool(rule, "active")) {
				ui::TextColored(kGood, "%s (%s) - true now", text.c_str(), effect);
			} else {
				ui::Text("%s (%s)", text.c_str(), effect);
			}
			ui::PopID();
		}
	}

	// Author / On / Off for a switch the author's file has a say in ("user": -1, 1, 0)
	void AuthorSwitch(const char* a_label, const char* a_cmd, const std::string& a_file, const json& a_switch)
	{
		if (!a_switch.is_object()) {
			return;
		}
		const int  user   = Int(a_switch, "user", -1);
		const bool author = Bool(a_switch, "author", true);
		ui::AlignTextToFramePadding();
		ui::Text("%s", a_label);
		static const char* const kValues[] = { "auto", "on", "off" };
		const std::string        labels[]  = { std::string("Author (") + (author ? "on" : "off") + ")", "On", "Off" };
		const int                now       = user < 0 ? 0 : user == 1 ? 1 : 2;
		for (int i = 0; i < 3; ++i) {
			ui::SameLine();
			ui::PushID(a_cmd);
			if (ui::RadioButton(labels[i].c_str(), now == i) && now != i) {
				Send({ { "cmd", a_cmd }, { "file", a_file }, { "value", kValues[i] } });
			}
			ui::PopID();
		}
	}

	void Armor(const json& a_armor, bool a_open)
	{
		const auto file   = Str(a_armor, "file");
		const auto name   = Str(a_armor, "name", file.c_str());
		const bool worn   = Bool(a_armor, "worn");
		const auto header = name + (worn ? "" : "  (not worn)") + "###" + file;
		ui::PushID(file.c_str());
		if (ui::CollapsingHeader(header.c_str(), a_open ? ui::ImGuiTreeNodeFlags_DefaultOpen : 0)) {
			bool managed = Bool(a_armor, "managed", true);
			if (ui::Checkbox("Enabled", &managed)) {
				Send({ { "cmd", "managed" }, { "file", file }, { "on", managed } });
			}
			ui::SameLine();
			ui::TextColored(kDim, "%s", file.c_str());
			if (Str(a_armor, "appliesTo") == "npcs") {
				ui::TextColored(kDim, "This file is for NPCs only (\"appliesTo\": \"npcs\").");
			}
			if (!managed) {
				ui::TextColored(kDim, "Off: this armour looks as the game shows it.");
			}
			AuthorSwitch("Helmets and hoods:", "headgear", file, At(a_armor, "headgear"));
			AuthorSwitch("Automatic undress:", "autoUndress", file, At(a_armor, "autoUndress"));
			if (const auto& size = At(a_armor, "basketSize"); size.is_object()) {
				// how big its pieces lie in a basket (0: the author's value, or as they fit; else 0.25 to 4, as in OMR)
				const auto key     = "basketSize/" + file;
				const auto pending = s_pending.find(key);
				float      value   = pending != s_pending.end() ? pending->second : static_cast<float>(Num(size, "user"));
				ui::SetNextItemWidth(ui::GetFontSize() * 10.0f);
				if (ui::SliderFloat("Size in a basket", &value, 0.0f, 4.0f, value < 0.05f ? (Num(size, "author") > 0.0 ? "author's" : "as they fit") : "%.2f")) {
					s_pending[key] = value < 0.13f ? 0.0f : (std::max)(value, 0.25f);
				}
				if (ui::IsItemDeactivatedAfterEdit() && s_pending.contains(key)) {
					Send({ { "cmd", "basketSize" }, { "file", file }, { "size", s_pending[key] } });
					s_pending.erase(key);
				}
			}
			if (const int bundle = Int(a_armor, "bundle"); bundle) {
				ui::TextColored(kDim, bundle == 1 ? "Bundle: its items are worn as one." : "Bundle: not merged (bundles are off).");
			}
			for (const auto& other : Items(a_armor, "overriddenBy")) {
				const auto by = Str(other, "file");
				ui::TextColored(kOff, "%d of its armours are decided by %s (%s, priority %d)", Int(other, "count"), Str(other, "name", by.c_str()).c_str(), by.c_str(),
					Int(other, "priority"));
			}

			const auto& layers = Items(a_armor, "layers");
			if (!layers.empty()) {
				ui::SeparatorText("Layers");
			}
			for (const auto& layer : layers) {
				const auto id = Str(layer, "id");
				ui::PushID(("L:" + id).c_str());
				ui::AlignTextToFramePadding();
				ui::Text("%s", Str(layer, "name", id.c_str()).c_str());
				TriState("layer", file, id, Int(layer, "forced", -1));
				ui::SameLine();
				ui::TextColored(kDim, "%s", Why(Bool(layer, "visible", true), At(layer, "reason")).c_str());
				if (!Items(layer, "rules").empty() && ui::TreeNode("Rules of this layer")) {
					Rules(file, layer);
					ui::TreePop();
				}
				ui::PopID();
			}

			const auto& components = Items(a_armor, "components");
			if (!components.empty()) {
				ui::SeparatorText(worn ? "Pieces you wear" : "Pieces");
			}
			for (const auto& component : components) {
				if (worn && !Bool(component, "worn")) {
					continue;  // a piece of the set that is not on now
				}
				const auto id = Str(component, "id");
				ui::PushID(("C:" + id).c_str());
				ui::AlignTextToFramePadding();
				ui::Text("%s", id.c_str());
				if (Bool(component, "left")) {
					ui::SameLine();
					ui::TextColored(kDim, "headgear, left to other mods");
				} else {
					TriState("component", file, id, Int(component, "forced", -1));
					ui::SameLine();
					ui::TextColored(kDim, "%s", Why(Bool(component, "visible", true), At(component, "reason")).c_str());
				}
				const auto& textures = At(component, "textures");
				const auto& sets     = Items(textures, "sets");
				const bool  rules    = !Items(component, "rules").empty();
				const bool  detect   = Bool(textures, "detect") && Bool(component, "worn", true);
				if ((rules || !sets.empty() || detect) && ui::TreeNode("Rules and textures")) {
					if (detect) {
						// texture variants OMR finds next to the worn textures: looked up only when asked for
						if (At(textures, "candidatesKnown").is_boolean() && !Bool(textures, "candidatesKnown")) {
							static std::map<std::string, std::uint64_t> asked;
							if (auto& at = asked[file + "/" + id]; GetTickCount64() > at + 3000) {
								at = GetTickCount64();
								Send({ { "cmd", "textureCandidates" }, { "file", file }, { "id", id } });
							}
							ui::TextColored(kDim, "looking for texture variants...");
						}
						int index = 0;
						for (const auto& candidate : Items(textures, "candidates")) {
							ui::PushID(index++);
							if (ui::SmallButton("use")) {
								Send({ { "cmd", "textureCandidate" }, { "file", file }, { "id", id }, { "candidate", candidate } });
							}
							ui::SameLine();
							ui::Text("found variant \"%s\" (%d of %d shapes)", Str(candidate, "name").c_str(), Int(candidate, "shapes"), Int(candidate, "total"));
							ui::PopID();
						}
					}
					if (!sets.empty()) {
						const auto forced  = Str(textures, "forced", "auto");
						std::string preview = forced == "auto" ? "Automatic" : forced == "original" ? "Its own textures" : forced;
						for (const auto& set : sets) {
							if (Str(set, "id") == forced) {
								preview = Str(set, "name", forced.c_str());
							}
						}
						ui::SetNextItemWidth(ui::GetFontSize() * 14.0f);
						if (ui::BeginCombo("Textures", preview.c_str())) {
							const auto pick = [&](const char* a_label, const std::string& a_value) {
								if (ui::Selectable(a_label, forced == a_value) && forced != a_value) {
									Send({ { "cmd", "texture" }, { "file", file }, { "id", id }, { "value", a_value } });
								}
							};
							pick("Automatic", "auto");
							pick("Its own textures", "original");
							for (const auto& set : sets) {
								const auto setId = Str(set, "id");
								const auto label = Str(set, "name", setId.c_str()) + (Bool(set, "active") ? "  (used now)" : "") + "##" + setId;
								pick(label.c_str(), setId);
							}
							ui::EndCombo();
						}
					}
					Rules(file, component);
					ui::TreePop();
				}
				ui::PopID();
			}
		}
		ui::PopID();
	}

	// ── pages ────────────────────────────────────────────────────────────────────────────────────────────────────
	void __stdcall RenderWorn()
	{
		try {
			if (!Poll()) {
				return;
			}
			if (Bool(s_state, "testMode")) {
				ui::TextWrapped("Test mode is on (bTestHideAll): definitions are not used.");
			}
			if (Bool(s_state, "hotkeys") && ui::Button("Clear the layer hotkeys (the rules decide again)")) {
				Send({ { "cmd", "resetHotkeys" } });
			}
			int worn = 0;
			for (const auto& armor : Items(s_state, "armors")) {
				if (Bool(armor, "worn")) {
					Armor(armor, true);
					++worn;
				}
			}
			if (!worn) {
				ui::TextWrapped("Nothing you wear has an Open Mesh Replacer definition. Definitions are the .json files in "
								"Data/SKSE/Plugins/OpenMeshReplacer; \"All definitions\" lists the ones that are loaded.");
			}
			ui::Spacing();
			ui::TextColored(kDim, "Your choices are saved per armour in OpenMeshReplacer/User and never change an author's file.");
		} catch (...) {
			Log("the Worn page failed to draw");
		}
	}

	void __stdcall RenderLibrary()
	{
		try {
			if (!Poll()) {
				return;
			}
			if (ui::Button("Reload JSON files")) {
				Send({ { "cmd", "reload" } });
				Note("Reading the definition and keep files again.");
			}
			ui::SameLine();
			ui::TextColored(kDim, "%d definition(s) loaded", static_cast<int>(Items(s_state, "armors").size()));
			ui::Separator();
			for (const auto& armor : Items(s_state, "armors")) {
				Armor(armor, false);
			}
			if (Items(s_state, "armors").empty()) {
				ui::TextWrapped("No definition files are loaded. They live in Data/SKSE/Plugins/OpenMeshReplacer.");
			}
		} catch (...) {
			Log("the definitions page failed to draw");
		}
	}

	struct Setting
	{
		const char* state;    // key in the state's "settings"
		const char* label;
		const char* ini;      // key OMR writes into OpenMeshReplacer.ini
		char        type;     // b on / off, n number, k key code, c choice (the names after the label, one a line)
		float       lo, hi;
		bool        restart;
	};
	struct Group
	{
		const char*          title;
		const char*          text;
		std::vector<Setting> settings;
	};
	const std::vector<Group>& Groups()
	{
		// the same values, limits and words as the Settings page of OMR's own menu (and "setting" in ArmorFade.cpp)
		static const std::vector<Group> groups = {
			{ "Switching", "How a layer or piece changes when the rules change. Your own clicks never wait.",
				{ { "switchDelay", "Wait before switching (seconds)", "fSwitchDelay", 'n', 0.0f, 10.0f, false },
					{ "fade", "Fade", "bFade", 'b', 0, 1, false },
					{ "fadeInSeconds", "Fade in (seconds)", "fFadeInSeconds", 'n', 0.0f, 10.0f, false },
					{ "fadeOutSeconds", "Fade out (seconds)", "fFadeOutSeconds", 'n', 0.0f, 10.0f, false },
					{ "sneakDelay", "Sneak must hold (seconds)", "fSneakDelay", 'n', 0.0f, 5.0f, false },
					{ "firstPerson", "Also in first person", "bFirstPerson", 'b', 0, 1, false } } },
			{ "Features", "Switch a whole feature off for every armour.",
				{ { "manageHeadgear", "Helmets and hoods (off: left to other mods)", "bManageHeadgear", 'b', 0, 1, false },
					{ "transitions", "Authors' effects (portals)", "bTransitions", 'b', 0, 1, false },
					{ "effectScale", "Size of the portals (1 = the game's own)", "fEffectScale", 'n', 0.1f, 3.0f, false },
					{ "actorAnimations", "Portals and undress animations on NPCs", "bActorAnimations", 'b', 0, 1, false },
					{ "textureSets", "Texture sets", "bTextureSets", 'b', 0, 1, false },
					{ "physics", "Physics files", "bEnabled", 'b', 0, 1, true },
					{ "bundles", "Bundles", "bBundles", 'b', 0, 1, true },
					{ "replaceArmorSkin", "Body under hidden pieces", "bReplaceArmorSkin", 'b', 0, 1, false } } },
			{ "Undressing", "Piece by piece, where an author's file asks for it.",
				{ { "undress", "Automatic undress (all armours)", "bUndress", 'b', 0, 1, false },
					{ "undressAnimations", "Animations", "bUndressAnimations", 'b', 0, 1, false },
					{ "undressMotion", "Which animations\nAutomatic: premade, else procedural\nPremade (Pandora)\nProcedural (no Pandora)", "iUndressMotion", 'c', 0, 2, false },
					{ "undressDrops", "Pieces in the hand and on the floor", "bUndressDrops", 'b', 0, 1, false },
					{ "undressFrozenCopies", "Folded copies without a ground model", "bUndressFrozenCopies", 'b', 0, 1, false },
					{ "doorWarning", "Door warning while undressed (Skyrim 1.6)", "bDoorWarning", 'b', 0, 1, true } } },
			{ "Basket", "The Flower Basket: sneak and activate a dropped one to anchor it.",
				{ { "basketSpike", "Basket", "bBasketSpike", 'b', 0, 1, true },
					{ "basketScale", "Anchored basket scale", "fBasketScale", 'n', 0.5f, 3.0f, false },
					{ "basketCarry", "Put clothes in and take them out by hand (on: restart once)", "bBasketCarry", 'b', 0, 1, false },
					{ "realUndress", "Real undressing: you (off: always visual)", "bRealUndress", 'b', 0, 1, false },
					{ "realUndressNpcs", "Real undressing: NPCs (off: always visual)", "bRealUndressNpcs", 'b', 0, 1, false },
					{ "realKeepPieces", "Really: pieces you keep on stay visible without their item", "bRealKeepPieces", 'b', 0, 1, false },
					{ "realBlockWear", "What you really took off cannot be worn from the inventory", "bRealBlockWear", 'b', 0, 1, false },
					{ "undressUndefined", "Also take armour without a definition (whole items)", "bUndressUndefined", 'b', 0, 1, false },
					{ "keepFiles", "Keep list (Keep/*.json: what never comes off)", "bKeepFiles", 'b', 0, 1, true },
					{ "keepKeywords", "Keep list: keywords", "bKeepKeywords", 'b', 0, 1, true } } },
			{ "Keys and files", "Key codes are DirectX scan codes (the chart is KeyCodes.jpg in the OpenMeshReplacer folder).",
				{ { "menuKey", "Menu key of OMR's own (PrismaUI) menu", "iMenuKey", 'k', 0, 255, true },
					{ "layerHotkeys", "Layer hotkeys", "bLayerHotkeys", 'b', 0, 1, true },
					{ "resetKey", "Hotkey reset key", "iResetKey", 'k', 0, 255, true },
					{ "writeTemplates", "Write templates for unknown armour", "bWriteTemplates", 'b', 0, 1, false },
					{ "testHideAll", "Test mode (no definitions)", "bTestHideAll", 'b', 0, 1, true } } },
		};
		return groups;
	}

	// The test panel of OMR's own menu ("dev" in its title bar), at the end of the Wear page, behind a small button.
	void TestPanel()
	{
		static bool  s_open    = false;
		static float s_seconds = 60.0f;
		const auto&  wear      = At(s_state, "wear");
		if (!wear.is_object()) {
			return;  // an older OMR
		}
		ui::Spacing();
		if (ui::SmallButton(s_open ? "close the test panel" : "dev")) {
			s_open = !s_open;
		}
		if (!s_open) {
			return;
		}
		const auto send = [](const char* a_op, double a_item, double a_value = 0.0) {
			Send({ { "cmd", "wearTest" }, { "op", a_op }, { "item", a_item }, { "value", a_value } });
		};
		const auto stages = [&](double a_item, int a_now) {
			static constexpr const char* kNames[] = { "Clean", "Used", "Worn", "Damaged", "Ruined" };
			for (int i = 0; i < 5; ++i) {
				if (i > 0) {
					ui::SameLine();
				}
				if (ui::RadioButton(kNames[i], a_now == i)) {
					send("stage", a_item, i);
				}
			}
		};
		ui::SeparatorText("Test panel: worn armour");
		ui::TextColored(kDim, "%s", "Only for trying it out, the settings are on the page Wear. Nothing here is saved; it ends when a game is loaded. Damage over time only goes on while the game runs: close the menu if it pauses the game.");
		ui::PushID("wearAll");
		ui::Text("%s", "Everything you wear");
		stages(0, -1);
		ui::SetNextItemWidth(ui::GetFontSize() * 12.0f);
		ui::SliderFloat("seconds from new to ruined", &s_seconds, 10.0f, 600.0f, "%.0f");
		const bool growing = Num(wear, "growing") > 0.0;
		if (ui::Button(growing ? "Stop the damage" : "Damage over time")) {
			send(growing ? "stop" : "grow", 0, s_seconds);
		}
		ui::SameLine();
		if (ui::Button("New pattern")) {
			send("pattern", 0);
		}
		ui::SameLine();
		if (ui::Button("End the test")) {
			send("end", 0);
		}
		ui::SameLine();
		if (ui::Button("Forget what other mods sent")) {
			send("forget", 0);
		}
		ui::PopID();
		for (const auto& item : Items(wear, "items")) {
			const double id  = Num(item, "item");
			const auto   key = "wear" + std::to_string(static_cast<std::uint64_t>(id));
			ui::PushID(key.c_str());
			ui::Separator();
			const auto source = Str(item, "source");
			ui::Text("%s: %d%%, says %s", Str(item, "name").c_str(), static_cast<int>(std::lround(Num(item, "wear") * 100.0)),
				source == "durability" ? "the durability mod" : source == "mod" ? "another mod" : source == "test" ? "this panel" : "nobody");
			stages(id, Int(item, "stage"));
			const auto pending = s_pending.find(key);
			float      amount  = pending != s_pending.end() ? pending->second : static_cast<float>(Num(item, "wear"));
			ui::SetNextItemWidth(ui::GetFontSize() * 12.0f);
			if (ui::SliderFloat("##wear", &amount, 0.0f, 1.0f, "%.2f")) {
				s_pending[key] = amount;
			}
			if (ui::IsItemDeactivatedAfterEdit() && s_pending.contains(key)) {
				send("set", id, s_pending[key]);
				s_pending.erase(key);
			}
			ui::SameLine();
			if (ui::Button("Over time")) {
				send("grow", id, s_seconds);
			}
			ui::SameLine();
			if (ui::Button("New pattern")) {
				send("pattern", id);
			}
			ui::PopID();
		}
	}

	// The Wear page of OMR's own menu: the same settings and words. The colour is shown while it is dragged and written when let go of.
	void __stdcall RenderWear()
	{
		try {
			if (!Poll()) {
				return;
			}
			const auto& values = At(s_state, "settings");
			if (At(values, "wear").is_null()) {
				ui::TextWrapped("This Open Mesh Replacer has no such settings.");
				return;
			}
			const auto set = [](const char* a_key, const std::string& a_value) { Send({ { "cmd", "setting" }, { "key", a_key }, { "value", a_value } }); };
			const auto box = [&](const char* a_label, const char* a_state, const char* a_ini) {
				const auto pending = s_pending.find(a_ini);
				bool       on      = pending != s_pending.end() ? pending->second != 0.0f : Bool(values, a_state);
				if (ui::Checkbox(a_label, &on)) {
					s_pending[a_ini] = on ? 1.0f : 0.0f;
					set(a_ini, on ? "1" : "0");
				}
				return on;
			};
			ui::TextWrapped("Rust, dents, scuffs, stains and tears on your own armour, as worn as another mod says it is. OMR wears nothing out itself and changes no stats. Repaired: clean again.");
			box("Show wear", "wear", "bWear");
			const auto styled = s_pending.find("iWearStyle");
			const bool simple = styled != s_pending.end() ? styled->second != 0.0f : Int(values, "wearStyle") == 1;
			ui::Text("%s", "Look:");
			for (const bool one : { false, true }) {
				ui::SameLine();
				if (ui::RadioButton(one ? "Simple (only the colour changes: for slower systems)" : "Full", simple == one) && simple != one) {
					s_pending["iWearStyle"] = one ? 1.0f : 0.0f;
					set("iWearStyle", one ? "1" : "0");
				}
			}

			ui::SeparatorText("Who decides");
			ui::TextColored(kDim, "%s", "Without one of these your armour stays clean.");
			box(Bool(At(At(s_state, "wear"), "durability"), "found") ? "Equipment Durability System NG (installed)###eds" : "Equipment Durability System NG (not installed)###eds", "wearDurability", "bWearDurability");
			if (!At(values, "wearRecipes").is_null()) {
				static constexpr const char* kNames[] = { "No", "Armour", "Clothes too" };
				const auto                   waits    = s_pending.find("iWearRecipes");
				const int                    now      = waits != s_pending.end() ? static_cast<int>(waits->second) : Int(values, "wearRecipes");
				ui::Text("%s", "Give armour a repair recipe (restart):");
				for (int i = 0; i < 3; ++i) {
					ui::SameLine();
					if (ui::RadioButton(kNames[i], now == i) && now != i) {
						s_pending["iWearRecipes"] = static_cast<float>(i);
						set("iWearRecipes", std::to_string(i));
					}
				}
				ui::TextColored(kDim, "%s", "That mod only wears out what the armour workbench can improve. Modded armour without such a recipe gets one when the game starts.");
			}
			for (const auto& item : Items(At(s_state, "wear"), "items")) {
				if (Bool(item, "noRecipe")) {
					ui::TextWrapped("It never wears out %s: it only counts what can be improved at the armour workbench, and there is no recipe for this.", Str(item, "name").c_str());
				}
			}
			box("Other mods", "wearMods", "bWearMods");

			ui::SeparatorText(simple ? "Colour" : "Tears");
			ui::TextColored(kDim, "%s", simple ? "The more worn an armour is, the closer it gets to this colour. No rust, dents or tears." : "In cloth and leather, from Worn on. Metal never tears.");
			const auto waiting = s_pending.find("bWearHoles");
			const bool through = !simple && (waiting != s_pending.end() ? waiting->second != 0.0f : Bool(values, "wearHoles"));
			if (!simple) {
				ui::Text("%s", "What a tear shows:");
				ui::SameLine();
				if (ui::RadioButton("See-through", through) && !through) {
					s_pending["bWearHoles"] = 1.0f;
					set("bWearHoles", "1");
				}
				ui::SameLine();
				if (ui::RadioButton("A colour", !through) && through) {
					s_pending["bWearHoles"] = 0.0f;
					set("bWearHoles", "0");
				}
			}
			if (through) {
				box("Keep the chest and hips covered", "wearKeepCovered", "bWearKeepCovered");
			}
			static float       s_colours[2][3]{ { 0.784f, 0.690f, 0.439f }, { 0.420f, 0.353f, 0.282f } };
			static bool        s_dragged = false;
			auto&              s_colour  = s_colours[simple ? 1 : 0];
			const char* const  ini       = simple ? "sWearSimpleColour" : "sWearTearColour";
			const auto         code      = Str(values, simple ? "wearSimpleColour" : "wearTearColour");
			const bool         own       = code.size() == 6;
			const auto         text      = [&] {
                char out[8];
                std::snprintf(out, sizeof(out), "%02X%02X%02X", static_cast<unsigned>(std::lround(s_colour[0] * 255.0f)) & 0xFFu, static_cast<unsigned>(std::lround(s_colour[1] * 255.0f)) & 0xFFu,
					static_cast<unsigned>(std::lround(s_colour[2] * 255.0f)) & 0xFFu);
                return std::string(out);
			};
			if (own && !s_dragged) {
				const auto number = std::strtoul(code.c_str(), nullptr, 16);
				for (int i = 0; i < 3; ++i) {
					s_colour[i] = static_cast<float>((number >> (16 - 8 * i)) & 0xFF) / 255.0f;
				}
			}
			ui::Text("%s", simple ? "Moves towards:" : through ? "Colour of torn edges:" : "Colour of tears:");
			ui::SameLine();
			if (ui::RadioButton("Automatic", !own) && own) {
				set(ini, "auto");
			}
			ui::SameLine();
			if (ui::RadioButton("My colour", own) && !own) {
				set(ini, text());
			}
			if (own) {
				ui::SetNextItemWidth(ui::GetFontSize() * 18.0f);
				if (ui::ColorEdit3("##tears", s_colour, ui::ImGuiColorEditFlags_DisplayRGB)) {
					s_dragged = true;
					Send({ { "cmd", "wearColour" }, { "key", ini }, { "value", text() } });
				}
				ui::SetNextItemWidth(ui::GetFontSize() * 18.0f);
				if (ui::ColorEdit3("colour code##tearsCode", s_colour, ui::ImGuiColorEditFlags_DisplayHex | ui::ImGuiColorEditFlags_NoPicker | ui::ImGuiColorEditFlags_NoSmallPreview)) {
					s_dragged = true;
					Send({ { "cmd", "wearColour" }, { "key", ini }, { "value", text() } });
				}
				if (s_dragged && !ui::IsAnyItemActive()) {  // let go of, in the field or in the picker it opens
					set(ini, text());
					s_dragged = false;
				}
			}
			if (through) {
				ui::TextColored(kDim, "%s", "Where nothing may show through, a tear is painted: over the chest and hips, in first person, and in armour without a body under it.");
			}

			ui::SeparatorText("Quality");
			ui::Text("%s", "Size of worn textures:");
			const int size = Int(values, "wearTextureSize");
			for (const int side : { 512, 1024, 2048 }) {
				ui::SameLine();
				if (ui::RadioButton(std::to_string(side).c_str(), size == side) && size != side) {
					set("iWearTextureSize", std::to_string(side));
				}
			}
			ui::Spacing();
			TestPanel();
		} catch (...) {
			Log("the Wear page failed to draw");
		}
	}

	void __stdcall RenderSettings()
	{
		try {
			if (!Poll()) {
				return;
			}
			const auto& values = At(s_state, "settings");
			if (!values.is_object()) {
				ui::TextWrapped("This Open Mesh Replacer does not report its settings.");
				return;
			}
			ui::TextWrapped("These apply to every armour. A change is written to Data/SKSE/Plugins/OpenMeshReplacer.ini at once. "
							"Values marked (restart) apply after a game restart.");
			for (const auto& group : Groups()) {
				ui::SeparatorText(group.title);
				ui::TextColored(kDim, "%s", group.text);
				for (const auto& setting : group.settings) {
					if (At(values, setting.state).is_null()) {
						continue;  // an older OMR does not have it
					}
					ui::PushID(setting.ini);
					const std::string label   = std::string(setting.label) + (setting.restart ? "  (restart)" : "");
					const auto        pending = s_pending.find(setting.ini);
					if (setting.type == 'b') {
						bool on = pending != s_pending.end() ? pending->second != 0.0f : Bool(values, setting.state);
						if (ui::Checkbox(label.c_str(), &on)) {
							s_pending[setting.ini] = on ? 1.0f : 0.0f;
							Send({ { "cmd", "setting" }, { "key", setting.ini }, { "value", on ? "1" : "0" } });
						}
					} else if (setting.type == 'c') {
						std::vector<std::string> names;
						for (std::size_t from = 0, to = 0; to != std::string::npos; from = to + 1) {
							to = label.find('\n', from);
							names.push_back(label.substr(from, to == std::string::npos ? to : to - from));
						}
						const int now = pending != s_pending.end() ? static_cast<int>(pending->second) : Int(values, setting.state);
						ui::SetNextItemWidth(ui::GetFontSize() * 18.0f);
						if (now >= 0 && now + 1 < static_cast<int>(names.size()) && ui::BeginCombo(names[0].c_str(), names[static_cast<std::size_t>(now) + 1].c_str())) {
							for (int i = 0; i + 1 < static_cast<int>(names.size()); ++i) {
								if (ui::Selectable(names[static_cast<std::size_t>(i) + 1].c_str()) && i != now) {
									s_pending[setting.ini] = static_cast<float>(i);
									Send({ { "cmd", "setting" }, { "key", setting.ini }, { "value", std::to_string(i) } });
								}
							}
							ui::EndCombo();
						}
					} else if (setting.type == 'k') {
						int code = pending != s_pending.end() ? static_cast<int>(pending->second) : Int(values, setting.state);
						ui::SetNextItemWidth(ui::GetFontSize() * 8.0f);
						if (ui::InputInt(label.c_str(), &code, 1, 10)) {
							s_pending[setting.ini] = static_cast<float>(code < 0 ? 0 : code > 255 ? 255 : code);
						}
						if (ui::IsItemDeactivatedAfterEdit() && s_pending.contains(setting.ini)) {
							Send({ { "cmd", "setting" }, { "key", setting.ini }, { "value", std::to_string(static_cast<int>(s_pending[setting.ini])) } });
						}
					} else {
						float number = pending != s_pending.end() ? pending->second : static_cast<float>(Num(values, setting.state));
						ui::SetNextItemWidth(ui::GetFontSize() * 12.0f);
						if (ui::SliderFloat(label.c_str(), &number, setting.lo, setting.hi, "%.2f")) {
							s_pending[setting.ini] = number;
						}
						if (ui::IsItemDeactivatedAfterEdit() && s_pending.contains(setting.ini)) {
							char text[32];
							std::snprintf(text, sizeof(text), "%.2f", s_pending[setting.ini]);
							Send({ { "cmd", "setting" }, { "key", setting.ini }, { "value", text } });
						}
					}
					ui::PopID();
				}
			}
		} catch (...) {
			Log("the Settings page failed to draw");
		}
	}

#include "editor.inl"
#include "pages.inl"

	void __stdcall RenderAbout()
	{
		try {
			ui::Text("%s %d.%d.%d", kName, OMR_MENU_VERSION_MAJOR, OMR_MENU_VERSION_MINOR, OMR_MENU_VERSION_PATCH);
			if (!s_api) {
				s_api = OMR_API::Request();
			}
			if (s_api) {
				ui::Text("Open Mesh Replacer %u.%u.%u, API %u", (s_api->pluginVersion >> 16) & 0xFF, (s_api->pluginVersion >> 8) & 0xFF,
					s_api->pluginVersion & 0xFF, s_api->apiVersion);
			} else {
				ui::TextColored(kOff, "Open Mesh Replacer was not found, or it is older than 0.5.2.");
			}
			ui::Separator();
			ui::TextWrapped("Open Mesh Replacer's menu inside SKSE Menu Framework. It sends the same commands as OMR's own (PrismaUI) "
							"menu and shows the same state, so what is changed here shows there and the other way round.");
			ui::TextWrapped("Only in OMR's own menu: the tail's drag pad (here: sliders), drag and drop, the search box, and the "
							"two-panel layout. Rule files for NPCs are written by hand in both.");
		} catch (...) {
			Log("the About page failed to draw");
		}
	}

	// ── registering with SKSE Menu Framework ─────────────────────────────────────────────────────────────────────
	std::atomic<bool> s_registered{ false };

	void Register(const char* a_when)
	{
		if (s_registered) {
			return;
		}
		if (!GetMenuFrameworkModule() || !GetMenuFrameworkFunction<void*>("AddSectionItem")) {
			Log("%s: SKSE Menu Framework is not loaded (yet).", a_when);
			return;
		}
		s_registered = true;
		SKSEMenuFramework::SetSection(kSection);
		SKSEMenuFramework::AddSectionItem("Worn armour", RenderWorn);
		SKSEMenuFramework::AddSectionItem("All definitions", RenderLibrary);
		SKSEMenuFramework::AddSectionItem("Workbench", RenderWorkbench);
		SKSEMenuFramework::AddSectionItem("Underlayers", RenderUnderlayers);
		SKSEMenuFramework::AddSectionItem("Actors", RenderActors);
		SKSEMenuFramework::AddSectionItem("Baskets", RenderBaskets);
		SKSEMenuFramework::AddSectionItem("Body", RenderBody);
		SKSEMenuFramework::AddSectionItem("Wear", RenderWear);
		SKSEMenuFramework::AddSectionItem("Settings", RenderSettings);
		SKSEMenuFramework::AddSectionItem("About", RenderAbout);
		Log("%s: nine pages added to the Mod Control Panel, under \"%s\".", a_when, kSection);
		if (!OMR_API::Request()) {
			Log("Open Mesh Replacer's API was not found: OpenMeshReplacer.dll is missing or older than 0.5.2. The pages will say so.");
		}
	}

	constexpr std::uint32_t kInterfaceMessaging = 5;
	constexpr std::uint32_t kMessagePostLoad    = 0;
	constexpr std::uint32_t kMessageDataLoaded  = 8;
	constexpr std::uint32_t kPluginVersion      = (OMR_MENU_VERSION_MAJOR << 24) | (OMR_MENU_VERSION_MINOR << 16) | (OMR_MENU_VERSION_PATCH << 4);

	void OnMessage(SKSEMessage* a_message)
	{
		if (!a_message) {
			return;
		}
		// every plugin is loaded at kPostLoad; once more when the game's data is there, in case the framework was late
		if (a_message->type == kMessagePostLoad) {
			Register("SKSE post-load");
		} else if (a_message->type == kMessageDataLoaded) {
			Register("data loaded");
		}
	}
}

extern "C"
{
	// Skyrim 1.6 and later: SKSE reads this before it loads the plugin
	__declspec(dllexport) extern const SKSEPluginVersionData SKSEPlugin_Version = {
		1, kPluginVersion, "OMR Menu SMF", "Aboda7m", "", 1, 2, { 0 }, 0
	};

	// Skyrim 1.5.97: SKSE asks instead
	__declspec(dllexport) bool SKSEPlugin_Query(const SKSEInterface*, SKSEPluginInfo* a_info)
	{
		if (a_info) {
			a_info->infoVersion = 1;
			a_info->name        = "OMR Menu SMF";
			a_info->version     = kPluginVersion;
		}
		return true;
	}

	__declspec(dllexport) bool SKSEPlugin_Load(const SKSEInterface* a_skse)
	{
		OpenLog();
		Log("%s %d.%d.%d", kName, OMR_MENU_VERSION_MAJOR, OMR_MENU_VERSION_MINOR, OMR_MENU_VERSION_PATCH);
		if (!a_skse || a_skse->isEditor) {
			return false;
		}
		if (!SKSEMenuFramework::IsInstalled()) {
			Log("Data/SKSE/Plugins/SKSEMenuFramework.dll is not installed: nothing to add pages to. Install SKSE Menu Framework.");
			return true;  // loaded, idle: no error box for a missing optional mod
		}
		auto* messaging = a_skse->QueryInterface ? static_cast<SKSEMessagingInterface*>(a_skse->QueryInterface(kInterfaceMessaging)) : nullptr;
		if (!messaging || !messaging->RegisterListener || !messaging->RegisterListener(a_skse->GetPluginHandle(), "SKSE", OnMessage)) {
			Log("SKSE's messaging interface is not available: trying to add the pages now.");
			Register("plugin load");
			return true;
		}
		return true;
	}
}
