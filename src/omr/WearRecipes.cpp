#include "omr/WearRecipes.h"
#include "omr/Compat.h"
#include "omr/wear/Recipe.h"

#include <chrono>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>

namespace OMR::WearRecipes
{
	namespace
	{
		constexpr RE::FormID kArmourTable = 0xADB78;  // CraftingSmithingArmorTable
		constexpr RE::FormID kIronCuirass = 0x12E49;  // its recipe's conditions are borrowed: not enchanted, or the Arcane Blacksmith perk

		std::unordered_map<RE::FormID, bool> s_tempers;  // by the armour a recipe improves; true: by a recipe of ours
		bool                                 s_read = false;

		bool AtTheTable(const RE::BGSConstructibleObject* a_recipe) { return a_recipe && a_recipe->createdItem && a_recipe->benchKeyword && a_recipe->benchKeyword->GetFormID() == kArmourTable; }

		void ReadAll()
		{
			if (std::exchange(s_read, true)) {
				return;
			}
			if (auto* data = RE::TESDataHandler::GetSingleton()) {
				for (const auto* recipe : data->GetFormArray<RE::BGSConstructibleObject>()) {
					if (AtTheTable(recipe)) {
						s_tempers.try_emplace(recipe->createdItem->GetFormID(), false);
					}
				}
			}
		}
	}

	bool Tempers(const RE::TESObjectARMO* a_armor, bool* a_added)
	{
		ReadAll();
		if (!a_armor || !a_armor->GetPlayable()) {
			return false;
		}
		const auto it = s_tempers.find((a_armor->templateArmor ? a_armor->templateArmor : a_armor)->GetFormID());
		if (a_added) {
			*a_added = it != s_tempers.end() && it->second;
		}
		return it != s_tempers.end();
	}

	void Add(int a_what)
	{
		const auto start = std::chrono::steady_clock::now();
		ReadAll();
		auto* data    = RE::TESDataHandler::GetSingleton();
		auto* table   = RE::TESForm::LookupByID<RE::BGSKeyword>(kArmourTable);
		auto* factory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::BGSConstructibleObject>();
		if (a_what <= 0 || !data || !table || !factory) {
			return;
		}
		auto&                      recipes = data->GetFormArray<RE::BGSConstructibleObject>();
		const RE::TESConditionItem* checks = nullptr;
		for (const auto* recipe : recipes) {
			if (AtTheTable(recipe) && recipe->createdItem->GetFormID() == kIronCuirass) {
				checks = recipe->conditions.head;
			}
		}
		std::map<std::string, int> counts;  // by plugin, for the log
		int                        added = 0;
		for (auto* armor : data->GetFormArray<RE::TESObjectARMO>()) {
			if (!armor || armor->templateArmor || s_tempers.contains(armor->GetFormID())) {
				continue;  // (an enchanted copy goes by its template)
			}
			const auto* file = armor->GetFile(0);
			Recipe::Item item;
			item.name     = armor->GetName() ? armor->GetName() : "";
			item.plugin   = file ? std::string(file->GetFilename()) : std::string();
			item.playable = armor->GetPlayable();
			item.slots    = Compat::SlotMask(armor);
			item.weight   = armor->IsHeavyArmor() ? Recipe::kHeavy : armor->IsLightArmor() ? Recipe::kLight : Recipe::kClothing;
			for (const auto* keyword : armor->GetKeywords()) {
				if (keyword && keyword->formEditorID.c_str()) {
					item.keywords += std::string(keyword->formEditorID.c_str()) + " ";
				}
			}
			if (!Recipe::Wants(item, a_what >= 2)) {
				continue;
			}
			const auto material = Recipe::MaterialOf(item);
			auto*      ingot    = RE::TESForm::LookupByID<RE::TESObjectMISC>(material.form);
			ingot               = ingot ? ingot : RE::TESForm::LookupByID<RE::TESObjectMISC>(Recipe::kSteelIngot);
			auto* recipe        = ingot ? factory->Create() : nullptr;
			if (!recipe) {
				continue;
			}
			recipe->requiredItems.AddObjectToContainer(ingot, 1, nullptr);
			recipe->conditions.head     = const_cast<RE::TESConditionItem*>(checks);  // shared with the game's own recipe: neither is ever destroyed
			recipe->createdItem         = armor;
			recipe->benchKeyword        = table;
			recipe->data.numConstructed = 1;
			recipes.push_back(recipe);
			s_tempers.emplace(armor->GetFormID(), true);
			++counts[item.plugin], ++added;
		}
		std::string text;
		for (const auto& [plugin, count] : counts) {
			text += (text.empty() ? "" : ", ") + plugin + " " + std::to_string(count);
		}
		logger::info("[Wear] tempering recipes added for {} item(s) that had none, in {:.1f} ms, so that they wear out and can be repaired{}{}", added,
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(), text.empty() ? "" : ": ", text);
	}
}
