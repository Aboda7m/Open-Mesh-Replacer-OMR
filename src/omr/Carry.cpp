#include "omr/Carry.h"

#include "omr/BasketFit.h"
#include "omr/Drop.h"
#include "omr/PoseHook.h"
#include "omr/Settings.h"
#include "omr/motion/Carry.h"

#include <array>
#include <bit>
#include <cstring>
#include <format>
#include <list>
#include <map>
#include <set>

namespace OMR::Carry
{
	namespace
	{
		using Motion::Vec3;

		// Ways of bringing an actor somewhere. A position set from outside is taken back by the character controller of a player who stands in the world (log of
		// 29 Dec 2026: 72 units asked, 2 gone), so the game is asked to do it; which of these works is measured, and said in the log.
		enum class Mover
		{
			kTranslate,  // the game's own ObjectReference.TranslateTo
			kPush,       // a speed on the character controller (as in Procedural Furniture Animations)
			kPlace,      // the position itself, every frame
			kNone
		};
		constexpr const char* kMoverNames[] = { "the game's translation", "a push on its capsule", "setting its place", "nothing" };

		struct State
		{
			RE::ActorHandle               who;
			RE::FormID                    id     = 0;
			std::string                   name;
			int                           slot   = -1;
			std::uintptr_t                bones  = 0;      // the graph's bone nodes: another address, another 3D
			RE::NiPointer<RE::NiAVObject> frame;           // the space bone 0 hangs in
			Motion::CarryMotion           motion;
			RE::FormID                    basket = 0;      // the one it came to
			bool                          came   = false;  // looked at where it stands; walked there if need be
			bool                          ready  = false;  // ... and it can be done from here
			bool                          walked = false;  // to this basket already: once, whatever came of it
			RE::NiPoint3                  judged;          // from where that was found
			Vec3                          goal;            // of the walk
			Mover                         mover  = Mover::kNone;  // what moves it just now
			float                         under  = 0.0f;   // seconds it has been moving it
			float                         last   = 0.0f;   // seconds the walk should take
			bool                          asking = false;  // Come said kWalking since the last tick
			float                         total  = 0.0f;   // seconds it has been saying so
			const Motion::LiveClip*       clip   = nullptr;  // waits for the first pose
			struct
			{
				bool                active = false, begun = false;
				Motion::CarryJob    job;
				RE::ObjectRefHandle basket;
				std::string         part;
				int                 grab = 0;                             // omr/Drop's number, once the hands have it
				float               t = 0.0f, pick = 0.0f, worn = 0.0f;   // seconds
			} fetch;
			float                         waited = 0.0f;   // for the first pose
			float                         idle   = 0.0f;
			int                           dropId = -1;     // what the hands hold
			RE::NiPoint3                  stood;           // where it stood when it took it
		};
		std::list<State> s_states;  // (few; references stay valid)
		bool             s_farSaid = false;
		std::map<RE::FormID, int> s_tries;  // attached so often without a pose coming through: its 3D does not hold still

		constexpr float kKeep     = 8.0f;   // seconds a state is kept between two pieces
		constexpr float kFirst    = 0.6f;   // seconds to wait for the first pose
		constexpr float kPushed   = 12.0f;  // units: moved this far off its place, the hands let go
		constexpr float kRimMost  = 75.0f;  // units its rim may be over the actor's feet
		constexpr float kLower    = 30.0f;  // units the basket may stand lower than the actor
		constexpr float kPatience = 6.0f;   // seconds after which the undressing goes on, whatever the way to the basket is doing
		constexpr float kTrial    = 0.7f;   // seconds after which a way of moving the actor must have got it somewhere
		Mover           s_first[2]{ Mover::kTranslate, Mover::kTranslate };  // the one that worked last: NPCs, the player
		std::set<RE::FormID> s_premade;     // a premade clip was started: it has to be ended (EndPremade)

		Vec3         V(const RE::NiPoint3& a_p) { return { a_p.x, a_p.y, a_p.z }; }
		RE::NiPoint3 P(const Vec3& a_v) { return { a_v.x, a_v.y, a_v.z }; }

		// ── the actor's skeleton (as Procedural Furniture Animations finds it) ──────────────────────────────────────
		struct HkArrayView
		{
			const std::byte* data;
			std::int32_t     size;
			std::int32_t     capacityAndFlags;
		};
		constexpr std::size_t kSkeletonParents = 0x18, kSkeletonBones = 0x28, kBoneStride = 0x10;  // hkaSkeleton, Havok 2010.2

