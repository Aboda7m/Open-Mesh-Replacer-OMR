// Skyrim17.h: the Skyrim 1.7 build's library differences, in one place.
//
// Included by pch.h (after every RE / SKSE header) only when OMR_SKYRIM_17 is defined, i.e. only by build-1.7/xmake.lua.
// The 1.6 build never sees this file.
//
// OMR is one source tree, written against lib/commonlibsse-ng (the 1.6 build). The 1.7 DLL compiles the same files
// against CommonLibSSE-GG (a newer CommonLibSSE-NG with Address Library format 5 and the 1.7.99 / 1.7.104 layouts), in
// which a few names changed. They are mapped here, so new 1.6 code carries over without edits. When the 1.7 build alone
// stops compiling on an unknown RE:: name, the fix belongs here.
//
// Differences checked against CommonLibSSE-GG 5507da6 (every RE:: name and member OMR uses):
//  - RE::DebugNotification is SendHUDMessage::ShowHUDMessage there (below);
//  - BSGeometry's runtime data has shaderProperty instead of properties[States::kEffect] (omr/Compat.h).
#pragma once

#if !OMR_SKYRIM_17
#	error "compat/Skyrim17.h is for the Skyrim 1.7 build only (build-1.7/xmake.lua)"
#endif

// The library declares one virtual too many in TESObjectREFR (Unk_8C, a Skyrim VR slot) for SE / AE builds; every later
// virtual (Actor, PlayerCharacter too) would call the next slot. build-1.7/build.ps1 corrects the header and defines this name.
#ifndef PPR_FIXED_REFR_VTABLE
#	error "lib/commonlibsse-gg is not corrected: build with build_1.7.bat, not with xmake alone"
#endif

namespace RE
{
	// Renamed to SendHUDMessage::ShowHUDMessage (same game function).
	inline void DebugNotification(const char* a_notification, const char* a_soundToPlay = nullptr, bool a_cancelIfAlreadyQueued = true)
	{
		SendHUDMessage::ShowHUDMessage(a_notification, a_soundToPlay, a_cancelIfAlreadyQueued);
	}
}
