#include "omr/WearDrive.h"
#include "omr/WearLook.h"
#include "omr/WearRecipes.h"
#include "omr/Settings.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#include <Windows.h>

namespace OMR::WearDrive
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using Wear::Source;

		constexpr RE::FormID kPlayer    = 0x14;
		constexpr auto       kReadEvery = std::chrono::seconds(1);
		constexpr const char* kStages[] = { "clean", "used", "worn", "damaged", "ruined" };

		// main thread
		Wear::Book                                        s_book;
		std::vector<std::uint32_t>                        s_worn;    // form ids
		std::map<std::uint32_t, float>                    s_health;  // as read, for the test panel
		std::map<std::uint32_t, std::pair<int, Source>>   s_told;    // for the log
		Clock::time_point                                 s_nextRead{};
		bool                                              s_found = false;  // the durability mod's DLL is loaded
		bool                                              s_ask   = false;

		// any thread
		struct Request
		{
			bool          clear   = false;
			std::uint32_t item    = 0;
			float         damage  = 0.0f;
			int           pattern = -1;
		};
		std::mutex                     s_lock;
		std::vector<Request>           s_requests;
		std::map<std::uint32_t, float> s_shown;  // a copy for Get

		const char* SourceName(Source a_source)
		{
			switch (a_source) {
			case Source::kDurability:
				return "durability";
			case Source::kMod:
				return "mod";
			case Source::kTest:
				return "test";
			default:
				return "none";
			}
		}

		std::string NameOf(std::uint32_t a_item)
		{
			const auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(a_item);
			const char* name  = armor ? armor->GetName() : nullptr;
			return name && *name ? name : std::format("{:08X}", a_item);
		}

		// The tempering value of the instances that are worn (another one of the same kind in the pack has its own). Nothing noted: whole.
		void ReadConditions(RE::Actor* a_player)
		{
			s_health.clear();
			std::map<std::uint32_t, float> damages;
			for (const auto item : s_worn) {
				damages[item] = 0.0f;
			}
			auto* changes = a_player->GetInventoryChanges();
			if (changes && changes->entryList) {
				for (const auto* entry : *changes->entryList) {
					if (!entry || !entry->object || !entry->extraLists || !damages.contains(entry->object->GetFormID())) {
						continue;
					}
					for (const auto* list : *entry->extraLists) {
						if (!list || (!list->HasType(RE::ExtraDataType::kWorn) && !list->HasType(RE::ExtraDataType::kWornLeft))) {
							continue;
						}
						if (const auto* health = list->GetByType<RE::ExtraHealth>()) {
							const auto item = entry->object->GetFormID();
							s_health[item]  = health->health;
							damages[item]   = Wear::DamageOfHealth(health->health);
						}
					}
				}
			}
			s_book.Condition(std::move(damages));
		}

		// Mod events: a script needs neither OMR.pex nor OMR to be installed for them.
		struct EventSink final : RE::BSTEventSink<SKSE::ModCallbackEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const SKSE::ModCallbackEvent* a_event, RE::BSTEventSource<SKSE::ModCallbackEvent>*) override
			{
				const char* name = a_event ? a_event->eventName.c_str() : nullptr;
				if (!name || _strnicmp(name, "OMR_", 4) != 0) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const bool amount = _stricmp(name, "OMR_SetWear") == 0, stage = _stricmp(name, "OMR_SetWearStage") == 0, clear = _stricmp(name, "OMR_ClearWear") == 0;
				if (!amount && !stage && !clear) {
					return RE::BSEventNotifyControl::kContinue;
				}
				// sender: the armour; none or the player: everything worn; any other actor is not shown yet
				RE::FormID actor = kPlayer, item = 0;
				if (a_event->sender && a_event->sender->Is(RE::FormType::Armor)) {
					item = a_event->sender->GetFormID();
				} else if (a_event->sender) {
					actor = a_event->sender->GetFormID();
				}
				if (clear) {
					Clear(actor, item);
					return RE::BSEventNotifyControl::kContinue;
				}
				int                    pattern = -1;
				const std::string_view text    = a_event->strArg.c_str() ? a_event->strArg.c_str() : "";
				std::from_chars(text.data(), text.data() + text.size(), pattern);
				Send(actor, item, stage ? Wear::DamageOfStage(std::isfinite(a_event->numArg) ? static_cast<int>(std::clamp(a_event->numArg, 0.0f, 4.0f)) : 0) : a_event->numArg, pattern);
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		EventSink s_eventSink;

		namespace Papyrus
		{
			RE::FormID Id(const RE::TESForm* a_form) { return a_form ? a_form->GetFormID() : 0; }

			bool SetArmorWear(RE::StaticFunctionTag*, RE::Actor* a_who, RE::TESObjectARMO* a_armor, float a_wear, std::int32_t a_pattern) { return Send(Id(a_who), Id(a_armor), a_wear, a_pattern); }
			bool SetArmorWearStage(RE::StaticFunctionTag*, RE::Actor* a_who, RE::TESObjectARMO* a_armor, std::int32_t a_stage, std::int32_t a_pattern)
			{
				return Send(Id(a_who), Id(a_armor), Wear::DamageOfStage(a_stage), a_pattern);
			}
			bool         ClearArmorWear(RE::StaticFunctionTag*, RE::Actor* a_who, RE::TESObjectARMO* a_armor) { return Clear(Id(a_who), Id(a_armor)); }
			float        GetArmorWear(RE::StaticFunctionTag*, RE::Actor* a_who, RE::TESObjectARMO* a_armor) { return Get(Id(a_who), Id(a_armor)); }
			std::int32_t GetArmorWearStage(RE::StaticFunctionTag*, RE::Actor* a_who, RE::TESObjectARMO* a_armor)
			{
				const float damage = Get(Id(a_who), Id(a_armor));
				return damage < 0.0f ? -1 : Wear::StageOf(damage);
			}

			bool Register(RE::BSScript::IVirtualMachine* a_vm)
			{
				a_vm->RegisterFunction("SetArmorWear", "OMR", SetArmorWear);
				a_vm->RegisterFunction("SetArmorWearStage", "OMR", SetArmorWearStage);
				a_vm->RegisterFunction("ClearArmorWear", "OMR", ClearArmorWear);
				a_vm->RegisterFunction("GetArmorWear", "OMR", GetArmorWear);
				a_vm->RegisterFunction("GetArmorWearStage", "OMR", GetArmorWearStage);
				logger::info("[Wear] Papyrus: 5 native functions registered on script OMR.");
				return true;
			}
		}
	}

	void Install()
	{
		s_found = GetModuleHandleW(L"EquipmentDurabilitySystem-NG.dll") != nullptr;
		logger::info("[Wear] Equipment Durability System NG: {}{}", s_found ? "found" : "not installed", s_found && !Settings::Get().wearDurability ? ", but not asked (bWearDurability = 0)" : "");
		if (s_found && Settings::Get().wearRecipes > 0) {
			WearRecipes::Add(Settings::Get().wearRecipes);
		}
		if (Settings::Get().wear) {
			WearLook::Prepare();
		}
		if (auto* source = SKSE::GetModCallbackEventSource()) {
			source->AddEventSink(&s_eventSink);
		}
	}

	void Quiet(int a_priority) { SetThreadPriority(GetCurrentThread(), a_priority); }

	void RegisterPapyrus()
	{
		if (const auto* papyrus = SKSE::GetPapyrusInterface(); !papyrus || !papyrus->Register(Papyrus::Register)) {
			logger::warn("[Wear] the Papyrus functions could not be registered.");
		}
	}

	void Forget()
	{
		s_book.Clear();
		s_health.clear();
		s_told.clear();
		s_nextRead = {};
		const std::scoped_lock lock(s_lock);
		s_requests.clear();
		s_shown.clear();
	}

	void Loaded() { s_ask = true; }

	bool Tick(RE::Actor* a_player, float a_delta, const std::vector<RE::TESObjectARMO*>& a_worn)
	{
		if (s_ask) {
			s_ask = false;
			if (auto* source = SKSE::GetModCallbackEventSource()) {
				SKSE::ModCallbackEvent event;
				event.eventName = "OMR_WearAsk";
				event.numArg    = 0.0f;
				event.sender    = a_player;
				source->SendEvent(&event);
			}
		}
		std::vector<std::uint32_t> worn;
		for (const auto* armor : a_worn) {
			if (armor && std::ranges::find(worn, armor->GetFormID()) == worn.end()) {
				worn.push_back(armor->GetFormID());
			}
		}
		const auto now = Clock::now();
		if (worn != s_worn) {
			s_worn     = std::move(worn);
			s_nextRead = {};
			if (s_found) {
				static std::set<RE::FormID> s_said;
				for (const auto* armor : a_worn) {
					if (armor && s_said.insert(armor->GetFormID()).second && !WearRecipes::Tempers(armor)) {
						logger::info("[Wear] '{}' never wears out by Equipment Durability System NG: no recipe at the armour workbench improves it.", NameOf(armor->GetFormID()));
					}
				}
			}
		}
		std::vector<Request> requests;
		{
			const std::scoped_lock lock(s_lock);
			requests.swap(s_requests);
		}
		for (const auto& request : requests) {
			if (request.clear) {
				s_book.Unsend(request.item);
			} else {
				s_book.Send(request.item, request.damage, request.pattern);
			}
		}
		const auto& settings = Settings::Get();
		s_book.useMods       = settings.wearMods;
		s_book.useDurability = settings.wearDurability && s_found;
		if (s_book.useDurability && now >= s_nextRead) {
			s_nextRead = now + kReadEvery;
			ReadConditions(a_player);
		}
		s_book.Step(a_delta, s_worn);

		bool                           any = false;
		std::map<std::uint32_t, float> shown;
		for (const auto item : s_worn) {
			const auto is    = s_book.Of(item);
			const int  stage = Wear::StageOf(is.damage);
			shown[item]      = is.damage;
			any |= Wear::LookOf(is.damage) > 0.0f;
			auto&      told = s_told.try_emplace(item, 0, Source::kNone).first->second;
			const auto next = std::pair(stage, stage > 0 ? is.source : Source::kNone);
			if (told != next) {
				told = next;
				logger::info("[Wear] '{}' is {} ({:.2f} of 1), says: {}", NameOf(item), kStages[stage], is.damage, SourceName(is.source));
			}
		}
		const std::scoped_lock lock(s_lock);
		s_shown = std::move(shown);
		return any;
	}

	Wear::Shown Of(const RE::TESObjectARMO* a_armor) { return a_armor ? s_book.Of(a_armor->GetFormID()) : Wear::Shown{}; }

	bool Send(RE::FormID a_actor, RE::FormID a_armor, float a_damage, int a_pattern)
	{
		if (a_actor != kPlayer || !std::isfinite(a_damage)) {
			return false;
		}
		const std::scoped_lock lock(s_lock);
		// only the newest value for an item counts: a mod may send as often as it likes
		std::erase_if(s_requests, [&](const Request& a_request) { return !a_request.clear && a_request.item == a_armor; });
		s_requests.push_back({ false, a_armor, a_damage, a_pattern < 0 ? -1 : a_pattern });
		return true;
	}

	bool Clear(RE::FormID a_actor, RE::FormID a_armor)
	{
		if (a_actor != kPlayer) {
			return false;
		}
		const std::scoped_lock lock(s_lock);
		std::erase_if(s_requests, [&](const Request& a_request) { return a_armor == 0 || a_request.item == a_armor; });
		s_requests.push_back({ true, a_armor });
		return true;
	}

	float Get(RE::FormID a_actor, RE::FormID a_armor)
	{
		const std::scoped_lock lock(s_lock);
		const auto             it = a_actor == kPlayer ? s_shown.find(a_armor) : s_shown.end();
		return it == s_shown.end() ? -1.0f : it->second;
	}

	// { "cmd": "wearTest", "op": "set" | "stage" | "end" | "grow" | "stop" | "pattern" | "forget", "item": form id (0: all), "value": number }
	bool MenuCommand(const nlohmann::json& a_command)
	{
		if (a_command.value("cmd", std::string()) == "wearColour") {  // the menu's colour is being dragged: shown, not written ("setting" writes it)
			const auto it = a_command.find("value");
			if (auto* colour = Settings::Get().ColourOf(a_command.value("key", std::string())); colour && it != a_command.end() && it->is_string()) {
				colour->Set(it->get<std::string>());
			}
			return true;
		}
		if (a_command.value("cmd", std::string()) != "wearTest") {
			return false;
		}
		const auto number = [&](const char* a_key) {
			const auto it = a_command.find(a_key);
			return it != a_command.end() && it->is_number() ? it->get<double>() : 0.0;
		};
		const auto  op    = a_command.value("op", std::string());
		const auto  item  = static_cast<std::uint32_t>(std::clamp(number("item"), 0.0, 4294967295.0));
		const float value = static_cast<float>(number("value"));
		if (op == "set") {
			s_book.Test(item, value, s_worn);
		} else if (op == "stage") {
			s_book.Test(item, Wear::DamageOfStage(static_cast<int>(std::clamp(value, 0.0f, 4.0f))), s_worn);
		} else if (op == "end") {
			s_book.EndTest(item);
		} else if (op == "grow") {
			s_book.Grow(item, value);
		} else if (op == "stop") {
			s_book.StopGrowing();
		} else if (op == "pattern") {
			s_book.NewPattern(item, s_worn);
		} else if (op == "forget") {
			Clear(kPlayer, 0);  // what other mods have sent
		}
		return true;
	}

	nlohmann::json MenuState()
	{
		auto        state     = nlohmann::json::object();
		const auto& settings  = Settings::Get();
		state["durability"]   = { { "found", s_found }, { "on", settings.wearDurability } };
		state["mods"]         = settings.wearMods;
		state["holes"]        = settings.wearHoles;
		state["keepCovered"]  = settings.wearKeepCovered;
		state["growing"]      = s_book.Growing();
		state["growingItem"]  = s_book.GrowingItem();
		auto& items           = state["items"] = nlohmann::json::array();
		for (const auto item : s_worn) {
			const auto is = s_book.Of(item);
			auto       j  = nlohmann::json::object();
			j["item"]     = item;
			j["name"]     = NameOf(item);
			j["wear"]     = std::round(is.damage * 1000.0f) / 1000.0f;
			j["stage"]    = Wear::StageOf(is.damage);
			j["pattern"]  = is.pattern;
			j["source"]   = SourceName(is.source);
			if (const auto health = s_health.find(item); health != s_health.end() && s_found) {
				j["health"] = std::round(health->second * 10000.0f) / 10000.0f;
			}
			if (s_found && settings.wearDurability && !WearRecipes::Tempers(RE::TESForm::LookupByID<RE::TESObjectARMO>(item))) {
				j["noRecipe"] = true;
			}
			items.push_back(std::move(j));
		}
		return state;
	}
}