		struct Resolved
		{
			std::uintptr_t                bones = 0;
			Motion::Skeleton              skeleton;
			RE::NiPointer<RE::NiAVObject> frame;
		};
		// null: found. a_full = false: only the address of the bone nodes.
		const char* Resolve(RE::Actor* a_actor, Resolved& a_out, bool a_full)
		{
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
			if (!a_actor->GetAnimationGraphManager(manager) || !manager) {
				return "no animation graph manager";
			}
			RE::BSSpinLockGuard lock(manager->GetRuntimeData().updateLock);
			const auto          index = manager->GetRuntimeData().activeGraph;
			if (index >= manager->graphs.size() || !manager->graphs[index]) {
				return "no active graph";
			}
			auto* graph = manager->graphs[index].get();
			if (graph->holder != a_actor) {
				return "the active graph belongs to another actor";
			}
			a_out.bones = reinterpret_cast<std::uintptr_t>(&graph->boneNodes);
			if (!a_full) {
				return nullptr;
			}
			const auto* setup = graph->characterInstance.setup.get();
			const void* skel  = setup ? static_cast<const void*>(setup->animationSkeleton.get()) : nullptr;
			if (!skel) {
				return "no animation skeleton";
			}
			HkArrayView parents{}, bones{};
			std::memcpy(&parents, static_cast<const std::byte*>(skel) + kSkeletonParents, sizeof(parents));
			std::memcpy(&bones, static_cast<const std::byte*>(skel) + kSkeletonBones, sizeof(bones));
			if (!parents.data || !bones.data || parents.size != bones.size || bones.size <= 0 || bones.size > Motion::kMaxBones) {
				return "unexpected animation skeleton";
			}
			std::array<std::int16_t, Motion::kMaxBones> par{};
			std::memcpy(par.data(), parents.data, static_cast<std::size_t>(bones.size) * sizeof(std::int16_t));
			const auto nameOf = [&](int a_index) -> std::string_view {
				const char* name = reinterpret_cast<const RE::hkStringPtr*>(bones.data + static_cast<std::size_t>(a_index) * kBoneStride)->c_str();
				return name ? std::string_view(name) : std::string_view();
			};
			if (!Motion::BuildSkeleton(a_out.skeleton, bones.size, par.data(), nameOf)) {
				return "not a humanoid skeleton";
			}
			// pose bone i = graph bone node i: checked on the bones that are written (a mismatch would write the wrong bone)
			for (int b = 0; b < Motion::kRequired; ++b) {
				const auto i = static_cast<std::size_t>(a_out.skeleton.id[static_cast<std::size_t>(b)]);
				if (i >= graph->boneNodes.size()) {
					return "the graph has fewer bone nodes than the skeleton";
				}
				const auto& e = graph->boneNodes[static_cast<RE::BSTArray<RE::BShkbAnimationGraph::BoneNodeEntry>::size_type>(i)];
				if (static_cast<std::int32_t>(e.unk08) < 0 && e.node && nameOf(static_cast<int>(i)) != std::string_view(e.node->name.c_str())) {
					return "pose bones and graph nodes do not line up";
				}
			}
			auto*           root3D = a_actor->Get3D(false);
			RE::NiAVObject* bone0  = nullptr;
			if (!graph->boneNodes.empty()) {
				const auto& e = graph->boneNodes[0];
				if (static_cast<std::int32_t>(e.unk08) < 0 && e.node) {
					bone0 = e.node;
				}
			}
			if (!bone0 && root3D) {
				bone0 = root3D->GetObjectByName(RE::BSFixedString(std::string(nameOf(0))));
			}
			a_out.frame.reset(bone0 && bone0->parent ? static_cast<RE::NiAVObject*>(bone0->parent) : root3D);
			return a_out.frame ? nullptr : "no 3D";
		}

		// It stands, with free hands, and can be seen from outside
		bool Able(RE::Actor* a_actor)
		{
			const auto* state = a_actor ? a_actor->AsActorState() : nullptr;
			if (!state || !a_actor->Is3DLoaded() || a_actor->IsDead() || a_actor->IsInCombat() || a_actor->IsOnMount() || state->IsWeaponDrawn() || state->IsSwimming() ||
				state->IsSneaking() || state->IsBleedingOut() || state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal || a_actor->IsInRagdollState() || a_actor->IsInKillMove()) {
				return false;
			}
			auto* camera = a_actor->IsPlayerRef() ? RE::PlayerCamera::GetSingleton() : nullptr;
			return !(camera && camera->IsInFirstPerson());
		}

		State* Find(RE::FormID a_id)
		{
			const auto it = std::ranges::find(s_states, a_id, &State::id);
			return it != s_states.end() ? &*it : nullptr;
		}

		// ── moving an actor ─────────────────────────────────────────────────────────────────────────────────────────
		bool CallOn(RE::Actor* a_actor, const char* a_function, RE::BSScript::IFunctionArguments* a_args)
		{
			auto*       vm     = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			auto*       policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto  handle = policy ? policy->GetHandleForObject(RE::FormType::ActorCharacter, a_actor) : 0;
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
			RE::BSTSmartPointer<RE::BSScript::Object>                self;
			if (policy && handle != policy->EmptyHandle() && (!vm->FindBoundObject(handle, "Actor", self) || !self)) {
				// no script holds this actor yet: a handle of its own, as the VM makes when a script asks for one
				if (vm->CreateObject(RE::BSFixedString("Actor"), self) && self) {
					vm->BindObject(self, handle, false);
				}
			}
			if (!self) {
				delete a_args;
				return false;
			}
			return vm->DispatchMethodCall(self, a_function, a_args, callback);
		}

