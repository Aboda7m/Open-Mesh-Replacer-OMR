#pragma once

#include <string>

// 0.5.6: pieces are laid into the basket by hand (setting bBasketCarry). The motion itself is omr/motion/Carry.h, the piece is omr/Drop's; this finds the
// actor's skeleton, brings the actor to the basket, and keeps the two together. For the player and for NPCs.
//
// Nothing depends on it: wherever it says no (another game version, first person, a weapon in the hand, a fight, the basket too far away or behind something),
// the piece flies into the basket as before 0.5.6. The piece always arrives, whatever becomes of the motion.
// Main thread.
namespace OMR::Carry
{
	void Install();  // kDataLoaded; hooks nothing when neither the baskets nor the live motions want it

	enum class Way
	{
		kNo,       // not by hand
		kWalking,  // on the way to the basket: ask again next tick
		kReady
	};
	// The actor is about to undress into a_basket: it turns to it and, when it stands too far away (or on top of it), goes there. Once per basket: if that does not bring it into reach, no.
	Way Come(RE::Actor* a_actor, RE::TESObjectREFR* a_basket);
	void Anew(RE::Actor* a_actor);  // it begins to undress, or to dress: it may walk to its basket (once) again
	// The hands have just taken a_dropId (omr/Drop). True: they carry it. a_let: seconds until they let go of it (the caller then calls Drop::DropInto and
	// LetGo); a_next: until the next step may begin.
	bool Begin(RE::Actor* a_actor, int a_dropId, RE::TESObjectREFR* a_basket, const std::string& a_part, float& a_let, float& a_next);
	void LetGo(RE::Actor* a_actor);
	// The way back: the actor begins to put on what it left in a_basket with this part (Come first, then Play when there is a motion). The hands take it out
	// a_pick seconds from now; a_worn: seconds from now until it is on the body and has to be shown there. False: as before, it just goes from the basket.
	bool Fetch(RE::Actor* a_actor, RE::TESObjectREFR* a_basket, const std::string& a_part, float a_pick, bool a_played, float& a_worn);

	// An undress or dress step's motion (iUndressMotion): the premade clip Pandora put into the behavior, or the same motion worked out live (omr/motion/Clips.h).
	// 0: premade, and live where that is not there or will not play. 1: premade only. 2: live; premade where live will not do.
	enum class Played
	{
		kNo,
		kPremade,
		kLive
	};
	Played Play(RE::Actor* a_actor, const std::string& a_event);
	bool   Stop(RE::Actor* a_actor);        // in the middle of a step: a live one is let go at once; returns EndPremade
	bool   EndPremade(RE::Actor* a_actor);  // true once after a premade one: the caller sends the actor back to its idle
	// Every tick, before Drop::Update.
	void Update(float a_delta);
	void Reset();  // new game / load
}
