#include "omr/PrismaKeys.h"

#ifdef _WIN32
#	include <Windows.h>
#endif

#include <cstdio>

namespace PrismaKeys
{
	namespace
	{
		bool IsEditKey(std::uint32_t c)
		{
			using namespace DIK;
			return c == kBackspace || c == kDelete || c == kLeft || c == kRight || c == kUp || c == kDown || c == kHome || c == kEnd;
		}

		const char* KeyName(std::uint32_t c)
		{
			using namespace DIK;
			switch (c) {
			case kBackspace: return "Backspace";
			case kDelete: return "Delete";
			case kLeft: return "ArrowLeft";
			case kRight: return "ArrowRight";
			case kUp: return "ArrowUp";
			case kDown: return "ArrowDown";
			case kHome: return "Home";
			case kEnd: return "End";
			case kEnter:
			case kNumEnter: return "Enter";
			case kTab: return "Tab";
			default: return nullptr;
			}
		}

		// Ctrl shortcuts by key position (QWERTY positions, as Windows maps them for Arabic and most layouts)
		char ShortcutLetter(std::uint32_t c)
		{
			switch (c) {
			case 0x1E: return 'a';
			case 0x2E: return 'c';
			case 0x2F: return 'v';
			case 0x2D: return 'x';
			case 0x2C: return 'z';
			case 0x15: return 'y';
			default: return 0;
			}
		}

		std::string StripControls(const std::string& s)
		{
			std::string out;
			for (const char ch : s) {
				const auto u = static_cast<unsigned char>(ch);
				if (u >= 0x20 && u != 0x7F) out.push_back(ch);
			}
			return out;
		}
	}

	std::string JsonString(const std::string& a_utf8)
	{
		std::string o = "\"";
		for (std::size_t i = 0; i < a_utf8.size(); ++i) {
			const auto c = static_cast<unsigned char>(a_utf8[i]);
			if (c == '"') o += "\\\"";
			else if (c == '\\') o += "\\\\";
			else if (c == '\n') o += "\\n";
			else if (c == '\r') o += "\\r";
			else if (c == '\t') o += "\\t";
			else if (c < 0x20 || c == 0x7F) {
				char b[8];
				std::snprintf(b, sizeof(b), "\\u%04x", c);
				o += b;
			} else if (c == 0xE2 && i + 2 < a_utf8.size() && static_cast<unsigned char>(a_utf8[i + 1]) == 0x80 &&
			           (static_cast<unsigned char>(a_utf8[i + 2]) == 0xA8 || static_cast<unsigned char>(a_utf8[i + 2]) == 0xA9)) {
				o += static_cast<unsigned char>(a_utf8[i + 2]) == 0xA8 ? "\\u2028" : "\\u2029";  // end a JS line otherwise
				i += 2;
			} else o.push_back(static_cast<char>(c));
		}
		return o + "\"";
	}

	bool Translator::Modifier(std::uint32_t a_code, bool a_down)
	{
		using namespace DIK;
		switch (a_code) {
		case kLShift: _lShift = a_down; break;
		case kRShift: _rShift = a_down; break;
		case kLCtrl: _lCtrl = a_down; break;
		case kRCtrl: _rCtrl = a_down; break;
		case kLAlt: _mods.alt = a_down; break;
		case kRAlt: _mods.altGr = a_down; break;
		case kLWin:
		case kRWin: return true;
		default: return false;
		}
		_mods.shift = _lShift || _rShift;
		_mods.ctrl  = _lCtrl || _rCtrl;
		return true;
	}

	void Translator::Reset()
	{
		_nextRepeat.clear();
		_lShift = _rShift = _lCtrl = _rCtrl = false;
		_mods.shift = _mods.ctrl = _mods.alt = _mods.altGr = false;  // Caps Lock is a toggle: kept
	}

	std::vector<std::string> Translator::Feed(std::uint32_t a_code, float a_value, float a_heldSecs, bool a_textFocus)
	{
		const bool pressed = a_value > 0.0F;
		if (Modifier(a_code, pressed)) return {};
		if (a_code == DIK::kCapsLock) {
			if (pressed && a_heldSecs == 0.0F) _mods.caps = !_mods.caps;
			return {};
		}
		if (!pressed) {
			_nextRepeat.erase(a_code);
			return {};
		}
		if (a_heldSecs == 0.0F) {
			_nextRepeat[a_code] = kRepeatDelay;
			return Press(a_code, a_textFocus);
		}
		const auto it = _nextRepeat.find(a_code);
		if (it == _nextRepeat.end() || a_heldSecs < it->second) return {};  // held since before Reset, or not time yet
		it->second = a_heldSecs + kRepeatEvery;                             // frames missed meanwhile are not caught up
		using namespace DIK;
		if (a_code == kEscape || a_code == kEnter || a_code == kNumEnter || a_code == kTab) return {};
		if (_mods.ctrl && !_mods.altGr && !IsEditKey(a_code)) return {};  // no repeated paste / select all
		return Press(a_code, a_textFocus);
	}

