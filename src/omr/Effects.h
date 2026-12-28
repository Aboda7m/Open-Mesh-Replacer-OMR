#pragma once

#include "omr/Definitions.h"

// The art object (portal) and the animation event of a "transitions" entry, for any actor (0.5.0; until then in ArmorFade,
// for the player), and the size of the art.
//
// The engine plays an art object at the size its NIF was made: the summon portal is made for a whole creature. Its 3D is a
// scene graph object like any other, so OMR scales its root: fEffectScale (INI, menu) times the transition's own "scale".
// Smaller, it is lifted so that its middle stays where it was, or it would shrink towards the feet (not with "attachNode":
// there it shrinks towards that node). Sounds and the brightness of its light are unchanged.
//
// Play from any update; Update and Reset from the game's update.
namespace OMR::Effects
{
	// a_art: false = only the event (the same art has just been started on this actor)
	void Play(RE::Actor* a_actor, const Definitions::Transition& a_transition, bool a_art);
	// every frame: the engine loads the 3D some frames after the start, and moves it with the actor
	void Update(float a_delta);
	void Reset();
}
