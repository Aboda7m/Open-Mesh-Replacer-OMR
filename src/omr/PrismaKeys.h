#pragma once
// Keyboard fallback for the PrismaUI menu. No key is reserved for a window hotkey: Menu.cpp
// itself ignores OMR's menu key while a text field has the keyboard.
//
// Prisma UI types into a page only from the game window's WM_KEYDOWN / WM_CHAR messages (its WndProc subclass). When those
// do not reach it, a focused text field takes the focus and nothing is typed. The game's own keyboard input (DirectInput,
// BSInputDeviceManager: the input our hotkeys use) is independent of that path. This translator turns those key events into
// small JSON items for the page (omrKeys([...]) in index.html); the page applies a kind of input only after it has seen that
// Prisma UI does not deliver it, so nothing is typed twice.
//
// No game code: Menu.cpp feeds it ButtonEvent values; the characters come from the active Windows keyboard layout
// (WindowsChars, _WIN32 only) or from a test double.
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace PrismaKeys
{
	// DirectInput scan codes (Skyrim ButtonEvent::GetIDCode for the keyboard)
	namespace DIK
	{
		inline constexpr std::uint32_t kEscape = 0x01, kBackspace = 0x0E, kTab = 0x0F, kEnter = 0x1C, kLCtrl = 0x1D, kLShift = 0x2A,
		                               kRShift = 0x36, kLAlt = 0x38, kCapsLock = 0x3A, kNumEnter = 0x9C, kRCtrl = 0x9D, kRAlt = 0xB8,
		                               kHome = 0xC7, kUp = 0xC8, kLeft = 0xCB, kRight = 0xCD, kEnd = 0xCF, kDown = 0xD0, kDelete = 0xD3,
		                               kLWin = 0xDB, kRWin = 0xDC, kInsert = 0xD2;
	}

	struct Modifiers
	{
		bool shift = false, ctrl = false, alt = false, altGr = false, caps = false;
	};

	// Text a key produces with these modifiers in the active layout (UTF-8; empty: none, e.g. a dead key or a control key).
	using CharSource = std::function<std::string(std::uint32_t a_scanCode, const Modifiers& a_mods)>;
	// Text on the clipboard (UTF-8), for Ctrl+V.
	using ClipboardSource = std::function<std::string()>;

	class Translator
	{
	public:
		Translator(CharSource a_chars, ClipboardSource a_clipboard) : _chars(std::move(a_chars)), _clipboard(std::move(a_clipboard)) {}

		// One keyboard ButtonEvent (value > 0: pressed; heldSecs 0: first frame). Returns the JSON items for the page.
		// a_textFocus: a text field of the page has the keyboard (characters and editing keys are sent only then; Escape
		// always, so the window can be closed).
		std::vector<std::string> Feed(std::uint32_t a_scanCode, float a_value, float a_heldSecs, bool a_textFocus);

		// The window closed / lost focus: forget held keys and modifiers (no repeat afterwards).
		void Reset();

		// Caps Lock state when the translator starts (Windows: GetKeyState(VK_CAPITAL) & 1).
		void SetCapsLock(bool a_on) { _mods.caps = a_on; }
		[[nodiscard]] const Modifiers& Mods() const noexcept { return _mods; }

		static constexpr float kRepeatDelay = 0.45F;   // seconds before a held key repeats
		static constexpr float kRepeatEvery = 0.035F;  // seconds between repeats

	private:
		std::vector<std::string> Press(std::uint32_t a_code, bool a_textFocus);
		bool                     Modifier(std::uint32_t a_code, bool a_down);

		CharSource                        _chars;
		ClipboardSource                   _clipboard;
		Modifiers                         _mods;
		bool                              _lShift = false, _rShift = false, _lCtrl = false, _rCtrl = false;
		std::map<std::uint32_t, float>    _nextRepeat;  // held key -> heldSecs of its next repeat
	};

	// JSON string literal (UTF-8 kept; quotes, backslashes, control characters and U+2028/U+2029 escaped)
	std::string JsonString(const std::string& a_utf8);

#ifdef _WIN32
	// The active keyboard layout of the game window's thread (ToUnicodeEx, keyboard state built from a_mods, the thread's
	// dead-key state left untouched).
	std::string WindowsChars(std::uint32_t a_scanCode, const Modifiers& a_mods);
	std::string WindowsClipboardText();               // CF_UNICODETEXT, at most 200000 characters
	bool        WindowsSetClipboardText(const std::string& a_utf8);
	bool        WindowsCapsLock();
#endif
}
