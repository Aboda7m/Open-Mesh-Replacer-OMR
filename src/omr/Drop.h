#pragma once

#include <functional>
#include <string>
#include <vector>

// Undress drops (0.3.7): what comes off in an undress step is seen in the hand and then on the floor, instead of only
// fading. Visual only: nothing is unequipped, nothing is placed as a reference, nothing is saved.
//
// Per step, for what it takes off:
//  - a component's JSON "groundModel" (a NIF path), else
//  - the item's own ground model (TESObjectARMO world model) when the step takes the whole item off, else
//  - a FROZEN COPY of exactly the step's shapes: the shapes are cloned and their skin is pointed at OMR's own bone nodes,
//    frozen at the pose of the moment the hands take the piece. The copy is held in the right hand (it starts exactly where
//    it was worn), then falls to the floor while its bones fold into a compact pose (arms across the chest for a top,
//    legs folded up for trousers) and it lies down.
// The pile is removed when those components are shown again, on a cell change and on load.
namespace OMR::Drop
{
	struct TakeRequest
	{
		std::vector<RE::BSGeometry*> freeze;  // third-person shapes to copy frozen (never body skin)
		std::vector<std::string>     models;  // ground model paths (as in the CK: relative to meshes\)
		std::vector<std::string>     keys;    // the component keys (definition file + "/" + id) this drop stands for
		std::string                  part;    // head / hands / feet / top / bottom / custom: how it folds and lies
		std::string                  file;    // the armour definition it belongs to ("" none): its "basketSize"
		bool                         toBasket = false;  // it will go into a basket: folded for that (omr/BasketFit.h)
	};

	// The hands take the piece now. Returns an id for Drop(), or -1 when nothing could be made (the step then fades).
	int  Take(RE::Actor* a_actor, const TakeRequest& a_request);
	// The hands let go: it falls (and folds) to the floor in front of the actor.
	void Drop(RE::Actor* a_actor, int a_id);
	// 0.4.1 basket: the hands let go and it goes (folding) onto the pile in a_basket's 3D, and stays there with the basket.
	// 0.5.1: how big it is and where it lies comes from everything that is in there (omr/BasketFit.h); the others make
	// room, and settle again when a piece is taken out. No basket 3D: Drop() (the floor) instead. It goes when the
	// basket's 3D goes.
	// 0.5.3 a_atOnce: it lies there on the next Update, without the fall (a pile that is made again after a cell change).
	void DropInto(RE::Actor* a_actor, int a_id, RE::TESObjectREFR* a_basket, bool a_atOnce = false);
	// 0.5.1: the wished size of what an armour definition (its file, "" none) and an actor leave in a basket, on top of
	// what fits: 1 as it is. Asked whenever a pile is arranged.
	using SizeSource = std::function<float(const std::string& a_file, RE::TESObjectREFR* a_basket, RE::Actor* a_who)>;
	void SetSizeSource(SizeSource a_source);
	// A wished size was changed (the menu): the piles are arranged again on the next Update.
	void Rearrange();
	// A component is shown again: the drops that stand for it go.
	void Shown(const std::string& a_key);
	// 0.4.0 redressing: where the pile of a component lies now (world position of its drop on the floor, or still in the
	// hand). False: no drop stands for it (none was made, or it is gone: cell change, load, shown again).
	bool Where(const std::string& a_key, RE::NiPoint3& a_out);
	// Every tick: falling drops move; drops of another cell go.
	void Update(RE::Actor* a_actor, float a_delta);
	// New game / load: everything goes (the old 3D is gone).
	void Reset();
}