		void PushTo(RE::Actor* a_actor, const Vec3& a_velocity, float a_seconds)
		{
			auto* controller = a_actor->GetCharController();
			if (!controller) {
				return;
			}
			constexpr float kHavok = 69.99125f;  // units in one of Havok's
			RE::hkVector4   now;
			controller->GetLinearVelocityImpl(now);
			alignas(16) float f[4];
			_mm_store_ps(f, now.quad);
			const RE::hkVector4 full(a_velocity.x / kHavok, a_velocity.y / kHavok, a_seconds > 0.0f && std::isfinite(f[2]) ? f[2] : 0.0f, 0.0f);  // (its own fall is kept)
			controller->SetLinearVelocityImpl(full);
			controller->outVelocity  = full;
			controller->velocityMod  = RE::hkVector4(a_velocity.x / kHavok, a_velocity.y / kHavok, 0.0f, 0.0f);
			controller->velocityTime = a_seconds;
		}

		void StopMoving(State& a_state)
		{
			const auto mover = std::exchange(a_state.mover, Mover::kNone);
			const auto actor = a_state.who.get();
			if (!actor) {
				return;
			}
			if (mover == Mover::kTranslate) {
				CallOn(actor.get(), "StopTranslation", RE::MakeFunctionArguments());
			} else if (mover == Mover::kPush) {
				PushTo(actor.get(), {}, 0.0f);
			}
		}

		// From where it stands now to its goal, the feet along with it
		void StartMoving(State& a_state, RE::Actor* a_actor, Mover a_mover)
		{
			const auto at = a_actor->GetPosition();
			a_state.mover = a_mover;
			a_state.under = 0.0f;
			a_state.last  = a_state.motion.Walk(PoseHook::GetFeedback(a_state.slot), V(at), a_state.goal);
			if (a_mover == Mover::kTranslate) {
				const auto  angle = a_actor->GetAngle();
				const float dist  = Motion::Len(a_state.goal - V(at));
				if (!CallOn(a_actor, "TranslateTo",
						RE::MakeFunctionArguments(static_cast<float>(a_state.goal.x), static_cast<float>(a_state.goal.y), static_cast<float>(a_state.goal.z),
							Motion::Deg(angle.x), Motion::Deg(angle.y), Motion::Deg(angle.z), static_cast<float>(dist / (std::max)(a_state.last, 0.1f)), 0.0f))) {
					a_state.under = kTrial;  // (nobody took the call: the next way)
				}
			}
		}

		// Every frame of a walk. False: it is over, as far as it got.
		bool KeepMoving(State& a_state, RE::Actor* a_actor, float a_delta)
		{
			const auto  at    = a_actor->GetPosition();
			const float gone  = a_state.motion.Went(V(at));
			const auto    kind  = a_actor->IsPlayerRef() ? 1 : 0;
			const Vec3    way{ a_state.goal.x - at.x, a_state.goal.y - at.y, 0.0f };
			const float   left = Motion::Len(way);
			if (a_state.mover == Mover::kNone) {
				return left < kPushed;  // it is there and the last step closes up; or it has gone off again
			}
			a_state.under += a_delta;
			if (gone > 0.97f || left < 1.5f) {
				logger::info("[Carry] {} {:08X}: there, by {} ({:.1f} s).", a_state.name, a_state.id, kMoverNames[static_cast<int>(a_state.mover)], a_state.under);
				s_first[kind] = a_state.mover;
				StopMoving(a_state);
				a_state.motion.Arrived();
				return true;
			}
			const float asked = (std::min)(1.0f, a_state.under / (std::max)(a_state.last, 0.1f));
			if (a_state.under >= kTrial && gone < 0.25f * asked) {
				const auto tried = a_state.mover;
				logger::info("[Carry] {} {:08X}: {} did not bring it there ({:.0f}% of the way in {:.1f} s, {:.0f} units to go).", a_state.name, a_state.id, kMoverNames[static_cast<int>(tried)], gone * 100.0f,
					a_state.under, left);
				StopMoving(a_state);
				for (int i = static_cast<int>(tried) + 1; i < static_cast<int>(Mover::kNone); ++i) {
					if (static_cast<Mover>(i) == Mover::kPush && kind == 0) {
						continue;  // (an NPC's controller belongs to its AI)
					}
					s_first[kind] = static_cast<Mover>(i);  // (the next actor starts with it)
					StartMoving(a_state, a_actor, static_cast<Mover>(i));
					return true;
				}
				s_first[kind] = Mover::kTranslate;
				return false;
			}
			if (a_state.under > a_state.last * 2.0f + 0.5f) {
				logger::info("[Carry] {} {:08X}: held up {:.0f} units short.", a_state.name, a_state.id, left);
				StopMoving(a_state);
				return false;
			}
			if (a_state.mover == Mover::kPush) {
				const float speed = Motion::Len(a_state.goal - a_state.motion.Place(0.0f)) / (std::max)(a_state.last, 0.1f);
				PushTo(a_actor, way * (speed / left), 0.1f);
			} else if (a_state.mover == Mover::kPlace) {
				const auto place = a_state.motion.Place(a_state.under);
				a_actor->SetPosition({ place.x, place.y, at.z }, true);
				a_actor->Update3DPosition(true);
			}
			return true;
		}

