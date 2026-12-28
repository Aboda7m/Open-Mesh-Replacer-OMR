#include "omr/Keeper.h"

#include "omr/Compat.h"
#include "omr/Conditions.h"
#include "omr/Keep.h"
#include "omr/Settings.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <mutex>

namespace OMR::Keeper
{
	namespace
	{
		constexpr auto kFolder = "Data/SKSE/Plugins/OpenMeshReplacer/Keep";

		std::mutex              s_lock;
		std::vector<Keep::List> s_lists;
		// per armour and side: why it stays on ("": it does not). Emptied when the files are read again.
		std::map<std::pair<RE::FormID, bool>, std::string> s_items;

		std::string Str(const char* a_text) { return a_text ? std::string(a_text) : std::string(); }

		Keep::Facts FactsOf(RE::TESObjectARMO* a_armor)
		{
			Keep::Facts facts;
			facts.form  = a_armor->GetFormID();
			facts.slots = Compat::SlotMask(a_armor);
			if (const auto* file = a_armor->GetFile(0)) {
				facts.plugin = Claims::Lower(Str(file->fileName));
			}
			a_armor->ForEachKeyword([&](RE::BGSKeyword* a_keyword) {
				if (a_keyword) {
					if (auto id = Claims::Lower(Str(a_keyword->GetFormEditorID())); !id.empty()) {
						facts.keywords.push_back(std::move(id));
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			return facts;
		}
	}

	void Load()
	{
		const std::scoped_lock lock(s_lock);
		s_lists.clear();
		s_items.clear();
		if (!Settings::Get().keepFiles) {
			logger::info("[Keep] bKeepFiles = 0: no keep file is read; undressing takes what the basket or the armour says.");
			return;
		}
		Keep::Lookup lookup;
		lookup.armour = [](const nlohmann::json& a_ref) -> std::uint32_t {
			const auto* form = Conditions::ResolveForm(a_ref, RE::FormType::Armor);
			return form ? form->GetFormID() : 0u;
		};
		lookup.keyword = [](const nlohmann::json& a_ref) -> std::string {
			const auto* form = Conditions::ResolveForm(a_ref, RE::FormType::Keyword);
			return form ? Str(form->GetFormEditorID()) : std::string();
		};
		std::vector<std::filesystem::path> files;
		std::error_code                    ec;
		if (std::filesystem::is_directory(kFolder, ec)) {
			for (const auto& entry : std::filesystem::directory_iterator(kFolder, ec)) {
				std::error_code ignore;
				if (entry.is_regular_file(ignore) && Claims::Lower(entry.path().extension().string()) == ".json") {
					files.push_back(entry.path());
				}
			}
		}
		std::sort(files.begin(), files.end());
		for (const auto& path : files) {
			const auto file = path.filename().string();
			try {
				std::ifstream            in(path);
				const auto               root = nlohmann::json::parse(in, nullptr, true, true);  // comments allowed
				std::vector<std::string> problems, missing;
				auto                     list = Keep::Parse(root, file, lookup, problems, missing);
				for (const auto& problem : problems) {
					logger::warn("[Keep] {}", problem);
				}
				std::string absent;
				for (const auto& entry : missing) {
					absent += (absent.empty() ? "" : ", ") + entry;
				}
				logger::info("[Keep] {} ('{}', for {}): {}{}", file, list.name,
					list.scope == Keep::Scope::kPlayer ? "you" : list.scope == Keep::Scope::kNpcs ? "NPCs" : "everyone", Keep::Describe(list),
					absent.empty() ? std::string() : "; not in this game, skipped: " + absent);
				s_lists.push_back(std::move(list));
			} catch (const std::exception& e) {
				logger::warn("[Keep] {}: not read: {}", file, e.what());
			}
		}
		// a keyword no loaded plugin has can never be on an item: said once, so a typing mistake shows
		if (Settings::Get().keepKeywords) {
			std::string unknown;
			for (const auto& list : s_lists) {
				for (const auto& keyword : list.keywords) {
					if (!RE::TESForm::LookupByEditorID<RE::BGSKeyword>(keyword) && unknown.find("'" + keyword + "'") == std::string::npos) {
						unknown += (unknown.empty() ? "" : ", ") + ("'" + keyword + "'");
					}
				}
			}
			if (!unknown.empty()) {
				logger::info("[Keep] keyword(s) no loaded plugin has (fine when the mod is not installed): {}", unknown);
			}
		} else {
			logger::info("[Keep] bKeepKeywords = 0: the \"keywords\" lists are not asked.");
		}
		logger::info("[Keep] {} file(s) in {}.", s_lists.size(), kFolder);
	}

	std::string Item(RE::TESObjectARMO* a_armor, bool a_player)
	{
		if (!a_armor) {
			return {};
		}
		const std::scoped_lock lock(s_lock);
		if (s_lists.empty()) {
			return {};
		}
		const auto [it, added] = s_items.try_emplace({ a_armor->GetFormID(), a_player });
		if (added) {
			it->second = Keep::Item(s_lists, FactsOf(a_armor), a_player, Settings::Get().keepKeywords);
			if (!it->second.empty()) {
				logger::info("[Keep] '{}' {:08X} stays on when {} undress: {}.", Str(a_armor->GetName()), a_armor->GetFormID(), a_player ? "you" : "NPCs", it->second);
			}
		}
		return it->second;
	}

	std::string Unit(const std::string& a_layer, const std::string& a_component, const std::string& a_part, bool a_player)
	{
		const std::scoped_lock lock(s_lock);
		return s_lists.empty() ? std::string() : Keep::Unit(s_lists, a_layer, a_component, a_part, a_player);
	}

	bool HasUnits(bool a_player)
	{
		const std::scoped_lock lock(s_lock);
		return Keep::HasUnits(s_lists, a_player);
	}

	std::vector<std::string> Parts(bool a_player)
	{
		const std::scoped_lock lock(s_lock);
		return Keep::Parts(s_lists, a_player);
	}
}
