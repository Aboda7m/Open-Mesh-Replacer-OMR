#include "omr/BasketSpike.h"

#include "omr/Actors.h"

#include "omr/ArmorFade.h"
#include "omr/Settings.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace OMR::BasketSpike
{
	namespace
	{
		constexpr RE::FormID kFlowerBasketLocal = 0x0D955A;  // Skyrim.esm MISC FlowerBasketDrop, "Flower Basket" (USSEP name)

		constexpr std::uint32_t Tag(const char (&a_text)[5])
		{
			return (static_cast<std::uint32_t>(a_text[0]) << 24) | (static_cast<std::uint32_t>(a_text[1]) << 16) |
			       (static_cast<std::uint32_t>(a_text[2]) << 8) | static_cast<std::uint32_t>(a_text[3]);
		}
		constexpr std::uint32_t kUniqueID = Tag("OMR_");
		constexpr std::uint32_t kRecord   = Tag("BSKT");
		constexpr std::uint32_t kVersion  = 1;

		struct Anchor
		{
			RE::ObjectRefHandle handle;
			RE::FormID          ref           = 0;
			RE::NiPoint3        pos;
			RE::NiPoint3        angle;
			float               scale         = 1.0f;  // set at anchoring (fBasketScale)
			float               originalScale = 1.0f;  // given back on release
			const void*         last3D        = nullptr;  // only compared (3D loaded / reloaded / unloaded), never used
			float               moveLogCooldown = 0.0f;
			bool                inMemory      = true;  // false: the reference is not loaded now (its cell unloaded?)
			std::atomic<bool>   grabbed{ false };      // set by the grab event
			std::atomic<bool>   gone{ false };         // released or lost: whoever still holds this entry leaves the basket alone
		};
		using AnchorPtr = std::shared_ptr<Anchor>;

		// 0.5.1: any number of anchored baskets. The lock is for the list alone: it is read by the activation hook (the game's
		// worker threads), tasks (a job thread) and the player's update. Nothing of the game is called while it is held.
		std::mutex             s_lock;
		std::vector<AnchorPtr> s_anchors;
		RE::TESBoundObject*    s_base = nullptr;

		std::vector<AnchorPtr> Anchors()
		{
			const std::scoped_lock lock(s_lock);
			return s_anchors;
		}
		AnchorPtr AnchorOf(RE::FormID a_ref)
		{
			const std::scoped_lock lock(s_lock);
			const auto             it = std::ranges::find_if(s_anchors, [&](const AnchorPtr& a_anchor) { return a_anchor->ref == a_ref; });
			return it != s_anchors.end() ? *it : nullptr;
		}
		// Replaces the entry of the same reference.
		void Keep(AnchorPtr a_anchor)
		{
			const std::scoped_lock lock(s_lock);
			std::erase_if(s_anchors, [&](const AnchorPtr& a_other) { return a_other->ref == a_anchor->ref; });
			s_anchors.push_back(std::move(a_anchor));
		}
		// Takes it out of the list: null when it is not (or no longer) in it.
		AnchorPtr TakeOut(RE::FormID a_ref)
		{
			const std::scoped_lock lock(s_lock);
			const auto             it = std::ranges::find_if(s_anchors, [&](const AnchorPtr& a_anchor) { return a_anchor->ref == a_ref; });
			if (it == s_anchors.end()) {
				return nullptr;
			}
			auto anchor  = *it;
			anchor->gone = true;
			s_anchors.erase(it);
			return anchor;
		}

		struct PendingBox
		{
			RE::ObjectRefHandle ref;
			bool                release = false;  // false: "Anchor / Take (Steal) / Leave unanchored", true: "Release / Keep anchored"
			// the activation that was held back, as the game made it: "Take" goes on with it
			std::uint8_t        arg3   = 0;
			RE::TESBoundObject* object = nullptr;
			std::int32_t        count  = 0;
		};
		PendingBox              s_pending;
		std::atomic<RE::FormID> s_takeNow{ 0 };  // "Take" was chosen for this basket: its next activation is the game's own
		bool       s_boxOpen = false;

		RE::TESObjectREFR* CrosshairRef()
		{
			auto* pick = RE::CrosshairPickData::GetSingleton();
			if (!pick) {
				return nullptr;
			}
			// CommonLibSSE-NG has no GetActiveTarget(); same member access as the door warning's CrosshairTarget()
#if OMR_SKYRIM_17
			return pick->GetActiveTarget().get().get();
#elif defined(EXCLUSIVE_SKYRIM_FLAT)
			return pick->target.get().get();
#else
			return pick->target[0].get().get();
#endif
		}

		bool IsBasket(const RE::TESObjectREFR* a_ref) { return s_base && a_ref && a_ref->GetBaseObject() == s_base; }
		bool IsAnchored(const RE::TESObjectREFR* a_ref) { return a_ref && AnchorOf(a_ref->GetFormID()) != nullptr; }

		std::string Describe(RE::TESObjectREFR* a_ref)
		{
			if (!a_ref) {
				return "none";
			}
			const auto  id   = a_ref->GetFormID();
			auto*       cell = a_ref->GetParentCell();
			auto*       root = a_ref->Get3D();
			const auto  pos  = a_ref->GetPosition();
			return std::format("{:08X} ({}, {}{}{}) cell {:08X} at {:.1f} {:.1f} {:.1f} angle z {:.3f} scale {:.2f}, 3D {}, collision {}", id,
				(id >> 24) == 0xFF ? "created in game" : "placed by a plugin", a_ref->IsPersistent() ? "persistent" : "not persistent",
				a_ref->IsDisabled() ? ", disabled" : "", a_ref->IsDeleted() ? ", deleted" : "", cell ? cell->GetFormID() : 0, pos.x, pos.y,
				pos.z, a_ref->GetAngle().z, a_ref->GetScale(), root ? "loaded" : "not loaded",
				root ? (root->GetCollisionObject() ? "yes" : "no") : "-");
		}

		// Keyframe the basket's 3D (havok then follows the node and no longer falls or gets pushed) and put it back where it
		// was anchored. Run after anchoring and whenever its 3D is (re)loaded; the engine does not save a motion type.
		void Hold(RE::TESObjectREFR* a_ref, Anchor& a, const char* a_why)
		{
			auto* root = a_ref->Get3D();
			if (!root) {
				logger::info("[BasketSpike] hold ({}): {:08X} has no 3D now; held when it loads", a_why, a_ref->GetFormID());
				return;
			}
			// TESObjectREFR::SetMotionType = NiAVObject::SetMotionType on its 3D (recursive) + AddChange(kHavokMoved)
			const bool keyframed = a_ref->SetMotionType(RE::hkpMotion::MotionType::kKeyframed, true);
			const float moved    = a_ref->GetPosition().GetDistance(a.pos);
			if (moved > 1.0f || std::abs(a_ref->GetAngle().z - a.angle.z) > 0.01f) {
				a_ref->SetPosition(a.pos);
				a_ref->SetAngle(a.angle);
				a_ref->Update3DPosition(true);
			}
			if (std::abs(a_ref->GetScale() - a.scale) > 0.001f) {
				logger::info("[BasketSpike] hold ({}): scale was {:.2f}, set to {:.2f} again", a_why, a_ref->GetScale(), a.scale);
				a_ref->SetScale(a.scale);
			}
			a.last3D = root;
			logger::info("[BasketSpike] hold ({}): SetMotionType(keyframed) -> {}; was {:.1f} units from its anchor{}; now {}", a_why,
				keyframed, moved, moved > 1.0f ? " (put back)" : "", Describe(a_ref));
		}

		// 0.4.5. The anchor is the reference's stored position, which is also what the game saves. That is not always
		// where the basket is drawn: physics moves the 3D, and the reference follows later. Seen once: a save held
		// an anchor (and a reference) 62 units above where the basket came to rest when it was released, so it hung in
		// the air after every load, while nothing had looked wrong in the session that anchored it (most likely: keyframed, the 3D
		// stays where it lay and the stored position is never corrected). So a basket whose stored position is not where
		// it is drawn is not anchored yet: it stays free until the two agree (Update), a few seconds at most.
		constexpr float kSettleGap     = 1.0f;  // units between the stored and the drawn position that count as the same place
		constexpr float kSettleSeconds = 5.0f;
		struct Settling
		{
			RE::ObjectRefHandle ref;
			float               waited = 0.0f;
		};
		std::vector<Settling> s_settling;  // (guarded by s_lock, as the anchors)

		// units between where the reference says it is and where its 3D is drawn (0 without 3D)
		float DrawnGap(RE::TESObjectREFR* a_ref)
		{
			auto* root = a_ref ? a_ref->Get3D() : nullptr;
			return root ? root->world.translate.GetDistance(a_ref->GetPosition()) : 0.0f;
		}

		// a_waited: how long it has been waiting to come to rest already (0: the player's answer)
		void DoAnchor(RE::TESObjectREFR* a_ref, float a_waited = 0.0f)
		{
			if (!IsBasket(a_ref) || a_ref->IsDisabled() || a_ref->IsDeleted()) {
				logger::info("[BasketSpike] anchor: the basket is gone or not a flower basket; nothing done");
				return;
			}
			if (IsAnchored(a_ref)) {
				return;
			}
			const float gap = DrawnGap(a_ref);
			if (gap > kSettleGap && a_waited < kSettleSeconds) {
				{
					const std::scoped_lock lock(s_lock);
					const auto             handle = a_ref->GetHandle();
					if (std::ranges::any_of(s_settling, [&](const Settling& a_entry) { return a_entry.ref == handle; })) {
						return;  // it waits already
					}
					s_settling.push_back({ handle, 0.0f });
				}
				auto* root = a_ref->Get3D();
				logger::info("[BasketSpike] anchor: {:08X} is drawn at {:.1f} {:.1f} {:.1f}, {:.1f} units from its stored position {:.1f} {:.1f} {:.1f} (it has not come to rest, or the "
							 "reference has not followed its physics yet): anchored when the two agree, {:.0f} s at most",
					a_ref->GetFormID(), root->world.translate.x, root->world.translate.y, root->world.translate.z, gap, a_ref->GetPosition().x, a_ref->GetPosition().y,
					a_ref->GetPosition().z, kSettleSeconds);
				RE::DebugNotification("OMR: the basket is still coming to rest. It is anchored in a moment.");
				return;
			}
			if (gap > kSettleGap) {
				// They never agreed. The drawn place is the one the player sees: the reference is moved there (its stored
				// angles stay: there is no safe way here to read the game's angles back from the 3D).
				auto*      root  = a_ref->Get3D();
				const auto drawn = root->world.translate;
				logger::warn("[BasketSpike] anchor: after {:.0f} s {:08X} is still drawn {:.1f} units from its stored position; the reference is moved to where it is drawn "
							 "({:.1f} {:.1f} {:.1f}), its stored angles are kept",
					kSettleSeconds, a_ref->GetFormID(), gap, drawn.x, drawn.y, drawn.z);
				a_ref->SetPosition(drawn);
				a_ref->Update3DPosition(true);
			}
			auto a           = std::make_shared<Anchor>();
			a->handle        = a_ref->GetHandle();
			a->ref           = a_ref->GetFormID();
			a->pos           = a_ref->GetPosition();
			a->angle         = a_ref->GetAngle();
			a->originalScale = a_ref->GetScale();
			a->scale         = Settings::Get().basketScale;
			logger::info("[BasketSpike] anchor: {} (scale {:.2f} -> {:.2f}); drawn {:.1f} units from that position", Describe(a_ref), a->originalScale, a->scale, DrawnGap(a_ref));
			a_ref->SetScale(a->scale);
			Hold(a_ref, *a, "anchored");
			Keep(std::move(a));
			logger::info("[BasketSpike] {} basket(s) anchored now", Anchors().size());
			RE::DebugNotification("OMR: basket anchored. What it takes off: the OMR menu, Baskets.");
		}

		// a_ref: null when it is not loaded
		void DoRelease(RE::FormID a_id, RE::TESObjectREFR* a_ref, const char* a_why)
		{
			const auto a = TakeOut(a_id);
			if (!a) {
				return;
			}
			if (!a_ref) {
				logger::info("[BasketSpike] release ({}): {:08X} is not loaded or gone; forgotten", a_why, a->ref);
				return;
			}
			a_ref->SetScale(a->originalScale);
			const bool dynamic = a_ref->Get3D() && a_ref->SetMotionType(RE::hkpMotion::MotionType::kDynamic, true);
			logger::info("[BasketSpike] release ({}): scale {:.2f}, SetMotionType(dynamic) -> {}; {}", a_why, a->originalScale, dynamic,
				Describe(a_ref));
		}

		// a lost anchor: say why, forget it (nothing to give back: the reference is gone or not ours anymore)
		void Lost(RE::FormID a_id, const char* a_why)
		{
			logger::warn("[BasketSpike] the anchored basket {:08X} is lost: {}", a_id, a_why);
			ArmorFade::BasketGone(a_id, a_why);  // 0.4.1: what lies in it is put back on
			RE::DebugNotification(std::format("OMR: an anchored basket is gone ({}).", a_why).c_str());
			TakeOut(a_id);
		}

		void UpdateAnchor(Anchor& a, float a_delta);

		void Update(float a_delta)
		{
			// baskets that wait to be anchored until their stored position is where they are drawn
			std::vector<Settling> settling;
			{
				const std::scoped_lock lock(s_lock);
				for (auto& entry : s_settling) {
					entry.waited += a_delta;
				}
				settling = s_settling;
			}
			for (const auto& entry : settling) {
				const auto ref  = entry.ref.get();
				const bool here = ref && ref->Get3D();
				if (here && DrawnGap(ref.get()) > kSettleGap && entry.waited < kSettleSeconds) {
					continue;
				}
				{
					const std::scoped_lock lock(s_lock);
					std::erase_if(s_settling, [&](const Settling& a_other) { return a_other.ref == entry.ref; });
				}
				if (here) {
					DoAnchor(ref.get(), kSettleSeconds);  // (anchors; when the time is up it is moved to where it is drawn)
				} else {
					logger::info("[BasketSpike] anchor: the basket that was coming to rest is gone or has no 3D; not anchored");
				}
			}
			for (const auto& anchor : Anchors()) {
				if (!anchor->gone) {
					UpdateAnchor(*anchor, a_delta);
				}
			}
		}

		void UpdateAnchor(Anchor& a, float a_delta)
		{
			a.moveLogCooldown = (std::max)(0.0f, a.moveLogCooldown - a_delta);
			RE::TESObjectREFR* ref = a.handle.get().get();
			if (!ref) {
				auto* form = RE::TESForm::LookupByID(a.ref);
				ref        = form ? form->AsReference() : nullptr;
				if (ref) {
					a.handle = ref->GetHandle();
				}
			}
			if (!ref) {
				// Not in memory. A reference created in game (a dropped item) of an unloaded cell is not loaded, so this alone
				// does not mean it is gone: wait until it comes back and say so once.
				if (a.inMemory) {
					a.inMemory = false;
					a.last3D   = nullptr;
					logger::info("[BasketSpike] {:08X} is not in memory now (its cell unloaded?); waiting for it to come back", a.ref);
				}
				return;
			}
			if (!a.inMemory) {
				a.inMemory = true;
				logger::info("[BasketSpike] {:08X} is back: {}", a.ref, Describe(ref));
			}
			if (ref->IsDeleted()) {
				return Lost(a.ref, "deleted");
			}
			if (ref->IsDisabled()) {
				return Lost(a.ref, "disabled");
			}
			if (!IsBasket(ref)) {
				return Lost(a.ref, "its base form changed");
			}
			const void* root = ref->Get3D();
			if (root != a.last3D) {
				if (!root) {
					logger::info("[BasketSpike] 3D of {:08X} unloaded (cell detached or far away)", a.ref);
					a.last3D = nullptr;
				} else {
					Hold(ref, a, a.last3D ? "3D replaced" : "3D loaded");
				}
				return;
			}
			if (!root || a.grabbed) {
				return;
			}
			const float moved = ref->GetPosition().GetDistance(a.pos);
			if (moved > 2.0f) {
				if (a.moveLogCooldown <= 0.0f) {
					logger::info("[BasketSpike] {:08X} moved {:.1f} units away from its anchor (pushed? keyframing not holding?): put back",
						a.ref, moved);
					a.moveLogCooldown = 1.0f;
				}
				ref->SetPosition(a.pos);
				ref->SetAngle(a.angle);
				ref->Update3DPosition(true);
			}
		}

		[[maybe_unused]] void OnChoice(int a_button)
		{
			s_boxOpen          = false;
			const auto pending = s_pending;
			s_pending          = {};
			auto ref           = pending.ref.get();
			logger::info("[BasketSpike] box answer: button {} ({})", a_button, pending.release ? "release box" : "anchor box");
			if (a_button == 1 && !pending.release) {  // Take it / Steal it: the activation goes on as if OMR were not there
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (!ref || !player || ref->IsDisabled() || ref->IsDeleted()) {
					logger::info("[BasketSpike] take: the basket is gone; nothing to do");
					return;
				}
				s_takeNow     = ref->GetFormID();
				const bool ok = ref->ActivateRef(player, pending.arg3, pending.object, pending.count, true);  // default processing only, as the door warning's "Leave anyway"
				s_takeNow     = 0;  // (not used up when the activation did not get as far as the hook: never left armed)
				logger::info("[BasketSpike] take: the basket was activated again without OMR -> {}", ok);
				return;
			}
			if (a_button != 0) {
				return;  // Leave unanchored / Keep anchored
			}
			if (pending.release) {
				if (ref) {
					DoRelease(ref->GetFormID(), ref.get(), "released by the player");
					RE::DebugNotification("OMR: basket released.");
				}
			} else {
				DoAnchor(ref.get());
			}
		}

#if !OMR_SKYRIM_17
		class BasketChoice final : public RE::IMessageBoxCallback
		{
		public:
			void Run(Message a_message) override
			{
				const int button = static_cast<int>(a_message);
				if (const auto* tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([button]() { OnChoice(button); });
				} else {
					OnChoice(button);
				}
			}
		};

		// a_crime: taking it would be stealing (only said on the button; the game decides the rest)
		bool ShowBox(bool a_release, bool a_crime)
		{
			auto* factory = RE::MessageDataFactoryManager::GetSingleton();
			auto* strings = RE::InterfaceStrings::GetSingleton();
			auto* creator = factory && strings ? factory->GetCreator<RE::MessageBoxData>(strings->messageBoxData) : nullptr;
			auto* box     = creator ? creator->Create() : nullptr;
			if (!box) {
				return false;
			}
			box->bodyText = a_release ? "This basket is anchored." : "Anchor this basket here?";
			box->buttonText.push_back(RE::BSString(a_release ? "Release anchor" : "Anchor basket"));     // button 0
			if (!a_release) {
				box->buttonText.push_back(RE::BSString(a_crime ? "Steal it" : "Take it"));  // button 1
			}
			box->buttonText.push_back(RE::BSString(a_release ? "Keep anchored" : "Leave unanchored"));  // the last one
			box->callback          = RE::BSTSmartPointer<RE::IMessageBoxCallback>(new BasketChoice());
			box->cancelOptionIndex = a_release ? 1 : 2;
			box->isCancellable     = true;
			box->QueueMessage();
			return true;
		}
#endif

		// Sneak + activate: the box (1.6), or at once (1.7, no box there)
		void Ask(RE::TESObjectREFR* a_ref, const PendingBox& a_asked)
		{
			const bool a_release = a_asked.release;
			if (a_release && ArmorFade::BasketHolds(a_ref->GetFormID())) {
				logger::info("[BasketSpike] release asked while {:08X} holds clothes; not released", a_ref->GetFormID());
				RE::DebugNotification("OMR: your clothes are in the basket. Activate it to get dressed first.");
				return;
			}
#if !OMR_SKYRIM_17
			if (s_boxOpen) {
				auto* ui = RE::UI::GetSingleton();
				if (ui && ui->IsMenuOpen(RE::MessageBoxMenu::MENU_NAME)) {
					return;
				}
				s_boxOpen = false;  // the last box never answered: do not stay stuck
			}
			s_pending = a_asked;
			if (ShowBox(a_release, !a_release && a_ref->IsCrimeToActivate())) {
				s_boxOpen = true;
				return;
			}
			s_pending = {};
			logger::warn("[BasketSpike] the message box could not be created; nothing done");
#else
			logger::info("[BasketSpike] Skyrim 1.7 build: no message box (CommonLibSSE-GG has no MessageBoxData::QueueMessage); {} at once",
				a_release ? "releasing" : "anchoring");
			if (a_release) {
				DoRelease(a_ref->GetFormID(), a_ref, "released by the player (1.7: no box)");
				RE::DebugNotification("OMR: basket released. Sneak and activate again to anchor it.");
			} else {
				DoAnchor(a_ref);
			}
#endif
		}

		// The game calls Activate on worker threads (seen in a log). The decision
		// (pick up or not) is made there, everything else (box, anchoring, notifications) runs as an SKSE task.
		void Later(std::function<void()> a_job)
		{
			if (const auto* tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask(std::move(a_job));
			} else {
				a_job();
			}
		}

		void AskLater(const PendingBox& a_asked)
		{
			Later([a_asked]() {
				const auto ref = a_asked.ref.get();
				if (!ref || !IsBasket(ref.get())) {
					logger::info("[BasketSpike] the basket is gone before its box could open; nothing done");
					return;
				}
				Ask(ref.get(), a_asked);
			});
		}

		// true: OMR handled the activation and the vanilla one (pick up) does not happen
		bool OnActivate(RE::TESObjectREFR* a_target, RE::TESObjectREFR* a_activator, std::uint8_t a_arg3, RE::TESBoundObject* a_object, std::int32_t a_count)
		{
			if (!IsBasket(a_target)) {
				return false;
			}
			auto*      player   = RE::PlayerCharacter::GetSingleton();
			const bool isPlayer = player && a_activator == player;
			if (auto id = a_target->GetFormID(); isPlayer && s_takeNow.compare_exchange_strong(id, 0)) {
				return false;  // "Take it" / "Steal it" in the box
			}
			const bool sneaking = isPlayer && player->IsSneaking();
			const bool anchored = IsAnchored(a_target);
			logger::info("[BasketSpike] Activate hook: {} by {:08X}{}{}, anchored {}, crosshair {}", Describe(a_target),
				a_activator ? a_activator->GetFormID() : 0, isPlayer ? " (player)" : "", sneaking ? " sneaking" : "", anchored,
				CrosshairRef() == a_target ? "on it" : "elsewhere (script or another mod?)");
			if (anchored) {
				if (!isPlayer) {
					// 0.4.5: any actor that activates the anchored basket uses it (omr/Actors decides, in the player's tick).
					// A follower sent by the vanilla command is doing the player's favour: that is what assigns the basket.
					auto*      actor     = a_activator ? a_activator->As<RE::Actor>() : nullptr;
					const auto commander = player ? player->GetActorDoingPlayerCommand() : RE::NiPointer<RE::Actor>();
					const bool commanded = actor && (actor->IsDoingFavor() || commander.get() == actor);
					logger::info("[BasketSpike] not the player: activator {:08X} is {}; doing the player's favour {}, the actor doing the player's command {:08X} -> {}",
						a_activator ? a_activator->GetFormID() : 0, actor ? "an actor" : "not an actor", actor ? actor->IsDoingFavor() : false, commander ? commander->GetFormID() : 0,
						!actor ? "the basket is not taken, nothing else" : Actors::Enabled() ? "handed to the actors' manager" : "the basket is not taken (bActors = 0)");
					if (actor && Actors::Enabled()) {
						Actors::BasketActivated(a_target->GetFormID(), actor->GetFormID(), commanded);
					}
				} else if (sneaking) {
					AskLater({ a_target->GetHandle(), true });
				} else if (const auto occupant = Actors::BasketOccupant(a_target->GetFormID())) {
					logger::info("[BasketSpike] the player activated the basket, but the clothes of actor {:08X} are in it; nothing done", occupant);
					Later([]() { RE::DebugNotification("OMR: someone else's clothes are in this basket."); });
				} else {
					// 0.4.1: undress into it, or dress from it (ArmorFade's next tick decides)
					const auto handle = a_target->GetHandle();
					Later([handle]() {
						const auto ref = handle.get();
						if (ref && IsAnchored(ref.get())) {
							ArmorFade::UseBasket(ref.get());
						}
					});
				}
				return true;  // an anchored basket is never picked up
			}
			if (!isPlayer || !sneaking) {
				return false;  // vanilla: picked up
			}
#if OMR_SKYRIM_17
			if (a_target->IsCrimeToActivate()) {
				return false;  // no box there to choose in: sneaking at somebody else's basket steals it, as without OMR
			}
#endif
			AskLater({ a_target->GetHandle(), false, a_arg3, a_object, a_count });
			return true;
		}

		void OnActivateText(RE::TESObjectMISC* a_base, RE::TESObjectREFR* a_ref, RE::BSString& a_dst)
		{
			if (!s_base || a_base != s_base) {
				return;
			}
			// What is the parameter (CommonLib calls it a_activator)? Logged for the first calls.
			auto*      target = CrosshairRef();
			static int logged = 0;
			if (logged < 6) {
				++logged;
				const char* text = a_dst.c_str();
				std::string shown(text ? text : "");
				for (auto& c : shown) {
					if (c == '\n') {
						c = '|';
					}
				}
				logger::info("[BasketSpike] GetActivateText hook: parameter {:08X} (the crosshair basket: {}), crosshair {:08X}, text '{}'",
					a_ref ? a_ref->GetFormID() : 0, a_ref && a_ref == target ? "yes" : "no", target ? target->GetFormID() : 0, shown);
			}
			RE::TESObjectREFR* basket = IsBasket(a_ref) ? a_ref : IsBasket(target) ? target : nullptr;
			if (!basket) {
				return;
			}
			auto*       player   = RE::PlayerCharacter::GetSingleton();
			const bool  sneaking = player && player->IsSneaking();
			const char* verb     = IsAnchored(basket) ? (sneaking                                    ? "Release anchor" :
			                                             ArmorFade::BasketHolds(basket->GetFormID()) ? "Get dressed" :
			                                                                                           "Undress") :
			                                            (sneaking ? "Anchor" : nullptr);
#if OMR_SKYRIM_17
			if (verb && sneaking && !IsAnchored(basket) && basket->IsCrimeToActivate()) {
				verb = nullptr;  // it is stolen, not anchored (OnActivate)
			}
#endif
			if (!verb) {
				return;  // unanchored, standing: the vanilla text ("Take" / "Steal")
			}
			const char*       text = a_dst.c_str();
			const std::string old(text ? text : "");
			const auto        nl   = old.find('\n');
			std::string       rest = nl != std::string::npos ? old.substr(nl) : std::string("\n") + (a_base->GetName() ? a_base->GetName() : "");
			// 0.5.1: an anchored basket is called what the player called it: which of several this one is
			if (const auto label = IsAnchored(basket) ? Actors::BasketLabel(basket->GetFormID()) : std::string(); !label.empty()) {
				const auto more = rest.find('\n', 1);  // (whatever follows the item's name stays)
				rest            = "\n" + label + (more != std::string::npos ? rest.substr(more) : std::string());
			}
			a_dst = RE::BSString((std::string(verb) + rest).c_str());
		}

		struct ActivateHook
		{
			static bool Thunk(RE::TESObjectMISC* a_this, RE::TESObjectREFR* a_targetRef, RE::TESObjectREFR* a_activatorRef, std::uint8_t a_arg3,
				RE::TESBoundObject* a_object, std::int32_t a_targetCount)
			{
				if (OnActivate(a_targetRef, a_activatorRef, a_arg3, a_object, a_targetCount)) {
					return true;
				}
				return s_original(a_this, a_targetRef, a_activatorRef, a_arg3, a_object, a_targetCount);
			}
			static inline REL::Relocation<decltype(Thunk)> s_original;
		};

		struct ActivateTextHook
		{
			static bool Thunk(RE::TESObjectMISC* a_this, RE::TESObjectREFR* a_ref, RE::BSString& a_dst)
			{
				const bool result = s_original(a_this, a_ref, a_dst);
				OnActivateText(a_this, a_ref, a_dst);
				return result;
			}
			static inline REL::Relocation<decltype(Thunk)> s_original;
		};

		// chained behind ArmorFade's PlayerCharacter::Update hook (installed after it)
		struct UpdateHook
		{
			static void Thunk(RE::PlayerCharacter* a_this, float a_delta)
			{
				s_original(a_this, a_delta);
				Update(a_delta);
			}
			static inline REL::Relocation<decltype(Thunk)> s_original;
		};

		struct GrabSink final : RE::BSTEventSink<RE::TESGrabReleaseEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESGrabReleaseEvent* a_event, RE::BSTEventSource<RE::TESGrabReleaseEvent>*) override
			{
				if (const auto anchor = a_event && a_event->ref ? AnchorOf(a_event->ref->GetFormID()) : nullptr) {
					anchor->grabbed = a_event->grabbed;
					logger::info("[BasketSpike] the anchored basket was {} by the player{}", a_event->grabbed ? "grabbed" : "let go",
						a_event->grabbed ? "" : ": put back next frame if it moved");
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		GrabSink s_grabSink;

		// a flower basket taken from the world into a container / inventory while some are anchored: if it is one of
		// them, the activation hook did not stop the pickup (or another mod took it)
		struct ContainerSink final : RE::BSTEventSink<RE::TESContainerChangedEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESContainerChangedEvent* a_event,
				RE::BSTEventSource<RE::TESContainerChangedEvent>*) override
			{
				if (a_event && s_base && a_event->baseObj == s_base->GetFormID() && a_event->oldContainer == 0 && !Anchors().empty()) {
					const auto ref = a_event->reference.get();
					logger::warn("[BasketSpike] a Flower Basket was taken from the world into {:08X} (reference {:08X}){}", a_event->newContainer, ref ? ref->GetFormID() : 0,
						IsAnchored(ref.get()) ? ": an ANCHORED basket was picked up" : "");
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		ContainerSink s_containerSink;

		// ── co-save: the anchor survives save / load only if the original reference does ───────────────────────────────
		void OnSave(SKSE::SerializationInterface* a_intf)
		{
			Actors::Save(a_intf);  // 0.4.5: the baskets' owners and choices (records of their own; BSKT stays as it was)
			for (const auto& anchor : Anchors()) {  // one record per basket (an older OMR reads the last one)
				const auto& a = *anchor;
				if (auto ref = a.handle.get()) {  // what the game is about to save for it, next to what is drawn
					logger::info("[BasketSpike] save: {:08X} stored at {:.1f} {:.1f} {:.1f}, anchor {:.1f} {:.1f} {:.1f}, drawn {:.1f} units from its stored position", a.ref,
						ref->GetPosition().x, ref->GetPosition().y, ref->GetPosition().z, a.pos.x, a.pos.y, a.pos.z, DrawnGap(ref.get()));
				}
				if (!a_intf->OpenRecord(kRecord, kVersion)) {
					logger::error("[BasketSpike] save: could not open the co-save record of {:08X}", a.ref);
					continue;
				}
				const bool ok = a_intf->WriteRecordData(a.ref) && a_intf->WriteRecordData(a.pos.x) && a_intf->WriteRecordData(a.pos.y) &&
				                a_intf->WriteRecordData(a.pos.z) && a_intf->WriteRecordData(a.angle.x) && a_intf->WriteRecordData(a.angle.y) &&
				                a_intf->WriteRecordData(a.angle.z) && a_intf->WriteRecordData(a.scale) && a_intf->WriteRecordData(a.originalScale);
				logger::info("[BasketSpike] save: anchored basket {:08X} written to the co-save -> {}", a.ref, ok);
			}
		}

		void OnLoad(SKSE::SerializationInterface* a_intf)
		{
			std::uint32_t type = 0, version = 0, length = 0;
			while (a_intf->GetNextRecordInfo(type, version, length)) {
				if (Actors::LoadRecord(a_intf, type, version, length)) {
					continue;  // 0.4.5: BSK2 / LEDG
				}
				if (type != kRecord || version != kVersion) {
					logger::warn("[BasketSpike] load: unknown co-save record {:08X} v{} skipped", type, version);
					continue;
				}
				auto       anchor = std::make_shared<Anchor>();
				auto&      a      = *anchor;
				RE::FormID saved  = 0;
				const bool ok = a_intf->ReadRecordData(saved) && a_intf->ReadRecordData(a.pos.x) && a_intf->ReadRecordData(a.pos.y) &&
				                a_intf->ReadRecordData(a.pos.z) && a_intf->ReadRecordData(a.angle.x) && a_intf->ReadRecordData(a.angle.y) &&
				                a_intf->ReadRecordData(a.angle.z) && a_intf->ReadRecordData(a.scale) && a_intf->ReadRecordData(a.originalScale);
				if (!ok) {
					logger::error("[BasketSpike] load: the co-save record is damaged; no anchor");
					continue;
				}
				RE::FormID now = 0;
				if (!a_intf->ResolveFormID(saved, now)) {
					logger::warn("[BasketSpike] load: basket {:08X} could not be resolved (its plugin is gone); no anchor", saved);
					continue;
				}
				auto* form = RE::TESForm::LookupByID(now);
				auto* ref  = form ? form->AsReference() : nullptr;
				if (!ref) {
					// a reference of a cell that is not loaded may simply not be in memory yet: keep the anchor and report when
					// (or whether) it comes back
					logger::warn("[BasketSpike] load: anchored basket {:08X} is not in memory now. If you go back to its cell and the "
								 "log never says \"is back\", the original reference did not survive.",
						now);
					a.ref      = now;
					a.inMemory = false;
					Keep(anchor);
					continue;
				}
				logger::info("[BasketSpike] load: anchored basket {:08X} found: {}; {:.1f} units from where it was anchored, scale {:.2f} "
							 "(anchored at {:.2f})",
					now, Describe(ref), ref->GetPosition().GetDistance(a.pos), ref->GetScale(), a.scale);
				a.ref    = now;
				a.handle = ref->GetHandle();
				Keep(anchor);  // checked every frame from now on (Update): held when its 3D loads
			}
		}

		void OnRevert(SKSE::SerializationInterface*)
		{
			Actors::Revert();
			{
				const std::scoped_lock lock(s_lock);
				for (const auto& anchor : s_anchors) {
					anchor->gone = true;
				}
				s_anchors.clear();
				s_settling.clear();
			}
			s_pending = {};
			s_boxOpen = false;
		}
	}

	std::vector<RE::FormID> AnchoredRefs()
	{
		std::vector<RE::FormID> refs;
		for (const auto& anchor : Anchors()) {
			refs.push_back(anchor->ref);
		}
		return refs;
	}

	bool Anchored(RE::FormID a_ref)
	{
		return a_ref && AnchorOf(a_ref) != nullptr;
	}

	RE::TESObjectREFR* RefOf(RE::FormID a_ref)
	{
		const auto anchor = AnchorOf(a_ref);
		if (!anchor) {
			return nullptr;
		}
		auto* form = RE::TESForm::LookupByID(a_ref);
		return form ? form->AsReference() : nullptr;
	}

	void Release(RE::FormID a_ref, const char* a_why)
	{
		DoRelease(a_ref, RefOf(a_ref), a_why);
	}

	RE::TESObjectREFR* LookedAt()
	{
		return CrosshairRef();
	}

	void RegisterSerialization()
	{
		if (!Settings::Get().basketSpike && !Settings::Get().actors) {
			return;
		}
		auto* serialization = SKSE::GetSerializationInterface();
		if (!serialization) {
			logger::error("[BasketSpike] no SKSE serialization interface: the anchor is not kept in saves");
			return;
		}
		serialization->SetUniqueID(kUniqueID);
		serialization->SetSaveCallback(OnSave);
		serialization->SetLoadCallback(OnLoad);
		serialization->SetRevertCallback(OnRevert);
		logger::info("[BasketSpike] co-save callbacks registered (records BSKT; BSK2 and LEDG with bActors = 1)");
	}

	void Install()
	{
		if (!Settings::Get().basketSpike) {
			logger::info("[BasketSpike] off (bBasketSpike = 0): misc items are not hooked, baskets are vanilla");
			return;
		}
		auto* data = RE::TESDataHandler::GetSingleton();
		// LookupForm<T> checks T::FORMTYPE; TESBoundObject has none of its own (it would always fail), so ask for the MISC
		s_base = data ? data->LookupForm<RE::TESObjectMISC>(kFlowerBasketLocal, "Skyrim.esm") : nullptr;
		if (!s_base || !s_base->Is(RE::FormType::Misc)) {
			logger::error("[BasketSpike] Skyrim.esm 000D955A (FlowerBasketDrop) not found or not a misc item; the spike stays off");
			s_base = nullptr;
			return;
		}
		REL::Relocation<std::uintptr_t> misc{ RE::VTABLE_TESObjectMISC[0] };
		ActivateHook::s_original     = misc.write_vfunc(0x37, ActivateHook::Thunk);
		ActivateTextHook::s_original = misc.write_vfunc(0x4C, ActivateTextHook::Thunk);
		REL::Relocation<std::uintptr_t> player{ RE::VTABLE_PlayerCharacter[0] };
		UpdateHook::s_original = player.write_vfunc(0xAD, UpdateHook::Thunk);
		if (auto* events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESGrabReleaseEvent>(&s_grabSink);
			events->AddEventSink<RE::TESContainerChangedEvent>(&s_containerSink);
		}
		const auto base = REL::Module::get().base();
		logger::info("[BasketSpike] ON: '{}' {:08X}. TESObjectMISC::Activate (0x37) and GetActivateText (0x4C) hooked (previous "
					 "functions at game+{:X} and game+{:X}; far outside the game's code = another mod hooked them first), "
					 "PlayerCharacter::Update chained. Anchor scale {:.2f}.",
			s_base->GetName(), s_base->GetFormID(), ActivateHook::s_original.address() - base, ActivateTextHook::s_original.address() - base,
			Settings::Get().basketScale);
	}
}