		// Something solid between two places (not an actor)?
		bool RayHits(RE::Actor* a_actor, const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, float* a_share, const RE::TESObjectREFR* a_not = nullptr)
		{
			auto* cell  = a_actor->GetParentCell();
			auto* world = cell ? cell->GetbhkWorld() : nullptr;
			if (!world) {
				return false;
			}
			RE::bhkPickData pick;
			const float     s = RE::bhkWorld::GetWorldScale();
			pick.rayInput.from                        = RE::hkVector4(a_from.x * s, a_from.y * s, a_from.z * s, 0.0f);
			pick.rayInput.to                          = RE::hkVector4(a_to.x * s, a_to.y * s, a_to.z * s, 0.0f);
			pick.rayInput.enableShapeCollectionFilter = false;
			pick.rayInput.filterInfo                  = std::bit_cast<decltype(pick.rayInput.filterInfo)>(static_cast<std::uint32_t>(RE::COL_LAYER::kLOS));
			RE::BSReadLockGuard lock(world->worldLock);
			world->PickObject(pick);
			if (!pick.rayOutput.HasHit() || !pick.rayOutput.rootCollidable) {
				return false;
			}
			const auto* ref = RE::TESHavokUtilities::FindCollidableRef(*pick.rayOutput.rootCollidable);
			if (ref && (ref == a_not || ref->As<RE::Actor>())) {
				return false;
			}
			if (a_share) {
				*a_share = pick.rayOutput.hitFraction;
			}
			return true;
		}

		void Forget(State& a_state)
		{
			StopMoving(a_state);
			PoseHook::Detach(a_state.slot);
			const auto id = a_state.id;
			std::erase_if(s_states, [&](const State& a_other) { return a_other.id == id; });
		}

		State* Attach(RE::Actor* a_actor)
		{
			int slot = 0;
			while (slot < PoseHook::kSlots && std::ranges::find(s_states, slot, &State::slot) != s_states.end()) {
				++slot;
			}
			if (slot == PoseHook::kSlots) {
				return nullptr;
			}
			Resolved found;
			if (const char* why = Resolve(a_actor, found, true)) {
				logger::info("[Carry] {:08X}: {}; its pieces fly into the basket.", a_actor->GetFormID(), why);
				return nullptr;
			}
			auto& state = s_states.emplace_back();
			state.who   = a_actor->GetHandle();
			state.id    = a_actor->GetFormID();
			state.name  = a_actor->GetName() ? a_actor->GetName() : "";
			state.slot  = slot;
			state.bones = found.bones;
			state.frame = found.frame;
			PoseHook::Attach(slot, found.bones, found.skeleton);
			return &state;
		}

		void Heading(RE::Actor* a_actor, const RE::NiPoint3& a_to)
		{
			const auto to = a_to - a_actor->GetPosition();
			if (to.x * to.x + to.y * to.y > 1.0f) {
				const float angle = std::atan2(to.x, to.y);
				a_actor->SetHeading(angle);
				if (!a_actor->IsPlayerRef()) {
					a_actor->data.angle.z = angle;  // (an NPC's heading does not follow SetHeading alone)
				}
			}
		}

		// The middle of the basket, on its floor
		RE::NiPoint3 MiddleOf(RE::TESObjectREFR* a_basket)
		{
			auto* basket3D = a_basket->Get3D();
			return basket3D ? basket3D->world * RE::NiPoint3{ 0.0f, BasketFit::kMiddleY, 0.0f } : a_basket->GetPosition();
		}

		// From the middle of this basket to its outside, on the side that faces a_from
		float HalfOf(RE::TESObjectREFR* a_basket, const RE::NiPoint3& a_from)
		{
			const auto* basket3D = a_basket->Get3D();
			const auto  to       = MiddleOf(a_basket) - a_from;
			const float dist     = std::sqrt(to.x * to.x + to.y * to.y);
			if (!basket3D || dist < 1.0f) {
				return 0.0f;
			}
			constexpr float kWall = 2.5f;
			const auto&     turn  = basket3D->world.rotate.entry;  // columns: its long side, its short side
			const float     along = std::fabs(turn[0][0] * to.x + turn[1][0] * to.y) / dist, across = std::fabs(turn[0][1] * to.x + turn[1][1] * to.y) / dist;
			// (an oval, not a box: from a corner the box put the actor 7 units too far away, log of 29 Dec 2026)
			return std::hypot(along * (BasketFit::kInsideW * 0.5f + kWall), across * (BasketFit::kInsideD * 0.5f + kWall)) * basket3D->world.scale;
		}

		// How far the actor stands from this basket: by its size as it is now, and by which side of it faces the actor
		Motion::Stand StandOf(RE::TESObjectREFR* a_basket, const RE::NiPoint3& a_from, float a_scale)
		{
			return Motion::StandAt(HalfOf(a_basket, a_from), a_scale);
		}
	}

