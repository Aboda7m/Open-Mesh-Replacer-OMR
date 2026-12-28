#pragma once

#include <string>
#include <vector>

// Per-component SMP physics files ("physics": { "file", "priority" } on a component).
//
// For every worn addon (part clone) of a managed armor: of the components that have "physics" and manage a shape of
// that addon, the shown ones (fading counts as shown) are taken, and the highest priority names the wanted file (ties:
// the first in the file). None shown: the addon's original file (the NIF's "HDT Skinned Mesh Physics Object").
// When the wanted file changes, Faster HDT-SMP's DynamicHDT.ReloadPhysicsFile(actor, addon, file, persist = false) is
// called through Papyrus (no link-time dependency). Once per change, never per frame; re-applied after every attach.
// Without hdtSMP64.dll or the DynamicHDT script: one log line, nothing else.
//
// 0.3.9: the file to go back to is Faster HDT-SMP's own answer (DynamicHDT.QueryCurrentPhysicsFile, asked once per
// attach before anything is changed; the mesh's own entry is only the fallback), so default physics given by shape name
// and "no physics at all" are both restored correctly. An addon that is still worn but no longer listed (management
// switched off, definition or "physics" keys gone after a reload) gets that file back.
namespace OMR::Physics
{
	struct Want
	{
		RE::NiAVObject*    root   = nullptr;  // the addon's part clone (identifies one attach)
		RE::TESObjectARMA* addon  = nullptr;
		RE::TESObjectARMO* armor  = nullptr;
		bool               any    = false;    // a component with "physics" is shown
		std::string        file;              // its file (when any)
		std::string        component;         // its id
		int                priority = 0;
	};

	// 0.4.2: a worn addon whose bones were posed (BonePose): Faster HDT-SMP builds its system again around the new pose,
	// with the file it uses now. Its own reload skips a path equal to the current one letter by letter, so the spelling of
	// the first letter alternates (Windows and the archives do not care). Queued with the file switches of the same addon:
	// a file switch in the same tick is the rebuild.
	struct Rebuild
	{
		RE::NiAVObject*    root  = nullptr;
		RE::TESObjectARMA* addon = nullptr;
		RE::TESObjectARMO* armor = nullptr;
	};

	// main thread, every tick, third person only: one entry per worn addon that has components with "physics";
	// a_worn: the part clone of every worn piece (third person), listed or not
	void Update(RE::Actor* a_actor, const std::vector<Want>& a_wants, const std::vector<RE::NiAVObject*>& a_worn,
		const std::vector<Rebuild>& a_rebuild = {});

	// For the log: the file OMR last asked for on this part clone, or that it was not changed.
	[[nodiscard]] std::string Current(RE::NiAVObject* a_root);
	// For the log: asks Faster HDT-SMP which file it uses for the addon now; the answer is one "[Physics]" log line.
	void Report(RE::Actor* a_actor, RE::TESObjectARMA* a_addon, RE::TESObjectARMO* a_armor);

	// a rebuild asked for through Update's a_rebuild has not gone out yet (Faster HDT-SMP is asked for the file first)
	[[nodiscard]] bool Pending(RE::NiAVObject* a_root);
	// 0.4.2 Body page: Faster HDT-SMP's DynamicHDT.TogglePhysics(actor, bones, on) is there (4.1 and newer)
	[[nodiscard]] bool CanToggle();
	// Holds the actor's bones of these names still (on = false: kinematic, they follow their nodes) or lets the physics
	// move them again (on = true). Bone names are the nodes' names. False: the call could not be started.
	bool Toggle(RE::Actor* a_actor, const std::vector<std::string>& a_bones, bool a_on);
	// DynamicHDT.ResetPhysics(actor, full = false) is there
	[[nodiscard]] bool CanReset();
	// Builds every physics system of the actor again around the bones' current local pose (worn armour and head parts),
	// keeping the current motion. Heavier than a reload of one addon. False: the call could not be started.
	bool ResetSoft(RE::Actor* a_actor);

	// game loaded: the old 3D is gone
	void Reset();
}
