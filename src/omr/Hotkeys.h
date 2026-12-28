#pragma once

#include <cstdint>
#include <functional>

// OMR's hotkeys: a keyboard key by its DirectX scan code -> an action, once per press (not again while the key is held).
//
// Bindings are made while the game loads its data and stay for the session; a key changed in the INI counts from the next
// start. Whether a press counts (a text field has the keyboard) is up to the action.
namespace OMR::Hotkeys
{
	// kDataLoaded, once: starts listening to the keyboard. Keys may be bound before and after.
	void Install();

	// kDataLoaded only, always on that same thread. a_scanCode 0 = no key: nothing is bound. One key can have several actions.
	// The action runs inside the game's input dispatch: it may set an atomic or queue a task, and must not bind keys or throw.
	void Bind(std::uint32_t a_scanCode, std::function<void()> a_action);
}