	namespace
	{
		// What the hands have to do with a piece that lies, or will lie, there
		Motion::CarryJob JobFor(RE::Actor* a_actor, RE::TESObjectREFR* a_basket, const Motion::Feedback& a_fb, const Drop::CarryPlan& a_plan)
		{
			const float      scale = (std::max)(a_fb.body.scale, 0.01f), size = a_basket->Get3D()->world.scale;
			const auto       centre = MiddleOf(a_basket);
			Motion::CarryJob job;
			job.centre = V(centre);
			job.radius = HalfOf(a_basket, a_actor->GetPosition()) + 3.0f * scale;
			job.rim    = centre.z + BasketFit::kRim * size;
			job.end    = Motion::InReach(V(a_plan.middle), V(a_actor->GetPosition()), job.rim, scale);
			job.half   = std::clamp(a_plan.width * 0.5f, 5.0f * scale, 13.0f * scale);
			return job;
		}

		// Where on the body a part is worn (a ground model goes there; a copy of the worn shapes knows its own place)
		RE::NiPoint3 SpotOf(RE::Actor* a_actor, const std::string& a_part)
		{
			auto*      root = a_actor->Get3D(false);
			const auto at   = [&](const char* a_name) {
				auto* node = root ? root->GetObjectByName(RE::BSFixedString(a_name)) : nullptr;
				return node ? node->world.translate : a_actor->GetPosition() + RE::NiPoint3{ 0.0f, 0.0f, 70.0f };
			};
			if (a_part == "head") {
				return at("NPC Head [Head]");
			}
			if (a_part == "hands") {
				return (at("NPC L Hand [LHnd]") + at("NPC R Hand [RHnd]")) * 0.5f;
			}
			if (a_part == "feet") {
				return (at("NPC L Foot [Lft ]") + at("NPC R Foot [Rft ]")) * 0.5f;
			}
			return a_part == "bottom" ? at("NPC Pelvis [Pelv]") : at("NPC Spine2 [Spn2]");
		}
	}

	void Install()
	{
		const auto& settings = Settings::Get();
		if ((settings.basketCarry && (settings.basketSpike || settings.actors)) || (settings.undressAnimations && settings.undressMotion != 1)) {
			PoseHook::Install();
		}
	}

	static Way Look(RE::Actor* a_actor, RE::TESObjectREFR* a_basket)
	{
		if (!Settings::Get().basketCarry || !PoseHook::Installed() || !a_actor || !a_basket || !a_basket->Get3D() || !Able(a_actor)) {
			return Way::kNo;
		}
		auto* state = Find(a_actor->GetFormID());
		if (!state) {
			auto& tries = s_tries[a_actor->GetFormID()];
			state       = tries < 4 ? Attach(a_actor) : nullptr;
			tries += state ? 1 : 0;
			if (!state) {
				return Way::kNo;
			}
		}
		state->idle = 0.0f;
		if (state->motion.Now() == Motion::CarryMotion::Phase::kWalk) {
			return Way::kWalking;
		}
		if (state->basket != a_basket->GetFormID() || (state->came && a_actor->GetPosition().GetDistance(state->judged) > 10.0f)) {  // (it has moved since)
			state->walked = state->walked && state->basket == a_basket->GetFormID();
			state->basket = a_basket->GetFormID();
			state->came = state->ready = false;
			state->waited = 0.0f;
			Heading(a_actor, MiddleOf(a_basket));
		}
		if (state->came) {
			if (state->ready && state->motion.Idle()) {
				Heading(a_actor, MiddleOf(a_basket));  // (an NPC may have looked elsewhere since the last piece)
			}
			return state->ready ? Way::kReady : Way::kNo;
		}
		// a few poses that already face the basket
		if (state->waited < 0.1f || PoseHook::GetFeedback(state->slot).frames < 4) {
			if (state->waited < kFirst) {
				return Way::kWalking;  // (Update counts)
			}
			const auto counters = PoseHook::GetCounters(state->slot);
			logger::info("[Carry] {} {:08X}: no pose came through ({} seen, {} too short, the last with {} bones); its pieces fly into the basket.", state->name, state->id, counters.poses,
				counters.shortPoses, counters.lastCount);
			state->came   = true;
			state->judged = a_actor->GetPosition();
			return Way::kNo;
		}
		s_tries.erase(state->id);
		state->came       = true;
		state->judged     = a_actor->GetPosition();
		const auto  fb    = PoseHook::GetFeedback(state->slot);
		const float scale = (std::max)(fb.body.scale, 0.01f);
		const auto  at = a_actor->GetPosition(), to = MiddleOf(a_basket);
		const Vec3  way{ to.x - at.x, to.y - at.y, 0.0f };
		const float dist = Motion::Len(way);
		const float size  = a_basket->Get3D()->world.scale;
		const auto  stand = StandOf(a_basket, at, scale);
		if (to.z - at.z + BasketFit::kRim * size > kRimMost * scale || at.z - to.z > kLower * scale || dist < 1.0f) {
			logger::info("[Carry] {} {:08X}: the basket (scale {:.2f}) stands {:.0f} units {} than its feet; its pieces fly into it.", state->name, state->id, size, std::fabs(to.z - at.z), to.z > at.z ? "higher" : "lower");
			return Way::kNo;
		}
		const float slack = state->walked ? 4.0f : 0.0f;  // (what Begin still takes)
		if (dist >= stand.least - slack * scale && dist <= stand.most + slack * scale) {
			state->ready = true;
			logger::info("[Carry] {} {:08X}: {:.0f} units from the basket (scale {:.2f}; good from {:.0f} to {:.0f}): by hand.", state->name, state->id, dist, size, stand.least, stand.most);
			return Way::kReady;
		}
		const float go = dist - stand.best;
		const char* why = std::fabs(go) > Motion::kWalkMost * scale ? "too far to lay pieces into it" : state->walked ? "still not in reach of it" : nullptr;
		RE::NiPoint3 goal = P(V(at) + way * (go / dist));
		if (!why) {
			// nothing solid at the height of the hips, a little farther than it goes; and the ground there is about as high as here
			const RE::NiPoint3 hips{ 0.0f, 0.0f, 55.0f * scale };
			const RE::NiPoint3 past = P(way * ((go > 0.0f ? 14.0f : -14.0f) * scale / dist));
			float              share = 0.0f;
			if (RayHits(a_actor, at + hips, goal + hips + past, nullptr, a_basket)) {
				why = "with something in the way";
			} else if (RayHits(a_actor, goal + hips, goal - RE::NiPoint3{ 0.0f, 0.0f, 45.0f * scale }, &share)) {
				goal.z = goal.z + 55.0f * scale - share * 100.0f * scale;
				if (std::fabs(goal.z - at.z) > 30.0f * scale) {
					why = "over a step too high";
				}
			} else {
				why = "with no ground to stand on there";
			}
		}
		if (why) {
			logger::info("[Carry] {} {:08X}: {:.0f} units from the basket, {}; its pieces fly.", state->name, state->id, dist, why);
			if (a_actor->IsPlayerRef() && !s_farSaid) {
				s_farSaid = true;
				RE::DebugNotification("OMR: stand closer to the basket to lay your clothes into it.");
			}
			return Way::kNo;
		}
		state->walked = true;
		state->goal   = V(goal);
		StartMoving(*state, a_actor, s_first[a_actor->IsPlayerRef() ? 1 : 0]);
		logger::info("[Carry] {} {:08X}: {:.0f} units from the basket: goes {:.0f} units {} it ({:.1f} s, by {}).", state->name, state->id, dist, std::fabs(go), go > 0.0f ? "to" : "back from", state->last,
			kMoverNames[static_cast<int>(state->mover)]);
		return Way::kWalking;
	}

