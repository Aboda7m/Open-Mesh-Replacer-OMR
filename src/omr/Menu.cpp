#include "omr/Menu.h"
#include "omr/Compat.h"

#include "omr/Hotkeys.h"
#include "omr/PrismaKeys.h"
#include "omr/Settings.h"
#include "omr/TypingGuard.h"
#include "omr/WearDrive.h"

#include "OMR_API.h"
#include "PrismaUI_API.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

namespace OMR::Menu
{
	namespace
	{
		// PrismaUI's current ABI: uint64 view handles, plain function-pointer callbacks.
		// 0.3.9: the new menu, and the 0.3.8 one kept as "classic" until the new one has been verified in game. Which one
		// is loaded is chosen at game start ("classic" in User/_menu.json, set from either page).
		constexpr auto             kViewNew     = "OpenMeshReplacer/index.html";
		constexpr auto             kViewClassic = "OpenMeshReplacer/classic.html";
		const char*                s_viewPath   = kViewNew;
		constexpr std::string_view kFocusMenu = "PrismaUI_FocusMenu";  // PrismaUI opens it on Focus, closes it on Unfocus

		PRISMA_UI_API::IVPrismaUI1* s_api = nullptr;
		PrismaView                  s_view = 0;
		Callbacks                   s_callbacks;
		std::atomic<bool>           s_ready{ false };
		std::atomic<bool>           s_open{ false };      // main thread writes
		std::atomic<bool>           s_pushQueued{ false };

		// A text field of the page has the keyboard (the page reports it, cmd "textFocus"): OMR's own hotkeys are ignored
		// meanwhile (Menu::TextFocused), and the game's text-entry mode is on, as for the console. Ends on blur and on close.
		std::atomic<bool>           s_textFocus{ false };
		bool                        s_textEntry = false;       // ControlMap::AllowTextInput(true) is in effect (UI thread)
		std::atomic<std::uint32_t>  s_gameKeys{ 0 };           // key presses the game saw since the field took the keyboard

		constexpr auto              kUiFile = "Data/SKSE/Plugins/OpenMeshReplacer/User/_menu.json";  // window geometry / zoom
		nlohmann::json              s_ui    = nlohmann::json::object();

		void LoadUi()
		{
			std::ifstream in(kUiFile);
			if (in) {
				s_ui = nlohmann::json::parse(in, nullptr, false);
				if (!s_ui.is_object()) {
					s_ui = nlohmann::json::object();
				}
			}
		}

		void SaveUi(const nlohmann::json& a_ui)
		{
			const auto classic = s_ui.contains("classic") ? s_ui["classic"] : nlohmann::json();
			s_ui = a_ui.is_object() ? a_ui : nlohmann::json::object();
			if (!s_ui.contains("classic") && !classic.is_null()) {
				s_ui["classic"] = classic;  // the pages save their own keys only: which menu to load stays
			}
			std::error_code ec;
			std::filesystem::create_directories(std::filesystem::path(kUiFile).parent_path(), ec);
			if (std::ofstream out(kUiFile, std::ios::trunc); out) {
				out << s_ui.dump(2);
			}
		}

		std::mutex                  s_lock;
		std::vector<nlohmann::json> s_commands;

		// ── after 0.5.1: the API for other plugins (OMR_API.h) ────────────────────────────────────────────────────
		// A second DLL can show the menu in another UI framework. It gets what the page gets (the state, as JSON text)
		// and sends what the page sends (commands, as JSON text), from any thread: the state is a copy kept here, a
		// command goes into s_commands. While such a frontend says it is on screen (KeepAlive), a new copy is made as
		// often as the page gets one. Works without PrismaUI.
		std::atomic<bool>          s_installed{ false };       // Install has run: the callbacks are there
		std::atomic<long long>     s_externalUntil{ 0 };       // a frontend is on screen until then (NowMs)
		std::atomic<bool>          s_externalQueued{ false };
		std::atomic<std::uint64_t> s_externalSerial{ 0 };
		std::mutex                 s_externalLock;
		std::string                s_externalState;            // the newest state
		std::deque<std::string>    s_externalReplies;          // answers to commands, oldest first
		constexpr long long        kExternalMs      = 2000;
		constexpr std::size_t      kExternalReplies = 64;
		constexpr const char*      kExternalMark    = "_omrExternal";  // on a command that came through the API

