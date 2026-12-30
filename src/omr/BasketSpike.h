#pragma once

#include <vector>

// The anchored basket: a vanilla Flower Basket (Skyrim.esm MISC 000D955A "FlowerBasketDrop") that is held in place and takes
// the visual clothes. This module owns the anchors, the activation hooks and the plugin's co-save callbacks. What comes off is
// decided in omr/ArmorFade (the player) and omr/Actors (everyone else). The name is from its first version, which was a test.
//
// Off by default ([BasketSpike] bBasketSpike = 0). Off = nothing is hooked or registered, baskets behave as vanilla.
// On:
//  - activating an UNANCHORED flower basket normally: vanilla (picked up as usual);
//  - sneaking + activating it: a small box "Anchor basket / Take it (Steal it) / Leave unanchored" (Skyrim 1.6; 0.5.1: "Take
//    it" goes on with the game's own activation). Anchoring keeps that exact
//    reference (no copy is placed), keyframes its physics, sets its scale to fBasketScale and remembers its position;
//  - an ANCHORED basket is never picked up. Normal activation ("Undress" / "Get dressed", 0.4.1) is ArmorFade::UseBasket:
//    the undress sequence (clips, take / drop) puts what is worn into the basket, folded, onto one pile (omr/BasketFit.h;
//    twelve steps at most: the rest stays on); activating it again while it holds pieces is the redress.
//    Sneaking + activating offers "Release anchor / Keep anchored" (refused while it holds clothes). Release gives back
//    its scale and dynamic physics;
//  - every frame: the anchor is checked (gone, disabled, deleted, moved, 3D reloaded, scale lost) and logged;
//  - 0.5.1: any number of baskets can be anchored; the menu's Baskets page (omr/Actors) says what each one takes off;
//  - every anchor is written to the SKSE co-save (one record BSKT each) and checked on load, so the same dropped
//    reference stays anchored over saves, cell changes and restarts.
// Skyrim 1.7 build: CommonLibSSE-GG has no MessageBoxData::QueueMessage, so there is no box: sneak + activate anchors an
// unanchored basket and releases an anchored one at once (with a notification).
namespace OMR::BasketSpike
{
	// SKSEPlugin_Load (after the settings): registers the co-save callbacks, only with bBasketSpike = 1.
	void RegisterSerialization();
	// The anchored baskets (0.5.1: any number). Any thread.
	[[nodiscard]] std::vector<RE::FormID> AnchoredRefs();
	[[nodiscard]] bool                    Anchored(RE::FormID a_ref);
	// An anchored basket's reference, or null while it is not loaded (its cell is not). From the player's tick (omr/Actors).
	[[nodiscard]] RE::TESObjectREFR* RefOf(RE::FormID a_ref);
	// Lets go of an anchored basket: its own scale and physics again. Not loaded: only forgotten.
	void Release(RE::FormID a_ref, const char* a_why);
	// 0.4.5: the reference under the crosshair (what the activate prompt is for), or null. Main thread.
	[[nodiscard]] RE::TESObjectREFR* LookedAt();
	// kDataLoaded, AFTER ArmorFade::Install (its PlayerCharacter::Update hook is chained behind ArmorFade's). Does nothing
	// with bBasketSpike = 0.
	void Install();
}