	void Anew(RE::Actor* a_actor)
	{
		if (auto* state = a_actor ? Find(a_actor->GetFormID()) : nullptr) {
			state->walked = false;
		}
	}

	Way Come(RE::Actor* a_actor, RE::TESObjectREFR* a_basket)
	{
		const auto way   = Look(a_actor, a_basket);
		auto*      state = a_actor ? Find(a_actor->GetFormID()) : nullptr;
		if (!state || way != Way::kWalking) {
			if (state) {
				state->total  = 0.0f;
				state->asking = false;
			}
			return way;
		}
		if (state->total > kPatience) {
			logger::warn("[Carry] {} {:08X}: still not at the basket after {:.0f} s; its pieces fly into it.", state->name, state->id, state->total);
			StopMoving(*state);
			state->motion.Stop();
			state->total  = 0.0f;
			state->asking = false;
			state->came = state->walked = true;
			state->ready  = false;
			state->judged = a_actor->GetPosition();
			return Way::kNo;
		}
		state->asking = true;
		return way;
	}

	Played Play(RE::Actor* a_actor, const std::string& a_event)
	{
		const auto& settings = Settings::Get();
		if (!a_actor || a_event.empty() || !settings.undressAnimations) {
			return Played::kNo;
		}
		const auto premade = [&]() {
			if (!a_actor->NotifyAnimationGraph(a_event.c_str())) {
				return false;
			}
			s_premade.insert(a_actor->GetFormID());
			return true;
		};
		if (settings.undressMotion != 2 && premade()) {
			return Played::kPremade;
		}
		const auto* clip = settings.undressMotion != 1 && PoseHook::Installed() ? Motion::LiveClipOf(a_event) : nullptr;  // (an author's own event has none)
		if (clip && Able(a_actor) && !a_actor->IsMoving()) {
			auto* state = Find(a_actor->GetFormID());
			if (!state) {
				auto& tries = s_tries[a_actor->GetFormID()];
				state       = tries < 4 ? Attach(a_actor) : nullptr;
				tries += state ? 1 : 0;
			}
			if (state && state->motion.Now() != Motion::CarryMotion::Phase::kCarry && state->motion.Now() != Motion::CarryMotion::Phase::kWalk) {
				state->clip   = clip;
				state->waited = 0.0f;
				state->idle   = 0.0f;
				state->stood  = a_actor->GetPosition();
				logger::info("[Carry] {} {:08X}: '{}' is played live.", state->name, state->id, a_event);
				return Played::kLive;
			}
		}
		return settings.undressMotion == 2 && premade() ? Played::kPremade : Played::kNo;
	}

