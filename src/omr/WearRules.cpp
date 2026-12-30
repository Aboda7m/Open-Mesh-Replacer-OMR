#include "omr/WearRules.h"
#include "omr/Conditions.h"
#include "omr/Definitions.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace OMR::WearRules
{
	namespace
	{
		constexpr auto kFolder = "Data/SKSE/Plugins/OpenMeshReplacer/Wear";

		struct Rule
		{
			std::vector<const RE::TESForm*> armors;  // empty: any
			std::vector<std::string>        shapes;  // lower case, * and ?; empty: any
			Wear::Guide                     guide;
		};
		std::vector<Rule> s_rules;
		int               s_version = 0;

		std::string Lower(std::string a_text)
		{
			std::ranges::transform(a_text, a_text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return a_text;
		}

		void Read(const nlohmann::json& a_entry, const std::string& a_where, Rule& a_out)
		{
			const auto warn = [&](const char* a_key, const char* a_wanted) { logger::warn("[Wear] {}: \"{}\" should be {}; left out.", a_where, a_key, a_wanted); };
			if (const auto it = a_entry.find("shapes"); it != a_entry.end()) {
				for (const auto& shape : it->is_array() ? *it : nlohmann::json::array({ *it })) {
					if (shape.is_string()) {
						a_out.shapes.push_back(Lower(shape.get<std::string>()));
					}
				}
			}
			if (const auto it = a_entry.find("material"); it != a_entry.end()) {
				static constexpr std::string_view kNames[] = { "metal", "leather", "cloth", "fur" };
				const auto at = std::ranges::find(kNames, it->is_string() ? Lower(it->get<std::string>()) : std::string());
				if (at != std::end(kNames)) {
					a_out.guide.material = static_cast<int>(at - std::begin(kNames));
				} else {
					warn("material", "\"metal\", \"leather\", \"cloth\" or \"fur\"");
				}
			}
			const auto colour = [&](const char* a_key, const char* a_other, float (&a_to)[3]) {
				auto it = a_entry.find(a_key);
				it      = it == a_entry.end() ? a_entry.find(a_other) : it;
				if (it == a_entry.end()) {
					return false;
				}
				const bool good = it->is_string() && Wear::Colour(it->get<std::string>(), a_to);
				if (!good) {
					warn(a_key, "a colour like \"#6B5A48\"");
				}
				return good;
			};
			if (colour("colour", "color", a_out.guide.toward)) {
				a_out.guide.much = 0.6f;
				if (const auto it = a_entry.find("strength"); it != a_entry.end()) {
					if (it->is_number()) {
						a_out.guide.much = std::clamp(it->get<float>(), 0.0f, 1.0f);
					} else {
						warn("strength", "a number from 0 to 1");
					}
				}
			}
			a_out.guide.ownThread = colour("tearColour", "tearColor", a_out.guide.thread);
			if (const auto it = a_entry.find("tears"); it != a_entry.end()) {
				if (it->is_boolean()) {
					a_out.guide.tears = it->get<bool>() ? 1 : 0;
				} else {
					warn("tears", "true or false");
				}
			}
		}
	}

	void Load()
	{
		s_rules.clear();
		++s_version;
		std::error_code ec;
		if (!std::filesystem::is_directory(kFolder, ec)) {
			return;
		}
		std::vector<std::filesystem::path> files;
		for (const auto& entry : std::filesystem::directory_iterator(kFolder, ec)) {
			if (entry.is_regular_file(ec) && Lower(entry.path().extension().string()) == ".json") {
				files.push_back(entry.path());
			}
		}
		std::ranges::sort(files);
		for (const auto& path : files) {
			const auto name = path.filename().string();
			try {
				std::ifstream in(path);
				const auto    root = nlohmann::json::parse(in, nullptr, true, true);
				const auto    list = root.is_object() ? root.find("wear") : root.end();
				if (list == root.end() || !list->is_array()) {
					logger::warn("[Wear] Wear/{}: no \"wear\" list; not read.", name);
					continue;
				}
				std::vector<const RE::TESForm*> armors;
				const auto                      refs = root.find("armors");
				if (refs != root.end() && refs->is_array()) {
					for (const auto& ref : *refs) {
						if (const auto* form = Conditions::ResolveForm(ref, RE::FormType::Armor)) {
							armors.push_back(form);
						} else {
							logger::warn("[Wear] Wear/{}: armour {} not found.", name, ref.dump());
						}
					}
				}
				if (refs != root.end() && armors.empty()) {
					continue;  // its plugin is not there: not for every armour instead
				}
				std::size_t count = 0;
				for (const auto& entry : *list) {
					if (entry.is_object()) {
						Rule rule;
						rule.armors = armors;
						Read(entry, "Wear/" + name + " entry " + std::to_string(++count), rule);
						s_rules.push_back(std::move(rule));
					}
				}
				logger::info("[Wear] Wear/{}: {} entries for {}", name, count, armors.empty() ? std::string("every armour") : std::to_string(armors.size()) + " armour(s)");
			} catch (const std::exception& e) {
				logger::warn("[Wear] Wear/{}: {}", name, e.what());
			}
		}
	}

	int Version() { return s_version; }

	Wear::Guide Of(const RE::TESObjectARMO* a_armor, std::string_view a_shape)
	{
		for (const auto& rule : s_rules) {
			if (!rule.armors.empty() && (!a_armor || std::ranges::none_of(rule.armors, [&](const RE::TESForm* a_form) { return a_form == a_armor || a_form == a_armor->templateArmor; }))) {
				continue;
			}
			if (rule.shapes.empty() || Definitions::ShapeMatches(rule.shapes, a_shape)) {
				return rule.guide;
			}
		}
		return {};
	}
}
