#include "omr/Bodies.h"
#include "omr/Conditions.h"

#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <unordered_map>

namespace OMR::Bodies
{
	namespace
	{
		constexpr auto kFolder = "Data/SKSE/Plugins/OpenMeshReplacer/User";
		constexpr auto kFile   = "Data/SKSE/Plugins/OpenMeshReplacer/User/Bodies.json";

		std::mutex                                         s_lock;     // the menu's commands and the game's update
		BodyChoice::Map                                    s_entries;  // everything in the file, also of plugins not loaded now
		std::unordered_map<RE::FormID, BodyChoice::Choice> s_choices;  // by the armour's form id in this session
		bool                                               s_broken = false;  // the file is there and could not be read

		RE::FormID Resolve(const BodyChoice::Entry& a_entry)
		{
			const auto* form = Conditions::ResolveForm(nlohmann::json{ { "pluginName", a_entry.plugin }, { "formID", std::format("{:X}", a_entry.formID) } }, RE::FormType::Armor);
			return form ? form->GetFormID() : 0;
		}

		bool Save()
		{
			std::error_code ec;
			std::filesystem::create_directories(kFolder, ec);
			if (s_broken) {  // never written over unseen
				std::filesystem::copy_file(kFile, std::string(kFile) + ".unreadable", std::filesystem::copy_options::skip_existing, ec);
				s_broken = false;
			}
			std::ofstream out(kFile, std::ios::trunc);
			if (out) {
				out << BodyChoice::Dump(s_entries).dump(2) << "\n";
			}
			if (!out) {
				logger::error("[Bodies] {} could not be written.", kFile);
				return false;
			}
			return true;
		}
	}

	void Load()
	{
		const std::scoped_lock lock(s_lock);
		s_entries.clear();
		s_choices.clear();
		s_broken = false;
		std::error_code ec;
		if (!std::filesystem::exists(kFile, ec)) {
			return;
		}
		std::vector<std::string> problems;
		try {
			std::ifstream in(kFile);
			s_entries = BodyChoice::Parse(nlohmann::json::parse(in, nullptr, true, true), problems);
		} catch (const std::exception& e) {
			s_broken = true;
			problems.push_back(e.what());
		}
		for (const auto& problem : problems) {
			logger::warn("[Bodies] User/Bodies.json: {}", problem);
		}
		for (const auto& [key, entry] : s_entries) {
			if (const auto id = Resolve(entry)) {
				s_choices[id] = entry.choice;
			}
		}
		logger::info("[Bodies] {} armour(s) with a choice for their built-in body, {} of them loaded.", s_entries.size(), s_choices.size());
	}

	BodyChoice::Choice For(const RE::TESObjectARMO* a_armor)
	{
		const std::scoped_lock lock(s_lock);
		const auto             it = a_armor ? s_choices.find(a_armor->GetFormID()) : s_choices.end();
		return it != s_choices.end() ? it->second : BodyChoice::Choice{};
	}

	nlohmann::json Apply(const nlohmann::json& a_command)
	{
		const std::scoped_lock lock(s_lock);
		BodyChoice::Entry      asked;
		asked.plugin = a_command.value("plugin", std::string());
		asked.formID = static_cast<std::uint32_t>(std::strtoul(a_command.value("formID", std::string()).c_str(), nullptr, 16));
		asked.name   = a_command.value("name", std::string());
		auto reply   = nlohmann::json{ { "type", "builtIn" }, { "name", asked.name }, { "ok", false } };
		const auto id = asked.plugin.empty() ? 0u : Resolve(asked);
		if (!id) {
			reply["note"] = "this item has no plugin of its own: a choice for it cannot be kept";
			return reply;
		}
		const auto key   = BodyChoice::Key(asked.plugin, asked.formID);
		auto&      entry = s_entries.try_emplace(key, asked).first->second;
		entry.name       = asked.name;
		if (a_command.value("cmd", std::string()) == "builtInShape") {
			const auto shape = a_command.value("shape", std::string());
			if (a_command.value("hide", true)) {
				entry.choice.hide.insert(shape);
			} else {
				entry.choice.hide.erase(shape);
			}
		} else {
			entry.choice.mode = BodyChoice::ModeOf(a_command.value("value", std::string()));
		}
		reply["value"] = BodyChoice::ModeName(entry.choice.mode);
		logger::info("[Bodies] '{}' ({} {:X}): body {}, {} mesh(es) hidden one by one (the menu).", asked.name, asked.plugin, asked.formID, BodyChoice::ModeName(entry.choice.mode),
			entry.choice.hide.size());
		if (entry.choice.Any()) {
			s_choices[id] = entry.choice;
		} else {
			s_choices.erase(id);
			s_entries.erase(key);
		}
		reply["ok"] = Save();
		return reply;
	}
}