	bool Stop(RE::Actor* a_actor)
	{
		if (auto* state = a_actor ? Find(a_actor->GetFormID()) : nullptr) {
			StopMoving(*state);
			state->clip         = nullptr;
			state->fetch.active = false;
			state->motion.Stop();
		}
		return EndPremade(a_actor);
	}

	bool EndPremade(RE::Actor* a_actor)
	{
		return a_actor && s_premade.erase(a_actor->GetFormID()) != 0;
	}

	bool Begin(RE::Actor* a_actor, int a_dropId, RE::TESObjectREFR* a_basket, const std::string& a_part, float& a_let, float& a_next)
	{
		auto* state = a_actor ? Find(a_actor->GetFormID()) : nullptr;
		if (!state || !state->ready || !a_basket || state->basket != a_basket->GetFormID() || a_dropId < 0 || !Settings::Get().basketCarry || !Able(a_actor)) {
			return false;
		}
		const auto fb = PoseHook::GetFeedback(state->slot);
		if (fb.frames == 0) {
			return false;
		}
		// still in reach? (it may have been moved since)
		const float scale  = (std::max)(fb.body.scale, 0.01f);
		const auto  centre = MiddleOf(a_basket);
		const auto  ahead   = fb.body.ToBody(V(centre));
		const auto  stand   = StandOf(a_basket, a_actor->GetPosition(), scale);
		if (ahead.y * scale < stand.least - 5.0f * scale || ahead.y * scale > stand.most + 5.0f * scale || std::fabs(ahead.x) > Motion::kReachSide) {
			logger::info("[Carry] {} {:08X}: the basket is {:.0f} ahead and {:.0f} to the side now: '{}' flies.", state->name, state->id, ahead.y, ahead.x, a_part);
			return false;
		}
		Drop::CarryPlan plan;
		if (!Drop::PlanCarry(a_dropId, a_basket, P(fb.body.Right()), plan)) {
			return false;
		}
		auto job = JobFor(a_actor, a_basket, fb, plan);
		job.slow   = a_part != "hands" && a_part != "feet";
		state->motion.Begin(fb, job);
		state->dropId    = a_dropId;
		state->stood     = a_actor->GetPosition();
		state->idle      = 0.0f;
		const auto times = Motion::TimesOf(job.slow);
		a_let            = times.let;
		a_next           = times.next;
		logger::info("[Carry] {} {:08X}: '{}' is carried to the basket ({:.0f} ahead, {:.0f} aside), hands {:.0f} apart, let go after {:.2f} s.", state->name, state->id, a_part, ahead.y, ahead.x,
			job.half * 2.0f, times.let);
		return true;
	}

	bool Fetch(RE::Actor* a_actor, RE::TESObjectREFR* a_basket, const std::string& a_part, float a_pick, bool a_played, float& a_worn)
	{
		auto* state = a_actor ? Find(a_actor->GetFormID()) : nullptr;
		if (!state || !state->ready || !a_basket || !a_basket->Get3D() || state->basket != a_basket->GetFormID() || !Settings::Get().basketCarry || !Able(a_actor)) {
			return false;
		}
		const auto      fb = PoseHook::GetFeedback(state->slot);
		Drop::CarryPlan plan;
		if (fb.frames == 0 || !Drop::PlanFetch(a_basket, state->id, a_part, P(fb.body.Right()), plan)) {
			return false;
		}
		state->fetch        = {};
		state->fetch.active = true;
		state->fetch.job    = JobFor(a_actor, a_basket, fb, plan);
		state->fetch.basket = a_basket->GetHandle();
		state->fetch.part   = a_part;
		state->fetch.pick   = a_pick;
		state->fetch.worn   = a_played ? (std::max)(Motion::WornAt(a_part), a_pick + 0.6f) : a_pick + 0.75f;
		state->stood        = a_actor->GetPosition();
		state->idle         = 0.0f;
		a_worn              = state->fetch.worn;
		logger::info("[Carry] {} {:08X}: '{}' is taken out of the basket by hand (there after {:.2f} s, on the body after {:.2f} s).", state->name, state->id, a_part, a_pick, a_worn);
		return true;
	}

	void LetGo(RE::Actor* a_actor)
	{
		auto* state = a_actor ? Find(a_actor->GetFormID()) : nullptr;
		if (!state || state->dropId < 0) {
			return;
		}
		if (state->motion.Now() == Motion::CarryMotion::Phase::kCarry) {
			const auto fb = PoseHook::GetFeedback(state->slot);
			logger::info("[Carry] {} {:08X}: let go; the hands are {:.1f} and {:.1f} units from where they should be (arms at their end: {}).", state->name, state->id,
				Motion::Len(fb.body.ToWorld(fb.hand[0]) - state->motion.Hand(0)), Motion::Len(fb.body.ToWorld(fb.hand[1]) - state->motion.Hand(1)), fb.clamped[0] || fb.clamped[1] ? "yes" : "no");
		}
		state->dropId = -1;
		state->motion.Release();
	}