		long long NowMs()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		bool ExternalActive()
		{
			return s_installed && NowMs() < s_externalUntil.load();
		}

		void AddTask(std::function<void()> a_fn)
		{
			if (const auto* tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask(std::move(a_fn));
			}
		}

		// Every PrismaUI call goes through the UI thread, and only while the view is valid.
		void OnUi(std::function<void()> a_fn)
		{
			if (const auto* tasks = SKSE::GetTaskInterface()) {
				tasks->AddUITask([f = std::move(a_fn)] {
					if (s_api && s_api->IsValid(s_view)) {
						f();
					}
				});
			}
		}

		// Balanced: the game counts these calls. Switched off on blur, on close and when PrismaUI's focus menu goes.
		void SetTextEntry(bool a_on)
		{
			if (s_textEntry == a_on) {
				return;
			}
			if (auto* controls = RE::ControlMap::GetSingleton()) {
				controls->AllowTextInput(a_on);
				s_textEntry = a_on;
			}
		}

		// UI thread, also when the view is no longer valid (OnUi would skip it and leave the text-entry mode on)
		void TextEntryLater(bool a_on)
		{
			if (const auto* tasks = SKSE::GetTaskInterface()) {
				tasks->AddUITask([a_on] { SetTextEntry(a_on && s_open && s_textFocus); });
			}
		}

		// ── keyboard fallback (after 0.4.4) ───────────────────────────
		// PrismaUI types into a page only from the game window's WM_KEYDOWN / WM_CHAR messages. The 0.4.4 diagnostics
		// showed a setup where none of them arrive ("the game saw 33 key press(es); the page got 0 key down(s)"). The game's
		// own keyboard input (DirectInput, the input the hotkeys use) does arrive, so while the menu is open it is
		// translated (omr/PrismaKeys.h: active Windows layout, modifiers, repeat, paste) and sent to the page as
		// omrKeys([...]). The page applies a kind of input only after it has seen that PrismaUI does not deliver that kind,
		// so nothing is typed twice where PrismaUI works. While a text field has the keyboard, the rest of the game and other mods
		// do not see the keys (omr/TypingGuard.h).
		std::mutex s_keysLock;

		PrismaKeys::Translator& Keys()  // under s_keysLock
		{
			static auto* translator = new PrismaKeys::Translator(PrismaKeys::WindowsChars, PrismaKeys::WindowsClipboardText);
			return *translator;
		}

		void ResetKeys(bool a_open)
		{
			std::scoped_lock lock(s_keysLock);
			Keys().Reset();
			if (a_open) {
				Keys().SetCapsLock(PrismaKeys::WindowsCapsLock());
			}
		}

		TypingGuard s_guard;  // in the game's input dispatch only

		// What is typed into a text field is for that field alone: the event is made one of no key, neither pressed nor
		// released, for every listener behind this one (KeysFirst). The game fills these fields again for its next event.
		void HideFromOthers(RE::ButtonEvent* a_event)
		{
			a_event->idCode                        = 0xFF;  // no key has this scan code
			a_event->userEvent                     = RE::BSFixedString();
			a_event->GetRuntimeData().value        = 0.0f;
			a_event->GetRuntimeData().heldDownSecs = 0.0f;
		}

