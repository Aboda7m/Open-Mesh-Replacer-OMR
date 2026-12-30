#include "omr/ArmorFade.h"
#include "omr/Actors.h"
#include "omr/BasketFit.h"
#include "omr/Carry.h"
#include "omr/BasketSpike.h"
#include "omr/Bodies.h"
#include "omr/Claims.h"
#include "omr/BonePose.h"
#include "omr/Compat.h"

#include "omr/Conditions.h"
#include "omr/Definitions.h"
#include "omr/Drop.h"
#include "omr/Effects.h"
#include "omr/Hotkeys.h"
#include "omr/Menu.h"
#include "omr/Physics.h"
#include "omr/Real.h"
#include "omr/Settings.h"
#include "omr/SkinRestore.h"
#include "omr/HairCover.h"
#include "omr/Keeper.h"
#include "omr/Textures.h"
#include "omr/Underlayer.h"
#include "omr/WearDrive.h"
#include "omr/WearLook.h"
#include "omr/WearRules.h"

#include <algorithm>
#include <cctype>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace OMR::ArmorFade
{
	namespace
	{
		using Feature = RE::BSShaderMaterial::Feature;

		// One entry per MATERIAL: several shapes (and several actors) can share one material, so its original alpha is
		// read once, before anything of ours changes it, and put back once.
		struct TouchedMaterial
		{
			RE::NiPointer<RE::BSShaderProperty> owner;  // a property using the material: writes go through it
			float                               original = 1.0f;
		};

		// shapes this file culled, materials whose alpha it changed, piece roots it culled (Dynamic Helmet Hair reads a
		// helmet / hood as not visible when its part clone is culled, and then stops trimming hair for it)
		std::unordered_map<RE::BSGeometry*, RE::NiPointer<RE::BSGeometry>> s_culled;
		std::unordered_map<RE::BSShaderMaterial*, TouchedMaterial>        s_touched;
		std::unordered_map<RE::NiAVObject*, RE::NiPointer<RE::NiAVObject>> s_culledRoots;

		// "dissolve" transitions: alpha properties whose alpha test this file changed (put back once, like materials)
		struct TouchedAlpha
		{
			RE::NiPointer<RE::NiAlphaProperty> owner;
			bool                               testing   = false;
			std::uint8_t                       threshold = 0;
		};
		std::unordered_map<RE::NiAlphaProperty*, TouchedAlpha> s_alpha;
		bool                                                   s_wearShown = false;  // 0.5.7: worn textures may be on (omr/WearLook)

		// transitions: art objects recently played (no second portal for the same art within kArtCooldown), and
		// equip / unequip events of definition armor waiting for the next tick (events can arrive off the update)
		constexpr float                                  kArtCooldown = 0.5f;
		std::unordered_map<RE::BGSArtObject*, float>     s_artCooldown;
		struct EquipChange
		{
			std::string file;      // definition file (pointers into the definitions do not survive a reload)
			RE::FormID  armor    = 0;
			bool        equipped = true;
			float       age      = 0.0f;
		};
		std::mutex               s_equipLock;
		std::vector<EquipChange> s_equipQueue;   // filled by the event sink
		std::vector<EquipChange> s_equipWaiting; // onEquip: waiting for the armor's 3D (main thread only)
		constexpr float          kEquipWait = 5.0f;

		// For a few seconds after something is shown again: it is watched, and shown again if something else culls it.
		std::vector<RE::NiPointer<RE::NiAVObject>> s_guard;
		constexpr float                            kGuardSeconds = 3.0f;
		float                                      s_guardTimer  = 0.0f;

		// per component (or the single test-mode group)
		struct GroupState
		{
			float fade          = 1.0f;  // 1 visible, 0 hidden
			bool  targetVisible = true;
			bool  seen          = false; // first evaluation: no fade, jump to the state
			bool  pending       = false;
			float pendingTime   = 0.0f;
			// the running transition (from the last switch): wait, then fade with its own speed / mode
			float hold          = 0.0f;   // seconds left before the fade starts (revealAt / hideAt)
			float fadeSeconds   = -1.0f;  // -1 = INI fFadeInSeconds / fFadeOutSeconds
			bool  dissolve      = false;  // alpha-test dissolve instead of material alpha
			float pendingFor    = 0.0f;   // how long the pending state must hold (fSwitchDelay or a "delay")
		};
		std::map<std::string, GroupState> s_groups;
		bool                              s_hairHidden = false;  // the player's hair is hidden under a hood of OMR's now

		// layer hotkeys: order -> forced visibility (until reset); requests come from the input thread
		std::map<int, bool>        s_layerOverride;
		std::atomic<std::uint32_t> s_toggleRequests{ 0 };
		std::atomic<bool>          s_resetRequest{ false };

		// 0.3.9: the player's own clicks act at once. A definition file is in s_manual from a menu command that can
		// change what is shown (a layer / component choice, a rule switched on or off, management switched on) until the
		// next tick has stepped its components; s_manualAll the same for the layer hotkeys. Every switch of such a
		// definition in that tick skips the waits for automatic changes (fSwitchDelay, "delays") and is never queued as an
		// undress step. The transition's own timing, its effect and the fade are untouched.
		std::set<std::string> s_manual;
		bool                  s_manualAll = false;
		// management just switched on: the definition's worn components start from "shown" (what they were while it was
		// off) and go to what the rules say like any other click, instead of jumping there
		std::set<std::string> s_managedOn;

		// 0.4.0 redressing. The undress session of the cell the player is in: the components its undress steps
		// took off (only those: never one that was hidden before), and their body parts in the order they came off.
		// Redressing puts them back in the reverse order: each step adds its components to s_redressed, which makes them
		// shown after the player's own Always show / Always hide and before the rules (ComponentVisible), so fades,
		// textures, physics, hair and body follow the normal path. Visual pile and session only: nothing is equipped,
		// unequipped or moved in the inventory. Everything ends on a cell change and on load; the rules decide again.
		struct UndressSession
		{
			RE::TESObjectCELL*                 cell = nullptr;
			std::vector<std::string>           keys;    // still off, in the order they came off ("<file>/<component>")
			std::map<std::string, std::string> partOf;  // key -> undress part
		};
		struct RedressStep
		{
			std::string              part;
			std::vector<std::string> keys;
			std::vector<int>         items;  // 0.5.3: really taken off (omr/Real, their serials): equipped at the pick
			bool                     started  = false;
			bool                     animated = false;
			float                    pickAt   = 0.0f;  // on s_redressClock: its pieces are shown (and their pile copies go)
		};
		// 0.4.0: the dress clips: event, "OMR_Pick" time and length.
		// A part without a clip (a custom part), or a clip that cannot play now, is a plain fade, kRedressGap apart.
		struct DressClip
		{
			const char* part;
			const char* event;
			float       pick;
			float       duration;
		};
		constexpr DressClip kDressClips[] = { { "bottom", "OMR_DressBottom", 0.9f, 3.2f }, { "top", "OMR_DressTop", 0.9f, 3.0f },
			{ "feet", "OMR_DressFeet", 0.8f, 2.4f }, { "hands", "OMR_DressHands", 0.8f, 2.6f }, { "head", "OMR_DressHead", 0.8f, 2.6f } };
		UndressSession           s_session;
		std::set<std::string>    s_redressed;     // put back on: shown whatever the rules say, until the cell changes
		std::vector<RedressStep> s_redressSteps;  // still to come; the front one runs
		RE::FormID               s_redressFrom = 0;  // the basket they come out of (0: the floor)
		float                    s_redressClock = 0.0f;
		float                    s_redressNext  = 0.0f;   // when the next step may start
		float                    s_redressEnd   = 0.0f;   // when the last animated clip has ended
		bool                     s_redressAnimated = false;  // a dress clip played: back to the idle at the end
		std::atomic<bool>        s_redressRequest{ false };
		constexpr float          kRedressGap     = 1.2f;  // seconds between steps that only fade (no clip)
		constexpr std::uint32_t  kRedressTestKey = 0x4A;  // Num- : test key, redresses at once wherever the player stands

		// 0.4.0: the door warning's "Get dressed": walk back to the pile (the player walks; nothing moves them)
		struct WalkToPile
		{
			bool                active = false;
			RE::NiPoint3        pile;          // where the pile lies now (followed every tick)
			RE::ObjectRefHandle door;          // the exit the player wanted (for the log and the closing notification)
			RE::NiPoint3        last;          // the player's position last tick
			float               still = 0.0f;  // seconds standing still
		};
		WalkToPile             s_walk;
		bool                   s_dressedForDoor = false;  // the running redress came from the door warning
		constexpr float        kPileReach     = 105.0f;   // about 1.5 m (1 unit = 1.43 cm)
		constexpr float        kStillSeconds  = 0.5f;

		// 0.4.1 basket: activating the anchored Flower Basket (BasketSpike, bBasketSpike = 1) undresses into it, and, while
		// it holds pieces, dresses from it. The undressing is the normal undress sequence (steps, clips, take / drop): what
		// is shown, managed, not held by the player's Always show / hide and not "undress": false is taken off, and each step's
		// piece goes (folded, and as big as the basket allows: omr/BasketFit.h) onto the pile in the basket. Its components stay hidden
		// (s_keptOff: after the player's own choice, before redressing and the rules) and are part of the undress session,
		// so the door warning and the walk back see them. Dressing from the basket is the normal redress. Visual only:
		// nothing is unequipped, moved in the inventory, or saved; the session ends on a cell change and on load (the rules
		// decide again, the pieces are worn again).
		struct BasketUse
		{
			RE::ObjectRefHandle        ref;
			RE::FormID                 id = 0;
			std::map<std::string, int> placeOf;  // key -> its step (0 to BasketFit::kSteps - 1): taken off into it (or on the way)
		};
		BasketUse               s_basket;
		std::set<std::string>   s_keptOff;        // in the basket: hidden whatever the rules say
		std::set<std::string>   s_basketCapture;  // planned this tick: queued as basket steps when they switch
		RE::ObjectRefHandle     s_basketRequest;  // UseBasket: handled by the next tick
		bool                    s_basketRequested = false;
		bool                    s_basketGone      = false;
		std::atomic<RE::FormID> s_basketHeld{ 0 };  // the basket that holds pieces now (read on other threads)
		// 0.5.3 real undressing (omr/Real): worn items the basket took pieces of, to be unequipped when the sequence has
		// ended and nothing of them is on; and the components of those that were, let go of here once their shapes are gone
		// (from then on the ledger alone knows them: this session may end, they stay off)
		std::set<RE::FormID>    s_realWanted;
		std::set<std::string>   s_realGone;
		std::set<std::string>   s_realKeep;       // 0.5.5: components a "keep" names: they may stay visible without their item
		std::set<int>           s_pileFailed;     // ledger entries whose pile could not be made again (no ground model)
		float                   s_pileIn = 0.0f;
		// what scripts were told last about the player's basket (Actors::PlayerUndress)
		enum class Told : std::uint8_t
		{
			kDressed,
			kUndressing,
			kUndressed,
			kDressing
		};
		Told                    s_told = Told::kDressed;
		RE::FormID              s_toldBasket = 0;
		bool                    s_toldReal   = false;
		bool                    s_toldLoaded = false;  // a save was loaded: what its ledger holds is no news
		// redress picks of this tick: shown at once (no wait) and without the definition's "onShow" transition (a piece
		// put back on by hand is no conjuration); only these keys, the rest of their definition keeps its waits
		std::set<std::string>   s_redressShownNow;

		// after 0.5.1: armour without a definition in the basket ([Definitions] bUndressUndefined = 1). Everything the
		// player's undressing does (steps, clips, the piece in the hand, the pile in the basket, dressing again) works on
		// components of a definition. So while a basket session needs it, each worn item that has no definition gets one
		// component in this one shared definition: all of the item's shapes (by its armor addons), coming off with the
		// part its body slots say. One definition for all of them, so that their steps come in one order: head, hands,
		// feet, top, bottom. It exists only for the session: when nothing of it is off any more it is emptied, and those
		// items are again what they were, armour OMR does not touch. Items a keep file names (omr/Keep.h), items whose
		// management the player switched off, and headgear left to other mods never get a component.
		constexpr auto          kImplicitFile = "(no definition)";
		Definitions::Definition s_implicit;
		std::set<RE::FormID>    s_implicitArmors;   // items with a component in s_implicit
		std::vector<RE::FormID> s_implicitPending;  // get theirs at the start of the next tick (never while a tick holds pointers into it)
		bool                    s_implicitOn   = false;
		int                     s_implicitWait = 0;  // ticks the basket request waits, until the new components have been stepped once

		bool ImplicitKey(const std::string& a_key)
		{
			static const std::string prefix = std::string(kImplicitFile) + "/";
			return a_key.starts_with(prefix);
		}

		// may this worn item, which no definition manages, come off as a whole item?
		bool ImplicitEligible(RE::TESObjectARMO* a_armor)
		{
			const auto& settings = Settings::Get();
			if (!a_armor || !settings.undressUndefined || Definitions::For(a_armor) || Definitions::Unmanaged(a_armor)) {
				return false;
			}
			if (!settings.manageHeadgear && Definitions::IsHeadgear(a_armor)) {
				return false;  // bManageHeadgear = 0: helmets, hoods and circlets are another mod's
			}
			if (!Keeper::Item(a_armor, true).empty()) {
				return false;  // the keep list: it stays on
			}
			return Keeper::Unit({}, {}, Claims::PartOf(Compat::SlotMask(a_armor)), true).empty();
		}

		void ImplicitAdd(RE::TESObjectARMO* a_armor)
		{
			if (!a_armor || !s_implicitArmors.insert(a_armor->GetFormID()).second) {
				return;
			}
			s_implicit.file = kImplicitFile;
			s_implicit.name = "Armour without a definition";
			Definitions::Component component;
			component.id             = std::format("{:08X}", a_armor->GetFormID());
			component.undressPart    = Claims::PartOf(Compat::SlotMask(a_armor));
			component.detectTextures = false;
			for (auto* addon : a_armor->armorAddons) {
				if (addon) {
					component.addons.push_back(addon);
				}
			}
			logger::info("[Basket] '{}' {} has no definition: for this basket it comes off as a whole item, with the {}.", a_armor->GetName(),
				component.id, component.undressPart);
			s_implicit.components.push_back(std::move(component));
		}

		// something of it is off, on its way, or about to be planned
		bool ImplicitInUse()
		{
			if (s_implicitWait > 0 || s_basketRequested || !s_implicitPending.empty()) {
				return true;
			}
			const auto any = [](const auto& a_keys) { return std::ranges::any_of(a_keys, [](const std::string& a_key) { return ImplicitKey(a_key); }); };
			if (any(s_keptOff) || any(s_basketCapture) || any(s_session.keys)) {
				return true;
			}
			if (std::ranges::any_of(s_basket.placeOf, [](const auto& a_entry) { return ImplicitKey(a_entry.first); })) {
				return true;
			}
			if (std::ranges::any_of(s_redressSteps, [&](const RedressStep& a_step) { return any(a_step.keys); })) {
				return true;
			}
			// a component that is not fully shown yet (still fading in after it was put back on)
			return std::ranges::any_of(s_groups, [](const auto& a_entry) {
				return ImplicitKey(a_entry.first) && a_entry.second.seen && !(a_entry.second.targetVisible && a_entry.second.fade >= 1.0f);
			});
		}

		void ImplicitEnd(const char* a_why)
		{
			if (!s_implicitOn && s_implicit.components.empty() && s_implicitPending.empty()) {
				return;
			}
			logger::info("[Basket] the {} item(s) without a definition are left alone again ({}).", s_implicit.components.size(), a_why);
			s_implicitOn   = false;
			s_implicitWait = 0;
			s_implicit.components.clear();
			s_implicitArmors.clear();
			s_implicitPending.clear();
			std::erase_if(s_groups, [](const auto& a_entry) { return ImplicitKey(a_entry.first); });
			std::erase_if(s_redressed, [](const std::string& a_key) { return ImplicitKey(a_key); });
		}

		bool BasketPickHas(const Definitions::BasketPick& a_pick, const Definitions::Component& a_component, const std::string& a_part)
		{
			const auto in = [](const std::vector<std::string>& a_list, const std::string& a_id) {
				return !a_id.empty() && std::ranges::find(a_list, a_id) != a_list.end();
			};
			return in(a_pick.components, a_component.id) || in(a_pick.layers, a_component.layer) || in(a_pick.parts, a_part);
		}

		bool  s_snap        = true;  // next tick after a load: jump to the wanted state (test mode)
		float s_sinceTick   = 0.0f;  // seconds between the last two player updates (long: a menu had paused the game)
		bool  s_lastWanted  = false;
		bool  s_sneakLatch  = false;
		float s_sneakTimer  = 0.0f;
		bool  s_loggedShape = false;

		void Guard(RE::NiAVObject* a_object)
		{
			s_guardTimer = kGuardSeconds;  // the watch runs until 3 s after the last thing shown
			if (a_object && std::ranges::none_of(s_guard, [&](const auto& g) { return g.get() == a_object; })) {
				s_guard.emplace_back(a_object);
			}
		}

		RE::BSShaderProperty* ShaderOf(RE::BSGeometry* a_geometry)
		{
			auto* effect = Compat::EffectProperty(a_geometry);
			return effect ? netimmerse_cast<RE::BSShaderProperty*>(effect) : nullptr;
		}

		bool IsSkin(RE::BSShaderProperty* a_property)
		{
			auto* lighting = a_property ? netimmerse_cast<RE::BSLightingShaderProperty*>(a_property) : nullptr;
			if (!lighting || !lighting->material) {
				return false;
			}
			const auto feature = lighting->material->GetFeature();
			return feature == Feature::kFaceGen || feature == Feature::kFaceGenRGBTint;
		}

		const char* ShaderKind(RE::BSShaderProperty* a_shader)
		{
			if (!a_shader) {
				return "none";
			}
			if (netimmerse_cast<RE::BSLightingShaderProperty*>(a_shader)) {
				return "lighting";
			}
			if (netimmerse_cast<RE::BSEffectShaderProperty*>(a_shader)) {
				return "effect";
			}
			return "other";
		}

		// ── worn armor ──────────────────────────────────────────────────────────────────────────────────────────────
		struct WornPiece
		{
			RE::TESObjectARMO*                 armor       = nullptr;
			RE::NiAVObject*                    root        = nullptr;  // the piece's part clone
			bool                               firstPerson = false;
			bool                               hasSkin     = false;    // a skin-tinted shape (its own body / hands / feet)
			std::uint32_t                      slots       = 0;        // biped slots this part clone fills (bit 0 = 30)
			RE::TESObjectARMA*                 addon       = nullptr;  // the addon this part clone was made from
			std::vector<RE::BSGeometry*>       geometries;             // every shape under the root
			const Definitions::Definition*     definition  = nullptr;
			// 0.3.9: the definition that would manage it, while the player has its management switched off (definition
			// is null then: the piece is treated like any armor without one)
			const Definitions::Definition*     released    = nullptr;
			// 0.5.0: components on this piece that are headgear its definition leaves to other mods (the hood of an outfit
			// in one item; a helmet that is its own item has no definition then, but a released one)
			std::set<int>                      leftAlone;
		};

		// The component a shape of the piece belongs to; -1: none, or one that is left to other mods.
		int ManagedComponent(const WornPiece& a_piece, RE::BSGeometry* a_geometry)
		{
			if (!a_piece.definition) {
				return -1;
			}
			const int index = a_piece.definition->ComponentFor(a_geometry->name.c_str(), IsSkin(ShaderOf(a_geometry)), a_piece.addon);
			return a_piece.leftAlone.contains(index) ? -1 : index;
		}

		// 0.4.5: a definition with "appliesTo": "npcs" is not the player's. For the player its armour is then treated as
		// with management switched off (the piece's "released" definition): everything is as the game shows it.
		bool ForPlayer(const Definitions::Definition& a_definition)
		{
			return a_definition.managed && a_definition.appliesTo != Definitions::AppliesTo::kNpcs;
		}

		const Definitions::Definition* AnyDefinition(const RE::TESObjectARMO* a_armor)
		{
			const auto* d = Definitions::For(a_armor);
			return d ? d : Definitions::Unmanaged(a_armor);
		}

		// A component covers the hair if it says so, or (auto) if one of its shapes is on a hair partition: armor
		// partitions 31 (hair) / 41 (long hair), written 131 / 141 in some tools.
		bool CoversHair(const Definitions::Component& a_component, RE::BSGeometry* a_geometry)
		{
			if (a_component.coversHair >= 0) {
				return a_component.coversHair == 1;
			}
			auto* skin      = a_geometry->GetGeometryRuntimeData().skinInstance.get();
			auto* dismember = skin ? netimmerse_cast<RE::BSDismemberSkinInstance*>(skin) : nullptr;
			if (!dismember) {
				return false;
			}
			auto& rd = dismember->GetRuntimeData();
			for (std::int32_t i = 0; rd.partitions && i < rd.numPartitions && i < 256; ++i) {
				const int base = rd.partitions[i].slot % 100;
				if (base == 31 || base == 41) {
					return true;
				}
			}
			return false;
		}

		std::vector<WornPiece> Gather(RE::Actor* a_actor)
		{
			std::vector<WornPiece> worn;
			auto*                  skin  = a_actor->GetSkin();
			const auto*            race  = a_actor->GetRace();
			auto*                  rskin = race ? race->skin : nullptr;
			for (const bool firstPerson : { false, true }) {
				if (firstPerson && !Settings::Get().firstPerson) {
					continue;
				}
				const auto& biped = a_actor->GetBiped(firstPerson);
				if (!biped) {
					continue;
				}
				for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal && slot < 32; ++slot) {
					auto& object = biped->objects[slot];
					if (!object.item || !object.partClone) {
						continue;
					}
					auto* armor = object.item->As<RE::TESObjectARMO>();
					if (!armor || armor == skin || armor == rskin) {
						continue;
					}
					auto* root = object.partClone.get();
					if (auto it = std::ranges::find_if(worn, [&](const WornPiece& w) { return w.root == root; }); it != worn.end()) {
						it->slots |= 1u << slot;
						continue;
					}
					WornPiece piece;
					piece.armor       = armor;
					piece.root        = root;
					piece.slots       = 1u << slot;
					piece.addon       = object.addon;
					piece.firstPerson = firstPerson;
					piece.definition  = Definitions::For(armor);
					if (piece.definition && !ForPlayer(*piece.definition)) {  // 0.4.5 "appliesTo": "npcs"
						piece.released   = piece.definition;
						piece.definition = nullptr;
					} else {
						piece.released = piece.definition ? nullptr : Definitions::Unmanaged(armor);
					}
					// after 0.5.1: an item without a definition that a basket session takes off as a whole item
					const bool implicit = s_implicitOn && !piece.definition && !piece.released && a_actor->IsPlayerRef() &&
					                      s_implicitArmors.contains(armor->GetFormID());
					if (implicit) {
						piece.definition = &s_implicit;
					}
					RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geometry) {
						piece.geometries.push_back(a_geometry);
						piece.hasSkin = piece.hasSkin || IsSkin(ShaderOf(a_geometry));
						return RE::BSVisit::BSVisitControl::kContinue;
					});
					if (piece.definition && !implicit && !Definitions::HeadgearManaged(*piece.definition)) {
						piece.leftAlone = Definitions::HeadParts(*piece.definition, piece.geometries, piece.addon, [](RE::BSGeometry* a_geometry) { return IsSkin(ShaderOf(a_geometry)); });
					}
					worn.push_back(std::move(piece));
				}
			}
			return worn;
		}

		// ── applying a fade value to a set of shapes ────────────────────────────────────────────────────────────────
		bool Eligible(RE::BSGeometry* a_geometry, RE::BSShaderProperty* a_shader)
		{
			// body skin shapes reach a group only through a "manageSkin" component (or never, in test mode)
			(void)a_shader;
			return s_culled.contains(a_geometry) || !a_geometry->GetAppCulled();  // hidden by the NIF / another mod: not ours
		}

		void RestoreMaterial(RE::BSShaderProperty* a_shader)
		{
			if (!a_shader || !a_shader->material) {
				return;
			}
			if (const auto it = s_touched.find(a_shader->material); it != s_touched.end()) {
				it->second.owner->SetMaterialAlpha(it->second.original);
			}
		}

		void RestoreAlpha(RE::BSGeometry* a_geometry)
		{
			auto* alpha = Compat::AlphaProperty(a_geometry);
			if (const auto it = alpha ? s_alpha.find(alpha) : s_alpha.end(); it != s_alpha.end()) {
				alpha->SetAlphaTesting(it->second.testing);
				alpha->alphaThreshold = it->second.threshold;
				s_alpha.erase(it);
			}
		}

		// "dissolve": alpha test on, threshold raised from the shape's own value to 255 as the fade goes 1 -> 0. Pixels with
		// a low diffuse alpha go first, so a noise pattern in the diffuse alpha burns away. False: the shape has no alpha
		// property (opaque NIF), the caller fades its material alpha instead.
		bool ApplyDissolve(RE::BSGeometry* a_geometry, float a_fade)
		{
			auto* alpha = Compat::AlphaProperty(a_geometry);
			if (!alpha) {
				return false;
			}
			auto it = s_alpha.find(alpha);
			if (it == s_alpha.end()) {
				it = s_alpha.emplace(alpha, TouchedAlpha{ RE::NiPointer<RE::NiAlphaProperty>(alpha), alpha->GetAlphaTesting(),
												 alpha->alphaThreshold }).first;
			}
			const float base      = it->second.testing ? static_cast<float>(it->second.threshold) : 0.0f;
			const float threshold = base + (255.0f - base) * (1.0f - std::clamp(a_fade, 0.0f, 1.0f));
			alpha->SetAlphaTesting(true);
			alpha->alphaThreshold = static_cast<std::uint8_t>(std::clamp(threshold, 0.0f, 255.0f));
			return true;
		}

		void ApplyGroup(const std::vector<RE::BSGeometry*>& a_geometries, float a_fade, bool a_dissolve = false)
		{
			const bool fade = Settings::Get().fade;

			// pass 1: originals of materials seen for the first time, before this tick writes anything
			if (fade && a_fade > 0.0f && a_fade < 1.0f) {
				for (auto* geometry : a_geometries) {
					auto* shader = ShaderOf(geometry);
					if (shader && shader->material && Eligible(geometry, shader) && !s_touched.contains(shader->material)) {
						s_touched.emplace(shader->material,
							TouchedMaterial{ RE::NiPointer<RE::BSShaderProperty>(shader), shader->QMaterialAlpha() });
					}
				}
			}

			// pass 2: cull / show / fade
			for (auto* geometry : a_geometries) {
				auto* shader = ShaderOf(geometry);
				if (!Eligible(geometry, shader)) {
					continue;
				}
				const bool ours = s_culled.contains(geometry);
				if (a_fade <= 0.0f || a_fade >= 1.0f) {
					RestoreAlpha(geometry);
				}
				if (a_fade <= 0.0f) {
					RestoreMaterial(shader);  // a shared material must not stay faded on other actors / shapes
					if (!ours) {
						geometry->SetAppCulled(true);
						s_culled.emplace(geometry, RE::NiPointer<RE::BSGeometry>(geometry));
					}
					continue;
				}
				if (ours) {
					geometry->SetAppCulled(false);
					s_culled.erase(geometry);
					Guard(geometry);
				}
				if (!fade || !shader || !shader->material) {
					continue;
				}
				if (a_dissolve && a_fade < 1.0f && ApplyDissolve(geometry, a_fade)) {
					RestoreMaterial(shader);
					continue;
				}
				RestoreAlpha(geometry);  // the mode changed mid-transition
				if (a_fade >= 1.0f) {
					RestoreMaterial(shader);
				} else if (const auto it = s_touched.find(shader->material); it != s_touched.end()) {
					shader->SetMaterialAlpha(it->second.original * a_fade);
				}
			}
		}

		// Everything fully shown again: put back anything still held (pieces unequipped while hidden).
		void ReleaseAll()
		{
			for (auto& [geometry, holder] : s_culled) {
				holder->SetAppCulled(false);
				Guard(holder.get());
			}
			s_culled.clear();
			for (auto& [root, holder] : s_culledRoots) {
				holder->SetAppCulled(false);
				Guard(holder.get());
			}
			s_culledRoots.clear();
			for (auto& [material, touched] : s_touched) {
				touched.owner->SetMaterialAlpha(touched.original);
			}
			s_touched.clear();
			for (auto& [alpha, touched] : s_alpha) {
				touched.owner->SetAlphaTesting(touched.testing);
				touched.owner->alphaThreshold = touched.threshold;
			}
			s_alpha.clear();
		}

		// Starts a transition on a group: wait a_delay, then fade with its speed / mode. Null: the INI fade.
		void BeginTransition(GroupState& a_state, const Definitions::Transition* a_transition, bool a_show)
		{
			if (!Settings::Get().transitions) {
				a_transition = nullptr;  // bTransitions = 0: plain INI fade
			}
			a_state.hold        = a_transition ? a_transition->Delay(a_show) : 0.0f;
			a_state.fadeSeconds = a_transition ? a_transition->fadeSeconds : -1.0f;
			a_state.dissolve    = a_transition && a_transition->dissolve;
		}

		// Returns true when the group's target switched this tick (the caller plays the transition's art).
		// a_now: the player's own click, no wait before the switch.
		bool StepGroup(GroupState& a_state, bool a_wantVisible, float a_delta, const Definitions::Transition* a_show,
			const Definitions::Transition* a_hide, float a_delay = -1.0f, bool a_now = false)
		{
			const auto& settings = Settings::Get();
			if (!a_state.seen) {
				a_state.seen          = true;
				a_state.targetVisible = a_wantVisible;
				a_state.fade          = a_wantVisible ? 1.0f : 0.0f;
				a_state.hold          = 0.0f;
				return false;
			}
			bool switched = false;
			if (a_wantVisible != a_state.targetVisible) {
				a_state.pendingTime = a_state.pending ? a_state.pendingTime + a_delta : 0.0f;
				a_state.pending     = true;
				a_state.pendingFor  = a_now ? 0.0f : (std::max)(settings.switchDelay, a_delay);
				if (a_state.pendingTime >= a_state.pendingFor) {
					a_state.targetVisible = a_wantVisible;
					a_state.pending       = false;
					switched              = true;
					BeginTransition(a_state, a_wantVisible ? a_show : a_hide, a_wantVisible);
				}
			} else {
				a_state.pending = false;
			}
			if (a_state.hold > 0.0f) {
				a_state.hold -= a_delta;  // the portal opens first; the armor waits
				return switched;
			}
			const float target = a_state.targetVisible ? 1.0f : 0.0f;
			if (a_state.fade != target) {
				const float seconds = a_state.fadeSeconds >= 0.0f ? a_state.fadeSeconds :
				                      a_state.targetVisible        ? settings.fadeInSeconds :
				                                                     settings.fadeOutSeconds;
				const float step    = (!settings.fade || seconds <= 0.0f) ? 1.0f : a_delta / seconds;
				a_state.fade = a_state.targetVisible ? (std::min)(1.0f, a_state.fade + step) : (std::max)(0.0f, a_state.fade - step);
			}
			return switched;
		}

		// ── transitions: art object (portal) and optional animation event; never an effect shader ───────────────────
		void PlayTransition(RE::Actor* a_actor, const Definitions::Transition& a_transition, std::string_view a_why)
		{
			if (!Settings::Get().transitions) {
				return;
			}
			auto* art = a_transition.art;
			if (art) {
				if (auto& cooldown = s_artCooldown[art]; cooldown > 0.0f) {
					art = nullptr;  // the same portal is already playing (several components switched together)
				} else {
					cooldown = kArtCooldown;
				}
			}
			if (!art && a_transition.animEvent.empty()) {
				return;
			}
			logger::info("[Transition] {}: art {:08X} ({:.2f}s{}{}){}{}", a_why, art ? art->GetFormID() : 0u,
				a_transition.artDuration, a_transition.attachNode.empty() ? "" : " on ", a_transition.attachNode,
				a_transition.animEvent.empty() ? "" : ", event ", a_transition.animEvent);
			Effects::Play(a_actor, a_transition, art != nullptr);
		}

		// ── undress sequence (0.3.6) ────────────────────────────────────────────────────────────────────────────────
		// One clock while steps are queued; each step: an animation event at "at", its components fade at at + take.
		struct UndressEvent
		{
			float                    at = 0.0f;
			std::string              event;
			std::string              part;
			std::vector<std::string> keys;  // its components (s_groups keys)
			float                    take     = 0.0f;  // clock time the hands take it (0.3.7 drops)
			float                    drop     = 0.0f;  // clock time they let go
			float                    end      = 0.0f;  // clock time the step is over
			std::string              file;             // its definition
			int                      phase    = 0;     // 0 animation due, 1 take due, 2 drop due
			bool                     animated = false;
			int                      dropId   = -1;
			int                      place    = -1;    // 0.4.1: into the basket, as this step of it; -1 the floor
			RE::ObjectRefHandle      basket;
			bool                     animOnly = false; // after 0.5.1: only its clip plays; its components come off in a later step
		};
		std::vector<UndressEvent> s_undressEvents;
		std::set<std::string>     s_keepSaid;             // components the keep list left on, already in the log
		float                     s_undressClock = 0.0f;
		float                     s_undressEnd   = 0.0f;  // when the last queued step ends (on the clock)
		// 0.5.6: a step takes a_longer than planned: everything that comes after it waits
		void UndressLater(float a_from, float a_longer)
		{
			for (auto& ev : s_undressEvents) {
				if (ev.phase == 0 && ev.at >= a_from - 0.001f) {
					ev.at += a_longer;
					ev.take += a_longer;
					ev.drop += a_longer;
					ev.end += a_longer;
					if (!ev.animOnly) {  // (the same components are in the step after it)
						for (const auto& key : ev.keys) {
							if (const auto it = s_groups.find(key); it != s_groups.end() && it->second.hold > 0.0f) {
								it->second.hold += a_longer;
							}
						}
					}
				}
			}
			s_undressEnd += a_longer;
		}
		std::set<std::string>     s_undressWarned;        // events already reported as not playable
		bool                      s_undressAnimated = false;  // a step's animation played: return to the idle at the end

		std::string LowerText(std::string a_text)
		{
			std::ranges::transform(a_text, a_text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return a_text;
		}

		// The part a component comes off with: its "undress", else guessed from its id and shape names, else its slots.
		std::string UndressPart(const Definitions::Component& a_component, const std::vector<RE::BSGeometry*>& a_geometries,
			std::uint32_t a_slots)
		{
			if (!a_component.undressPart.empty()) {
				return a_component.undressPart;
			}
			std::string text = LowerText(a_component.id);
			for (auto* geometry : a_geometries) {
				text += " " + LowerText(geometry->name.c_str());
			}
			const auto has = [&](std::initializer_list<const char*> a_words) {
				return std::ranges::any_of(a_words, [&](const char* w) { return text.find(w) != std::string::npos; });
			};
			if (has({ "helm", "hood", "hat", "mask", "diadem", "circlet", "crown", "cowl", "head", "veil" })) {
				return "head";
			}
			if (has({ "glove", "gauntlet", "bracer", "vambrace", "hand" })) {
				return "hands";
			}
			if (has({ "boot", "shoe", "sabaton", "greave", "sandal", "feet", "foot" })) {
				return "feet";
			}
			if (has({ "skirt", "pant", "legging", "trouser", "tasset", "loincloth", "bustle", "thigh", "cuisse", "fauld", "leg" })) {
				return "bottom";
			}
			constexpr std::uint32_t kHead = (1u << 0) | (1u << 1) | (1u << 11) | (1u << 12) | (1u << 13);  // 30 31 41 42 43
			if (a_slots & kHead && !(a_slots & (1u << 2))) {
				return "head";
			}
			if (a_slots == (1u << 3)) {
				return "hands";  // 33
			}
			if (a_slots == (1u << 7)) {
				return "feet";  // 37
			}
			return "top";
		}

		// 0.4.1: does a shown shape of this component hide the body under it? "coversBody" when written, else false for
		// lace / sheer / fishnet in the component's id, its layer or the shape's name. A piece whose other managed shapes
		// are hidden and whose only shown ones are sheer gets the body skin under it (a lace glove left on after the
		// gauntlets came off: the hand is shown under the lace instead of missing).
		bool CoversBody(const Definitions::Component& a_component, RE::BSGeometry* a_geometry)
		{
			if (a_component.coversBody >= 0) {
				return a_component.coversBody == 1;
			}
			const auto text = LowerText(a_component.id) + " " + LowerText(a_component.layer) + " " +
			                  LowerText(a_geometry ? a_geometry->name.c_str() : "");
			for (const char* word : { "lace", "sheer", "fishnet", "transparent" }) {
				if (text.find(word) != std::string::npos) {
					return false;
				}
			}
			return true;
		}

		// Is a_event in the actor's behavior (put there by Pandora / Nemesis)? 1 yes, 0 no, -1 can't tell (no graph yet).
		int BehaviorHasEvent(RE::Actor* a_actor, const std::string& a_event)
		{
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
			if (!a_actor || !a_actor->GetAnimationGraphManager(manager) || !manager) {
				return -1;
			}
			bool any = false;
			for (auto& graph : manager->graphs) {
				auto* behavior = graph ? graph->behaviorGraph : nullptr;
				auto* data     = behavior ? behavior->data.get() : nullptr;
				auto* strings  = data ? data->stringData.get() : nullptr;
				if (!strings) {
					continue;
				}
				any = true;
				for (std::int32_t i = 0; i < strings->eventNames.size(); ++i) {
					const char* name = strings->eventNames[i].c_str();
					if (name && _stricmp(name, a_event.c_str()) == 0) {
						return 1;
					}
				}
			}
			return any ? 0 : -1;
		}

		// Once per load, when the player's graph is there: which OMR undress events Pandora put into the behavior.
		bool s_behaviorReported = false;
		void ReportBehavior(RE::Actor* a_actor)
		{
			if (s_behaviorReported) {
				return;
			}
			static const char* kEvents[] = { "OMR_UndressHead", "OMR_UndressHands", "OMR_UndressFeet", "OMR_UndressTop",
				"OMR_UndressBottom", "OMR_DressBottom", "OMR_DressTop", "OMR_DressFeet", "OMR_DressHands", "OMR_DressHead" };
			std::string missing;
			int         found = 0;
			for (const char* e : kEvents) {
				const int has = BehaviorHasEvent(a_actor, e);
				if (has < 0) {
					return;  // no behavior graph yet: try again next tick
				}
				found += has;
				if (!has) {
					missing += std::string(missing.empty() ? "" : ", ") + e;
				}
			}
			s_behaviorReported = true;
			constexpr int total = static_cast<int>(std::size(kEvents));
			if (found == total) {
				logger::info("[Undress] the player's behavior has all {} OMR undress and dress animations (Pandora ran with them).",
					total);
			} else {
				logger::info("[Undress] the player's behavior has {} of {} OMR undress and dress animations; missing: {}. Run "
							 "Pandora (Nemesis / FNIS) with the OMR animations mod (0.4.0) enabled, then load again: until "
							 "then those steps fade only.",
					found, total, missing);
			}
		}

		bool UndressActive(const Definitions::Definition& a_definition, RE::Actor* a_actor)
		{
			const auto& u = a_definition.undress;
			return u.set && u.On() && (u.conditions.items.empty() ? u.conditions.valid : u.conditions.Evaluate(a_actor));
		}

		// the order of a definition's undress steps: its "undress" order (the default one without a block), then parts named
		// only on a component; only the parts in a_parts
		std::vector<std::string> PartOrder(const Definitions::Definition&                         a_definition,
			const std::map<std::string, std::vector<std::string>>& a_parts)
		{
			std::vector<std::string> order = a_definition.undress.set ? a_definition.undress.order :
			                                                            std::vector<std::string>{ "head", "hands", "feet", "top", "bottom" };
			for (const auto& [part, keys] : a_parts) {
				if (std::ranges::find(order, part) == order.end()) {
					order.push_back(part);
				}
			}
			std::erase_if(order, [&](const std::string& a_part) { return !a_parts.contains(a_part); });
			return order;
		}

		// The steps of several definitions, in the order they come: each definition's own parts in its order, one
		// definition after the other. After 0.5.1, when the items without a definition (s_implicit) are among them: all
		// of them by part, head, hands, feet, top, bottom (then parts an armour names itself), so that a helmet without a
		// definition comes off before the cuirass that has one. Without such items nothing changes.
		using StepBatch = std::map<const Definitions::Definition*, std::map<std::string, std::vector<std::string>>>;
		std::vector<std::pair<const Definitions::Definition*, std::string>> StepOrder(const StepBatch& a_batch)
		{
			std::vector<std::pair<const Definitions::Definition*, std::string>> order;
			for (const auto& [definition, parts] : a_batch) {
				for (auto& part : PartOrder(*definition, parts)) {
					order.emplace_back(definition, std::move(part));
				}
			}
			if (a_batch.size() > 1 && a_batch.contains(&s_implicit)) {
				const auto rank = [](const std::string& a_part) {
					static const char* const kParts[] = { "head", "hands", "feet", "top", "bottom" };
					const auto it = std::ranges::find_if(kParts, [&](const char* a_name) { return a_part == a_name; });
					return static_cast<int>(it - std::begin(kParts));
				};
				std::ranges::stable_sort(order, [&](const auto& a, const auto& b) { return rank(a.second) < rank(b.second); });
			}
			return order;
		}

		// ── 0.4.0 redressing ──────────────────────────────────────────────────────────────────────────────
		std::string FileOf(const std::string& a_key) { return a_key.substr(0, a_key.find('/')); }

		// an undress step takes a_key off (called when the step is queued, in the order the steps come)
		void SessionAdd(RE::Actor* a_actor, const std::string& a_key, const std::string& a_part)
		{
			auto* cell = a_actor ? a_actor->GetParentCell() : nullptr;
			if (s_session.cell != cell) {
				s_session      = {};
				s_session.cell = cell;
			}
			if (std::ranges::find(s_session.keys, a_key) == s_session.keys.end()) {
				s_session.keys.push_back(a_key);
			}
			s_session.partOf[a_key] = a_part;
			s_redressed.erase(a_key);
			logger::info("[Redress] session: {} ({}) taken off by undressing", a_key, a_part);
		}

		void SessionEnd(const char* a_why)
		{
			if (!s_session.keys.empty() || !s_redressed.empty() || !s_redressSteps.empty()) {
				logger::info("[Redress] session ended ({}): {} piece(s) still off, {} put back on; the rules decide again", a_why,
					s_session.keys.size(), s_redressed.size());
			}
			s_session = {};
			s_redressed.clear();
			s_redressSteps.clear();
			s_redressClock = s_redressNext = s_redressEnd = 0.0f;
			s_redressAnimated = false;  // a clip still playing is left to end by itself (it returns to the idle)
			if (s_walk.active) {
				logger::info("[Door] walk back to the pile ended ({})", a_why);
			}
			s_walk           = {};
			s_dressedForDoor = false;
			if (!s_keptOff.empty()) {
				logger::info("[Basket] {} piece(s) in the basket are worn again ({})", s_keptOff.size(), a_why);
			}
			s_keptOff.clear();
			s_basketCapture.clear();
			s_realWanted.clear();
			s_realGone.clear();
			s_realKeep.clear();
			s_basket     = {};
			s_basketHeld = 0;
		}

		// components OMR lets go of (a_mine: is it one of them) leave the session and redressing
		template <class Mine>
		void SessionForgetIf(const Mine& mine)
		{
			std::erase_if(s_session.keys, mine);
			std::erase_if(s_redressed, mine);
			std::erase_if(s_keptOff, mine);
			std::erase_if(s_basketCapture, mine);
			std::erase_if(s_realGone, mine);
			for (auto it = s_basket.placeOf.begin(); it != s_basket.placeOf.end();) {
				if (mine(it->first)) {
					Drop::Shown(it->first);  // its piece in the basket goes too
					it = s_basket.placeOf.erase(it);
				} else {
					++it;
				}
			}
			for (auto& step : s_redressSteps) {
				std::erase_if(step.keys, mine);
			}
			std::erase_if(s_redressSteps, [](const RedressStep& a_step) { return a_step.keys.empty(); });
		}

		// a definition's management was switched: all of its components
		void SessionForget(const std::string& a_file)
		{
			SessionForgetIf([&](const std::string& a_key) { return FileOf(a_key) == a_file; });
		}

		// what the session took off that is still off, managed, and not held by the player's own Always show / hide
		std::vector<std::string> RedressKeys(bool a_log)
		{
			std::vector<std::string> keys;
			for (const auto& key : s_session.keys) {
				// (an item without a definition: its component is in the session's own definition, after 0.5.1)
				const auto*                   d  = ImplicitKey(key) ? (s_implicitOn ? &s_implicit : nullptr) : Definitions::ByFileName(FileOf(key));
				const auto                    id = key.substr(key.find('/') + 1);
				const Definitions::Component* c  = nullptr;
				for (std::size_t i = 0; d && i < d->components.size(); ++i) {
					if (d->components[i].id == id) {
						c = &d->components[i];
						break;
					}
				}
				if (!d || !ForPlayer(*d) || !c) {
					continue;
				}
				if (c->forced >= 0) {
					if (a_log) {
						logger::info("[Redress] {} stays as you set it ({})", key, c->forced ? "always show" : "always hide");
					}
					continue;
				}
				keys.push_back(key);
			}
			return keys;
		}

		// where the session's pile lies now: the first piece still off that has a drop
		bool PileWhere(const std::vector<std::string>& a_keys, RE::NiPoint3& a_out)
		{
			for (const auto& key : a_keys) {
				if (Drop::Where(key, a_out)) {
					return true;
				}
			}
			return false;
		}

		// a_basket: only what lies in it (0: the whole session, and nothing that is really off)
		void StartRedress(RE::FormID a_basket = 0)
		{
			if (!s_redressSteps.empty()) {
				logger::info("[Redress] already putting the armour back on");
				return;
			}
			if (!s_undressEvents.empty() || s_undressClock < s_undressEnd) {
				RE::DebugNotification("OMR: still undressing");
				logger::info("[Redress] not started: an undress sequence is still running");
				return;
			}
			auto keys = RedressKeys(true);
			std::vector<Real::Item> items;
			if (a_basket) {  // 0.4.1: what lies in the basket (a pile on the floor stays)
				std::erase_if(keys, [&](const std::string& a_key) { return s_basket.id != a_basket || !s_basket.placeOf.contains(a_key); });
				items = Real::In(a_basket);
			}
			if (keys.empty() && items.empty()) {
				RE::DebugNotification("OMR: nothing to put back on");
				logger::info("[Redress] nothing to put back on ({} piece(s) in the session)", s_session.keys.size());
				return;
			}
			// body parts in the reverse of the order they came off
			std::vector<std::string> order;
			for (const auto& key : s_session.keys) {
				if (const auto& part = s_session.partOf[key]; std::ranges::find(order, part) == order.end()) {
					order.push_back(part);
				}
			}
			std::ranges::reverse(order);
			if (!items.empty()) {  // 0.5.3: also what is known only by its item (after a cell change or a load): the usual order, reversed
				for (const auto& item : items) {
					if (std::ranges::find(order, item.part) == order.end()) {
						order.push_back(item.part);
					}
				}
				const auto rank = [](const std::string& a_part) {
					static const char* const kParts[] = { "bottom", "top", "feet", "hands", "head" };
					return static_cast<int>(std::ranges::find_if(kParts, [&](const char* a_name) { return a_part == a_name; }) - std::begin(kParts));
				};
				std::ranges::stable_sort(order, [&](const std::string& a, const std::string& b) { return rank(a) < rank(b); });
			}
			std::string list;
			for (const auto& part : order) {
				RedressStep step;
				step.part = part;
				for (const auto& key : keys) {
					if (s_session.partOf[key] == part) {
						step.keys.push_back(key);
					}
				}
				for (const auto& item : items) {
					if (item.part == part) {
						step.items.push_back(item.serial);
					}
				}
				if (step.keys.empty() && step.items.empty()) {
					continue;
				}
				list += (list.empty() ? "" : " > ") + part;
				s_redressSteps.push_back(std::move(step));
			}
			s_redressClock = s_redressNext = s_redressEnd = 0.0f;
			s_redressAnimated = false;
			s_redressFrom     = a_basket;
			Carry::Anew(RE::PlayerCharacter::GetSingleton());
			RE::NiPoint3 pile;
			const bool   hasPile = PileWhere(keys, pile);
			logger::info("[Redress] putting back on {} piece(s) and {} unequipped item(s) in {} step(s): {}; pile {}", keys.size(), items.size(), s_redressSteps.size(), list,
				hasPile ? std::format("at {:.0f} {:.0f} {:.0f}", pile.x, pile.y, pile.z) : std::string("gone (cell change, load) or never made"));
			RE::DebugNotification("OMR: putting the armour back on");
		}

		// every tick, before the groups are built
		void UpdateRedress(RE::Actor* a_player, float a_delta)
		{
			if (s_session.cell && s_session.cell != a_player->GetParentCell()) {
				SessionEnd("left the cell");
			}
			// shown again by anything else (the rules changed, the player's Always show): no longer off, not redressed later
			std::erase_if(s_session.keys, [&](const std::string& a_key) {
				const auto it = s_groups.find(a_key);
				if (it == s_groups.end() || !it->second.targetVisible) {
					return false;
				}
				if (s_keptOff.erase(a_key) | s_basket.placeOf.erase(a_key)) {
					logger::info("[Basket] {} is shown again by something else (your Always show?): no longer in the basket", a_key);
				}
				return true;
			});
			if (s_redressRequest.exchange(false)) {
				StartRedress();  // the test key: at once, wherever the player stands
			}
			// the door warning's "Get dressed": start when the player stands still within reach of the pile
			if (s_walk.active) {
				const auto keys = RedressKeys(false);
				RE::NiPoint3 pile;
				const auto   pos = a_player->GetPosition();
				if (keys.empty()) {
					logger::info("[Door] walk back to the pile ended: nothing left to put back on");
					s_walk = {};
				} else if (!PileWhere(keys, pile)) {
					logger::info("[Door] the pile is gone: getting dressed where the player stands");
					RE::DebugNotification("Your armour pile is gone: getting dressed here.");
					s_walk           = {};
					s_dressedForDoor = true;
					StartRedress();
				} else {
					s_walk.pile        = pile;
					const float dx = pos.x - pile.x, dy = pos.y - pile.y, dz = pos.z - pile.z;
					const float moved  = s_walk.last.GetDistance(pos);
					s_walk.last        = pos;
					s_walk.still       = moved < 0.5f ? s_walk.still + a_delta : 0.0f;
					const auto* state  = a_player->AsActorState();
					const bool  free   = !a_player->IsInCombat() && !a_player->IsOnMount() &&
					                     !(state && state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal);
					if (std::sqrt(dx * dx + dy * dy) <= kPileReach && std::abs(dz) <= 120.0f && s_walk.still >= kStillSeconds && free) {
						logger::info("[Door] at the pile ({:.0f} units), standing still: getting dressed", std::sqrt(dx * dx + dy * dy));
						s_walk           = {};
						s_dressedForDoor = true;
						StartRedress();
					}
				}
			}
			if (s_redressSteps.empty() && !s_redressAnimated) {
				return;
			}
			s_redressClock += a_delta;
			// one step at a time: start it (clip or plain fade), then at its pick time show its pieces
			while (!s_redressSteps.empty()) {
				auto& step = s_redressSteps.front();
				if (!step.started) {
					if (s_redressClock < s_redressNext) {
						break;
					}
					// 0.5.6: out of the basket by hand: up to it first (Carry gives up by itself when that takes too long)
					auto* form   = s_redressFrom ? RE::TESForm::LookupByID(s_redressFrom) : nullptr;
					auto* basket = form ? form->AsReference() : nullptr;
					if (basket && !Drop::InBasketOf(basket, a_player->GetFormID(), step.part)) {
						basket = nullptr;  // nothing to be seen of it in there
					}
					if (basket && Carry::Come(a_player, basket) == Carry::Way::kWalking) {
						break;
					}
					step.started = true;
					// still off? (something else may have shown them meanwhile: then nothing to play)
					const bool due = !step.items.empty() || std::ranges::any_of(step.keys, [](const std::string& k) {
						const auto it = s_groups.find(k);
						return it == s_groups.end() || !it->second.targetVisible;
					});
					const DressClip* clip = nullptr;
					for (const auto& c : kDressClips) {
						if (step.part == c.part) {
							clip = &c;
						}
					}
					auto* camera = RE::PlayerCamera::GetSingleton();
					if (due && clip && Settings::Get().undressAnimations && !(camera && camera->IsInFirstPerson())) {
						if (const auto played = Carry::Play(a_player, clip->event); played != Carry::Played::kNo) {
							step.animated     = true;
							s_redressAnimated = true;
						} else if (s_undressWarned.insert(clip->event).second) {
							const int has = BehaviorHasEvent(a_player, clip->event);
							logger::info("[Redress] '{}' {}. The step fades only.", clip->event,
								has == 0 ? "is not in the player's behavior: Pandora has not been run with the OMR animations mod (0.4.0) "
								           "enabled" :
								           "could not play now (moving, sitting, swimming, mounted, in a menu, or another animation running)");
						}
					}
					step.pickAt   = s_redressClock + (step.animated ? clip->pick : 0.0f);
					s_redressNext = s_redressClock + (step.animated ? clip->duration : kRedressGap);
					if (float worn = 0.0f; due && basket && Carry::Fetch(a_player, basket, step.part, step.animated ? clip->pick : 0.85f, step.animated, worn)) {
						step.pickAt   = s_redressClock + worn;  // shown when it is on the body
						s_redressNext = (std::max)(s_redressNext, step.pickAt + 0.45f);
					}
					if (step.animated) {
						s_redressEnd = s_redressNext;
					}
					logger::info("[Redress] step '{}': {}", step.part, step.animated ? std::format("{} (pick at +{:.1f}s)", clip->event, clip->pick) :
					                                                                   std::string("fade only"));
				}
				if (s_redressClock < step.pickAt) {
					break;
				}
				// the pick: shown now whatever the clip is doing (moved, interrupted), so the pieces and the pile never stay
				// half way; the pile copies go when the pieces switch (Drop::Shown in the group loop)
				for (const auto& key : step.keys) {
					s_redressed.insert(key);
					s_redressShownNow.insert(key);  // this tick: no wait before the switch, no "onShow" transition
					s_keptOff.erase(key);          // 0.4.1: out of the basket
					s_basket.placeOf.erase(key);
				}
				std::erase_if(s_session.keys, [&](const std::string& a_key) { return std::ranges::find(step.keys, a_key) != step.keys.end(); });
				if (!step.items.empty()) {  // 0.5.3: really off: equipped now; its 3D comes a moment later and is shown as it arrives
					if (!s_session.cell) {
						s_session.cell = a_player->GetParentCell();  // (what is put back on stays on until this cell is left)
					}
					for (const auto& item : Real::In(0)) {
						if (std::ranges::find(step.items, item.serial) == step.items.end()) {
							continue;
						}
						Real::PutOn(a_player, item.serial);
						for (const auto& key : item.keys) {
							Drop::Shown(key);
							s_realGone.erase(key);
							if (!Real::IsPileKey(key) && !ImplicitKey(key)) {
								s_redressed.insert(key);
							}
						}
					}
				}
				logger::info("[Redress] step '{}': {} piece(s) put back on, {} item(s) equipped", step.part, step.keys.size(), step.items.size());
				s_redressSteps.erase(s_redressSteps.begin());
				if (s_redressSteps.empty()) {
					logger::info("[Redress] dressed; the pieces stay on until you leave this cell");
					if (s_dressedForDoor) {
						s_dressedForDoor = false;
						RE::DebugNotification("Dressed. The door is open to you.");
					}
				}
			}
			// after the last clip has played out: back to the normal idle (a play-once FNIS clip holds its last state)
			if (s_redressSteps.empty() && s_redressClock >= s_redressEnd) {
				if (s_redressAnimated) {
					s_redressAnimated = false;
					if (Carry::EndPremade(a_player)) {
						a_player->NotifyAnimationGraph("IdleForceDefaultState");
					}
				}
				s_redressClock = s_redressNext = s_redressEnd = 0.0f;
			}
		}

#if !OMR_SKYRIM_17
		// ── 0.4.0: the door warning (Skyrim 1.6 build only) ─────────────────────────────────────────────────────
		// TESObjectDOOR::Activate (vtable slot 0x37) is called by TESObjectREFR::ActivateRef for the door's default
		// processing. For a load door the player activates with the crosshair, while pieces of this cell's undress session
		// are still off, it returns false (the door does nothing) and shows a message box. "Leave anyway" activates the door
		// again (default processing only, once let through), "Stay" does nothing, "Get dressed" starts the walk back to the
		// pile. Not intercepted: other activators, scripts / quests (the crosshair is not on the door), doors that are not
		// load doors, combat, a redress already running, bDoorWarning = 0.
		struct PendingDoor
		{
			RE::ObjectRefHandle ref;
			std::uint8_t        arg3   = 0;
			RE::TESBoundObject* object = nullptr;
			std::int32_t        count  = 1;
			bool                pile   = false;  // a pile was there when the box was shown ("Get dressed" vs "... here")
		};
		PendingDoor         s_pendingDoor;
		bool                s_doorBoxOpen = false;
		RE::ObjectRefHandle s_doorBypass;  // the next activation of this door goes through ("Leave anyway")

		RE::ObjectRefHandle CrosshairTarget()
		{
			auto* pick = RE::CrosshairPickData::GetSingleton();
			if (!pick) {
				return {};
			}
#	if defined(EXCLUSIVE_SKYRIM_FLAT)
			return pick->target;
#	else
			return pick->target[0];
#	endif
		}

		void OnDoorChoice(int a_button)
		{
			s_doorBoxOpen     = false;
			auto  pending     = s_pendingDoor;
			s_pendingDoor     = {};
			auto* player      = RE::PlayerCharacter::GetSingleton();
			const auto doorRef = pending.ref.get();
			if (a_button == 1) {  // Leave anyway: today's behaviour, the rules decide outside
				if (!doorRef || !player) {
					logger::info("[Door] leave anyway: the door is gone; nothing to do");
					return;
				}
				s_doorBypass = pending.ref;
				const bool ok = doorRef->ActivateRef(player, pending.arg3, pending.object, pending.count, true);  // default processing only
				logger::info("[Door] leave anyway: door {:08X} activated again (default processing only) -> {}", doorRef->GetFormID(), ok);
				if (s_doorBypass) {
					s_doorBypass.reset();  // not consumed (the door did not reach its Activate): never left armed
				}
				return;
			}
			if (a_button != 0) {
				logger::info("[Door] stay: the door was not used");
				return;
			}
			const auto keys = RedressKeys(false);
			if (keys.empty()) {
				logger::info("[Door] get dressed: nothing left to put back on");
				return;
			}
			RE::NiPoint3 pile;
			if (PileWhere(keys, pile) && player) {
				s_walk        = {};
				s_walk.active = true;
				s_walk.pile   = pile;
				s_walk.door   = pending.ref;
				s_walk.last   = player->GetPosition();
				logger::info("[Door] get dressed: walk back to the pile at {:.0f} {:.0f} {:.0f} ({:.0f} units away)", pile.x, pile.y, pile.z,
					player->GetPosition().GetDistance(pile));
				RE::DebugNotification("Your armour is where you took it off. Walk back to it and stand still to get dressed.");
			} else {
				logger::info("[Door] get dressed here: no pile");
				s_dressedForDoor = true;
				StartRedress();
			}
		}

		class DoorChoice final : public RE::IMessageBoxCallback
		{
		public:
			void Run(Message a_message) override
			{
				const int button = static_cast<int>(a_message);
				if (const auto* tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([button]() { OnDoorChoice(button); });
				} else {
					OnDoorChoice(button);
				}
			}
		};

		bool ShowDoorBox(bool a_pile)
		{
			auto* factory = RE::MessageDataFactoryManager::GetSingleton();
			auto* strings = RE::InterfaceStrings::GetSingleton();
			auto* creator = factory && strings ? factory->GetCreator<RE::MessageBoxData>(strings->messageBoxData) : nullptr;
			auto* box     = creator ? creator->Create() : nullptr;
			if (!box) {
				return false;
			}
			box->bodyText = a_pile ? "You haven't put your armour back on.\nIt is still where you took it off." :
			                         "You haven't put your armour back on.";
			box->buttonText.push_back(RE::BSString(a_pile ? "Get dressed" : "Get dressed here"));  // button 0
			box->buttonText.push_back(RE::BSString("Leave anyway"));                             // button 1
			box->buttonText.push_back(RE::BSString("Stay"));                                     // button 2
			box->callback          = RE::BSTSmartPointer<RE::IMessageBoxCallback>(new DoorChoice());
			box->cancelOptionIndex = 2;  // Esc / Tab = Stay
			box->isCancellable     = true;
			box->QueueMessage();
			return true;
		}

		// true: the door does nothing now (the box is shown)
		bool InterceptDoor(RE::TESObjectREFR* a_door, RE::TESObjectREFR* a_activator, std::uint8_t a_arg3, RE::TESBoundObject* a_object,
			std::int32_t a_count)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!a_door || !player || a_activator != player) {
				return false;
			}
			const auto handle = a_door->GetHandle();
			if (s_doorBypass && s_doorBypass == handle) {
				s_doorBypass.reset();
				logger::info("[Door] door {:08X}: let through (leave anyway)", a_door->GetFormID());
				return false;
			}
			if (s_doorBoxOpen) {
				auto* ui = RE::UI::GetSingleton();
				if (ui && ui->IsMenuOpen(RE::MessageBoxMenu::MENU_NAME)) {
					return false;
				}
				s_doorBoxOpen = false;  // the box never came back with an answer: do not stay stuck
				logger::warn("[Door] the last warning box got no answer; asking again");
			}
			if (!Settings::Get().doorWarning || !a_door->extraList.GetByType<RE::ExtraTeleport>()) {
				return false;  // off, or not a load door
			}
			if (!s_session.cell || s_session.cell != player->GetParentCell() || !s_redressSteps.empty()) {
				return false;
			}
			const auto keys = RedressKeys(false);
			if (keys.empty()) {
				return false;  // nothing of the session is still off
			}
			if (CrosshairTarget() != handle) {
				logger::info("[Door] door {:08X}: activated by a script or another mod, not from the crosshair: not stopped",
					a_door->GetFormID());
				return false;
			}
			if (player->IsInCombat()) {
				logger::info("[Door] door {:08X}: in combat: not stopped", a_door->GetFormID());
				return false;
			}
			RE::NiPoint3 pile;
			const bool   hasPile = PileWhere(keys, pile);
			s_pendingDoor        = { handle, a_arg3, a_object, a_count, hasPile };
			if (!ShowDoorBox(hasPile)) {
				logger::warn("[Door] door {:08X}: the message box could not be created; the door opens as usual", a_door->GetFormID());
				s_pendingDoor = {};
				return false;
			}
			s_doorBoxOpen = true;
			logger::info("[Door] door {:08X} ('{}'): {} piece(s) still off{}: asking first", a_door->GetFormID(),
				a_door->GetBaseObject() ? a_door->GetBaseObject()->GetName() : "", keys.size(),
				hasPile ? std::format(", pile at {:.0f} {:.0f} {:.0f}", pile.x, pile.y, pile.z) : std::string(", no pile"));
			return true;
		}

		struct DoorActivateHook
		{
			static bool Thunk(RE::TESObjectDOOR* a_this, RE::TESObjectREFR* a_targetRef, RE::TESObjectREFR* a_activatorRef, std::uint8_t a_arg3,
				RE::TESBoundObject* a_object, std::int32_t a_targetCount)
			{
				if (InterceptDoor(a_targetRef, a_activatorRef, a_arg3, a_object, a_targetCount)) {
					return false;
				}
				return s_original(a_this, a_targetRef, a_activatorRef, a_arg3, a_object, a_targetCount);
			}
			static inline REL::Relocation<decltype(Thunk)> s_original;
		};
