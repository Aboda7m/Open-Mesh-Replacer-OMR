#pragma once

#include "omr/BodyChoice.h"

#include <string>
#include <vector>

// Shows the actor's own skin where hidden armor pieces cover it.
//
// The engine does not show the skin under slots that worn armor covers:
//  - head / ears: the face node's BSDismemberSkinInstance partitions for those slots are switched off
//    (Dynamic Helmet Hair re-enables hair partitions the same way);
//  - hands / feet / body: the race skin's armor addons for covered slots are never attached.
// While OMR hides armor this file
//  - switches on the hidden face-node partitions whose slot a hidden piece covers, and switches back off exactly those
//    it switched on when the armor shows again (only if a worn piece still covers the slot);
//  - attaches the race skin's addon model (e.g. hands, feet) for every slot covered only by pieces that carry no skin
//    shape of their own, skinned to the actor's skeleton, and removes it when the armor shows again.
//  - with bReplaceArmorSkin (default) the same for pieces that DO carry their own body (the usual cuirass): the race skin
//    body is attached and the piece's own skin shapes are culled, so head, body, hands and feet all come from the one
//    race skin set (no seams), exactly as when naked. If the replacement cannot be attached the piece's body stays.
//  - 0.5.1, the player's choice per armour (omr/BodyChoice.h): the body inside a VISIBLE armour is not drawn, or replaced by
//    the race skin in the same way (without its forearms / calves where another visible item covers them, as the engine
//    does), or single meshes of it are not drawn.
namespace OMR::SkinRestore
{
	struct Piece
	{
		RE::TESObjectARMO* armor       = nullptr;
		bool               hasSkin     = false;  // the piece's 3D has a skin-tinted shape (its own body / hands / feet)
		RE::NiAVObject*    root        = nullptr;
		bool               hidden      = false;  // all of the piece's managed shapes are hidden or fading
		std::uint32_t      slots       = 0;      // biped slots THIS part clone fills (bit 0 = slot 30); not the ARMO's
		                                         // whole mask: one ARMO with several addons has one part clone per addon
		bool               replaceSkin = true;   // bReplaceArmorSkin and the definition's "replaceArmorSkin" allow it
		BodyChoice::Choice choice;               // 0.5.1: the player's choice for its built-in body (wins over replaceSkin)
	};

	// Called every tick with every worn piece (third person); pieces with hidden = true get the skin under them, the
	// others get back exactly what this file changed for them.
	void Update(RE::Actor* a_actor, const std::vector<Piece>& a_pieces);

	// The shape names of the actor's own body, hands and feet (its race skin's models): for the menu.
	[[nodiscard]] std::vector<std::string> OwnShapes(RE::Actor* a_actor);

	// The actor's real hair (hair head part and its extra parts), decided by OMR's hair-covering components:
	//  kGame: nothing of OMR's applied (no OMR piece covers the hair)
	//  kHide: a hair-covering component is fully there: hair culled, so nothing pokes through the hood
	//  kShow: hair-covering components exist but are hidden, waiting or fading (HairCover::Timing): hair un-culled and its partitions switched on, although
	//         the item still holds the hair slot (the engine would leave only the hairline)
	// Call every tick; it re-applies if someone else changes it back and gives back exactly what it changed.
	// a_wornSlots: biped slots of every piece worn now (third person, bit 0 = slot 30). When OMR lets go of the hair, what
	// it switched on is switched off again only while a worn piece still covers that slot (fix after 0.4.3: the hair stayed partly
	// hidden after the headgear was unequipped).
	enum class Hair
	{
		kGame,
		kHide,
		kShow
	};
	void SetHair(RE::Actor* a_actor, Hair a_mode, std::uint32_t a_wornSlots);

	// 0.4.5: all of the above is kept per actor (by form id). Update and SetHair work on the state of the actor they
	// are called with; the player's calls are unchanged.

	// Something of this file is still applied to the actor (partitions shown or skin parts attached). Default: the player.
	[[nodiscard]] bool IsActive(RE::FormID a_actor = 0x14);

	// The actor's 3D is gone (unloaded, dead and released, no longer tracked after everything was given back): forget its
	// state without touching the scene. To give things back while the 3D is there, call SetHair(kGame) and Update with
	// every piece shown first.
	void Forget(RE::FormID a_actor);

	// Game loaded: the old 3D is gone. Forget everything, for every actor, without touching it.
	void Reset();
}