	void Update(float a_delta)
	{
		for (auto it = s_states.begin(); it != s_states.end();) {
			auto& state = *it++;  // (Forget takes it out of the list)
			auto  actor = state.who.get();
			Resolved now;
			if (!actor || !actor->Is3DLoaded() || Resolve(actor.get(), now, false) || now.bones != state.bones || !state.frame) {
				Forget(state);  // gone, or it has another 3D: the piece in its hands stays where it is until it is let go
				continue;
			}
			using Phase      = Motion::CarryMotion::Phase;
			const auto phase = state.motion.Now();
			state.waited += a_delta;
			state.total  = state.asking ? state.total + a_delta : 0.0f;
			state.asking = false;
			state.idle = phase == Phase::kIdle ? state.idle + a_delta : 0.0f;
			if (state.idle > kKeep) {
				Forget(state);
				continue;
			}
			if (phase != Phase::kIdle && !Able(actor.get())) {
				logger::info("[Carry] {} {:08X}: stopped (a fight, first person, a weapon drawn, or it cannot stand).", state.name, state.id);
				StopMoving(state);
				state.motion.Stop();
				state.clip         = nullptr;
				state.fetch.active = false;
				state.ready = false;
			} else if ((phase == Phase::kCarry || phase == Phase::kClip) && actor->GetPosition().GetDistance(state.stood) > kPushed) {
				logger::info("[Carry] {} {:08X}: it moved {:.0f} units in the middle of it: the motion is let go.", state.name, state.id, actor->GetPosition().GetDistance(state.stood));
				state.motion.Stop();
				state.fetch.active = false;
				state.came = state.ready = false;
			}

			const auto      fb = PoseHook::GetFeedback(state.slot);
			if (state.clip && Able(actor.get()) && fb.frames >= 2) {
				state.motion.Play(fb, *state.clip, state.waited);
				state.clip = nullptr;
				s_tries.erase(state.id);
			} else if (state.clip && state.waited > kFirst) {
				logger::info("[Carry] {} {:08X}: no pose came through, the motion is left out ({} seen).", state.name, state.id, PoseHook::GetCounters(state.slot).poses);
				state.clip = nullptr;
			}
			// dressing out of the basket: the hands go to the piece as soon as the motion under them runs
			if (auto& fetch = state.fetch; fetch.active) {
				fetch.t += a_delta;
				if (!fetch.begun && !state.clip) {
					fetch.begun = true;
					state.motion.Fetch(fb, fetch.job, (std::max)(0.3f, fetch.pick - fetch.t));
				}
				const auto hands = P(fb.body.ToWorld((fb.hand[0] + fb.hand[1]) * 0.5f));
				if (!fetch.grab && fetch.t >= fetch.pick) {
					const auto basket = fetch.basket.get();
					fetch.grab        = Drop::Grab(basket.get(), state.id, fetch.part, hands);
					logger::info("[Carry] {} {:08X}: takes '{}'; the hands are {:.1f} and {:.1f} units from where they should be.", state.name, state.id, fetch.part,
						Motion::Len(fb.body.ToWorld(fb.hand[0]) - state.motion.Hand(0)), Motion::Len(fb.body.ToWorld(fb.hand[1]) - state.motion.Hand(1)));
				}
				if (fetch.grab) {
					Drop::FetchStep step;
					step.hands   = hands;
					step.forward = P(fb.body.forward);
					step.actor   = actor->Get3D(false)->world;
					step.spot    = SpotOf(actor.get(), fetch.part);
					step.age     = fetch.t - fetch.pick;
					step.left    = (std::max)(0.0f, fetch.worn - fetch.t);
					Drop::FetchTo(fetch.grab, step);
				}
				if (fetch.t > fetch.worn + 0.25f || (!fetch.grab && fetch.t > fetch.pick)) {
					fetch.active = false;  // worn (or it was gone already)
				}
				state.idle = 0.0f;
			}
			// the walk, before the feet are asked to follow it
			if (state.motion.Now() == Phase::kWalk && !KeepMoving(state, actor.get(), a_delta)) {
				state.motion.Stop();
			}
			Motion::Command command;
			command.modelToWorld.q = Motion::QFromRows(state.frame->world.rotate.entry);
			command.modelToWorld.t = V(state.frame->world.translate);
			command.modelToWorld.s = state.frame->world.scale;
			command.hasFloor       = true;
			command.floorZ         = actor->GetPosition().z;
			state.motion.Update(a_delta, fb, command);
			PoseHook::SetCommand(state.slot, command);

			if (phase == Phase::kWalk && state.motion.Now() != Phase::kWalk) {
				state.came = state.ready = false;  // Come looks again, from where it really is now; it does not walk a second time
				state.waited = 0.0f;
			}
			if (state.motion.Now() == Phase::kCarry && state.dropId >= 0) {
				Drop::CarryTo(state.dropId, P(state.motion.Middle(fb.body)), P(fb.body.forward), state.motion.Along(), state.motion.Age());
			}
		}
	}

	void Reset()
	{
		for (auto& state : s_states) {
			PoseHook::Detach(state.slot);  // (a translation does not outlive the load)
		}
		s_premade.clear();
		s_states.clear();
		s_tries.clear();
	}
}
