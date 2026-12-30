#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <vector>

// 0.5.7: how worn each item is, and who says so. No game types in here, so it can be tested outside the game.
//
// One scale for everybody, the DAMAGE: 0 = as new, 1 = ruined. The four stages start at 0.25, 0.5, 0.75 and 0.95 of it. What is drawn (the filter's "wear")
// follows from it in LookOf.
//
// Who is asked, first to last: the menu's test panel; a value another mod has sent (for this item, then for everything worn); the durability mod's condition.
namespace OMR::Wear
{
	enum class Source
	{
		kNone,
		kDurability,  // read from the item itself (Equipment Durability System NG)
		kMod,         // sent through OMR_API.h, the script OMR or a mod event
		kTest         // the menu's test panel
	};

	inline constexpr float kStageFrom[] = { 0.0f, 0.25f, 0.50f, 0.75f, 0.95f };
	inline constexpr float kStageLook[] = { 0.0f, 0.36f, 0.60f, 0.80f, 1.0f };  // the filter's value at the start of each stage
	inline constexpr float kSteps       = 32.0f;                                // the look changes in this many steps: each one is painted once

	inline float Clean(float a_damage) { return std::isfinite(a_damage) ? std::clamp(a_damage, 0.0f, 1.0f) : 0.0f; }

	inline int StageOf(float a_damage)
	{
		int stage = 0;
		for (int i = 1; i <= 4; ++i) {
			stage = a_damage + 1e-4f >= kStageFrom[i] ? i : stage;
		}
		return stage;
	}
	inline float DamageOfStage(int a_stage) { return a_stage >= 4 ? 1.0f : kStageFrom[std::clamp(a_stage, 0, 4)]; }

	// What the filter is told, in steps. Below 3 percent nothing is painted.
	inline float LookOf(float a_damage)
	{
		const float damage = Clean(a_damage);
		if (damage < 0.03f) {
			return 0.0f;
		}
		float look = 1.0f;
		for (int i = 1; i <= 4; ++i) {
			if (damage < kStageFrom[i]) {
				const float part = (damage - kStageFrom[i - 1]) / (kStageFrom[i] - kStageFrom[i - 1]);
				look             = kStageLook[i - 1] + part * (kStageLook[i] - kStageLook[i - 1]);
				break;
			}
		}
		return (std::max)(1.0f, std::round(look * kSteps)) / kSteps;
	}

	// The game's tempering value as Equipment Durability System NG uses it: 1.0 whole (more: tempered), 0.9 worn out, 0.1 broken. 0 is "nothing noted".
	inline float DamageOfHealth(float a_health)
	{
		return !std::isfinite(a_health) || a_health == 0.0f ? 0.0f : Clean((1.0f - a_health) / 0.1f);
	}

	struct Shown
	{
		float  damage  = 0.0f;
		int    pattern = 0;
		Source source  = Source::kNone;
	};

	// One actor's items, by the form id of the armour. Item 0 stands for everything worn. Not thread safe.
	class Book
	{
	public:
		using Item = std::uint32_t;
		struct Sent
		{
			float damage  = 0.0f;
			int   pattern = -1;  // -1: OMR picks one
		};

		bool useDurability = true, useMods = true;

		void Send(Item a_item, float a_damage, int a_pattern) { _mods[a_item] = { Clean(a_damage), a_pattern }; }
		void Unsend(Item a_item)  // 0: all of them
		{
			if (a_item == 0) {
				_mods.clear();
			} else {
				_mods.erase(a_item);
			}
		}
		void Condition(std::map<Item, float> a_damages) { _condition = std::move(a_damages); }

		void Test(Item a_item, float a_damage, const std::vector<Item>& a_worn)
		{
			for (const auto item : Each(a_item, a_worn)) {
				_tests[item] = Clean(a_damage);
			}
		}
		void EndTest(Item a_item)
		{
			if (a_item == 0) {
				_tests.clear();
				_seconds = 0.0f;
			} else {
				_tests.erase(a_item);
				_growing = _growing == a_item ? 0 : _growing;
				_seconds = _growing == 0 && !_growAll ? 0.0f : _seconds;
			}
		}
		// Damage over time: from what is shown now to ruined; a_seconds: how long from new to ruined.
		void Grow(Item a_item, float a_seconds)
		{
			_growing = a_item, _growAll = a_item == 0;
			_seconds = std::isfinite(a_seconds) ? std::clamp(a_seconds, 10.0f, 3600.0f) : 60.0f;
		}
		void StopGrowing() { _seconds = 0.0f; }
		[[nodiscard]] float Growing() const { return _seconds; }
		[[nodiscard]] Item  GrowingItem() const { return _growAll ? 0 : _growing; }

		void NewPattern(Item a_item, const std::vector<Item>& a_worn)
		{
			for (const auto item : Each(a_item, a_worn)) {
				++_renewals[item];
			}
		}

		// Each tick of the running game.
		void Step(float a_delta, const std::vector<Item>& a_worn)
		{
			if (_seconds > 0.0f && a_delta > 0.0f) {
				bool more = false, any = false;
				for (const auto item : a_worn) {
					if (_growAll || item == _growing) {
						const float now = Clean(Of(item).damage + a_delta / _seconds);
						_tests[item]    = now;
						any = true, more |= now < 1.0f;
					}
				}
				if (any && !more) {
					_seconds = 0.0f;
				}
			}
			for (const auto item : a_worn) {  // repaired: the next time it wears out another way
				const bool worn = LookOf(Of(item).damage) > 0.0f;
				bool&      was  = _was[item];
				if (was && !worn) {
					++_renewals[item];
				}
				was = worn;
			}
		}

		[[nodiscard]] Shown Of(Item a_item) const
		{
			Shown out;
			out.pattern = PatternOf(a_item);
			if (const auto test = _tests.find(a_item); test != _tests.end()) {
				out.damage = test->second, out.source = Source::kTest;
				return out;
			}
			if (useMods) {
				auto sent = _mods.find(a_item);
				if (sent == _mods.end()) {
					sent = _mods.find(0);
				}
				if (sent != _mods.end()) {
					out.damage = sent->second.damage, out.source = Source::kMod;
					out.pattern = sent->second.pattern >= 0 ? sent->second.pattern % 100 : out.pattern;
					return out;
				}
			}
			if (const auto own = _condition.find(a_item); useDurability && own != _condition.end()) {
				out.damage = own->second, out.source = Source::kDurability;
			}
			return out;
		}

		void Clear()
		{
			_mods.clear(), _tests.clear(), _condition.clear(), _was.clear(), _renewals.clear();
			_seconds = 0.0f;
		}

	private:
		static std::vector<Item> Each(Item a_item, const std::vector<Item>& a_worn) { return a_item ? std::vector<Item>{ a_item } : a_worn; }
		[[nodiscard]] int PatternOf(Item a_item) const
		{
			const auto    it   = _renewals.find(a_item);
			std::uint32_t hash = a_item * 2654435761u + (it != _renewals.end() ? it->second : 0u) * 40503u;
			hash ^= hash >> 15;
			return static_cast<int>(hash % 100u);
		}

		std::map<Item, Sent>          _mods;
		std::map<Item, float>         _tests, _condition;
		std::map<Item, bool>          _was;
		std::map<Item, std::uint32_t> _renewals;
		Item                          _growing = 0;
		bool                          _growAll = false;
		float                         _seconds = 0.0f;  // > 0: growing
	};
}
