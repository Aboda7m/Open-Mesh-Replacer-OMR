#pragma once

#include <functional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

struct OMR_API_V1;  // OMR_API.h: the API for other plugins

// Optional in-game manager (PrismaUI). Without PrismaUI.dll nothing here does anything: the JSON files work as usual.
// With it: iMenuKey (default Num5) opens Data/PrismaUI/views/OpenMeshReplacer/index.html, which lists the worn OMR
// armor's layers, components and rules and sends edits back (saved to the definition's User/ file). Its second page
// (0.3.8) builds a new definition file from the worn armor.
//
// The menu runs on SKSE tasks, not on the player's update, so it keeps working while the game is paused (a message
// box, any other pausing menu): hotkey, Esc / Close, clicks and the live view.
namespace OMR::Menu
{
	struct Callbacks
	{
		std::function<nlohmann::json()>                         state;  // main thread: what the page shows
		// main thread: edits from the page (not "close"). Returns an array of replies for the page (each is passed to the
		// page's omrReply), or null / an empty array.
		std::function<nlohmann::json(const std::vector<nlohmann::json>&)> apply;
	};

	void Install(Callbacks a_callbacks);  // kDataLoaded

	// After 0.5.1: the table of functions another plugin gets through the export OMR_RequestAPI (OMR_API.h): the same
	// state and commands as the page, for a menu in another UI framework. nullptr: no API of that version.
	[[nodiscard]] const ::OMR_API_V1* Api(std::uint32_t a_version);

	[[nodiscard]] bool IsAvailable();
	[[nodiscard]] bool IsOpen();
	// A text field of the open page has the keyboard: OMR's hotkeys must not act on what is typed. Any thread.
	[[nodiscard]] bool TextFocused();
}