#endif

		struct EquipSink final : RE::BSTEventSink<RE::TESEquipEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent* a_event, RE::BSTEventSource<RE::TESEquipEvent>*) override
			{
				if (!a_event || !a_event->actor || !a_event->actor->IsPlayerRef()) {
					return RE::BSEventNotifyControl::kContinue;
				}
				auto*       form       = RE::TESForm::LookupByID(a_event->baseObject);
				auto*       armor      = form ? form->As<RE::TESObjectARMO>() : nullptr;
				const auto* definition = armor ? Definitions::For(armor) : nullptr;
				if (!definition || !ForPlayer(*definition) || Real::Ours(armor->GetFormID())) {  // (0.5.3: the basket's own doing: no portal)
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto& t = a_event->equipped ? definition->transitions.onEquip : definition->transitions.onUnequip;
				if (t.set && !t.none) {
					std::scoped_lock lock(s_equipLock);
					s_equipQueue.push_back({ definition->file, armor->GetFormID(), a_event->equipped, 0.0f });
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		EquipSink s_equipSink;

		// ── JSON resolution ─────────────────────────────────────────────────────────────────────────────────────────
		const Definitions::Rule* FirstMatch(const std::vector<Definitions::Rule>& a_rules, RE::Actor* a_actor)
		{
			for (const auto& rule : a_rules) {
				if (rule.enabled && rule.conditions.Evaluate(a_actor)) {
					return &rule;
				}
			}
			return nullptr;
		}

		bool LayerVisible(const Definitions::Layer& a_layer, RE::Actor* a_actor)
		{
			if (const auto it = s_layerOverride.find(a_layer.order); it != s_layerOverride.end()) {
				return it->second;  // hotkey (this session)
			}
			if (a_layer.forced >= 0) {
				return a_layer.forced == 1;  // user file / menu
			}
			if (const auto* rule = FirstMatch(a_layer.rules, a_actor)) {
				return !rule->hide;
			}
			return a_layer.visible;
		}

		bool ComponentVisible(const Definitions::Definition& a_definition, const Definitions::Component& a_component,
			RE::Actor* a_actor)
		{
			if (a_component.forced >= 0) {
				return a_component.forced == 1;  // user file / menu
			}
			if (!s_keptOff.empty() && s_keptOff.contains(a_definition.file + "/" + a_component.id)) {
				return false;  // 0.4.1: taken off into the basket (after the player's own choice, before the rules)
			}
			if (!s_redressed.empty() && s_redressed.contains(a_definition.file + "/" + a_component.id)) {
				return true;  // 0.4.0: put back on by redressing (after the player's own choice, before the rules)
			}
			if (const auto* rule = FirstMatch(a_component.rules, a_actor)) {
				return !rule->hide;
			}
			if (a_component.followLayer) {
				if (const auto* layer = a_definition.FindLayer(a_component.layer)) {
					return LayerVisible(*layer, a_actor);
				}
			}
			return a_component.visible;
		}

		void HandleHotkeys(const std::vector<WornPiece>& a_worn, RE::Actor* a_actor)
		{
			if (s_resetRequest.exchange(false)) {
				s_layerOverride.clear();
				s_manualAll = true;
				RE::DebugNotification("OMR: layers follow their rules again");
				logger::info("[Hotkeys] layer overrides cleared");
			}
			const auto requests = s_toggleRequests.exchange(0);
			for (int order = 1; order <= 9; ++order) {
				if (!(requests & (1u << order))) {
					continue;
				}
				const Definitions::Layer* layer = nullptr;
				for (const auto& piece : a_worn) {
					if (piece.definition) {
						for (const auto& l : piece.definition->layers) {
							if (l.order == order) {
								layer = &l;
							}
						}
					}
					if (layer) {
						break;
					}
				}
				if (!layer) {
					RE::DebugNotification(std::format("OMR: no worn armor has a layer {}", order).c_str());
					continue;
				}
				const bool visible       = !LayerVisible(*layer, a_actor);
				s_layerOverride[order]   = visible;
				s_manualAll              = true;
				RE::DebugNotification(std::format("OMR: {} {}", layer->name, visible ? "shown" : "hidden").c_str());
				logger::info("[Hotkeys] layer {} ('{}') forced {}", order, layer->name, visible ? "shown" : "hidden");
			}
		}

		// ── menu (PrismaUI, optional) ───────────────────────────────────────────────────────────────────────────────
		// Why a layer / component is shown or hidden now (0.3.9). The same order as LayerVisible / ComponentVisible:
		// "hotkey", "choice" (the player's Show / Hide), "rule" (+ its id and comment), "layer" (a component following its
		// layer, + that layer's own reason in "via"), "default" (no rule matches).
		nlohmann::json LayerReason(const Definitions::Layer& a_layer, RE::Actor* a_actor)
		{
			nlohmann::json r = nlohmann::json::object();
			if (s_layerOverride.contains(a_layer.order)) {
				r["kind"] = "hotkey";
			} else if (a_layer.forced >= 0) {
				r["kind"] = "choice";
			} else if (const auto* rule = FirstMatch(a_layer.rules, a_actor)) {
				r["kind"] = "rule";
				r["rule"] = rule->id;
				r["text"] = rule->comment;
			} else {
				r["kind"] = "default";
			}
			return r;
		}

		nlohmann::json ComponentReason(const Definitions::Definition& a_definition, const Definitions::Component& a_component,
			RE::Actor* a_actor)
		{
			nlohmann::json r = nlohmann::json::object();
			if (a_component.forced >= 0) {
				r["kind"] = "choice";
			} else if (s_keptOff.contains(a_definition.file + "/" + a_component.id)) {
				r["kind"] = "basket";
			} else if (s_redressed.contains(a_definition.file + "/" + a_component.id)) {
				r["kind"] = "redress";
			} else if (const auto* rule = FirstMatch(a_component.rules, a_actor)) {
				r["kind"] = "rule";
				r["rule"] = rule->id;
				r["text"] = rule->comment;
			} else if (const auto* layer = a_component.followLayer ? a_definition.FindLayer(a_component.layer) : nullptr) {
				r["kind"]  = "layer";
				r["layer"] = layer->id;
				r["name"]  = layer->name;
				r["via"]   = LayerReason(*layer, a_actor);
			} else {
				r["kind"] = "default";
			}
			return r;
		}

		// a_truth: also every single condition's result now ("truth", shaped like "conditions": true / false, null for a
		// disabled one, { "v": result, "c": [ ... ] } for AND / OR / XOR / PLAYER). Only asked for worn armor.
		nlohmann::json RulesJson(const std::vector<Definitions::Rule>& a_rules, RE::Actor* a_actor, bool a_truth = false)
		{
			auto list = nlohmann::json::array();
			for (const auto& rule : a_rules) {
				nlohmann::json r = nlohmann::json::object();
				r["id"]          = rule.id;
				r["comment"]     = rule.comment;
				r["effect"]      = rule.hide ? "hidden" : "visible";
				r["priority"]    = rule.priority;
				r["enabled"]     = rule.enabled;
				r["valid"]       = rule.conditions.valid;
				r["active"]      = rule.enabled && rule.conditions.Evaluate(a_actor);
				r["conditions"]  = rule.source;
				if (a_truth && rule.conditions.valid) {
					r["truth"] = rule.conditions.Truth(a_actor);
				}
				list.push_back(r);
			}
			return list;
		}

		bool s_menuEditor = false;  // the menu shows its editor page: the state also lists every worn item's shapes
		// 0.5.2: the same for another plugin's menu (the API). It says so every second and is forgotten after three, so
		// neither menu can switch the other one's editor off.
		std::chrono::steady_clock::time_point s_menuEditorOutside{};

		// 0.3.9: detected texture candidates are looked for only when the menu asks for one component
		// ("textureCandidates", sent when the player opens that component), never while building the state on opening.
		// Results are kept per component and per set of its shapes' own textures (another worn variant asks again), until
		// "Reload JSON files". The folder listings behind them are cached in Textures for the whole session.
		std::map<std::string, nlohmann::json> s_candidates;         // "<file>/<component>|<diffuse>|..." -> candidates
		std::set<std::string>                 s_candidateRequests;  // "<file>/<component>" asked for, not looked up yet

		// 0.3.9: definition file -> ticks until its pieces' state is written to the log (after the management switch)
		std::map<std::string, int> s_managedCheck;
		constexpr int              kManagedCheckTicks = 90;

		// 0.5.0: worn headgear components ("<file>/<component>") of one definition, or of every one ("")
		std::set<std::string> WornHeadgear(const std::string& a_file)
		{
			std::set<std::string> keys;
			auto*                 player = RE::PlayerCharacter::GetSingleton();
			if (!player || !player->Is3DLoaded()) {
				return keys;
			}
			for (const auto& piece : Gather(player)) {
				const auto* d = piece.definition ? piece.definition : piece.released;
				if (!d || !ForPlayer(*d) || (!a_file.empty() && d->file != a_file)) {
					continue;
				}
				const auto isSkin = [](RE::BSGeometry* a_geometry) { return IsSkin(ShaderOf(a_geometry)); };
				const bool item   = Definitions::IsHeadgear(piece.armor);
				const auto parts  = item ? std::set<int>{} : Definitions::HeadParts(*d, piece.geometries, piece.addon, isSkin);
				for (auto* geometry : piece.geometries) {
					const int index = d->ComponentFor(geometry->name.c_str(), isSkin(geometry), piece.addon);
					if (index >= 0 && (item || parts.contains(index))) {
						keys.insert(d->file + "/" + d->components[static_cast<std::size_t>(index)].id);
					}
				}
			}
			return keys;
		}

		// Headgear was switched on or off: these components start over, as with the management switch of a whole definition.
		// Off: the next tick gives back what OMR changed on them. On: their rules decide at once.
		void HeadgearSwitched(const std::set<std::string>& a_keys, bool a_on)
		{
			if (a_keys.empty()) {
				return;
			}
			const auto mine = [&](const std::string& a_key) { return a_keys.contains(a_key); };
			std::erase_if(s_undressEvents, [&](const UndressEvent& e) { return !e.keys.empty() && std::ranges::all_of(e.keys, mine); });
			for (auto& e : s_undressEvents) {
				std::erase_if(e.keys, mine);
			}
			if (!a_on) {
				s_guard.clear();  // another mod may hide them from now on: no longer kept shown
			}
			SessionForgetIf(mine);
			for (const auto& key : a_keys) {
				Drop::Shown(key);  // a pile of it in the hand / on the floor goes
				s_groups.erase(key);
				const auto file = FileOf(key);
				std::erase_if(s_equipWaiting, [&](const EquipChange& e) {
					return e.file == file && Definitions::IsHeadgear(RE::TESForm::LookupByID<RE::TESObjectARMO>(e.armor));
				});
				s_managedCheck[file] = kManagedCheckTicks;
				if (a_on) {
					s_managedOn.insert(file);
					s_manual.insert(file);
				}
			}
		}

		// "32, 37" from a mask whose bit 0 is slot 30
		std::string SlotText(std::uint32_t a_mask)
		{
			std::string text;
			for (std::uint32_t i = 0; i < 32; ++i) {
				if (a_mask & (1u << i)) {
					text += (text.empty() ? "" : ", ") + std::to_string(30 + i);
				}
			}
			return text;
		}

		nlohmann::json FormJson(const RE::TESForm* a_form)
		{
			const auto*    file = a_form->GetFile(0);
			nlohmann::json j    = nlohmann::json::object();
			j["plugin"]         = file ? std::string(file->fileName) : std::string();
			j["formID"]         = std::format("{:X}", a_form->GetLocalFormID());
			return j;
		}

		// The editor's raw material: every worn armor item (with or without a definition) and the shapes of its 3D.
		nlohmann::json EditorWorn(const std::vector<WornPiece>& a_worn)
		{
			auto                         list = nlohmann::json::array();
			std::vector<RE::TESObjectARMO*> order;
			std::map<RE::TESObjectARMO*, std::uint32_t>                             slots;
			std::map<RE::TESObjectARMO*, std::vector<std::pair<std::string, bool>>> shapes;
			for (const auto& piece : a_worn) {
				if (piece.firstPerson) {
					continue;
				}
				if (std::ranges::find(order, piece.armor) == order.end()) {
					order.push_back(piece.armor);
				}
				slots[piece.armor] |= piece.slots;
				auto& mine = shapes[piece.armor];
				for (auto* geometry : piece.geometries) {
					std::string name = geometry->name.c_str();
					if (!name.empty() && std::ranges::find_if(mine, [&](const auto& s) { return s.first == name; }) == mine.end()) {
						mine.emplace_back(std::move(name), IsSkin(ShaderOf(geometry)));
					}
				}
			}
			for (auto* armor : order) {
				auto j      = FormJson(armor);
				j["name"]   = armor->GetName();
				j["slots"]  = SlotText(slots[armor]);
				const auto* d = AnyDefinition(armor);
				j["file"]   = d ? d->file : std::string();
				auto& out   = j["shapes"] = nlohmann::json::array();
				for (const auto& [name, skin] : shapes[armor]) {
					nlohmann::json sh = nlohmann::json::object();
					sh["name"]        = name;
					sh["skin"]        = skin;
					out.push_back(sh);
				}
				list.push_back(j);
			}
			return list;
		}

		// what the shape names of the player's own body say (BodyChoice::Family); read in the game's update (it loads models),
		// shown by the menu, which may build its state on another thread
		std::mutex               s_ownBodyLock;
		std::vector<std::string> s_ownBody;
		const void*              s_ownBodyOf = nullptr;  // the skin they were read for

		void ReadOwnBody(RE::Actor* a_player)
		{
			const void* skin = a_player->GetSkin();
			if (skin == s_ownBodyOf) {
				return;
			}
			s_ownBodyOf = skin;
			std::vector<std::string> families;
			for (const auto& name : SkinRestore::OwnShapes(a_player)) {
				if (auto family = BodyChoice::Family(name); !family.empty() && std::ranges::find(families, family) == families.end()) {
					families.push_back(std::move(family));
				}
			}
			const std::scoped_lock lock(s_ownBodyLock);
			s_ownBody = std::move(families);
		}

		// 0.5.1, Body page: every worn item (with or without a definition) whose NIF brings body skin, and those shapes.
		nlohmann::json BuiltInBodies(const std::vector<WornPiece>& a_worn)
		{
			const auto add = [](nlohmann::json& a_list, const std::string& a_text) {
				if (!a_text.empty() && std::find(a_list.begin(), a_list.end(), nlohmann::json(a_text)) == a_list.end()) {
					a_list.push_back(a_text);
				}
			};
			auto out = nlohmann::json::object();
			{
				const std::scoped_lock lock(s_ownBodyLock);
				out["mine"] = s_ownBody;
			}
			std::vector<RE::TESObjectARMO*>                 order;
			std::map<RE::TESObjectARMO*, nlohmann::json>    items;
			std::map<RE::TESObjectARMO*, std::uint32_t>     slots;
			std::map<RE::TESObjectARMO*, std::set<std::string>> seen;
			for (const auto& piece : a_worn) {
				if (piece.firstPerson || !piece.hasSkin) {
					continue;
				}
				auto [it, added] = items.try_emplace(piece.armor);
				auto& item       = it->second;
				const auto choice = Bodies::For(piece.armor);
				if (added) {
					order.push_back(piece.armor);
					item           = FormJson(piece.armor);
					item["name"]   = piece.armor->GetName();
					item["body"]   = BodyChoice::ModeName(choice.mode);
					item["family"] = nlohmann::json::array();
					item["shapes"] = nlohmann::json::array();
				}
				slots[piece.armor] |= piece.slots;
				for (auto* geometry : piece.geometries) {
					const std::string name = geometry->name.c_str();
					if (!IsSkin(ShaderOf(geometry)) || !seen[piece.armor].insert(name).second) {
						continue;
					}
					add(item["family"], BodyChoice::Family(name));
					item["shapes"].push_back({ { "name", name }, { "hide", choice.hide.contains(name) }, { "drawn", !geometry->GetAppCulled() } });
				}
			}
			auto& list = out["list"] = nlohmann::json::array();
			for (auto* armor : order) {
				items[armor]["slots"] = SlotText(slots[armor]);
				list.push_back(std::move(items[armor]));
			}
			return out;
		}

		nlohmann::json MenuState(const std::vector<WornPiece>& a_worn, RE::Actor* a_actor)
		{
			nlohmann::json state = nlohmann::json::object();
			state["testMode"]    = Settings::Get().testHideAll;
			{
				// 0.3.9 menu, Settings area (read only): the global values from OpenMeshReplacer.ini as loaded
				const auto&    s = Settings::Get();
				nlohmann::json g = nlohmann::json::object();
				g["switchDelay"]         = s.switchDelay;
				g["fade"]                = s.fade;
				g["fadeInSeconds"]       = s.fadeInSeconds;
				g["fadeOutSeconds"]      = s.fadeOutSeconds;
				g["sneakDelay"]          = s.sneakDelay;
				g["firstPerson"]         = s.firstPerson;
				g["transitions"]         = s.transitions;
				g["effectScale"]         = s.effectScale;
				g["actorAnimations"]     = s.actorAnimations;
				g["textureSets"]         = s.textureSets;
				g["physics"]             = s.physics;
				g["bundles"]             = s.bundles;
				g["undress"]             = s.undress;
				g["undressAnimations"]   = s.undressAnimations;
				g["undressMotion"]       = s.undressMotion;  // 0.5.6
				g["undressDrops"]        = s.undressDrops;
				g["undressFrozenCopies"] = s.undressFrozenCopies;
				g["replaceArmorSkin"]    = s.replaceArmorSkin;
				g["writeTemplates"]      = s.writeTemplates;
				g["layerHotkeys"]        = s.layerHotkeys;
				g["manageHeadgear"]      = s.manageHeadgear;
				g["menuKey"]             = s.menuKey;
				g["resetKey"]            = s.resetKey;
				g["testHideAll"]         = s.testHideAll;
				g["doorWarning"]         = s.doorWarning;
				g["basketSpike"]         = s.basketSpike;
				g["basketScale"]         = s.basketScale;
				g["undressUndefined"]    = s.undressUndefined;  // after 0.5.1
				g["keepFiles"]           = s.keepFiles;
				g["keepKeywords"]        = s.keepKeywords;
			g["basketCarry"]         = s.basketCarry;  // 0.5.6
			g["realUndress"]         = s.realUndress;  // 0.5.3
			g["realUndressNpcs"]     = s.realUndressNpcs;  // 0.5.4
			g["realBlockWear"]       = s.realBlockWear;
			g["realKeepPieces"]      = s.realKeepPieces;  // 0.5.5
			g["wear"]                = s.wear;  // 0.5.7
			g["wearDurability"]      = s.wearDurability;
			g["wearStyle"]           = s.wearSimple ? 1 : 0;
			g["wearTearColour"]      = s.wearTear.Text();
			g["wearSimpleColour"]    = s.wearTowards.Text();
			g["wearTextureSize"]     = s.wearTextureSize;
			g["wearRecipes"]         = s.wearRecipes;
			g["wearMods"]            = s.wearMods;
			g["wearHoles"]           = s.wearHoles;
			g["wearKeepCovered"]     = s.wearKeepCovered;
				state["settings"]        = std::move(g);
			}
			state["hotkeys"]     = Settings::Get().layerHotkeys;
			state["body"]        = BonePose::BodyState();  // 0.4.2 Body page
			state["bodies"]      = BuiltInBodies(a_worn);  // 0.5.1 Body page
			state["underlayers"] = Underlayer::MenuState();  // Underlayers page
			state["actors"]      = Actors::MenuState();      // 0.4.5 Actors page
			state["wear"]        = WearDrive::MenuState();   // 0.5.7: the Wear page and the test panel
			state["real"]        = Real::MenuState();        // 0.5.3 Baskets page: what you really took off, and where it lies
			if (s_menuEditor || std::chrono::steady_clock::now() - s_menuEditorOutside < std::chrono::seconds(3)) {
				state["editorWorn"] = EditorWorn(a_worn);
			}
			auto& armors         = state["armors"] = nlohmann::json::array();
			for (const auto& definition : Definitions::All()) {  // every loaded definition, worn or not
				const auto* d = &definition;
				// the set as one unit: every worn item of this definition, and which components have shapes on them now
				std::vector<std::string> items;
				std::set<int>            present;
				std::set<int>            left, kept;  // 0.5.0: components on headgear left to other mods / on what OMR manages
				bool                     head = false;  // it has headgear (as far as the definition or what is worn now tells)
				std::map<int, std::vector<RE::BSGeometry*>> sample;  // worn, non-skin third-person shapes per component
				for (const auto& other : a_worn) {
					if ((other.definition != d && other.released != d) || other.firstPerson) {
						continue;
					}
					if (std::ranges::find(items, other.armor->GetName()) == items.end()) {
						items.emplace_back(other.armor->GetName());
					}
					// released although its management is on and it is the player's: headgear that is left alone
					const bool itemLeft = other.released == d && ForPlayer(*d);
					head = head || !Definitions::HeadParts(*d, other.geometries, other.addon, [](RE::BSGeometry* a_geometry) { return IsSkin(ShaderOf(a_geometry)); }).empty();
					for (auto* geometry : other.geometries) {
						const bool skinShape = IsSkin(ShaderOf(geometry));
						if (const int index = d->ComponentFor(geometry->name.c_str(), skinShape, other.addon); index >= 0) {
							present.insert(index);
							(itemLeft || other.leftAlone.contains(index) ? left : kept).insert(index);
							if (!skinShape) {
								sample[index].push_back(geometry);
							}
						}
					}
				}
				nlohmann::json a = nlohmann::json::object();
				a["file"]        = d->file;
				a["name"]        = d->name;
				a["items"]       = items;
				a["worn"]        = !items.empty();
				a["armorCount"]  = d->armors.size();
				a["editor"]      = d->editorMade;
				a["managed"]     = d->managed;                      // 0.3.9: false = the player switched OMR off for it (menu: "Enabled")
				a["appliesTo"]   = d->appliesTo == Definitions::AppliesTo::kPlayer ? "player" : d->appliesTo == Definitions::AppliesTo::kNpcs ? "npcs" : "all";  // 0.4.5
				a["priority"]    = d->priority;
				head = head || std::ranges::any_of(d->armors, [](const auto* a_armor) { return Definitions::IsHeadgear(a_armor); }) ||
				       std::ranges::any_of(d->components, [](const auto& a_component) { return a_component.coversHair == 1 || a_component.undressPart == "head"; });
				if (head || !d->headgear || d->headgearUser >= 0) {  // 0.5.0 "Helmets and hoods": this file's switch
					auto& h     = a["headgear"];
					h["author"] = d->headgear;
					h["user"]   = d->headgearUser;
					h["on"]     = d->headgearUser >= 0 ? d->headgearUser == 1 : d->headgear;  // without bManageHeadgear ("settings")
				}
				a["basketSize"]  = { { "author", d->basketSize }, { "user", d->basketSizeUser } };  // 0.5.1: 0 = not said
				if (d->undress.set) {  // 0.4.1: automatic undress (the author's "undress" block) and the player's switch
					auto& u      = a["autoUndress"];
					u["author"]  = d->undress.enabled;
					u["user"]    = d->undress.userEnabled;
					u["on"]      = d->undress.On();
				}
				{
					// 0.4.1 overlap status, read only: which enabled definition decides each of this one's armors
					// (Definitions::For = Reindex's choice: the highest "priority" among the enabled ones; on equal priority the
					// file that comes first by name). Nothing here changes that choice.
					int                                   used = 0;
					std::map<std::string, nlohmann::json> others;
					for (auto* armor : d->armors) {
						const auto* owner = Definitions::For(armor);
						if (owner == d) {
							++used;
						} else if (owner) {
							auto& o = others[owner->file];
							if (o.is_null()) {
								o = { { "file", owner->file }, { "name", owner->name }, { "priority", owner->priority }, { "count", 0 } };
							}
							o["count"] = o["count"].get<int>() + 1;
						}
					}
					a["usedFor"]     = used;  // armors this definition decides now
					auto& by         = a["overriddenBy"] = nlohmann::json::array();
					for (auto& [otherFile, o] : others) {
						by.push_back(std::move(o));
					}
				}
				if (!d->basket.empty()) {  // 0.5.1 Baskets page: the armour's own basket plan, and which profile you would get here
					const auto* now   = items.empty() ? nullptr : d->BasketProfileFor(a_actor);
					auto&       plans = a["basket"] = nlohmann::json::array();
					for (const auto& profile : d->basket) {
						const auto pick = [](const Definitions::BasketPick& a_pick) {
							return nlohmann::json{ { "set", a_pick.set }, { "parts", a_pick.parts }, { "layers", a_pick.layers }, { "components", a_pick.components } };
						};
						plans.push_back({ { "id", profile.id }, { "name", profile.name }, { "take", pick(profile.take) }, { "keep", pick(profile.keep) }, { "conditions", profile.conditions.items.size() },
							{ "valid", profile.conditions.valid }, { "now", now == &profile }, { "mode", profile.real ? "real" : "visual" }, { "npcMode", profile.realNpcs ? "real" : "visual" } });
					}
				}
				a["bundle"]      = Definitions::BundleState(*d);    // 0 none, 1 merged, 2 not merged (off at game start)
				auto& layers     = a["layers"] = nlohmann::json::array();
				for (const auto& layer : d->layers) {
					nlohmann::json l = nlohmann::json::object();
					l["id"]          = layer.id;
					l["name"]        = layer.name;
					l["order"]       = layer.order;
					l["visible"]     = LayerVisible(layer, a_actor);
					l["forced"]      = layer.forced;
					const auto hk    = s_layerOverride.find(layer.order);
					l["hotkey"]      = hk != s_layerOverride.end() ? nlohmann::json(hk->second) : nlohmann::json();
					l["rules"]       = RulesJson(layer.rules, a_actor, !items.empty() && ForPlayer(*d));
					l["reason"]      = ForPlayer(*d) ? LayerReason(layer, a_actor) : nlohmann::json{ { "kind", "unmanaged" } };
					layers.push_back(l);
				}
				auto& components = a["components"] = nlohmann::json::array();
				for (std::size_t ci = 0; ci < d->components.size(); ++ci) {
					const auto&    component = d->components[ci];
					nlohmann::json c         = nlohmann::json::object();
					c["id"]          = component.id;
					c["layer"]       = component.layer;
					c["followLayer"] = component.followLayer;
					c["forced"]      = component.forced;
					const auto key   = d->file + "/" + component.id;
					const auto it    = s_groups.find(key);
					const bool worn  = present.contains(static_cast<int>(ci));  // not s_groups alone: it outlives unequipped items
					const bool alone = left.contains(static_cast<int>(ci)) && !kept.contains(static_cast<int>(ci));
					c["worn"]        = worn;
					c["left"]        = alone;  // 0.5.0: worn headgear that is left to other mods
					c["visible"]     = !ForPlayer(*d) || alone ? true :  // management off: everything is as the game shows it
					                   (worn && it != s_groups.end()) ? it->second.targetVisible : ComponentVisible(*d, component, a_actor);
					c["fade"]        = (ForPlayer(*d) && !alone && worn && it != s_groups.end()) ? it->second.fade : 1.0f;
					// a switch waiting for its delay: seconds left (null when none, or only the short fSwitchDelay)
					if (worn && !alone && it != s_groups.end() && it->second.pending && it->second.pendingFor > Settings::Get().switchDelay) {
						c["pending"] = (std::max)(0.0f, it->second.pendingFor - it->second.pendingTime);
					} else {
						c["pending"] = nullptr;
					}
					c["shapes"]      = component.shapes.size();
					c["physics"]     = component.physicsFile;
					c["coversHair"]  = component.coversHair;
					if (component.bonePose.set) {  // 0.4.2: shown in the inspector ("Also"); read only
						const auto& p = component.bonePose;
						c["bonePose"] = std::format("{}: side {:.0f}, up {:.0f} over {} bone(s){}", p.chain, p.side, p.up, p.bones,
							p.perBone.empty() ? std::string() : std::format(", {} bone(s) of their own", p.perBone.size()));
					}
					c["manageSkin"]  = component.manageSkin;
					c["rules"]       = RulesJson(component.rules, a_actor, worn && ForPlayer(*d));
					c["reason"]      = alone ? nlohmann::json{ { "kind", "headgear" } } : ForPlayer(*d) ? ComponentReason(*d, component, a_actor) : nlohmann::json{ { "kind", "unmanaged" } };

					// texture sets: the author's / picked ones, which is used now, the shape's textures, detected ones
					nlohmann::json tex = nlohmann::json::object();
					const auto*    used = component.TextureSetFor(a_actor);
					tex["forced"]       = component.textureForced.empty() ? "auto" : component.textureForced;
					tex["active"]       = used ? used->id : std::string();
					auto& sets          = tex["sets"] = nlohmann::json::array();
					for (const auto& set : component.textureSets) {
						nlohmann::json s = nlohmann::json::object();
						s["id"]          = set.id;
						s["name"]        = set.name;
						s["auto"]        = set.automatic;
						s["default"]     = set.isDefault;
						s["user"]        = set.user;
						s["active"]      = used == &set;
						s["valid"]       = set.conditions.valid;
						s["conditions"]  = set.conditionsSource;
						sets.push_back(s);
					}
					tex["detect"] = component.detectTextures;
					// undress part (only when the definition has an "undress" block)
					if (d->undress.set) {
						const auto sit = sample.find(static_cast<int>(ci));
						c["undress"]   = UndressPart(component, sit != sample.end() ? sit->second : std::vector<RE::BSGeometry*>{}, 0);
					}
					if (const auto it = sample.find(static_cast<int>(ci)); worn && it != sample.end()) {
						// per shape: its diffuse now; detected name variants over all its shapes (only when detection is on)
						nlohmann::json               current = nlohmann::json::object();
						std::vector<Textures::Paths> originals;
						for (auto* geometry : it->second) {
							Textures::Paths now, own;
							if (Textures::Current(geometry, now) && Textures::Original(geometry, own)) {
								current[geometry->name.c_str()] = now[0];
								originals.push_back(own);
							}
						}
						tex["current"] = current;
						if (component.detectTextures) {
							std::string cacheKey = key;
							for (const auto& own : originals) {
								cacheKey += "|" + own[0];
							}
							auto cached = s_candidates.find(cacheKey);
							if (cached == s_candidates.end() && s_candidateRequests.erase(key)) {
								const auto start = std::chrono::steady_clock::now();
								cached = s_candidates.emplace(cacheKey, Textures::Variants(originals)).first;
								logger::info("[Textures] {}: {} detected texture candidate(s), looked up in {} ms", key, cached->second.size(),
									std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
							}
							tex["candidatesKnown"] = cached != s_candidates.end();  // false: not looked for yet (the page asks)
							if (cached != s_candidates.end()) {
								tex["candidates"] = cached->second;
							}
						}
					}
					c["textures"] = tex;
					components.push_back(c);
				}
				armors.push_back(a);
			}
			return state;
		}

		// Edits from the menu (an SKSE task; also while the game is paused). A reload only swaps the
		// definitions: the next Tick gathers the worn pieces again.
		nlohmann::json ApplyMenuCommands(const std::vector<nlohmann::json>& a_commands)
		{
			auto replies = nlohmann::json::array();
			for (const auto& c : a_commands) {
				if (Underlayer::MenuCommand(c, replies)) {
					continue;  // Underlayers page ("under..." commands): logged there
				}
				if (WearDrive::MenuCommand(c)) {
					continue;  // 0.5.7: the test panel; what it changes is logged where it is shown
				}
				if (Actors::MenuCommand(c, replies)) {
					continue;  // 0.4.5 Actors page ("actor..." commands): queued for the player's tick
				}
				const auto cmd   = c.value("cmd", std::string());
				const auto file  = c.value("file", std::string());
				// a string for most commands; a number from the Body page's sliders (0.4.2): c.value() with a string default
				// throws on a number
				const auto  v     = c.find("value");
				const auto value = v == c.end() ? std::string("auto") : v->is_string() ? v->get<std::string>() : v->dump();
				const int  force = value == "on" ? 1 : value == "off" ? 0 : -1;
				if (cmd == "layer") {
					Definitions::SetLayerForced(file, c.value("id", std::string()), force);
					s_manual.insert(file);  // the player's click: acts at once (also Auto, which hands back to the rules)
				} else if (cmd == "component") {
					Definitions::SetComponentForced(file, c.value("id", std::string()), force);
					s_manual.insert(file);
				} else if (cmd == "rule") {
					Definitions::SetRuleEnabled(file, c.value("rule", std::string()), c.value("enabled", true));
					s_manual.insert(file);
				} else if (cmd == "texture") {
					Definitions::SetTextureForced(file, c.value("id", std::string()), value);
				} else if (cmd == "textureCandidate") {
					Definitions::PickTextureCandidate(file, c.value("id", std::string()), c.value("candidate", nlohmann::json::object()));
				} else if (cmd == "managed") {
					// 0.3.9: OMR's management of one definition's armor on / off
					const bool  on = c.value("on", true);
					const auto* d  = Definitions::ByFileName(file);
					if (d && d->managed != on) {
						// its components start over. Off: nothing of it is stepped anymore, and the next tick gives back what
						// OMR changed on it. On: its rules decide at once, as for any click (no wait, no undress;
						// its worn components fade from shown, see s_managedOn).
						for (const auto& component : d->components) {
							const auto key = file + "/" + component.id;
							Drop::Shown(key);  // a pile of it in the hand / on the floor goes
							s_groups.erase(key);
						}
						std::erase_if(s_undressEvents, [&](const UndressEvent& e) { return e.file == file; });
						std::erase_if(s_equipWaiting, [&](const EquipChange& e) { return e.file == file; });
						SessionForget(file);  // 0.4.0: its components leave the undress session and redressing
						const auto note      = Definitions::SetManaged(file, on);
						s_managedCheck[file] = kManagedCheckTicks;
						if (on) {
							s_managedOn.insert(file);  // from "shown" to what the rules say: at once, with the fade
							s_manual.insert(file);
						}
						RE::DebugNotification(std::format("OMR: {} {}", d->name, on ? "enabled" : "disabled").c_str());
						nlohmann::json reply = nlohmann::json::object();
						reply["type"]        = "managed";
						reply["file"]        = file;
						reply["on"]          = on;
						reply["note"]        = note;
						replies.push_back(std::move(reply));
					}
				} else if (cmd == "headgear") {
					// 0.5.0: "Helmets and hoods" of one definition: on, off, or auto (the author's choice)
					if (const auto* d = Definitions::ByFileName(file)) {
						const bool before = Definitions::HeadgearManaged(*d);
						const auto keys   = WornHeadgear(file);
						Definitions::SetHeadgear(file, force);
						const bool now = Definitions::HeadgearManaged(*d);
						if (now != before) {
							HeadgearSwitched(keys, now);
							RE::DebugNotification(std::format("OMR: {}: helmets and hoods {}", d->name, now ? "managed" : "left to other mods").c_str());
						}
						nlohmann::json reply = nlohmann::json::object();
						reply["type"]        = "headgear";
						reply["file"]        = file;
						reply["on"]          = d->headgearUser >= 0 ? d->headgearUser == 1 : d->headgear;
						replies.push_back(std::move(reply));
					}
				} else if (cmd == "basketSize") {  // 0.5.1: how big its pieces lie in a basket (0: the author's file, or as it fits)
					if (const auto it = c.find("size"); it != c.end() && it->is_number()) {
						Definitions::SetBasketSize(file, it->get<float>());
						Drop::Rearrange();
					}
				} else if (cmd == "autoUndress") {
					// 0.4.1: the player's switch for this definition's automatic undress ("auto" = the author's choice)
					if (const auto* d = Definitions::ByFileName(file); d && d->undress.set) {
						Definitions::SetAutoUndress(file, force);
						const bool now = d->undress.On();
						if (!now) {  // what has not started yet does not start; a step already playing finishes
							std::erase_if(s_undressEvents, [&](const UndressEvent& e) { return e.file == file && e.phase == 0 && e.at > s_undressClock; });
						}
						RE::DebugNotification(std::format("OMR: {}: automatic undress {}", d->name, now ? "on" : "off").c_str());
						nlohmann::json reply = nlohmann::json::object();
						reply["type"]        = "autoUndress";
						reply["file"]        = file;
						reply["on"]          = now;
						replies.push_back(std::move(reply));
					}
				} else if (cmd == "setting") {
					// 0.4.1: a value of the Settings page, written into OpenMeshReplacer.ini (only these keys)
					struct Known
					{
						const char* ini;
						char        type;     // b bool, s seconds / number, k key code
						float       lo, hi;
						bool        restart;  // read at game start only
					};
					static constexpr Known kKnown[] = { { "fSwitchDelay", 's', 0.0f, 10.0f, false }, { "bFade", 'b', 0, 1, false },
						{ "fFadeInSeconds", 's', 0.0f, 10.0f, false }, { "fFadeOutSeconds", 's', 0.0f, 10.0f, false },
						{ "fSneakDelay", 's', 0.0f, 5.0f, false }, { "bFirstPerson", 'b', 0, 1, false }, { "bTransitions", 'b', 0, 1, false },
						{ "bTextureSets", 'b', 0, 1, false }, { "bEnabled", 'b', 0, 1, true }, { "bBundles", 'b', 0, 1, true },
						{ "bReplaceArmorSkin", 'b', 0, 1, false }, { "bUndress", 'b', 0, 1, false }, { "bUndressAnimations", 'b', 0, 1, false }, { "iUndressMotion", 'k', 0, 2, false },
						{ "bUndressDrops", 'b', 0, 1, false }, { "bUndressFrozenCopies", 'b', 0, 1, false }, { "bDoorWarning", 'b', 0, 1, true },
						{ "iMenuKey", 'k', 0, 255, true }, { "bLayerHotkeys", 'b', 0, 1, true }, { "iResetKey", 'k', 0, 255, true },
						{ "bWriteTemplates", 'b', 0, 1, false }, { "bTestHideAll", 'b', 0, 1, true }, { "bBasketSpike", 'b', 0, 1, true },
						{ "fBasketScale", 's', 0.5f, 3.0f, false }, { "bManageHeadgear", 'b', 0, 1, false },
						{ "fEffectScale", 's', 0.1f, 3.0f, false }, { "bActorAnimations", 'b', 0, 1, false },
						{ "bUndressUndefined", 'b', 0, 1, false }, { "bKeepFiles", 'b', 0, 1, true }, { "bKeepKeywords", 'b', 0, 1, true },
						{ "bBasketCarry", 'b', 0, 1, false }, { "bRealUndress", 'b', 0, 1, false }, { "bRealUndressNpcs", 'b', 0, 1, false }, { "bRealKeepPieces", 'b', 0, 1, false }, { "bRealBlockWear", 'b', 0, 1, false },
						{ "bWear", 'b', 0, 1, false }, { "iWearTextureSize", 'k', 512, 2048, false }, { "iWearStyle", 'k', 0, 1, false }, { "bWearDurability", 'b', 0, 1, false }, { "iWearRecipes", 'k', 0, 2, true }, { "bWearMods", 'b', 0, 1, false }, { "bWearHoles", 'b', 0, 1, false }, { "bWearKeepCovered", 'b', 0, 1, false } };
					const auto  key   = c.value("key", std::string());
					const Known* known = nullptr;
					for (const auto& k : kKnown) {
						if (key == k.ini) {
							known = &k;
						}
					}
					nlohmann::json reply = nlohmann::json::object();
					reply["type"]        = "setting";
					reply["key"]         = key;
					if (const auto* now = Settings::Get().ColourOf(key)) {  // 0.5.7: "auto" or a colour code
						auto colour = *now;
						if (colour.Set(value)) {
							reply["ok"]      = Settings::Get().Write(key, colour.Text());
							reply["value"]   = colour.Text();
							reply["restart"] = false;
						} else {
							reply["ok"]   = false;
							reply["note"] = "a colour code is six digits, 0 to 9 and A to F";
						}
					} else if (!known) {
						reply["ok"]   = false;
						reply["note"] = "not a setting the menu can change";
					} else {
						float number = 0.0f;
						try {
							number = std::stof(value);
						} catch (...) {
							number = value == "true" ? 1.0f : 0.0f;
						}
						number = std::clamp(number, known->lo, known->hi);
						const auto text = known->type == 's' ? std::format("{:.2f}", number) :
						                  std::to_string(static_cast<int>(std::lround(number)));
						const bool headgear = Settings::Get().manageHeadgear;
						reply["ok"]      = Settings::Get().Write(key, text);
						if (Settings::Get().manageHeadgear != headgear) {
							const auto            keys = WornHeadgear({});
							std::set<std::string> changed;  // not those whose own switch is off anyway
							for (const auto& k : keys) {
								if (const auto* d = Definitions::ByFileName(FileOf(k)); d && (d->headgearUser >= 0 ? d->headgearUser == 1 : d->headgear)) {
									changed.insert(k);
								}
							}
							Definitions::HeadgearSettingChanged();
							HeadgearSwitched(changed, !headgear);
						}
						reply["value"]   = text;
						reply["restart"] = known->restart;
					}
					replies.push_back(std::move(reply));
				} else if (cmd == "tail" || cmd == "tailBone" || cmd == "tailReset") {
					// 0.4.2 Body page: applied at once; a slider being dragged sends save=false (not logged, not written)
					replies.push_back(BonePose::ApplyBody(c));
					if (!c.value("save", true)) {
						continue;
					}
				} else if (cmd == "builtIn" || cmd == "builtInShape") {
					replies.push_back(Bodies::Apply(c));  // 0.5.1 Body page: the body an armour brings along
				} else if (cmd == "realBack") {  // 0.5.3: everything that was really taken off, wherever its basket is
					Real::Back(0, "asked for in the menu");
				} else if (cmd == "resetHotkeys") {
					s_layerOverride.clear();
					s_manualAll = true;
				} else if (cmd == "textureCandidates") {
					// looked up by the state push that follows this command (it has the worn shapes); answered there
					s_candidateRequests.insert(file + "/" + c.value("id", std::string()));
					continue;  // not logged: one per component opened
				} else if (cmd == "reload") {
					Definitions::Load();
					WearRules::Load();
					Keeper::Load();
					s_keepSaid.clear();
					Bodies::Load();
					Underlayer::DefinitionsChanged();  // 0.4.5: a definition's own "underlayers"
					Textures::ClearCandidateCache();
					s_candidates.clear();
					s_candidateRequests.clear();
					RE::DebugNotification("OMR: definitions reloaded");
				} else if (cmd == "editorMode") {
					if (c.value("source", std::string()) == "external") {
						if (c.value("on", false)) {
							s_menuEditorOutside = std::chrono::steady_clock::now();
						}
					} else {
						s_menuEditor = c.value("on", false);
					}
					continue;  // not logged: sent on every page switch
				} else if (cmd == "editorCatalog") {
					auto reply    = Conditions::Catalogue();
					reply["type"] = "catalog";
					replies.push_back(std::move(reply));
					continue;
				} else if (cmd == "editorPlugin") {
					// every named armor of one plugin (variants that share the worn item's shape names)
					const auto     plugin = c.value("plugin", std::string());
					nlohmann::json reply  = nlohmann::json::object();
					reply["type"]         = "pluginArmors";
					reply["plugin"]       = plugin;
					auto& list            = reply["armors"] = nlohmann::json::array();
					if (auto* data = RE::TESDataHandler::GetSingleton()) {
						for (auto* armor : data->GetFormArray<RE::TESObjectARMO>()) {
							const auto* modFile = armor ? armor->GetFile(0) : nullptr;
							const char* name    = armor ? armor->GetName() : nullptr;
							if (!modFile || !name || !*name || _stricmp(modFile->fileName, plugin.c_str()) != 0) {
								continue;
							}
							auto j     = FormJson(armor);
							j["name"]  = name;
							const auto* d = AnyDefinition(armor);
							j["file"]  = d ? d->file : std::string();
							list.push_back(j);
							if (list.size() >= 500) {
								break;
							}
						}
					}
					replies.push_back(std::move(reply));
				} else if (cmd == "editorOpen") {
					nlohmann::json reply = nlohmann::json::object(), doc;
					std::string    error;
					reply["type"]        = "doc";
					reply["file"]        = file;
					reply["ok"]          = Definitions::ReadRaw(file, doc, error);
					reply["error"]       = error;
					reply["doc"]         = doc;
					reply["copy"]        = c.value("copy", false);
					replies.push_back(std::move(reply));
				} else if (cmd == "editorSave") {
					nlohmann::json reply = nlohmann::json::object();
					std::string    error, saved = file;
					const bool     ok = Definitions::SaveAuthored(saved, c.value("doc", nlohmann::json()), error);
					reply["type"]     = "saved";
					reply["ok"]       = ok;
					reply["file"]     = ok ? saved : file;
					reply["error"]    = error;
					if (ok) {
						Definitions::Load();
						Underlayer::DefinitionsChanged();
						Textures::ClearCandidateCache();
						reply["loaded"]  = Definitions::ByFileName(saved) != nullptr;
						reply["invalid"] = Definitions::InvalidRules(saved);
						RE::DebugNotification(std::format("OMR: {} saved", saved).c_str());
					}
					replies.push_back(std::move(reply));
					logger::info("[Menu] editorSave {} -> {}{}", file, ok ? "written" : "refused: ", error);
					continue;  // the whole document is not dumped into the log
				}
				logger::info("[Menu] {}", c.dump());
			}
			return replies;
		}

		// ── test mode (0.1): every worn armor, sheathed / sneaking ──────────────────────────────────────────────────
		// Diagnostics, once per worn set: every biped slot with 3D, and every shape under the armor pieces.
		void DumpOnce(RE::Actor* a_actor)
		{
			static std::vector<RE::NiAVObject*> s_lastRoots;
			std::vector<RE::NiAVObject*>        roots;
			auto*                               skin  = a_actor->GetSkin();
			const auto*                         race  = a_actor->GetRace();
			auto*                               rskin = race ? race->skin : nullptr;
			const auto&                         biped = a_actor->GetBiped(false);
			if (!biped) {
				return;
			}
			for (auto& object : biped->objects) {
				if (object.partClone) {
					roots.push_back(object.partClone.get());
				}
			}
			if (roots == s_lastRoots) {
				return;
			}
			s_lastRoots = roots;

			logger::info("[Dump] third-person biped (skin {:08X}, race skin {:08X}):", skin ? skin->GetFormID() : 0u,
				rskin ? rskin->GetFormID() : 0u);
			std::vector<RE::NiAVObject*> done;
			for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal; ++slot) {
				auto& object = biped->objects[slot];
				if (!object.partClone) {
					continue;
				}
				auto*       armor = object.item ? object.item->As<RE::TESObjectARMO>() : nullptr;
				const char* role  = !object.item ? "no item" : !armor ? "not armor" : (armor == skin || armor == rskin) ? "SKIN (kept)" : "armor";
				auto*       root  = object.partClone.get();
				const bool  again = std::ranges::find(done, root) != done.end();
				logger::info("[Dump]  biped {:2} item {:08X} '{}' addon {:08X} root '{}' -> {}{}", slot,
					object.item ? object.item->GetFormID() : 0u, object.item ? object.item->GetName() : "",
					object.addon ? object.addon->GetFormID() : 0u, root->name.c_str(), role, again ? " (same 3D as above)" : "");
				if (again || !armor || armor == skin || armor == rskin) {
					continue;
				}
				done.push_back(root);
				RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geometry) {
					auto*       shader  = ShaderOf(a_geometry);
					auto*       ls      = shader ? netimmerse_cast<RE::BSLightingShaderProperty*>(shader) : nullptr;
					const int   feature = (ls && ls->material) ? static_cast<int>(ls->material->GetFeature()) : -1;
					logger::info("[Dump]     shape '{}' shader {} feature {} skinned {} culled {} -> {}", a_geometry->name.c_str(),
						ShaderKind(shader), feature, a_geometry->GetGeometryRuntimeData().skinInstance ? "yes" : "no",
						a_geometry->GetAppCulled() && !s_culled.contains(a_geometry), IsSkin(shader) ? "kept (skin)" : "hidden");
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
		}

		bool WantHidden(RE::PlayerCharacter* a_player, float a_delta)
		{
			const auto& settings = Settings::Get();
			const auto* state    = a_player->AsActorState();
			const auto  weapon   = state ? state->GetWeaponState() : RE::WEAPON_STATE::kSheathed;
			const bool  drawn    = weapon == RE::WEAPON_STATE::kWantToDraw || weapon == RE::WEAPON_STATE::kDrawing ||
			                       weapon == RE::WEAPON_STATE::kDrawn;

			const bool sneaking = a_player->IsSneaking();
			if (sneaking != s_sneakLatch) {
				s_sneakTimer += a_delta;
				if (s_snap || s_sneakTimer >= settings.sneakDelay) {
					s_sneakLatch = sneaking;
					s_sneakTimer = 0.0f;
				}
			} else {
				s_sneakTimer = 0.0f;
			}

			const bool wanted = (settings.hideWhenSheathed && !drawn) || (settings.hideWhenSneaking && s_sneakLatch);
			if (wanted != s_lastWanted) {
				logger::info("[ArmorFade] armor {} (weapon {}, sneaking {})", wanted ? "hiding" : "showing",
					drawn ? "drawn" : "sheathed", s_sneakLatch);
				s_lastWanted = wanted;
				if (wanted) {
					DumpOnce(a_player);
				}
			}
			return wanted;
		}


		// ── 0.5.3 real undressing (omr/Real) ──────────────────────────────────────────────────────────────────────────────
		// a component leaves the visual session (not its pile)
		void RealForget(const std::string& a_key)
		{
			s_keptOff.erase(a_key);
			s_basket.placeOf.erase(a_key);
			s_session.partOf.erase(a_key);
			std::erase(s_session.keys, a_key);
			s_groups.erase(a_key);  // (worn again one day, it starts from what the rules say, without a fade)
		}

		// the pile of what is still off after a cell change or a load: the items' ground models
		void RealPiles(RE::Actor* a_player, float a_delta)
		{
			s_pileIn -= a_delta;
			if (s_pileIn > 0.0f || !s_undressEvents.empty() || !s_redressSteps.empty() || !s_realWanted.empty()) {
				return;
			}
			s_pileIn = 0.5f;
			for (const auto& item : Real::In(0)) {
				RE::NiPoint3 at;
				if (s_pileFailed.contains(item.serial) || Real::Waiting(item.item) || PileWhere(item.keys, at)) {
					continue;
				}
				auto* basket = BasketSpike::RefOf(item.basket);
				if (!basket || !basket->Get3D() || !a_player->Is3DLoaded()) {
					continue;
				}
				auto*             armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(item.item);
				const auto        model = GroundModelOf(armor, a_player);
				const auto*       d     = armor ? Definitions::For(armor) : nullptr;
				Drop::TakeRequest request;
				request.keys     = { Real::PileKey(item.serial) };
				request.part     = item.part;
				request.file     = d ? d->file : std::string();
				request.toBasket = true;
				if (!model.empty()) {
					request.models = { model };
				}
				const int id = model.empty() ? -1 : Drop::Take(a_player, request);
				if (id < 0) {
					s_pileFailed.insert(item.serial);
					logger::info("[Real] {:08X} has no ground model that could be shown in the basket; it lies there unseen.", item.item);
					continue;
				}
				Drop::DropInto(a_player, id, basket, true);
			}
		}

		// Every tick, with this tick's groups. When the undress sequence into the basket has ended: unequip each item of which
		// everything is in the basket. An item with something still on stays equipped (only its pieces are visually off).
		template <class Groups>
		void UpdateReal(RE::Actor* a_player, float a_delta, const Groups& a_groups)
		{
			const auto& settings = Settings::Get();
			if (!s_realWanted.empty() && s_basketCapture.empty() && s_undressEvents.empty() && s_undressClock >= s_undressEnd) {
				for (auto it = s_realWanted.begin(); it != s_realWanted.end();) {
					const auto               id = *it;
					std::vector<std::string> keys;
					std::string              on, part;
					bool                     fading = false;
					std::vector<std::string> kept;  // 0.5.5: seen, but a "keep" names it
					for (const auto& [key, group] : a_groups) {
						if (std::ranges::find(group.armors, id) == group.armors.end()) {
							continue;
						}
						if (!s_keptOff.contains(key)) {
							const auto st = s_groups.find(key);
							if (st == s_groups.end() || st->second.targetVisible || st->second.fade > 0.0f) {
								if (settings.realKeepPieces && group.component && s_realKeep.contains(key)) {
									kept.push_back(group.component->id);
									continue;
								}
								on = key;  // shown: the item is needed
								break;
							}
							continue;  // hidden by its own rule or choice: it does not hold the item, and is no matter of the basket
						}
						if (const auto st = s_groups.find(key); st != s_groups.end() && st->second.fade > 0.0f) {
							fading = true;
						}
						keys.push_back(key);
						if (const auto p = s_session.partOf.find(key); p != s_session.partOf.end() && (part.empty() || p->second == "top")) {
							part = p->second;
						}
					}
					if (on.empty() && fading) {
						++it;
						continue;  // a moment more
					}
					auto*       armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(id);
					if (std::string no; on.empty() && !kept.empty() && !keys.empty() && !Underlayer::CanKeep(a_player, armor, kept, no)) {
						on = std::format("{} ({})", kept.front(), no);
					}
					std::string why   = !on.empty() ? on + " of it is still on" : keys.empty() ? std::string("it is not worn any more") : std::string();
					if (why.empty() && Real::TakeOff(a_player, armor, s_basket.id, part.empty() ? std::string(Claims::PartOf(Compat::SlotMask(armor))) : part, keys, kept, why)) {
						s_realGone.insert(keys.begin(), keys.end());
					} else {
						logger::info("[Real] '{}' {:08X} stays equipped, what came off is only visual: {}.", armor && armor->GetName() ? armor->GetName() : "?", id, why);
						if (!on.empty() && armor) {
							RE::DebugNotification(std::format("OMR: {} stays equipped: a part of it is still on.", armor->GetName()).c_str());
						}
					}
					it = s_realWanted.erase(it);
				}
			}
			// unequipped, and its shapes are gone: the ledger has it from here on
			for (auto it = s_realGone.begin(); it != s_realGone.end();) {
				if (a_groups.contains(*it)) {
					++it;
				} else {
					RealForget(*it);
					it = s_realGone.erase(it);
				}
			}
			for (const auto& key : Real::Update(a_player, a_delta)) {  // worn again, sold, given back
				s_realGone.erase(key);
				if (!Real::IsPileKey(key)) {
					s_keptOff.erase(key);
					s_basket.placeOf.erase(key);
					std::erase(s_session.keys, key);
				}
				Drop::Shown(key);
			}
			RealPiles(a_player, a_delta);
		}

		// Tells scripts (mod events, IsUndressed) about the player's basket, like an NPC's.
		void TellScripts()
		{
			const auto real   = Real::In(0);
			const bool held   = !s_basket.placeOf.empty() || !real.empty();
			const auto basket = !s_basket.placeOf.empty() ? s_basket.id : !real.empty() ? real.front().basket : s_toldBasket;
			const bool isReal = !real.empty() || !s_realWanted.empty();
			const auto tell   = [&](const char* a_event, Told a_now) {
				s_told       = a_now;
				s_toldBasket = basket;
				s_toldReal   = held ? isReal : s_toldReal;
				Actors::PlayerUndress(a_event, a_now != Told::kDressed, basket, s_toldReal);
			};
			if (std::exchange(s_toldLoaded, false) && held) {
				tell(nullptr, Told::kUndressed);
				return;
			}
			if (!held) {
				if (s_told != Told::kDressed) {
					if (s_told != Told::kDressing) {
						tell("OMR_RedressStart", Told::kDressing);  // (at once: a cell change, everything back)
					}
					tell("OMR_Redressed", Told::kDressed);
				}
				return;
			}
			if (s_told == Told::kDressed) {
				tell("OMR_UndressStart", Told::kUndressing);
			} else if (s_told == Told::kUndressing && s_undressEvents.empty() && s_undressClock >= s_undressEnd && s_realWanted.empty() &&
					   std::ranges::none_of(real, [](const Real::Item& a_item) { return Real::Waiting(a_item.item); })) {
				tell("OMR_Undressed", Told::kUndressed);
			} else if (s_told == Told::kUndressed && !s_redressSteps.empty()) {
				tell("OMR_RedressStart", Told::kDressing);
			} else if (s_told == Told::kDressing && s_redressSteps.empty()) {
				tell(nullptr, Told::kUndressed);  // another basket still holds something
			}
		}

		// ── per frame ───────────────────────────────────────────────────────────────────────────────────────────────
		void Tick(RE::PlayerCharacter* a_player, float a_delta)
		{
			const auto& settings = Settings::Get();
			const float delta    = std::clamp(a_delta, 0.0f, 0.1f);

			// after 0.5.1, items without a definition in the basket: new ones get their component before anything of this
			// tick points into that definition; and when nothing of it is off any more, it is emptied again
			if (!s_implicitPending.empty()) {
				for (const auto id : s_implicitPending) {
					ImplicitAdd(RE::TESForm::LookupByID<RE::TESObjectARMO>(id));
				}
				s_implicitPending.clear();
				s_implicitOn = !s_implicit.components.empty();
			} else if (s_implicitOn && !ImplicitInUse()) {
				ImplicitEnd("nothing of them is off any more");
			}

			auto worn = Gather(a_player);
			HandleHotkeys(worn, a_player);
			UpdateRedress(a_player, delta);  // before the groups: a step that is due shows its components this tick

			// groups: component key -> its shapes (third and first person)
			struct Group
			{
				std::vector<RE::BSGeometry*> geometries;
				bool                         wantVisible = true;
				bool                         coversHair  = false;  // "coversHair", or its shapes sit on 31 / 41
				const Definitions::Transition* show      = nullptr;  // component -> layer -> definition "onShow"
				const Definitions::Transition* hide      = nullptr;  // ... "onHide"
				std::string                  file;                   // its definition file (equip transitions)
				std::vector<RE::FormID>      armors;                 // worn items with shapes in it
				std::uint32_t                slots = 0;              // biped slots of the pieces its shapes are on
				std::vector<RE::BSGeometry*> thirdPerson;            // its third-person, non-skin shapes (undress drops)
				const Definitions::Component* component  = nullptr;  // texture sets, delays (JSON mode)
				const Definitions::Definition* definition = nullptr;
			};
			std::map<std::string, Group>                  groups;
			std::unordered_map<RE::BSGeometry*, std::string> groupOf;
			std::vector<bool>                             pieceFullyManaged(worn.size(), false);
			std::vector<std::set<int>>                    pieceComponents(worn.size());  // components with shapes on it

			if (settings.testHideAll) {
				const bool wanted = WantHidden(a_player, delta);
				auto&      group  = groups["*test*"];
				group.wantVisible = !wanted;
				for (std::size_t i = 0; i < worn.size(); ++i) {
					for (auto* geometry : worn[i].geometries) {
						if (!IsSkin(ShaderOf(geometry))) {
							group.geometries.push_back(geometry);
							groupOf[geometry] = "*test*";
						}
					}
					pieceFullyManaged[i] = true;
				}
				if (!s_loggedShape && !worn.empty() && wanted) {
					logger::info("[ArmorFade] test mode: {} armor piece(s) on the player.", worn.size());
					s_loggedShape = true;
				}
			} else {
				static std::set<RE::NiAVObject*> s_reportedRoots;
				for (std::size_t i = 0; i < worn.size(); ++i) {
					auto& piece = worn[i];
					if (!piece.definition) {
						if (settings.writeTemplates && !piece.firstPerson && !piece.released) {
							std::vector<Definitions::TemplateShape> shapes;
							for (auto* geometry : piece.geometries) {
								Definitions::TemplateShape shape{ geometry->name.c_str(), IsSkin(ShaderOf(geometry)), {} };
								(void)Textures::Current(geometry, shape.textures);
								shapes.push_back(std::move(shape));
							}
							Definitions::WriteTemplate(piece.armor, shapes);
						}
						continue;
					}
					std::uint32_t      managed = 0;
					std::vector<std::string> unmanaged;
					for (auto* geometry : piece.geometries) {
						// body skin inside the armor: only a component with "manageSkin": true takes it
						const bool skinShape = IsSkin(ShaderOf(geometry));
						const int  index     = piece.definition->ComponentFor(geometry->name.c_str(), skinShape, piece.addon);
						if (skinShape && index < 0) {
							continue;
						}
						if (piece.leftAlone.contains(index)) {
							continue;  // 0.5.0: a hood left to other mods; what OMR had changed on it is given back below
						}
						if (index < 0) {
							unmanaged.emplace_back(geometry->name.c_str());
							continue;
						}
						const auto& component = piece.definition->components[index];
						const auto  key       = piece.definition->file + "/" + component.id;
						auto&       group     = groups[key];
						group.geometries.push_back(geometry);
						if (!piece.firstPerson && !skinShape) {
							group.thirdPerson.push_back(geometry);
						}
						group.wantVisible = ComponentVisible(*piece.definition, component, a_player);
						group.coversHair  = group.coversHair || CoversHair(component, geometry);
						group.show        = piece.definition->TransitionFor(component, true);
						group.hide        = piece.definition->TransitionFor(component, false);
						group.file        = piece.definition->file;
						group.component   = &component;
						group.definition  = piece.definition;
						group.slots      |= piece.slots;
						if (std::ranges::find(group.armors, piece.armor->GetFormID()) == group.armors.end()) {
							group.armors.push_back(piece.armor->GetFormID());
						}
						groupOf[geometry] = key;
						pieceComponents[i].insert(index);
						++managed;
					}
					pieceFullyManaged[i] = managed > 0 && unmanaged.empty();
					if (!piece.firstPerson && s_reportedRoots.insert(piece.root).second) {
						logger::info("[ArmorFade] '{}' ({}): {} shape(s) managed{}{}{}", piece.armor->GetName(),
							piece.definition->file, managed, unmanaged.empty() ? "" : ", not in any component: ",
							[&] {
								std::string list;
								for (const auto& n : unmanaged) {
									list += (list.empty() ? "" : ", ") + n;
								}
								return list;
							}(),
							// after 0.4.4: it was put on while the player was not updated (a pausing menu)
							s_sinceTick > 0.25f ? std::format("; first seen {:.1f} s after the player's last update", s_sinceTick) : std::string());
					}
				}
			}

			// 0.3.9: shapes of worn pieces that no component manages now but that still carry something of OMR's (its
			// management was switched off, or its definition / component is gone after "Reload JSON files"): given back at
			// once, whatever the other armors are doing. Until 0.3.8 they stayed as they were until every managed armor was
			// fully shown, and their textures never went back. Piece roots, skin and hair follow below as for any armor
			// without a definition; physics files in Physics::Update.
			if (!settings.testHideAll) {
				for (const auto& piece : worn) {
					std::size_t shown = 0, fades = 0, textures = 0;
					const bool  headgear = !piece.leftAlone.empty() || (piece.released && ForPlayer(*piece.released));  // left to other mods
					for (auto* geometry : piece.geometries) {
						if (groupOf.contains(geometry)) {
							continue;
						}
						if (const auto it = s_culled.find(geometry); it != s_culled.end()) {
							geometry->SetAppCulled(false);
							s_culled.erase(it);
							if (!headgear) {  // (not guarded: the other mod may want to hide it)
								Guard(geometry);
							}
							++shown;
						}
						if (auto* alpha = Compat::AlphaProperty(geometry); alpha && s_alpha.contains(alpha)) {
							RestoreAlpha(geometry);
							++fades;
						}
						// material alpha: only on a piece with nothing managed (a managed shape may share the material and be
						// mid-fade; ApplyGroup keeps that one right)
						auto* shader = ShaderOf(geometry);
						if (piece.definition && (piece.leftAlone.empty() || !shader || std::ranges::any_of(groupOf, [&](const auto& g) {
								auto* other = ShaderOf(g.first);
								return other && other->material == shader->material;
							}))) {
							shader = nullptr;
						}
						if (shader && shader->material) {
							if (const auto it = s_touched.find(shader->material);
								it != s_touched.end() && shader->QMaterialAlpha() != it->second.original) {
								it->second.owner->SetMaterialAlpha(it->second.original);
								++fades;
							}
						}
						if (Textures::Held(geometry)) {  // after the alpha: the texture swap copies the material as it is
							Textures::Apply(geometry, nullptr);
							++textures;
						}
					}
					if (shown || fades || textures) {
						logger::info("[Managed] '{}'{}: given back {} hidden shape(s), {} fade(s), {} texture set(s) ({}).",
							piece.armor->GetName(), piece.firstPerson ? " (first person)" : "", shown, fades, textures,
							headgear         ? std::format("helmets and hoods of {} are left to other mods", piece.definition ? piece.definition->file : piece.released->file) :
							piece.released   ? (piece.released->managed ? std::format("{} is for other actors only (\"appliesTo\": \"npcs\")", piece.released->file) :
							                                              std::format("management of {} is off", piece.released->file)) :
							piece.definition ? std::format("no component of {} has these shapes now", piece.definition->file) :
							                   std::string("no definition manages it now"));
					}
				}
			}

			// transitions: cooldowns, then equip / unequip events of definition armor
			for (auto it = s_artCooldown.begin(); it != s_artCooldown.end();) {
				it->second -= delta;
				it = it->second <= 0.0f ? s_artCooldown.erase(it) : std::next(it);
			}
			{
				std::vector<EquipChange> changes;
				{
					std::scoped_lock lock(s_equipLock);
					changes.swap(s_equipQueue);
				}
				for (auto& change : changes) {
					if (s_snap || settings.testHideAll || !settings.transitions) {
						continue;  // loading a save re-equips everything: no portal
					}
					if (change.equipped) {
						s_equipWaiting.push_back(std::move(change));
					} else if (const auto* d = Definitions::ByFileName(change.file); d && d->transitions.onUnequip.set) {
						// the engine has already removed the 3D: the portal plays, the armor is gone at once
						PlayTransition(a_player, d->transitions.onUnequip, std::format("{} unequipped", change.file));
					}
				}
			}
			// onEquip: once the armor's 3D is there, its shown components start hidden and appear inside the portal
			for (auto it = s_equipWaiting.begin(); it != s_equipWaiting.end();) {
				const auto* d      = Definitions::ByFileName(it->file);
				bool        found = false, anyVisible = false;
				for (auto& [key, group] : groups) {
					// only the components of the item just equipped (the rest of a worn set keeps its state)
					if (group.file != it->file || group.geometries.empty() ||
						std::ranges::find(group.armors, it->armor) == group.armors.end()) {
						continue;
					}
					found      = true;
					auto& state = s_groups[key];
					state.seen          = true;  // no snap to visible on the first evaluation
					state.pending       = false;
					state.targetVisible = group.wantVisible;
					if (group.wantVisible && d) {
						anyVisible = true;
						state.fade = 0.0f;
						BeginTransition(state, &d->transitions.onEquip, true);
					} else {
						state.fade = 0.0f;  // equipped while its rules hide it: stays hidden, no fade-out from an old state
						state.hold = 0.0f;
					}
				}
				if (found || !d || (it->age += delta) > kEquipWait) {
					if (found && anyVisible) {
						PlayTransition(a_player, d->transitions.onEquip, std::format("{} equipped", it->file));
					}
					it = s_equipWaiting.erase(it);
				} else {
					++it;
				}
			}

			// 0.4.1 basket: the anchored basket was activated (UseBasket) or is gone (BasketGone)
			if (s_basketGone) {
				s_basketGone = false;
				if (!s_basket.placeOf.empty()) {
					RE::DebugNotification("OMR: the basket is gone. Getting dressed.");
					StartRedress(s_basket.id);
				}
			}
			UpdateReal(a_player, delta, groups);
			if (s_basketRequested && s_implicitWait > 0) {
				--s_implicitWait;  // the items without a definition have their component since this tick: planned on the next
			} else if (s_basketRequested) {
				s_basketRequested = false;
				const auto ref    = s_basketRequest.get();
				auto*      basket = ref.get();
				s_basketRequest   = {};
				// in third person the player turns to the basket (the clips play where the player faces)
				const auto face = [&]() {
					auto* camera = RE::PlayerCamera::GetSingleton();
					if (!basket || (camera && camera->IsInFirstPerson())) {
						return;
					}
					const auto to = basket->GetPosition() - a_player->GetPosition();
					if (to.x * to.x + to.y * to.y > 1.0f) {
						a_player->SetHeading(std::atan2(to.x, to.y));
					}
				};
				if (!basket || !basket->Get3D()) {
					logger::info("[Basket] activated, but the basket has no 3D now; nothing done");
				} else if (!s_redressSteps.empty() || !s_undressEvents.empty() || s_undressClock < s_undressEnd) {
					RE::DebugNotification("OMR: wait until the last step has finished.");
					logger::info("[Basket] activated while an undress or redress sequence runs; nothing done");
				} else if (!s_basket.placeOf.empty() && s_basket.id != basket->GetFormID()) {
					RE::DebugNotification("OMR: your clothes are in another basket.");
					logger::info("[Basket] activated {:08X}, but the pieces lie in {:08X}; nothing done", basket->GetFormID(), s_basket.id);
				} else if (!s_basket.placeOf.empty() || Real::Holds(basket->GetFormID())) {
					if (!s_realWanted.empty() || std::ranges::any_of(Real::In(basket->GetFormID()), [](const Real::Item& a_item) { return Real::Waiting(a_item.item); })) {
						RE::DebugNotification("OMR: wait until the last step has finished.");
						logger::info("[Basket] activated while items are being unequipped; nothing done");
					} else {
						logger::info("[Basket] {:08X} holds {} piece(s) and {} unequipped item(s): getting dressed from it", basket->GetFormID(), s_basket.placeOf.size(),
							Real::In(basket->GetFormID()).size());
						face();
						StartRedress(basket->GetFormID());
					}
				} else if (a_player->IsInCombat()) {
					RE::DebugNotification("OMR: not in combat.");
					logger::info("[Basket] activated in combat; nothing done");
				} else if (const auto fresh = [&] {
							   // after 0.5.1: worn items without a definition that can come off and have no component yet
							   std::vector<RE::FormID> ids;
							   for (const auto& piece : worn) {
								   const auto id = piece.armor->GetFormID();
								   if (!piece.firstPerson && !piece.definition && !piece.released && !s_implicitArmors.contains(id) &&
									   std::ranges::find(ids, id) == ids.end() && ImplicitEligible(piece.armor)) {
									   ids.push_back(id);
								   }
							   }
							   return ids;
						   }();
						   !fresh.empty()) {
					// they get their component at the start of the next tick and are stepped once in it; the tick after
					// that plans the basket with them (the request is kept until then)
					s_implicitPending = fresh;
					s_implicitWait    = 1;
					s_basketRequest   = basket->GetHandle();
					s_basketRequested = true;
					logger::info("[Basket] {:08X}: {} worn item(s) without a definition; they are taken as whole items (bUndressUndefined).", basket->GetFormID(), fresh.size());
				} else if (Carry::Come(a_player, basket) == Carry::Way::kWalking) {
					// 0.5.6: up to the basket first; planned when the player stands there
					s_basketRequest   = basket->GetHandle();
					s_basketRequested = true;
				} else {
					Carry::Anew(a_player);
					s_basket     = {};
					s_basket.ref = basket->GetHandle();
					s_basket.id  = basket->GetFormID();
					// what can come off: shown, managed, not the player's Always show / hide, not "undress": false, with shapes
					std::map<const Definitions::Definition*, std::map<std::string, std::vector<std::string>>> plan;
					// each definition's "basket" profile that applies here (first match; none: everything)
					std::map<const Definitions::Definition*, const Definitions::BasketProfile*> profileOf;
					std::string profiles;
					// 0.5.3: what is really unequipped afterwards: 1 all of it, 0 nothing, -1 what the armour's own profile says
					const int             mode = settings.realUndress ? Actors::PlayerMode(basket, a_player) : 0;
					std::set<std::string> realKeys;
					// 0.5.1: a config picked for this basket (Baskets page), or one for every basket, goes before the armours' profiles
					const auto config = Actors::TakesFor(basket, a_player);
					if (config) {
						profiles = std::format("config '{}': comes off: {}", config->name, Baskets::Describe(config->what));
					}
					for (const auto& [key, group] : groups) {
						if (!group.definition || !group.component || group.thirdPerson.empty() || group.component->forced >= 0 ||
							!group.wantVisible || s_keptOff.contains(key)) {
							continue;
						}
						const auto st = s_groups.find(key);
						if (st == s_groups.end() || !st->second.seen || !st->second.targetVisible || st->second.fade <= 0.0f) {
							continue;  // hidden, or on its way off
						}
						const auto part = UndressPart(*group.component, group.geometries, group.slots);
						if (part == "none") {
							continue;
						}
						if ((config && config->what.keep.Names(group.component->layer, group.component->id, part, group.slots)) ||
							!Keeper::Unit(group.component->layer, group.component->id, part, true).empty()) {
							s_realKeep.insert(key);
						}
						if (config && !config->what.Takes(group.component->layer, group.component->id, part, group.slots)) {
							continue;  // the config keeps it on
						}
						// the keep list (omr/Keep.h): a component, its layer or its part, or a whole worn item with shapes in it
						if (auto why = Keeper::Unit(group.component->layer, group.component->id, part, true); !why.empty() ||
							std::ranges::any_of(group.armors, [&](RE::FormID a_id) {
								why = Keeper::Item(RE::TESForm::LookupByID<RE::TESObjectARMO>(a_id), true);
								return !why.empty();
							})) {
							if (s_keepSaid.insert(key).second) {
								logger::info("[Basket] {} stays on: the keep list, {}", key, why);
							}
							continue;
						}
						auto [pf, added] = profileOf.try_emplace(group.definition, nullptr);
						if (added && !config) {
							pf->second = group.definition->BasketProfileFor(a_player);
							profiles += std::format("{}{}: {}", profiles.empty() ? "" : ", ", group.definition->file,
								pf->second ? std::format("profile '{}' ({})", pf->second->id, pf->second->name) :
								group.definition->basket.empty() ? std::string("no \"basket\" profiles: everything") :
								                                   std::string("no profile applies here: everything"));
						}
						if (const auto* profile = pf->second) {
							if (profile->keep.set && BasketPickHas(profile->keep, *group.component, part)) {
								s_realKeep.insert(key);
							}
							if ((profile->take.set && !BasketPickHas(profile->take, *group.component, part)) ||
								(profile->keep.set && BasketPickHas(profile->keep, *group.component, part))) {
								continue;  // this profile keeps it on
							}
						}
						plan[group.definition][part].push_back(key);
						if (mode > 0 || (mode < 0 && pf->second && pf->second->real)) {
							realKeys.insert(key);
						}
					}
					if (!profiles.empty()) {
						logger::info("[Basket] {}", profiles);
					}
					// in the order the steps will come; more than the basket takes: that step stays on
					std::vector<int> used;
					std::size_t      taken = 0, left = 0;
					std::string      list;
					for (const auto& [definition, part] : StepOrder(plan)) {
						{
							const auto& parts = plan.at(definition);
							const auto& keys  = parts.at(part);
							const int   place = PickBasketPlace(used);
							if (place < 0) {
								left += keys.size();
								logger::info("[Basket] {} '{}': no place left in the basket; {} piece(s) stay on", definition->file, part,
									keys.size());
								continue;
							}
							for (const auto& key : keys) {
								s_basket.placeOf[key] = place;
								s_keptOff.insert(key);
								s_basketCapture.insert(key);
								groups[key].wantVisible = false;
								if (realKeys.contains(key)) {
									s_realWanted.insert(groups[key].armors.begin(), groups[key].armors.end());
								}
								++taken;
							}
							list += std::format("{}{} '{}' ({}) -> place {}", list.empty() ? "" : ", ", definition->file, part, keys.size(), place);
						}
					}
					if (!taken) {
						RE::DebugNotification(left ? "OMR: the basket is full." : "OMR: nothing to take off.");
						logger::info("[Basket] {:08X}: nothing to take off ({} piece(s) without a place)", s_basket.id, left);
					} else {
						std::string named = config ? config->name : std::string();  // else the profile's name when one definition has one (the common case)
						for (const auto& [d, p] : profileOf) {
							if (p) {
								named = named.empty() ? p->name : named;
							}
						}
						RE::DebugNotification(std::format("OMR: undressing into the basket{}{}.", named.empty() ? "" : " (" + named + ")",
							left ? std::format(", {} piece(s) stay on: it is full", left) : std::string())
								.c_str());
						logger::info("[Basket] {:08X}: undressing {} piece(s) into it: {}", s_basket.id, taken, list);
						face();
					}
				}
			}

			// undress: components turning hidden this tick, per definition and part
			std::map<const Definitions::Definition*, std::map<std::string, std::vector<std::string>>> undressBatch;

			// step and apply every group
			for (auto& [key, group] : groups) {
				auto& state      = s_groups[key];
				if (!s_snap && !state.seen && s_managedOn.contains(group.file)) {
					state.seen          = true;  // management switched on: it was shown until now
					state.targetVisible = true;
					state.fade          = 1.0f;
				}
				const bool before = state.targetVisible;
				const bool first  = !state.seen;
				if (s_snap) {
					state.seen = false;  // after a load: jump to the state
				}
				// the player's own click (menu, hotkey): no wait and no undress sequence for this definition's switches now
				const bool manual = !s_snap && (s_manualAll || s_manual.contains(group.file));
				// 0.4.1: planned into the basket this tick: no wait, and an undress step whatever "undress" says
				const bool toBasket = !s_snap && !s_basketCapture.empty() && s_basketCapture.contains(key);
				const bool redressNow = !s_snap && !s_redressShownNow.empty() && s_redressShownNow.contains(key);
				// "delays": only looked up while a switch is waiting (conditions are evaluated then, not every frame)
				float waitFor = -1.0f;
				if (!manual && !toBasket && !redressNow && group.definition && group.component && !s_snap && state.seen &&
					group.wantVisible != state.targetVisible) {
					if (const auto* delay = group.definition->DelayFor(*group.component, group.wantVisible, a_player)) {
						waitFor = delay->seconds;
						if (!state.pending && delay->seconds > settings.switchDelay) {
							logger::info("[ArmorFade] {}: waits {:.1f}s before turning {}{}{}", key, delay->seconds,
								group.wantVisible ? "visible" : "hidden", delay->comment.empty() ? "" : " - ", delay->comment);
						}
					}
				}
				const float fadeBefore = state.fade;
				const bool  switched   = StepGroup(state, group.wantVisible, delta, group.show, group.hide, waitFor, manual || toBasket || redressNow);
				// undress: a shown component turning hidden while the definition's "undress" applies waits for its step
				// (never for the player's own click)
				bool undressing = false;
				if (switched && !s_snap && !state.targetVisible && fadeBefore > 0.0f && group.definition && group.component &&
					(toBasket || (!manual && settings.undress && UndressActive(*group.definition, a_player)))) {
					auto part = UndressPart(*group.component, group.geometries, group.slots);
					if (part != "none") {
						state.fade = fadeBefore;
						state.hold = 1.0e6f;  // set to its step's time below, this tick
						undressBatch[group.definition][part].push_back(key);
						undressing = true;
					}
				}
				if (!first && before != state.targetVisible) {
					logger::info("[ArmorFade] {} -> {}{}", key, state.targetVisible ? "visible" : "hidden",
						manual && switched ? " (the player's click: no wait, no undress sequence)" : "");
				}
				if (switched && state.targetVisible) {
					Drop::Shown(key);  // shown again: its pile on the floor goes
				}
				if (switched && !s_snap && !undressing && !(redressNow && state.targetVisible)) {
					if (const auto* t = state.targetVisible ? group.show : group.hide) {
						PlayTransition(a_player, *t, std::format("{} {}", key, state.targetVisible ? "shown" : "hidden"));
					}
				}
				ApplyGroup(group.geometries, state.fade, state.dissolve);

				// texture set: changed only while the component is fully shown or fully hidden (a new material copies the
				// current material alpha, so never in the middle of a fade)
				if (settings.textureSets && group.component && (state.fade <= 0.0f || state.fade >= 1.0f)) {
					const auto* wanted = group.component->TextureSetFor(a_player);
					for (auto* geometry : group.geometries) {
						if (IsSkin(ShaderOf(geometry))) {
							continue;  // body skin keeps its tint material
						}
						Textures::Apply(geometry, group.component->ForShape(wanted, geometry->name.c_str()));
					}
				}
			}
			s_snap      = false;
			s_manualAll = false;  // the clicks have been acted on
			s_manual.clear();
			s_redressShownNow.clear();
			s_managedOn.clear();
			Textures::Prune();
			std::vector<RE::TESObjectARMO*> items;
			for (const auto& piece : worn) {
				items.push_back(piece.armor);
			}
			if (WearDrive::Tick(a_player, delta, items) || s_wearShown) {  // 0.5.7: worn textures, on what is shown and not fading
				std::vector<WearLook::Shape> shapes;
				for (const auto& piece : worn) {
					for (auto* geometry : piece.geometries) {
						auto* shader = ShaderOf(geometry);
						if (!shader || !shader->material || IsSkin(shader) || geometry->GetAppCulled() || s_alpha.contains(Compat::AlphaProperty(geometry))) {
							continue;
						}
						const auto faded = s_touched.find(shader->material);
						if (faded == s_touched.end() || shader->QMaterialAlpha() >= faded->second.original) {
							const auto is = WearDrive::Of(piece.armor);
							shapes.push_back({ geometry, piece.armor, settings.wear ? is.damage : 0.0f, is.pattern, piece.firstPerson });
						}
					}
				}
				s_wearShown = WearLook::Update(a_player, shapes);
			}
			WearLook::Tidy();

			// undress: queue this tick's parts as steps after anything still queued, in the definition's part order
			for (const auto& [definition, part] : StepOrder(undressBatch)) {
				// a part named only on a component comes after the listed ones; a part with nothing turning hidden now (e.g.
				// the head is already hidden) has no step
				{
					const auto& parts = undressBatch.at(definition);
					const auto it = parts.find(part);
					// a definition without "undress" (0.4.1 basket only) and a part named only on a component: the defaults
					const auto  found = definition->undress.steps.find(part);
					const auto  step  = found != definition->undress.steps.end() ? found->second : Definitions::DefaultUndressStep(part);
					// after 0.5.1: an outfit in one item, without a definition, that also covers the feet: the boots clip
					// plays first, then the whole item comes off with the top (nothing is taken in that first step)
					if (definition == &s_implicit && part == "top" && !parts.contains("feet") && settings.undressAnimations &&
						!(RE::PlayerCamera::GetSingleton() && RE::PlayerCamera::GetSingleton()->IsInFirstPerson()) &&
						std::ranges::any_of(it->second, [&](const std::string& a_key) {
							const auto g = groups.find(a_key);
							return g != groups.end() && ((g->second.slots & Claims::kFeetSlots) || std::ranges::any_of(g->second.armors, [](RE::FormID a_id) {
								const auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(a_id);
								return armor && (Compat::SlotMask(armor) & Claims::kFeetSlots);
							}));
						})) {
						const auto   feet  = Definitions::DefaultUndressStep("feet");
						const float  at    = (std::max)(s_undressClock, s_undressEnd);
						UndressEvent first{ at, feet.event, "feet", it->second };
						first.file     = definition->file;
						first.animOnly = true;
						first.end      = at + feet.duration;
						s_undressEvents.push_back(std::move(first));
						s_undressEnd = at + feet.duration;
						logger::info("[Undress] {}: step 'feet' at +{:.1f}s (the boots clip only: the outfit is one item and comes off with the top)",
							definition->file, at - s_undressClock);
					}
					const float start = (std::max)(s_undressClock, s_undressEnd);
					for (const auto& key : it->second) {
						auto& state       = s_groups[key];
						state.hold        = start - s_undressClock + step.take;
						state.fadeSeconds = step.fade;
						state.dissolve    = false;
						SessionAdd(a_player, key, part);
					}
					UndressEvent ev{ start, step.event, part, it->second };
					ev.take = start + step.take;
					ev.drop = start + (step.drop >= step.take ? step.drop : step.take + 0.45f);
					ev.end  = start + step.duration;
					ev.file = definition->file;
					for (const auto& key : it->second) {
						if (const auto p = s_basket.placeOf.find(key); p != s_basket.placeOf.end() && s_basketCapture.contains(key)) {
							ev.place  = p->second;
							ev.basket = s_basket.ref;
						}
					}
					const int place = ev.place;
					s_undressEvents.push_back(std::move(ev));
					s_undressEnd = start + step.duration;
					logger::info("[Undress] {}: step '{}' at +{:.1f}s ({} component(s){}{}){}", definition->file, part,
						start - s_undressClock, it->second.size(), step.event.empty() ? ", fade only" : ", event ", step.event,
						place >= 0 ? std::format(", into the basket (place {})", place) : std::string());
				}
			}
			if (!s_basketCapture.empty()) {
				for (const auto& key : s_basketCapture) {
					if (!s_session.partOf.contains(key)) {
						logger::info("[Basket] {} did not turn hidden as planned; it stays hidden without a piece in the basket", key);
					}
				}
				s_basketCapture.clear();
			}
			Carry::Update(delta);
			Drop::Update(a_player, delta);
			if (!s_behaviorReported && settings.undress && settings.undressAnimations) {
				ReportBehavior(a_player);
			}
			// undress: start each step's animation when its time comes (if its components are still on their way off)
			if (!s_undressEvents.empty() || s_undressClock < s_undressEnd) {  // runs until the last step has ended
				s_undressClock += delta;
				// 0.3.7 drops: the step's pieces in the hand at "take", on the floor at "drop" (only after its animation played)
				const auto takeStep = [&](const UndressEvent& a_ev) -> int {
					Drop::TakeRequest request;
					request.part = a_ev.part;
					request.keys = a_ev.keys;
					request.file = a_ev.file;
					request.toBasket = a_ev.place >= 0;
					const auto inStep = [&](const std::string& a_key) {
						return std::ranges::find(a_ev.keys, a_key) != a_ev.keys.end();
					};
					// an item is taken whole when every present component with its shapes is in this step or already off
					const auto whole = [&](RE::FormID a_armor) {
						return std::ranges::all_of(groups, [&](const auto& a_kv) {
							if (std::ranges::find(a_kv.second.armors, a_armor) == a_kv.second.armors.end() || inStep(a_kv.first)) {
								return true;
							}
							const auto& st = s_groups[a_kv.first];
							return !st.targetVisible && st.fade <= 0.0f;
						});
					};
					const auto modelOf = [&](RE::FormID a_armor) { return GroundModelOf(RE::TESForm::LookupByID<RE::TESObjectARMO>(a_armor), a_player); };
					std::vector<std::string> models;
					const auto addModel = [&](const std::string& a_path) {
						if (std::ranges::find(models, a_path) == models.end()) {
							models.push_back(a_path);
						}
					};
					for (const auto& key : a_ev.keys) {
						const auto g = groups.find(key);
						if (g == groups.end()) {
							continue;
						}
						const auto& group = g->second;
						if (group.component && !group.component->groundModel.empty()) {
							addModel(group.component->groundModel);
							continue;
						}
						std::vector<std::string> own;
						bool                     items = !group.armors.empty();
						for (const auto id : group.armors) {
							auto path = whole(id) ? modelOf(id) : std::string();
							if (path.empty()) {
								items = false;
								break;
							}
							own.push_back(std::move(path));
						}
						if (items) {
							for (const auto& path : own) {
								addModel(path);
							}
						} else if (settings.undressFrozenCopies || a_ev.place >= 0) {  // the basket always gets a piece
							request.freeze.insert(request.freeze.end(), group.thirdPerson.begin(), group.thirdPerson.end());
						}
					}
					request.models = std::move(models);
					if (request.freeze.empty() && request.models.empty()) {
						return -1;
					}
					const int id = Drop::Take(a_player, request);
					if (id >= 0) {
						// the worn piece goes at once: the one in the hand stands for it now
						for (const auto& key : a_ev.keys) {
							auto& st = s_groups[key];
							st.fade  = 0.0f;
							st.hold  = 0.0f;
							if (const auto g = groups.find(key); g != groups.end()) {
								ApplyGroup(g->second.geometries, 0.0f);
							}
						}
					}
					return id;
				};
				for (auto it = s_undressEvents.begin(); it != s_undressEvents.end();) {
					if (it->phase == 0) {
						if (it->at > s_undressClock) {
							++it;
							continue;
						}
						const bool stillDue = std::ranges::any_of(it->keys, [](const std::string& k) {
							const auto& st = s_groups[k];
							return !st.targetVisible && st.fade > 0.0f;
						});
						auto* camera = RE::PlayerCamera::GetSingleton();
						if (stillDue && !it->event.empty() && settings.undressAnimations && !(camera && camera->IsInFirstPerson())) {
							if (Carry::Play(a_player, it->event) != Carry::Played::kNo) {
								s_undressAnimated = true;
								it->animated      = true;
							} else {
								if (s_undressWarned.insert(it->event).second) {
									const int has = BehaviorHasEvent(a_player, it->event);
									if (has == 0) {
										logger::info("[Undress] '{}' is not in the player's behavior: Pandora (Nemesis / FNIS) "
													 "has not been run with the OMR animations mod enabled. The step fades only.",
											it->event);
									} else {
										logger::info("[Undress] '{}' is in the behavior, but the player could not play it now "
													 "(moving, sitting, swimming, mounted, in a menu, or another animation "
													 "running). The step fades only.",
											it->event);
									}
								}
							}
						}
						if (it->animOnly || (it->place < 0 && (!it->animated || !settings.undressDrops))) {
							it = s_undressEvents.erase(it);
							continue;
						}
						if (it->place >= 0 && !it->animated) {
							it->drop = it->take;  // 0.4.1 basket, no clip: from the body straight into the basket at "take"
						}
						it->phase = 1;
					}
					if (it->phase == 1) {
						if (it->take > s_undressClock) {
							++it;
							continue;
						}
						it->dropId = takeStep(*it);
						if (it->dropId < 0) {
							it = s_undressEvents.erase(it);
							continue;
						}
						it->phase = 2;
						// 0.5.6: the hands carry it to the basket and lay it down
						if (float let = 0.0f, next = 0.0f; it->place >= 0 && Carry::Begin(a_player, it->dropId, it->basket.get().get(), it->part, let, next)) {
							it->drop = s_undressClock + let;
							if (const float longer = s_undressClock + next - it->end; longer > 0.0f) {
								const float from = it->end;
								it->end += longer;
								UndressLater(from, longer);
							}
						}
					}
					if (it->drop > s_undressClock) {
						++it;
						continue;
					}
					if (it->place >= 0) {
						const auto basket = it->basket.get();
						Drop::DropInto(a_player, it->dropId, basket.get());
						Carry::LetGo(a_player);
					} else {
						Drop::Drop(a_player, it->dropId);
					}
					it = s_undressEvents.erase(it);
				}
				if (s_undressEvents.empty() && s_undressClock >= s_undressEnd) {
					s_undressClock = s_undressEnd = 0.0f;
					if (s_undressAnimated) {
						// a play-once FNIS clip holds its state after it ends: back to the normal idle / movement
						s_undressAnimated = false;
						if (Carry::EndPremade(a_player)) {
							a_player->NotifyAnimationGraph("IdleForceDefaultState");
						}
					}
				}
			}

			s_basketHeld = s_basket.placeOf.empty() ? 0 : s_basket.id;
			TellScripts();

			// hair: hidden while a hair-covering component is fully there, shown while it is hidden, waiting for its portal
			// or fading (HairCover.h: no bald head in between)
			HairCover::Timing cover;
			for (const auto& [key, group] : groups) {
				if (group.coversHair && !group.geometries.empty()) {
					const auto& state = s_groups[key];
					cover.Add({ state.targetVisible, state.fade });
				}
			}
			// a worn item OMR does not manage (a real helmet) holds the hair slot: the hair stays the game's business
			constexpr std::uint32_t kHairSlots = (1u << 1) | (1u << 11);  // slots 31, 41
			const bool foreignCover = std::ranges::any_of(worn, [&](const WornPiece& w) {
				return !w.firstPerson && !w.definition && (w.slots & kHairSlots);
			});
			// what is worn now: SetHair puts a hair partition back to "off" only while one of these still covers it
			std::uint32_t wornSlots = 0;
			for (const auto& w : worn) {
				if (!w.firstPerson) {
					wornSlots |= w.slots;
				}
			}
			const bool hairGame = !cover.Worn() || foreignCover;
			s_hairHidden        = !hairGame && cover.Hide(s_hairHidden);
			SkinRestore::SetHair(a_player, hairGame     ? SkinRestore::Hair::kGame :
			                               s_hairHidden ? SkinRestore::Hair::kHide :
			                                              SkinRestore::Hair::kShow, wornSlots);

			// per piece: hidden (all managed shapes hidden or fading) / fully culled
			std::vector<SkinRestore::Piece> skinPieces;
			for (std::size_t i = 0; i < worn.size(); ++i) {
				const auto& piece   = worn[i];
				bool        hidden  = pieceFullyManaged[i];
				bool        allZero = pieceFullyManaged[i] && piece.leftAlone.empty();  // a hood left alone stays: so does its root
				bool        anyOff  = false;  // 0.4.1: some managed shape of it is off (only sheer ones may stay shown)
				bool        seen    = false;
				for (auto* geometry : piece.geometries) {
					const auto it = groupOf.find(geometry);
					if (it == groupOf.end()) {
						continue;
					}
					const auto& state = s_groups[it->second];
					// still fully shown while waiting to go (undress step, hideAt): the skin under it is not needed yet
					const bool  shown = state.fade >= 1.0f && (state.targetVisible || state.hold > 0.0f);
					const auto  g     = groups.find(it->second);
					const bool  sheer = shown && g != groups.end() && g->second.component && !CoversBody(*g->second.component, geometry);
					hidden            = hidden && (!shown || sheer);
					anyOff            = anyOff || !shown;
					seen              = true;
					allZero           = allZero && state.fade <= 0.0f;
				}
				hidden = hidden && (anyOff || !seen);  // every shape shown (sheer or not): worn as it is, nothing to restore
				// piece roots: culled only while fully hidden, only those that were visible, and never a piece that
				// carries the body skin (the cuirass root also holds the body shown under the armor)
				const bool ours = s_culledRoots.contains(piece.root);
				if (allZero && !piece.hasSkin && !ours && !piece.root->GetAppCulled()) {
					piece.root->SetAppCulled(true);
					s_culledRoots.emplace(piece.root, RE::NiPointer<RE::NiAVObject>(piece.root));
				} else if (!allZero && ours) {
					piece.root->SetAppCulled(false);
					s_culledRoots.erase(piece.root);
					if (!(piece.released && ForPlayer(*piece.released))) {  // (headgear left to other mods is not guarded)
						Guard(piece.root);
					}
				}
				if (!piece.firstPerson) {
					const bool replaceSkin = !piece.definition ||
					                         (piece.definition->replaceArmorSkin && !piece.definition->managesSkin);
					skinPieces.push_back({ piece.armor, piece.hasSkin, piece.root, hidden, piece.slots, replaceSkin, Bodies::For(piece.armor) });
				}
			}
			SkinRestore::Update(a_player, skinPieces);
			if (Menu::IsOpen()) {
				ReadOwnBody(a_player);  // for the Body page
			}

			// per-component physics files: per addon, the shown component with "physics" and the highest priority
			std::vector<Physics::Want> wants;
			for (std::size_t i = 0; i < worn.size(); ++i) {
				const auto& piece = worn[i];
				if (piece.firstPerson || !piece.definition) {
					continue;
				}
				Physics::Want want{ piece.root, piece.addon, piece.armor };
				bool          has = false;
				for (const int index : pieceComponents[i]) {  // ascending: file order, so ties keep the first
					const auto& component = piece.definition->components[index];
					if (component.physicsFile.empty()) {
						continue;
					}
					has               = true;
					const auto& state = s_groups[piece.definition->file + "/" + component.id];
					const bool  shown = state.targetVisible || state.fade > 0.0f;  // fading in or out counts
					if (shown && (!want.any || component.physicsPriority > want.priority)) {
						want.any       = true;
						want.file      = component.physicsFile;
						want.component = component.id;
						want.priority  = component.physicsPriority;
					}
				}
				if (has) {
					wants.push_back(std::move(want));
				}
			}
			std::vector<RE::NiAVObject*> wornRoots;  // listed or not: an addon no longer listed gets its own file back
			for (const auto& piece : worn) {
				if (!piece.firstPerson) {
					wornRoots.push_back(piece.root);
				}
			}
			// 0.4.2 bone poses: per piece, the shown component with "bonePose" and the highest priority (ties: the first)
			std::vector<BonePose::Want>   poses;
			std::vector<Physics::Rebuild> rebuilds;
			for (std::size_t i = 0; i < worn.size(); ++i) {
				const auto& piece = worn[i];
				if (piece.firstPerson || !piece.definition) {
					continue;
				}
				const Definitions::Component* best = nullptr;
				bool                          has  = false;
				for (const int index : pieceComponents[i]) {
					const auto& component = piece.definition->components[index];
					if (!component.bonePose.set) {
						continue;
					}
					has               = true;
					const auto& state = s_groups[piece.definition->file + "/" + component.id];
					const bool  shown = state.targetVisible || state.fade > 0.0f;
					if (shown && (!best || component.bonePose.priority > best->bonePose.priority)) {
						best = &component;
					}
				}
				if (has) {
					poses.push_back({ piece.root, piece.addon, piece.armor, &piece.geometries, best ? &best->bonePose : nullptr,
						best ? best->id : std::string() });
				}
			}
			{
				std::vector<RE::NiAVObject*> posed;
				for (const auto& p : poses) {
					posed.push_back(p.root);
				}
				BonePose::UpdateBody(a_player, posed, rebuilds);  // 0.4.2 Body page (no definition needed)
			}
			BonePose::Update(poses, wornRoots, rebuilds);
			Physics::Update(a_player, wants, wornRoots, rebuilds);

			// 0.3.9: a moment after the management switch was used, what the armor's pieces look like now (for the log)
			for (auto it = s_managedCheck.begin(); it != s_managedCheck.end();) {
				if (--it->second > 0) {
					++it;
					continue;
				}
				bool any = false;
				for (const auto& piece : worn) {
					const auto* d = piece.definition ? piece.definition : piece.released;
					if (!d || d->file != it->first || piece.firstPerson) {
						continue;
					}
					any = true;
					std::size_t hidden = 0, ours = 0, textures = 0, fades = 0;
					for (auto* geometry : piece.geometries) {
						if (geometry->GetAppCulled()) {
							++hidden;
						}
						if (s_culled.contains(geometry)) {
							++ours;
						}
						if (Textures::Held(geometry)) {
							++textures;
						}
						auto* shader = ShaderOf(geometry);
						if (const auto t = (shader && shader->material) ? s_touched.find(shader->material) : s_touched.end();
							t != s_touched.end() && shader->QMaterialAlpha() != t->second.original) {
							++fades;
						}
					}
					logger::info("[Managed] check {} ({}): '{}' addon {:08X}: {} shape(s), hidden now {} (by OMR {}), OMR texture "
								 "sets {}, unfinished fades {}, piece root {}, physics: {}.",
						d->file, piece.released && ForPlayer(*d) ? "headgear left to other mods" : ForPlayer(*d) ? "managed" : d->managed ? "for other actors only" : "management off", piece.armor->GetName(),
						piece.addon ? piece.addon->GetFormID() : 0u, piece.geometries.size(), hidden, ours, textures, fades,
						piece.root->GetAppCulled() ? (s_culledRoots.contains(piece.root) ? "hidden by OMR" : "hidden, not by OMR") :
						                             "shown",
						Physics::Current(piece.root));
					if (piece.addon) {
						Physics::Report(a_player, piece.addon, piece.armor);  // Faster HDT-SMP's own answer, a moment later
					}
				}
				logger::info("[Managed] check {}: {}; skin / hair help of OMR {} for the whole character.", it->first,
					any ? "worn" : "not worn now", SkinRestore::IsActive() ? "is active" : "is not active");
				it = s_managedCheck.erase(it);
			}

			// after something was shown again: it must stay shown
			if (!s_guard.empty()) {
				for (auto& object : s_guard) {
					if (object && object->GetAppCulled() && !s_culled.contains(static_cast<RE::BSGeometry*>(object.get())) &&
						!s_culledRoots.contains(object.get())) {
						object->SetAppCulled(false);
						logger::info("[ArmorFade] '{}' was culled again by something else after it was shown; shown",
							object->name.c_str());
					}
				}
				s_guardTimer -= delta;
				if (s_guardTimer <= 0.0f) {
					s_guard.clear();
				}
			}

			// everything fully visible: let go of what we still hold
			const bool allVisible = std::ranges::all_of(groups, [&](const auto& g) {
				const auto& state = s_groups[g.first];
				return state.targetVisible && state.fade >= 1.0f;
			});
			if (allVisible && (!s_culled.empty() || !s_touched.empty() || !s_culledRoots.empty())) {
				ReleaseAll();
				s_loggedShape = false;
			}
		}

		// ── while a menu pauses the game (after 0.4.4) ─────────────────────────────────────────────────────────────
		// PlayerCharacter::Update is not called while a pausing menu is open (inventory, favourites, a message box), but
		// the engine still puts newly equipped armor on the player: the character behind the inventory changes. Until
		// the menu closed, OMR saw none of it, so shapes of hidden components were drawn for as long as the menu stayed
		// open, and underlayers waited as long.
		//
		// A small thread notices that the player's update has stopped and asks for PausedPass as an SKSE task, at most one
		// at a time. The task runs where the engine runs its own queued scene changes. It does three things and no more:
		//   - shapes that arrived while paused, of components that were hidden before (or never seen) and whose rules
		//     still hide them, are culled at once (ApplyGroup with 0, as Tick does on the first tick it sees them);
		//   - the hair comes back when the hood over it was taken off;
		//   - Underlayer::Tick, so an underlayer is put on, taken off or made again behind the menu.
		// Everything else waits for the game to run again, as before: fades, delays, the equip portal (shown components
		// stay as the engine shows them until then), undress steps, skin under hidden pieces, physics files, textures.
		constexpr std::int64_t    kPausedAfterMs = 100;  // no player update for this long: asked for
		constexpr auto            kPausedPump    = std::chrono::milliseconds(33);
		std::atomic<std::int64_t> s_lastTickMs{ 0 };     // steady clock at the last PlayerCharacter::Update (0: none yet)
		std::atomic<bool>         s_pausedQueued{ false };
		std::mutex                s_tickLock;            // Tick and PausedPass never run into each other

		std::int64_t NowMs()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		void HideArrivals(RE::PlayerCharacter* a_player)
		{
			const auto                   worn = Gather(a_player);
			std::map<std::string, bool>  shownBy;  // component key -> what its rules say now
			std::vector<RE::BSGeometry*> hide;
			std::string                  names;
			for (const auto& piece : worn) {
				if (!piece.definition || s_managedOn.contains(piece.definition->file)) {
					continue;  // (management switched on a moment ago: Tick fades those out)
				}
				std::size_t count = 0;
				for (auto* geometry : piece.geometries) {
					if (geometry->GetAppCulled()) {
						continue;  // hidden already: by OMR, by its NIF or by another mod
					}
					if (s_culled.contains(geometry)) {
						// OMR hid it and something else shows it again (seen with headgear in the inventory, every pass): hidden
						// again without a word. Until 0.5.0 ApplyGroup took it for hidden, so this only filled the log.
						geometry->SetAppCulled(true);
						continue;
					}
					const int index = ManagedComponent(piece, geometry);
					if (index < 0) {
						continue;
					}
					const auto& component = piece.definition->components[static_cast<std::size_t>(index)];
					const auto  key       = piece.definition->file + "/" + component.id;
					// only what is settled: never evaluated (Tick's first evaluation jumps to the state), or hidden with
					// nothing on its way. A component that is shown, fading or waiting for a delay is Tick's.
					if (const auto it = s_groups.find(key);
						it != s_groups.end() && it->second.seen && (it->second.targetVisible || it->second.fade > 0.0f || it->second.pending)) {
						continue;
					}
					const auto [entry, added] = shownBy.try_emplace(key, true);
					if (added) {
						entry->second = ComponentVisible(*piece.definition, component, a_player);
					}
					if (!entry->second) {
						hide.push_back(geometry);
						++count;
					}
				}
				if (count) {
					names += std::format("{}'{}'{}: {}", names.empty() ? "" : ", ", piece.armor->GetName(), piece.firstPerson ? " (first person)" : "", count);
				}
			}
			if (!hide.empty()) {
				ApplyGroup(hide, 0.0f);
				logger::info("[ArmorFade] while a menu pauses the game: {} shape(s) of hidden components culled as they arrived ({}).", hide.size(), names);
			}
			// the hood was taken off in the menu: the hair OMR hid under it comes back now, not when the menu closes
			if (s_hairHidden) {
				std::uint32_t wornSlots = 0;
				bool          covered   = false;
				for (const auto& piece : worn) {
					if (piece.firstPerson) {
						continue;
					}
					wornSlots |= piece.slots;
					for (auto* geometry : piece.geometries) {
						const int index = ManagedComponent(piece, geometry);
						covered         = covered || (index >= 0 && CoversHair(piece.definition->components[static_cast<std::size_t>(index)], geometry));
					}
				}
				if (!covered) {
					s_hairHidden = false;
					SkinRestore::SetHair(a_player, SkinRestore::Hair::kGame, wornSlots);
				}
			}
		}

		void PausedPass()
		{
			struct Done
			{
				~Done() { s_pausedQueued = false; }
			} done;
			const std::unique_lock lock(s_tickLock, std::try_to_lock);
			auto*                  ui     = RE::UI::GetSingleton();
			auto*                  player = RE::PlayerCharacter::GetSingleton();
			const auto             last   = s_lastTickMs.load();
			if (!lock || !ui || !player || last == 0 || NowMs() - last < kPausedAfterMs || !ui->GameIsPaused() ||
				ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) || ui->IsMenuOpen(RE::MainMenu::MENU_NAME) || ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME) ||
				!player->Is3DLoaded()) {
				return;  // the game runs, or this is no moment to touch the player's 3D (loading, main menu, race menu)
			}
			if (!Settings::Get().testHideAll) {
				HideArrivals(player);
			}
			Underlayer::Tick(player);
			Actors::Tick(player, 0.0f, true);  // 0.4.5: the menu's commands for other actors act behind the menu as well
		}

		struct PlayerUpdateHook
		{
			static void Thunk(RE::PlayerCharacter* a_this, float a_delta)
			{
				s_original(a_this, a_delta);
				const std::unique_lock lock(s_tickLock, std::try_to_lock);
				if (!lock) {
					return;  // a paused pass is still at work (not expected: this frame is skipped)
				}
				const auto now  = NowMs();
				const auto last = s_lastTickMs.exchange(now);
				s_sinceTick     = last ? static_cast<float>(now - last) / 1000.0f : 0.0f;
				Tick(a_this, a_delta);
				Effects::Update(a_delta);  // 0.5.0: the size of the portals that are playing, on anyone
				Underlayer::Tick(a_this);  // attached underlayers and the overlap report; nothing with bUnderlayers = 0
				Actors::Tick(a_this, a_delta, false);  // 0.4.5: other actors (definitions, rules, baskets); nothing with bActors = 0
			}
			static inline REL::Relocation<decltype(Thunk)> s_original;
		};
	}

	// ── 0.5.0: shared with omr/Actors ───────────────────────────────────────────────────────────────────────────────
	std::string PartOf(const Definitions::Component& a_component, const std::vector<RE::BSGeometry*>& a_geometries, std::uint32_t a_slots)
	{
		return UndressPart(a_component, a_geometries, a_slots);
	}

	bool IsSheer(const Definitions::Component& a_component, RE::BSGeometry* a_geometry)
	{
		return !CoversBody(a_component, a_geometry);
	}

	bool DressClipOf(const std::string& a_part, DressTiming& a_out)
	{
		for (const auto& clip : kDressClips) {
			if (a_part == clip.part) {
				a_out = { clip.event, clip.pick, clip.duration };
				return true;
			}
		}
		return false;
	}

	int PickBasketPlace(std::vector<int>& a_used)
	{
		const int next = static_cast<int>(a_used.size());
		if (next >= BasketFit::kSteps) {
			return -1;
		}
		a_used.push_back(next);
		return next;
	}

	int HasEvent(RE::Actor* a_actor, const std::string& a_event) { return BehaviorHasEvent(a_actor, a_event); }

	std::string GroundModelOf(const RE::TESObjectARMO* a_armor, RE::Actor* a_actor)
	{
		if (!a_armor || !a_actor) {
			return {};
		}
		auto*       base  = a_actor->GetActorBase();
		const auto  sex   = base && base->GetSex() == RE::SEX::kFemale ? RE::SEXES::kFemale : RE::SEXES::kMale;
		const auto  other = sex == RE::SEXES::kFemale ? RE::SEXES::kMale : RE::SEXES::kFemale;
		const char* path  = a_armor->worldModels[sex].GetModel();
		if (!path || !*path) {
			path = a_armor->worldModels[other].GetModel();
		}
		return path ? path : "";
	}

	// After 0.4.4, the "IsLayerShown" condition. What is drawn, not what the rules say: a worn armor of the definition
	// has a shape of the layer's components that is not culled (so a layer that is fading out still counts until its
	// shapes are culled, and pieces taken off into the basket do not count). Since 0.4.5 for any actor: what is drawn
	// on that actor (omr/Actors culls the shapes of other actors). No rule is evaluated here, so a layer's own rule may
	// ask about another layer.
	bool LayerShown(RE::Actor* a_actor, const std::string& a_file, const std::string& a_layer)
	{
		if (!a_actor) {
			return false;
		}
		const Definitions::Definition* d = nullptr;
		for (const auto& definition : Definitions::All()) {
			if (definition.file.size() == a_file.size() &&
				std::equal(a_file.begin(), a_file.end(), definition.file.begin(), [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); })) {
				d = &definition;
				break;
			}
		}
		const auto& biped = a_actor->GetBiped(false);
		if (!d || !biped) {
			return false;
		}
		std::vector<RE::NiAVObject*> looked;
		for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal && slot < 32; ++slot) {
			const auto& object = biped->objects[slot];
			auto*       root   = object.partClone.get();
			auto*       armor  = object.item ? object.item->As<RE::TESObjectARMO>() : nullptr;
			if (!root || !armor || std::ranges::find(d->armors, armor) == d->armors.end() || std::ranges::find(looked, root) != looked.end()) {
				continue;
			}
			looked.push_back(root);
			bool shown = false;
			RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geometry) {
				for (RE::NiAVObject* at = a_geometry; at; at = at->parent) {  // culled: the shape, or a node above it
					if (at->GetAppCulled()) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					if (at == root) {
						break;
					}
				}
				const int index = d->ComponentFor(a_geometry->name.c_str(), IsSkin(ShaderOf(a_geometry)), object.addon);
				if (index >= 0 && (a_layer.empty() || d->components[static_cast<std::size_t>(index)].layer == a_layer)) {
					shown = true;
					return RE::BSVisit::BSVisitControl::kStop;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			if (shown) {
				return true;
			}
		}
		return false;
	}

	void Install()
	{
		Definitions::Load();
		WearRules::Load();
		Keeper::Load();  // after 0.5.1: Keep/*.json, what undressing never takes off
		Bodies::Load();
		Conditions::WriteCatalogues();
		Drop::SetSizeSource([](const std::string& a_file, RE::TESObjectREFR* a_basket, RE::Actor* a_who) {
			const float armour = Definitions::BasketSize(a_file);  // the armour knows its own pieces best
			return armour > 0.0f ? armour : Actors::BasketSize(a_basket, a_who);
		});
		{
			// the optional OMR animations (FOMOD "Extra animations"): only reported here; each step checks its event itself
			RE::BSResourceNiBinaryStream list("meshes\\actors\\character\\animations\\OpenMeshReplacer\\FNIS_OpenMeshReplacer_List.txt");
			logger::info("[Undress] OMR animations {} (undress steps without them fade only).",
				list.good() ? "installed (needs a Pandora run to play)" : "not installed");
		}

		REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_PlayerCharacter[0] };
		PlayerUpdateHook::s_original = vtable.write_vfunc(0xAD, PlayerUpdateHook::Thunk);
