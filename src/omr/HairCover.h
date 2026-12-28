#pragma once

#include <cstdint>

// What SkinRestore::SetHair gives back when it lets go of the hair (fix after 0.4.3).
//
// While every hair-covering component of a worn OMR headgear is hidden, SetHair(kShow) switches on the hair partitions
// the engine had switched off for that headgear, and un-culls hair nodes. When OMR lets go it used to switch all of them
// off again, also after the headgear had been unequipped: nothing covered the hair any more, nothing switched it back
// on, and the top of the hair (partition 131) stayed missing. The rule is the one RestorePartitions already uses for the
// head: put a partition back to "off" only while a worn piece still covers its slot.
//
// No game types in here, so it can be tested outside the game.
namespace OMR::HairCover
{
	// biped slots 31 (hair) and 41 (long hair) as bits (bit 0 = slot 30)
	inline constexpr std::uint32_t kHairSlots = (1u << 1) | (1u << 11);

	// partition / body-part number -> biped slot bit (30..61 -> bit 0..31); 130 / 230 etc. map like 30; anything else 0
	[[nodiscard]] constexpr std::uint32_t SlotBit(std::uint32_t a_partition) noexcept
	{
		const std::uint32_t base = a_partition % 100;
		return (base >= 30 && base <= 61) ? (1u << (base - 30)) : 0u;
	}

	// A hair partition OMR switched on: switched off again when OMR lets go?
	// a_wornSlots: the slots of every piece worn now (third person), OMR's own headgear included while it is worn.
	[[nodiscard]] constexpr bool SwitchOffOnRelease(std::uint32_t a_partition, std::uint32_t a_wornSlots) noexcept
	{
		return (SlotBit(a_partition) & a_wornSlots) != 0;
	}

	// A hair node OMR un-culled: culled again when OMR lets go? Only while something worn still holds a hair slot.
	[[nodiscard]] constexpr bool CullAgainOnRelease(std::uint32_t a_wornSlots) noexcept
	{
		return (a_wornSlots & kHairSlots) != 0;
	}

	// When the hair goes and comes back while a hood changes (after 0.5.0's menu work). Until then the hair was hidden from
	// the moment a hood was wanted until it was wholly gone: bald for as long as the hood waited for its portal and faded
	// in, and again while it faded out. The hair is always loaded, so it can stay until the hood is there.
	struct Cover  // what one worn hair-covering component is doing
	{
		bool  target = false;  // it is shown, or on its way to be
		float fade   = 0.0f;   // 0 hidden .. 1 fully there
	};

	class Timing
	{
	public:
		void Add(const Cover& a_cover) noexcept
		{
			const bool solid = a_cover.fade >= 1.0f;
			_worn            = true;
			_solid           = _solid || solid;
			_target          = _target || a_cover.target;
			_arriving        = _arriving || (a_cover.target && !solid);
			_leaving         = _leaving || (!a_cover.target && !solid && a_cover.fade > 0.0f);
		}

		[[nodiscard]] bool Worn() const noexcept { return _worn; }

		// Hide the hair now? a_hidden: it is hidden already.
		[[nodiscard]] bool Hide(bool a_hidden) const noexcept
		{
			if (!_solid) {
				return false;  // nothing covers the head yet, or any more
			}
			if (a_hidden) {
				return _target || !_leaving;  // stays hidden under what stays; back as soon as the last ones start to go
			}
			return _target && !_arriving;  // goes when everything that is coming is there
		}

	private:
		bool _worn     = false;
		bool _solid    = false;
		bool _target   = false;
		bool _arriving = false;
		bool _leaving  = false;
	};
}
