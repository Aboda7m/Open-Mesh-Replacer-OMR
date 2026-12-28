#pragma once

#include <bitset>
#include <cstdint>

// Which key events the rest of the game may see while a text field of OMR's menu has the keyboard: none of those typed into
// it. Otherwise a key that is another mod's hotkey (Backspace, a letter) acts there while it edits the text here.
//
// A key belongs to the text field from its press to its release, also when the field loses the keyboard in between (Enter).
// A key that was already down before is not touched, so whoever saw its press also sees its release. Escape always passes.
//
// No game types in here, so it can be tested outside the game.
namespace OMR
{
	class TypingGuard
	{
	public:
		static constexpr std::uint32_t kKeys   = 256;   // DirectInput scan codes
		static constexpr std::uint32_t kEscape = 0x01;

		// One keyboard event, in order. a_down: the first event of a press; a_pressed: the key is down.
		// True: nobody else may see it.
		[[nodiscard]] bool Hide(std::uint32_t a_key, bool a_down, bool a_pressed, bool a_typing)
		{
			if (a_key >= kKeys) {
				return false;
			}
			if (a_down) {
				_ours[a_key] = a_typing && a_key != kEscape;
			}
			const bool hide = _ours[a_key];
			if (!a_pressed) {
				_ours[a_key] = false;
			}
			return hide;
		}

	private:
		std::bitset<kKeys> _ours;  // pressed while typing and not released yet
	};
}