		struct KeySink final : RE::BSTEventSink<RE::InputEvent*>
		{
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_events, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				if (!a_events) {
					return RE::BSEventNotifyControl::kContinue;
				}
				try {
					std::string batch;
					{
						std::scoped_lock lock(s_keysLock);
						const bool       open = s_open;
						const bool       text = open && s_textFocus;
						for (auto* e = *a_events; e; e = e->next) {
							if (e->eventType != RE::INPUT_EVENT_TYPE::kButton) {
								continue;
							}
							auto* button = e->AsButtonEvent();  // same calls as Hotkeys.cpp (both libraries)
							if (!button || button->GetDevice() != RE::INPUT_DEVICE::kKeyboard) {
								continue;
							}
							if (open) {
								if (text && button->IsDown()) {
									++s_gameKeys;  // the diagnostics' count: key presses the game saw while a field had the keyboard
								}
								for (const auto& item : Keys().Feed(button->GetIDCode(), button->Value(), button->HeldDuration(), text)) {
									batch += batch.empty() ? "[" : ",";
									batch += item;
								}
							}
							// also with the menu closed: a key pressed in the field stays hidden until it is released
							if (s_guard.Hide(button->GetIDCode(), button->IsDown(), button->IsPressed(), text)) {
								HideFromOthers(button);
							}
						}
					}
					if (!batch.empty()) {
						OnUi([script = "omrKeys(" + batch + "])"] { s_api->Invoke(s_view, script.c_str()); });
					}
				} catch (...) {  // the input thread of the game must not see an exception of ours
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		KeySink s_keySink;

		// Listeners are asked in order. At the front, the sink sees a key before the game and other mods do and can hide it
		// from them. Not called from PrismaUI's callbacks: the input dispatch holds the source's lock.
		void KeysFirst()
		{
			if (auto* input = RE::BSInputDeviceManager::GetSingleton()) {
				input->RemoveEventSink(&s_keySink);
				input->PrependEventSink(&s_keySink);
			}
		}

		// ── input shield ─────────────────────────────────────────────────────────────────
		// While the menu is open the game's menus underneath (message boxes, inventory...) get no mouse, so a click on the
		// page can never also press their buttons, and they cannot keep the cursor. Restored on close.
		namespace Shield
		{
			struct Saved
			{
				RE::GPtr<RE::IMenu> menu;
				std::uint32_t       count;
			};
			std::vector<Saved> s_saved;
			bool               s_on = false;

			bool IsPrismaMenu(const RE::GPtr<RE::IMenu>& a_menu)
			{
				const auto* ui = RE::UI::GetSingleton();
				if (!ui) {
					return false;
				}
				for (const auto& kv : ui->menuMap) {
					if (kv.second.menu.get() == a_menu.get()) {
						const char* raw = kv.first.c_str();
						return std::string_view(raw ? raw : "").find("Prisma") != std::string_view::npos;
					}
				}
				return false;
			}

			void Hold(const RE::GPtr<RE::IMenu>& a_menu)
			{
				if (!a_menu || !a_menu->uiMovie || IsPrismaMenu(a_menu)) {
					return;
				}
				for (const auto& s : s_saved) {
					if (s.menu == a_menu) {
						return;
					}
				}
				s_saved.push_back({ a_menu, a_menu->uiMovie->GetMouseCursorCount() });
				a_menu->uiMovie->SetMouseCursorCount(0);
			}

			void Engage()
			{
				s_on = true;
				if (const auto* ui = RE::UI::GetSingleton()) {
					for (const auto& m : ui->menuStack) {
						Hold(m);
					}
				}
			}

			void Release()
			{
				s_on = false;
				for (auto& s : s_saved) {
					if (s.menu && s.menu->uiMovie) {
						s.menu->uiMovie->SetMouseCursorCount(s.count);
					}
				}
				s_saved.clear();
			}
		}

		// ── main thread ─────────────────────────────────────────────────────────────────────────────────────────
		std::string StateScript()
		{
			nlohmann::json state = s_callbacks.state ? s_callbacks.state() : nlohmann::json::object();
			state["ui"]          = s_ui;
			// error_handler::replace: a name with broken UTF-8 must not throw here
			return "omrUpdate(" + state.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + ")";
		}

		void Open()
		{
			if (!s_api || !s_ready || s_open) {
				return;
			}
			s_open = true;
			ResetKeys(true);
			KeysFirst();  // again at each opening: another mod may have put its listener in front since
			const auto start  = std::chrono::steady_clock::now();
			const auto script = StateScript();
			logger::info("[Menu] opened: state built in {} ms ({} KB)",
				std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count(), script.size() / 1024);
			OnUi([script] {
				s_api->Show(s_view);
				s_api->Invoke(s_view, script.c_str());
				s_api->Invoke(s_view, "omrShow()");
				s_api->Focus(s_view, false, false);  // no pause
				Shield::Engage();
			});
			logger::info("[Menu] opened");
		}

		void Close(const char* a_why)
		{
			if (!s_open) {
				return;
			}
			s_open      = false;
			s_textFocus = false;  // the keyboard report ends with the window
			ResetKeys(false);
			TextEntryLater(false);
			OnUi([] {
				s_api->Invoke(s_view, "omrHide()");
				s_api->Unfocus(s_view);
				s_api->Hide(s_view);
				Shield::Release();
			});
			logger::info("[Menu] closed ({})", a_why);
		}

		void Push()
		{
			s_pushQueued = false;
			if (s_open) {
				const auto script = StateScript();
				OnUi([script] { s_api->Invoke(s_view, script.c_str()); });
			}
		}

		// an SKSE task, as Push: a new copy of the state for the frontends of other plugins
		void PushExternal()
		{
			s_externalQueued = false;
			if (!ExternalActive() || !s_callbacks.state) {
				return;
			}
			std::string text;
			try {
				text = s_callbacks.state().dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
			} catch (const std::exception& e) {
				logger::error("[Menu] the state for another plugin's menu could not be built: {}", e.what());
				return;
			}
			const std::scoped_lock lock(s_externalLock);
			s_externalState = std::move(text);
			++s_externalSerial;
		}

		void ProcessCommands()
		{
			std::vector<nlohmann::json> commands;
			{
				std::scoped_lock lock(s_lock);
				commands.swap(s_commands);
			}
			// [0] from OMR's own page, [1] from another plugin's menu (the API): each gets the answers to its own commands
			std::vector<nlohmann::json> edits[2];
			bool                        close = false;
			for (auto& c : commands) {
				const auto cmd      = c.value("cmd", std::string());
				const bool external = c.is_object() && c.erase(kExternalMark) > 0;
				if (external) {
					edits[1].push_back(std::move(c));
				} else if (cmd == "close") {
					close = true;
				} else if (cmd == "ui") {  // geometry / zoom of the window: kept by OMR, not a definition edit
					SaveUi(c.value("ui", nlohmann::json::object()));
				} else if (cmd == "menuStyle") {  // 0.3.9: which page is loaded from the next game start
					auto ui       = s_ui;
					ui["classic"] = c.value("classic", false);
					SaveUi(ui);
					logger::info("[Menu] the {} menu is loaded from the next game start", ui["classic"].get<bool>() ? "classic" : "new");
					RE::DebugNotification(ui["classic"].get<bool>() ? "OMR: the classic menu opens after a game restart" :
					                                                  "OMR: the new menu opens after a game restart");
				} else {
					edits[0].push_back(std::move(c));
				}
			}
			for (int from = 0; from < 2 && s_callbacks.apply; ++from) {
				if (edits[from].empty()) {
					continue;
				}
				nlohmann::json replies;
				try {
					replies = s_callbacks.apply(edits[from]);
				} catch (const std::exception& e) {  // a bad command must not take the game down
					logger::error("[Menu] a command from {} failed: {}", from ? "another plugin's menu" : "the page", e.what());
				}
				if (!replies.is_array()) {
					continue;
				}
				for (const auto& reply : replies) {
					const auto text = reply.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
					if (from) {
						const std::scoped_lock lock(s_externalLock);
						s_externalReplies.push_back(text);
						while (s_externalReplies.size() > kExternalReplies) {
							s_externalReplies.pop_front();
						}
					} else {
						const auto script = "omrReply(" + text + ")";
						OnUi([script] { s_api->Invoke(s_view, script.c_str()); });
					}
				}
			}
			if (close) {
				Close("page");
			} else if (!edits[0].empty() || !edits[1].empty()) {
				Push();  // show the result at once
				PushExternal();
			}
		}

		// ── PrismaUI callbacks (UI thread) ──────────────────────────────────────────────────────────────────────
		void OnDomReady(PrismaView)
		{
			s_ready = true;
			OnUi([] { s_api->Hide(s_view); });  // hidden until opened: an empty full-screen view must never sit on screen
			logger::info("[Menu] view ready");
		}

		// IVPrismaUI2 only: the page's console in OpenMeshReplacer.log (errors and warnings, and lines starting with "[OMR]")
		void OnConsole(PrismaView, PRISMA_UI_API::ConsoleMessageLevel a_level, const char* a_message)
		{
			const std::string_view text = a_message ? a_message : "";
			using Level                 = PRISMA_UI_API::ConsoleMessageLevel;
			if (a_level == Level::Error) {
				logger::warn("[Menu] page error: {}", text);
			} else if (a_level == Level::Warning) {
				logger::info("[Menu] page warning: {}", text);
			} else if (text.starts_with("[OMR]")) {
				logger::info("[Menu] page: {}", text);
			}
		}

		void OnCommand(const char* a_data)
		{
			try {
				auto command = nlohmann::json::parse(a_data ? a_data : "");
				// keyboard: handled here, at once (not a definition edit, and the hotkeys must know before the next key)
				if (const auto cmd = command.value("cmd", std::string()); cmd == "textFocus") {
					const bool on = command.value("on", false) && s_open;
					if (on && !s_textFocus) {
						s_gameKeys = 0;
					}
					s_textFocus = on;
					TextEntryLater(on);
					return;
				} else if (cmd == "keyDiag") {
					const auto game    = s_gameKeys.load();
					const auto keydown = command.value("keydown", 0), chars = command.value("chars", 0), input = command.value("input", 0);
					const bool changed = command.value("changed", false);
					const auto applied = command.value("applied", 0);  // items the page took from the game's keyboard input
					const char* verdict =
						game == 0                              ? "no key was pressed" :
						applied > 0                            ? "typed through the game's keyboard input (fallback): PrismaUI did not deliver it" :
						(chars > 0 || (input > 0 && changed))   ? "typing reaches the page through PrismaUI" :
						keydown > 0                            ? "key downs reach the page, characters do not" :
						                                         "nothing reached the page: PrismaUI did not deliver the keyboard";
					logger::info("[Menu] keyboard in field '{}' ({}): the game saw {} key press(es); the page got {} key down(s), {} "
								 "character(s), {} input event(s) from PrismaUI and applied {} item(s) from the game, text {}. {}.",
						command.value("field", std::string("?")), command.value("why", std::string("?")), game, keydown, chars, input, applied,
						changed ? "changed" : "unchanged", verdict);
					return;
				} else if (cmd == "keyPath") {  // decided by the page once per kind and menu opening
					logger::info("[Menu] keyboard: {} reach the page {}.", command.value("kind", std::string()) == "chars" ? "typed characters" : "editing keys",
						command.value("native", false) ? "through PrismaUI" : "only through the game's keyboard input: fallback in use");
					return;
				} else if (cmd == "copy") {  // Ctrl+C / Ctrl+X in a field while the fallback types
					AddTask([text = command.value("text", std::string())] { (void)PrismaKeys::WindowsSetClipboardText(text); });
					return;
				}
				{
					std::scoped_lock lock(s_lock);
					s_commands.push_back(std::move(command));
				}
				AddTask(ProcessCommands);
			} catch (const std::exception& e) {
				logger::warn("[Menu] bad command from the page: {}", e.what());
			}
		}

		// ── menus: keep the shield on new menus; PrismaUI's focus menu closed by someone else -> we are closed ─────
		struct MenuSink final : RE::BSTEventSink<RE::MenuOpenCloseEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
			{
				if (!a_event || !s_open) {
					return RE::BSEventNotifyControl::kContinue;
				}
				if (!a_event->opening && a_event->menuName == kFocusMenu) {
					AddTask([] { Close("PrismaUI focus menu closed"); });
				} else if (a_event->opening) {
					OnUi([] {
						if (Shield::s_on) {
							Shield::Engage();  // next frame: the new menu's movie exists
						}
					});
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		// ── the API's functions (any thread) ────────────────────────────────────────────────────────────────────
		std::uint32_t CopyOut(const std::string& a_text, char* a_buffer, std::uint32_t a_size)
		{
			if (a_text.empty()) {
				return 0;
			}
			const auto need = static_cast<std::uint32_t>(a_text.size() + 1);
			if (a_buffer && a_size >= need) {
				std::memcpy(a_buffer, a_text.c_str(), need);
			}
			return need;
		}

		bool ApiReady()
		{
			return s_installed;
		}

		void ApiKeepAlive()
		{
			const bool was = ExternalActive();
			s_externalUntil = NowMs() + kExternalMs;
			if (!was && s_installed && !s_externalQueued.exchange(true)) {
				AddTask(PushExternal);  // the first state at once, not a quarter of a second later
			}
		}

		std::uint64_t ApiStateSerial()
		{
			return s_externalSerial;
		}

		std::uint32_t ApiGetState(char* a_buffer, std::uint32_t a_size)
		{
			const std::scoped_lock lock(s_externalLock);
			return CopyOut(s_externalState, a_buffer, a_size);
		}

		bool ApiSendCommand(const char* a_json)
		{
			if (!s_installed || !a_json) {
				return false;
			}
			auto command = nlohmann::json::parse(a_json, nullptr, false);
			if (!command.is_object()) {
				return false;
			}
			// the page's own window and keyboard are not another plugin's business
			static constexpr const char* kOwn[] = { "close", "ui", "menuStyle", "textFocus", "keyDiag", "keyPath", "copy" };
			const auto cmd = command.value("cmd", std::string());
			if (cmd.empty() || std::ranges::any_of(kOwn, [&](const char* a_name) { return cmd == a_name; })) {
				return false;
			}
			command[kExternalMark] = true;  // its answers go back to the API only (ProcessCommands)
			{
				const std::scoped_lock lock(s_lock);
				s_commands.push_back(std::move(command));
			}
			AddTask(ProcessCommands);
			return true;
		}

		std::uint32_t ApiNextReply(char* a_buffer, std::uint32_t a_size)
		{
			const std::scoped_lock lock(s_externalLock);
			if (s_externalReplies.empty()) {
				return 0;
			}
			const auto need = CopyOut(s_externalReplies.front(), a_buffer, a_size);
			if (a_buffer && a_size >= need) {
				s_externalReplies.pop_front();  // taken: the next call gives the next one
			}
			return need;
		}

		// live states (conditions, fades) four times a second while a menu shows them; works while the game is paused
		void StartTicker()
		{
			std::thread([] {
				for (;;) {
					std::this_thread::sleep_for(std::chrono::milliseconds(250));
					if (s_open && !s_pushQueued.exchange(true)) {
						AddTask(Push);
					}
					if (ExternalActive() && !s_externalQueued.exchange(true)) {
						AddTask(PushExternal);
					}
				}
			}).detach();
		}
	}

	const ::OMR_API_V1* Api(std::uint32_t a_version)
	{
		static const ::OMR_API_V1 api{ sizeof(OMR_API_V1), OMR_API::kVersion,
			(static_cast<std::uint32_t>(Plugin::VERSION[0]) << 16) | (static_cast<std::uint32_t>(Plugin::VERSION[1]) << 8) | static_cast<std::uint32_t>(Plugin::VERSION[2]),
			&ApiReady, &ApiKeepAlive, &ApiStateSerial, &ApiGetState, &ApiSendCommand, &ApiNextReply,
			// 0.5.7: how worn an item looks
			[](std::uint32_t a_actor, std::uint32_t a_armor, float a_wear, std::int32_t a_pattern) { return WearDrive::Send(a_actor, a_armor, a_wear, a_pattern); },
			[](std::uint32_t a_actor, std::uint32_t a_armor, std::int32_t a_stage, std::int32_t a_pattern) { return WearDrive::Send(a_actor, a_armor, Wear::DamageOfStage(a_stage), a_pattern); },
			[](std::uint32_t a_actor, std::uint32_t a_armor) { return WearDrive::Clear(a_actor, a_armor); },
			[](std::uint32_t a_actor, std::uint32_t a_armor) { return WearDrive::Get(a_actor, a_armor); } };
		return a_version == OMR_API::kVersion ? &api : nullptr;
	}

	void Install(Callbacks a_callbacks)
	{
		// after 0.5.1: the callbacks and the ticker are there with or without PrismaUI (the API for other plugins)
		s_callbacks = std::move(a_callbacks);
		s_installed = true;
		StartTicker();
		s_api = PRISMA_UI_API::RequestPluginAPI<PRISMA_UI_API::IVPrismaUI1>();
		if (!s_api) {
			logger::info("[Menu] PrismaUI not installed: no menu of OMR's own (the JSON files work as usual; another plugin can show one through OMR_API.h).");
			return;
		}
		// A missing page still makes a blank view that swallows all input once focused: no menu then.
		LoadUi();
		const auto      exists = [](const char* a_view) {
            std::error_code ec;
            return std::filesystem::exists(std::filesystem::path("Data/PrismaUI/views") / a_view, ec);
		};
		const bool wantClassic = s_ui.value("classic", false);
		s_viewPath             = wantClassic && exists(kViewClassic) ? kViewClassic :
		                         exists(kViewNew)                    ? kViewNew :
		                         exists(kViewClassic)                ? kViewClassic :
		                                                               nullptr;
		if (!s_viewPath) {
			logger::warn("[Menu] Data/PrismaUI/views/{} is missing: no menu (the JSON files work as usual).", kViewNew);
			s_api = nullptr;
			return;
		}
		s_view      = s_api->CreateView(s_viewPath, OnDomReady);
		s_api->RegisterJSListener(s_view, "omrCommand", OnCommand);
		if (auto* api2 = PRISMA_UI_API::RequestPluginAPI<PRISMA_UI_API::IVPrismaUI2>()) {
			api2->RegisterConsoleCallback(s_view, OnConsole);
		}
		logger::info("[Menu] page {}{}", s_viewPath, wantClassic && s_viewPath == kViewNew ? " (classic.html missing)" : "");

		KeysFirst();
		if (const auto key = Settings::Get().menuKey) {
			Hotkeys::Bind(key, []() {
				if (TextFocused()) {
					return;  // typed into a text field of the page (the default key is Num5)
				}
				AddTask([] {
					if (s_open) {
						Close("menu key");
					} else {
						Open();
					}
				});
			});
		}
		if (auto* ui = RE::UI::GetSingleton()) {
			static MenuSink sink;
			ui->AddEventSink<RE::MenuOpenCloseEvent>(&sink);
		}
		logger::info("[Menu] PrismaUI found: menu on key {}", Settings::Get().menuKey);
	}

	bool IsAvailable()
	{
		return s_api != nullptr;
	}

	bool IsOpen()
	{
		return s_open || ExternalActive();  // (another plugin's menu shows the same state: the same menu-only work)
	}

	bool TextFocused()
	{
		return s_open && s_textFocus;
	}
}

// The one export other plugins look for (OMR_API.h): nullptr for a version this OMR does not have.
extern "C" DLLEXPORT const OMR_API_V1* OMR_RequestAPI(std::uint32_t a_version)
{
	return OMR::Menu::Api(a_version);
}