#if !OMR_SKYRIM_17
		if (Settings::Get().doorWarning) {
			REL::Relocation<std::uintptr_t> doorVtable{ RE::VTABLE_TESObjectDOOR[0] };
			DoorActivateHook::s_original = doorVtable.write_vfunc(0x37, DoorActivateHook::Thunk);
			logger::info("[Door] door warning on (TESObjectDOOR::Activate hooked, vtable slot 0x37)");
		} else {
			logger::info("[Door] door warning off (bDoorWarning = 0): doors are not hooked");
		}
#else
		logger::info("[Door] door warning: not in the Skyrim 1.7 build (CommonLibSSE-GG has no MessageBoxData::QueueMessage); "
					 "redress with the test key");
#endif
		logger::info("[ArmorFade] installed (PlayerCharacter::Update), mode: {}.",
			Settings::Get().testHideAll ? "test (hide every worn armor)" : "JSON definitions");
		if (Settings::Get().whilePaused) {
			// notices that the player's update has stopped; the work itself is PausedPass, an SKSE task
			std::thread([] {
				for (;;) {
					std::this_thread::sleep_for(kPausedPump);
					const auto last = s_lastTickMs.load();
					if (last != 0 && NowMs() - last >= kPausedAfterMs && !s_pausedQueued.exchange(true)) {
						if (const auto* tasks = SKSE::GetTaskInterface()) {
							tasks->AddTask([] { PausedPass(); });
						} else {
							s_pausedQueued = false;
						}
					}
				}
			}).detach();
			logger::info("[ArmorFade] while a menu pauses the game: hidden components of newly equipped armor are culled and underlayers follow (bWhilePaused = 1).");
		} else {
			logger::info("[ArmorFade] nothing is done while a menu pauses the game (bWhilePaused = 0).");
		}

		if (auto* events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESEquipEvent>(&s_equipSink);  // onEquip / onUnequip transitions
		}

		Hotkeys::Install();
		// 0.4.0 test key: put back on what the current undress session took off
		Hotkeys::Bind(kRedressTestKey, []() { if (!Menu::TextFocused()) { s_redressRequest.store(true); } });
		for (int order = 1; order <= 9 && Settings::Get().layerHotkeys; ++order) {
			if (const auto key = Settings::Get().layerKeys[order]) {
				Hotkeys::Bind(key, [order]() { if (!Menu::TextFocused()) { s_toggleRequests.fetch_or(1u << order); } });
			}
		}
		if (const auto key = Settings::Get().layerHotkeys ? Settings::Get().resetKey : 0u) {
			Hotkeys::Bind(key, []() { if (!Menu::TextFocused()) { s_resetRequest.store(true); } });
		}
		// optional: nothing happens without PrismaUI
		Menu::Install({
			.state = []() -> nlohmann::json {
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (!player || !player->Is3DLoaded()) {
					return nlohmann::json::object();
				}
				return MenuState(Gather(player), player);
			},
			.apply = [](const std::vector<nlohmann::json>& a_commands) { return ApplyMenuCommands(a_commands); },
		});
	}

	void UseBasket(RE::TESObjectREFR* a_basket)
	{
		if (a_basket) {
			s_basketRequest   = a_basket->GetHandle();
			s_basketRequested = true;
		}
	}

	bool BasketHolds(RE::FormID a_basket) { return a_basket != 0 && (s_basketHeld.load() == a_basket || Real::Holds(a_basket)); }

	void BasketGone(RE::FormID a_basket, const char* a_why)
	{
		if (Real::Holds(a_basket)) {
			Real::Back(a_basket, a_why);  // 0.5.3
		}
		if (a_basket != 0 && s_basket.id == a_basket && !s_basket.placeOf.empty()) {
			logger::info("[Basket] {:08X} is gone ({}) with {} piece(s) in it: getting dressed", a_basket, a_why, s_basket.placeOf.size());
			s_basketGone = true;
		}
	}

	void OnGameLoaded()
	{
		// Materials are shared and outlive the old 3D, so put back every alpha we changed; un-culling the old shapes is
		// harmless. Then start from the wanted state without a fade.
		SkinRestore::Reset();
		s_hairHidden = false;
		Physics::Reset();
		BonePose::Reset();
		WearLook::Reset();  // before the textures: its shapes get their own back
		Textures::Reset();
		Carry::Reset();
		Drop::Reset();
		Effects::Reset();
		ReleaseAll();
		s_guard.clear();
		s_groups.clear();
		s_layerOverride.clear();
		s_manual.clear();
		s_manualAll = false;
		s_managedOn.clear();
		s_artCooldown.clear();
		s_equipWaiting.clear();
		s_undressEvents.clear();
		s_undressClock = s_undressEnd = 0.0f;
		s_undressWarned.clear();
		s_behaviorReported = false;
		s_undressAnimated  = false;
		SessionEnd("game loaded");
		ImplicitEnd("game loaded");
		s_pileFailed.clear();
		s_told = Told::kDressed;  // (told again, without events, when the ledger of this save holds something)
		Actors::PlayerUndress(nullptr, false, 0, false);
		s_toldLoaded = true;
		s_keepSaid.clear();
		s_redressRequest  = false;
		s_basketRequest   = {};
		s_basketRequested = false;
		s_basketGone      = false;
#if !OMR_SKYRIM_17
		s_pendingDoor = {};
		s_doorBoxOpen = false;
		s_doorBypass.reset();
#endif
		{
			std::scoped_lock lock(s_equipLock);
			s_equipQueue.clear();
		}
		s_snap        = true;
		s_sneakLatch  = false;
		s_sneakTimer  = 0.0f;
		s_loggedShape = false;
	}
}
