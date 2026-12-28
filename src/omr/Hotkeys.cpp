#include "omr/Hotkeys.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <utility>

namespace OMR::Hotkeys
{
	namespace
	{
		struct Binding
		{
			std::uint32_t         scanCode = 0;
			std::function<void()> action;
		};

		// Append only. An entry is complete before s_count includes it and is never changed afterwards, so input can be read
		// while another key is still being bound, without a lock.
		std::array<Binding, 16>  s_bindings;  // OMR binds 13 at most
		std::atomic<std::size_t> s_count{ 0 };

		void Pressed(std::uint32_t a_scanCode)
		{
			const auto count = s_count.load(std::memory_order_acquire);
			for (std::size_t i = 0; i < count; ++i) {
				if (s_bindings[i].scanCode == a_scanCode) {
					s_bindings[i].action();
				}
			}
		}

		// The events belong to the game and are gone after the call: only the scan code is taken from them.
		class Listener final : public RE::BSTEventSink<RE::InputEvent*>
		{
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_first, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				for (const auto* event = a_first ? *a_first : nullptr; event; event = event->next) {
					if (event->GetDevice() == RE::INPUT_DEVICE::kKeyboard) {
						// IsDown: only the first event of a press, those of a held key have a duration
						if (const auto* button = event->AsButtonEvent(); button && button->IsDown()) {
							Pressed(button->GetIDCode());
						}
					}
				}
				return RE::BSEventNotifyControl::kContinue;  // never keeps a key from the game or other mods
			}
		};
	}

	void Install()
	{
		if (auto* input = RE::BSInputDeviceManager::GetSingleton()) {
			static Listener listener;
			input->AddEventSink(&listener);  // the game keeps the pointer; the same listener is never added twice
			logger::info("[Hotkeys] listening to the keyboard");
		} else {
			logger::error("[Hotkeys] no input device manager: OMR's hotkeys do not work in this session");
		}
	}

	void Bind(std::uint32_t a_scanCode, std::function<void()> a_action)
	{
		if (!a_scanCode || !a_action) {
			return;
		}
		const auto index = s_count.load(std::memory_order_relaxed);
		if (index >= s_bindings.size()) {
			logger::error("[Hotkeys] no room for key 0x{:X}", a_scanCode);
			return;
		}
		s_bindings[index] = { a_scanCode, std::move(a_action) };
		s_count.store(index + 1, std::memory_order_release);
		logger::info("[Hotkeys] key 0x{:X} bound", a_scanCode);
	}
}
