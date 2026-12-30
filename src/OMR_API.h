/*
 * Open Mesh Replacer: the API for other SKSE plugins (version 1, after OMR 0.5.1).
 * For modders: copy this file into your own project. It needs nothing but the Windows headers.
 *
 * What it is for: a second DLL can show OMR's menu in any UI framework, or drive OMR from its own code, without
 * OMR knowing that framework. OMR gives out what its own menu page gets, and takes what its own menu page sends:
 *
 *   state    one JSON object: "armors" (every definition with its layers, components, rules, texture sets and
 *            what is shown now and why), "settings" (the INI values), "actors", "underlayers", "body", "bodies".
 *            The same object OMR's PrismaUI page draws (README, "User overrides and the PrismaUI menu").
 *   command  one JSON object as text, { "cmd": "...", ... }: the same commands that page sends. For example
 *              { "cmd": "layer",     "file": "Blackthorn.json", "id": "plates", "value": "on" | "off" | "auto" }
 *              { "cmd": "component", "file": "Blackthorn.json", "id": "hood",   "value": "on" | "off" | "auto" }
 *              { "cmd": "rule",      "file": "Blackthorn.json", "rule": "hood#1", "enabled": false }
 *              { "cmd": "managed",   "file": "Blackthorn.json", "on": false }
 *              { "cmd": "setting",   "key": "bFade", "value": "0" }
 *              { "cmd": "reload" }
 *            Commands that belong to OMR's own page (its window, its keyboard) are refused: "close", "ui",
 *            "menuStyle", "textFocus", "keyDiag", "keyPath", "copy".
 *   reply    some commands answer ("setting", "editorOpen", "editorSave", "editorCatalog", "underModel"...): one
 *            JSON object each, with "type". NextReply gives you the answers to YOUR commands only, never those to
 *            the commands of OMR's own page; that page does not get yours either.
 *
 * One command differs for you. OMR lists every worn item's shapes ("editorWorn" in the state) only while an editor
 * is open. Say so with { "cmd": "editorMode", "on": true, "source": "external" } about once a second while your
 * editor is shown; OMR forgets it three seconds after the last one. (Without "source" the command is the page's own
 * switch, which you must leave alone.)
 *
 * How worn an item looks (after OMR 0.5.7; ask OMR_API::HasWear first). OMR draws rust, dents, scuffs, stains and
 * cracks on worn armour; it does not decide when. Send it a number, or simply the stage you want to see:
 *              if (OMR_API::HasWear(api)) { api->SetArmorWear(0x14, armorFormID, 0.4f, -1); }
 *              if (OMR_API::HasWear(api)) { api->SetArmorWearStage(0x14, armorFormID, 3, -1); }
 *            wear: 0 = as new, 1 = ruined. Stages: 0 clean, 1 used, 2 worn, 3 damaged, 4 ruined; they start at 0.25,
 *            0.5, 0.75 and 0.95. pattern: 0 to 99, or -1 (OMR picks one, another after each repair). Armour 0 =
 *            everything worn. 0 is a value too ("clean, whatever others say"); ClearArmorWear takes yours back.
 *            Only the player (0x14) in this version: false for any other actor. The item need not be worn yet. Two
 *            items of the same kind share the value. What you send comes before the durability mod OMR may read itself.
 *            Nothing is kept in the save: send your values again when a game was loaded (kPostLoadGame, or OMR's mod
 *            event "OMR_WearAsk"). Send as often as you like: OMR draws again only when the look changes.
 *
 * Rules:
 *  - Every function may be called from any thread. Nothing here touches the game on your thread: a command is put
 *    into OMR's queue and carried out on the game's side a moment later; the state is a copy made there.
 *  - Strings are UTF-8 and zero-terminated. You own every buffer: OMR copies into it and keeps no pointer of yours,
 *    and you never get a pointer into OMR's memory. Nothing is allocated across the two DLLs.
 *  - GetState and NextReply return the number of bytes the text needs, with its terminator (0: there is none). The
 *    text is copied only when your buffer is that big: call with (nullptr, 0) to ask, or keep one buffer and grow
 *    it when the answer is larger than it.
 *  - OMR builds a new state about four times a second, but only while somebody shows it: call KeepAlive on every
 *    frame your UI is drawn. Two seconds after the last call OMR stops (and its other menu-only work with it).
 *  - Ask for the API after SKSE's kPostLoad message, never while your DLL is being loaded. Request() returns
 *    nullptr when OMR is not installed or is older than this API: then do nothing.
 *  - A later OMR may make the struct longer. Check "size" before you use a member that version 1 does not have.
 */
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <Windows.h>

#include <cstddef>
#include <cstdint>

extern "C"
{
	struct OMR_API_V1
	{
		std::uint32_t size;           // sizeof(OMR_API_V1) in the OMR that answered
		std::uint32_t apiVersion;     // 1
		std::uint32_t pluginVersion;  // OMR's own version: (major << 16) | (minor << 8) | patch

		// OMR has read its files (after SKSE's kDataLoaded) and answers. Before that: no state, commands are refused.
		bool (*Ready)();
		// "My UI is on screen": call every frame it is drawn.
		void (*KeepAlive)();
		// Goes up by one with every new state. Parse the state again only when this changed.
		std::uint64_t (*StateSerial)();
		// The newest state as JSON text.
		std::uint32_t (*GetState)(char* a_buffer, std::uint32_t a_size);
		// Queues one command. False: not ready, not a JSON object, or a command of OMR's own page.
		bool (*SendCommand)(const char* a_json);
		// The next answer to an earlier command, oldest first (JSON text with a "type"; most commands have none).
		// Answers are kept only while KeepAlive is being called, the newest 64 of them.
		std::uint32_t (*NextReply)(char* a_buffer, std::uint32_t a_size);

		// ── since OMR 0.5.7: only when HasWear says so ──
		bool (*SetArmorWear)(std::uint32_t a_actorFormID, std::uint32_t a_armorFormID, float a_wear, std::int32_t a_pattern);
		bool (*SetArmorWearStage)(std::uint32_t a_actorFormID, std::uint32_t a_armorFormID, std::int32_t a_stage, std::int32_t a_pattern);
		bool (*ClearArmorWear)(std::uint32_t a_actorFormID, std::uint32_t a_armorFormID);  // armour 0: all you and others sent
		// What is shown now, whoever said it: 0 to 1; -1: the item is not worn.
		float (*GetArmorWear)(std::uint32_t a_actorFormID, std::uint32_t a_armorFormID);
	};
}

namespace OMR_API
{
	constexpr std::uint32_t kVersion = 1;

	// nullptr: OMR is not loaded, or it has no API of this version.
	[[nodiscard]] inline const OMR_API_V1* Request(std::uint32_t a_version = kVersion)
	{
		using RequestFunction = const OMR_API_V1* (*)(std::uint32_t);
		const HMODULE module = GetModuleHandleW(L"OpenMeshReplacer.dll");
		if (!module) {
			return nullptr;
		}
		const auto request = reinterpret_cast<RequestFunction>(GetProcAddress(module, "OMR_RequestAPI"));
		return request ? request(a_version) : nullptr;
	}

	// This OMR has the wear functions (an older one's struct ends before them).
	[[nodiscard]] inline bool HasWear(const OMR_API_V1* a_api)
	{
		return a_api && a_api->size >= offsetof(OMR_API_V1, GetArmorWear) + sizeof(a_api->GetArmorWear);
	}
}