	std::vector<std::string> Translator::Press(std::uint32_t a_code, bool a_textFocus)
	{
		const auto key = [this](const std::string& a_name) {
			return "{\"k\":\"key\",\"key\":" + JsonString(a_name) + ",\"ctrl\":" + (_mods.ctrl && !_mods.altGr ? "1" : "0") +
			       ",\"shift\":" + (_mods.shift ? "1" : "0") + ",\"alt\":" + (_mods.alt ? "1" : "0") + "}";
		};
		const bool ctrlCmd = _mods.ctrl && !_mods.alt && !_mods.altGr;
		const auto plain   = [&] {  // the key's text without Ctrl (zoom keys)
			Modifiers m = _mods;
			m.ctrl      = false;
			return _chars ? StripControls(_chars(a_code, m)) : std::string();
		};

		if (a_code == DIK::kEscape) return { key("Escape") };
		if (!a_textFocus) {
			if (ctrlCmd) {
				const auto c = plain();
				if (c == "+" || c == "=" || c == "-") return { key(c) };
			}
			return {};
		}
		if (const char* name = KeyName(a_code)) return { key(name) };
		if (ctrlCmd) {
			if (const char letter = ShortcutLetter(a_code)) {
				if (letter == 'v') {
					const auto text = _clipboard ? _clipboard() : std::string();
					if (text.empty()) return {};
					return { "{\"k\":\"paste\",\"t\":" + JsonString(text) + "}" };
				}
				return { key(std::string(1, letter)) };
			}
			const auto c = plain();
			if (c == "+" || c == "=" || c == "-") return { key(c) };
			return {};
		}
		if (_mods.alt && !_mods.altGr) return {};  // Alt+key: menu accelerators, never text
		const auto text = _chars ? StripControls(_chars(a_code, _mods)) : std::string();
		if (text.empty()) return {};
		return { "{\"k\":\"char\",\"t\":" + JsonString(text) + "}" };
	}

#ifdef _WIN32
	namespace
	{
		std::string Utf8(const wchar_t* a_p, int a_n)
		{
			if (!a_p || a_n <= 0) return {};
			const int len = WideCharToMultiByte(CP_UTF8, 0, a_p, a_n, nullptr, 0, nullptr, nullptr);
			if (len <= 0) return {};
			std::string out(static_cast<std::size_t>(len), '\0');
			WideCharToMultiByte(CP_UTF8, 0, a_p, a_n, out.data(), len, nullptr, nullptr);
			return out;
		}
	}

	std::string WindowsChars(std::uint32_t a_scanCode, const Modifiers& a_mods)
	{
		const HWND  fg  = GetForegroundWindow();
		const DWORD tid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
		const HKL   hkl = GetKeyboardLayout(tid);
		const UINT  sc  = (a_scanCode & 0x7F) | ((a_scanCode & 0x80) ? 0xE000 : 0);
		UINT        vk  = 0;
		if (!(a_scanCode & 0x80) && (GetKeyState(VK_NUMLOCK) & 1)) {  // numpad digits: the scan code alone maps to the arrow keys
			switch (a_scanCode) {
			case 0x47: vk = VK_NUMPAD7; break;
			case 0x48: vk = VK_NUMPAD8; break;
			case 0x49: vk = VK_NUMPAD9; break;
			case 0x4B: vk = VK_NUMPAD4; break;
			case 0x4C: vk = VK_NUMPAD5; break;
			case 0x4D: vk = VK_NUMPAD6; break;
			case 0x4F: vk = VK_NUMPAD1; break;
			case 0x50: vk = VK_NUMPAD2; break;
			case 0x51: vk = VK_NUMPAD3; break;
			case 0x52: vk = VK_NUMPAD0; break;
			case 0x53: vk = VK_DECIMAL; break;
			default: break;
			}
		}
		if (!vk) vk = MapVirtualKeyExW(sc, MAPVK_VSC_TO_VK_EX, hkl);
		if (!vk) return {};
		BYTE ks[256]{};
		if (a_mods.shift) ks[VK_SHIFT] = ks[VK_LSHIFT] = 0x80;
		if (a_mods.ctrl) ks[VK_CONTROL] = ks[VK_LCONTROL] = 0x80;
		if (a_mods.alt) ks[VK_MENU] = ks[VK_LMENU] = 0x80;
		if (a_mods.altGr) ks[VK_CONTROL] = ks[VK_LCONTROL] = ks[VK_MENU] = ks[VK_RMENU] = 0x80;  // AltGr = Ctrl+Alt
		if (a_mods.caps) ks[VK_CAPITAL] = 0x01;
		wchar_t   buf[8]{};
		const int n = ToUnicodeEx(vk, sc, ks, buf, 8, 0x4 /* keep the keyboard (dead-key) state */, hkl);
		return n > 0 ? Utf8(buf, n) : std::string();  // -1: dead key, 0: no text
	}

	std::string WindowsClipboardText()
	{
		if (!OpenClipboard(nullptr)) return {};
		std::string out;
		if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
			if (const auto* p = static_cast<const wchar_t*>(GlobalLock(h))) {
				out = Utf8(p, static_cast<int>(wcsnlen(p, 200000)));
				GlobalUnlock(h);
			}
		}
		CloseClipboard();
		return out;
	}

	bool WindowsSetClipboardText(const std::string& a_utf8)
	{
		const int n = MultiByteToWideChar(CP_UTF8, 0, a_utf8.data(), static_cast<int>(a_utf8.size()), nullptr, 0);
		if (n < 0 || !OpenClipboard(nullptr)) return false;
		bool ok = false;
		EmptyClipboard();
		if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (static_cast<SIZE_T>(n) + 1) * sizeof(wchar_t))) {
			if (auto* p = static_cast<wchar_t*>(GlobalLock(g))) {
				if (n > 0) MultiByteToWideChar(CP_UTF8, 0, a_utf8.data(), static_cast<int>(a_utf8.size()), p, n);
				p[n] = L'\0';
				GlobalUnlock(g);
				ok = SetClipboardData(CF_UNICODETEXT, g) != nullptr;
			}
			if (!ok) GlobalFree(g);
		}
		CloseClipboard();
		return ok;
	}

	bool WindowsCapsLock() { return (GetKeyState(VK_CAPITAL) & 1) != 0; }
#endif
}
