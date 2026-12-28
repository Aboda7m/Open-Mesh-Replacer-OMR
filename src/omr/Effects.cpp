#include "omr/Effects.h"
#include "omr/Settings.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <mutex>
#include <string>
#include <vector>

namespace OMR::Effects
{
	namespace
	{
		struct Playing
		{
			RE::NiPointer<RE::ModelReferenceEffect> effect;
			RE::NiPointer<RE::NiAVObject>           root;  // its 3D, once the engine has loaded it
			RE::FormID                              art      = 0;
			float                                   scale    = 1.0f;
			bool                                    lift     = true;
			float                                   left     = 0.0f;  // seconds this entry is kept at most
			float                                   shownFor = 0.0f;  // since the 3D is there
			float                                   own      = 1.0f;  // the 3D's own scale
			RE::NiPoint3                            at;               // its own position (without the lift)
			RE::NiPoint3                            set;              // what was written last
			float                                   raise    = 0.0f;
			bool                                    measured = false;
			bool                                    logged   = false;
			int                                     resets   = 0;  // how often something else wrote another scale
		};

		// Started, not found in the engine's list yet. ApplyArtObject's return value is NOT the effect, whatever CommonLib
		// declares: on 1.6.1170 it is 1 (using it as a pointer crashed). So the effect is looked up by its art
		// and the reference it is on, the way it is done to stop one.
		struct Started
		{
			std::uint32_t     actor = 0;  // native handle
			RE::BGSArtObject* art   = nullptr;
			float             scale = 1.0f;
			bool              lift  = true;
			float             keep  = 0.0f;
			float             wait  = 2.0f;   // seconds it may take to appear
			bool              known = false;  // one that has its size already is running: the engine may have let it go on
		};

		std::mutex           s_lock;  // tasks run on a job thread, Update in the player's update
		std::vector<Playing> s_playing;
		std::vector<Started> s_started;

		// True: found (or nothing to wait for any more).
		bool Find(Started& a_started, float a_delta)
		{
			std::vector<RE::NiPointer<RE::ModelReferenceEffect>> found;
			if (auto* lists = RE::ProcessLists::GetSingleton()) {
				lists->ForEachModelEffect([&](RE::ModelReferenceEffect* a_effect) {
					if (a_effect->artObject == a_started.art && !a_effect->finished && a_effect->target.native_handle() == a_started.actor) {
						found.emplace_back(a_effect);
					}
					return RE::BSContainer::ForEachResult::kContinue;
				});
			}
			bool added = false;
			for (auto& effect : found) {
				if (const auto it = std::ranges::find_if(s_playing, [&](const Playing& a_entry) { return a_entry.effect.get() == effect.get(); }); it != s_playing.end()) {
					it->left        = (std::max)(it->left, a_started.keep);
					a_started.known = true;  // (a new one may still be on its way: looked for until the time is up)
					continue;
				}
				Playing entry;
				entry.effect = effect;
				entry.art    = a_started.art->GetFormID();
				entry.scale  = a_started.scale;
				entry.lift   = a_started.lift;
				entry.left   = a_started.keep;
				s_playing.push_back(std::move(entry));
				added = true;
			}
			if (added) {
				return true;
			}
			a_started.wait -= a_delta;
			if (a_started.wait > 0.0f) {
				return false;
			}
			if (a_started.known) {
				return true;
			}
			logger::info("[Effect] art {:08X}: not found among the running effects; it plays at its own size.", a_started.art->GetFormID());
			return true;
		}

		void Step(Playing& a_entry, float a_delta)
		{
			auto* root = a_entry.effect->artObject3D.get();
			if (!root) {
				return;
			}
			if (a_entry.root.get() != root) {
				a_entry.root.reset(root);
				a_entry.own      = root->local.scale;
				a_entry.at       = root->local.translate;
				a_entry.set      = a_entry.at;
				a_entry.raise    = 0.0f;
				a_entry.measured = false;
			} else {
				a_entry.shownFor += a_delta;
				if (std::abs(root->local.scale - a_entry.own * a_entry.scale) > 0.001f) {
					++a_entry.resets;
				}
				if (root->local.translate.GetDistance(a_entry.set) > 0.01f) {
					a_entry.at = root->local.translate;  // the engine moved it (it follows the actor): the lift goes on top
				}
			}
			const float parent = root->parent ? (std::max)(0.01f, root->parent->world.scale) : 1.0f;
			if (a_entry.lift && !a_entry.measured && root->worldBound.radius > 1.0f) {
				// the height of its middle above its origin, at its own size (the bound may be measured at the new one already)
				const float now    = root->world.scale / (std::max)(0.01f, parent * a_entry.own);
				const float middle = std::clamp((root->worldBound.center.z - root->world.translate.z) / (std::max)(0.01f, now), 0.0f, 120.0f);
				a_entry.raise      = middle * (1.0f - a_entry.scale) / parent;
				a_entry.measured   = true;
			}
			root->local.scale       = a_entry.own * a_entry.scale;
			root->local.translate   = a_entry.at;
			root->local.translate.z += a_entry.raise;
			a_entry.set             = root->local.translate;
			if (!a_entry.logged && a_entry.shownFor > 0.5f) {
				a_entry.logged = true;
				logger::info("[Effect] art {:08X}: 3D '{}' under '{}' drawn at {:.0f}% of its size, raised {:.0f} units; its size was written back by something "
							 "else {} time(s) in the first half second.",
					a_entry.art, root->name.c_str(), root->parent ? root->parent->name.c_str() : "nothing", a_entry.scale * 100.0f, a_entry.raise, a_entry.resets);
			}
		}
	}

	void Play(RE::Actor* a_actor, const Definitions::Transition& a_transition, bool a_art)
	{
		auto* art = a_art ? a_transition.art : nullptr;
		if (!a_actor || (!art && a_transition.animEvent.empty())) {
			return;
		}
		const float scale = std::clamp(Settings::Get().effectScale * a_transition.artScale, 0.05f, 5.0f);
		// after this update, as a task (art objects are added to the process lists); it runs on one of the game's job threads
		SKSE::GetTaskInterface()->AddTask([handle = a_actor->GetHandle(), art, scale, duration = a_transition.artDuration, node = a_transition.attachNode,
											  event = a_transition.animEvent]() {
			const auto ref   = handle.get();
			auto*      actor = ref ? ref->As<RE::Actor>() : nullptr;
			if (!actor || !actor->Is3DLoaded()) {
				return;
			}
			if (art) {
				RE::NiAVObject* attach = nullptr;
				if (!node.empty()) {
					if (auto* root = actor->Get3D(false)) {
						attach = root->GetObjectByName(node.c_str());
					}
					if (!attach) {
						logger::warn("[Transition] attachNode '{}' not found on the actor; the art plays on the actor.", node);
					}
				}
				(void)actor->ApplyArtObject(art, duration, nullptr, false, false, attach, false);  // (its result is no pointer: see Started)
				if (std::abs(scale - 1.0f) > 0.01f) {
					Started started;
					started.actor = handle.native_handle();
					started.art   = art;
					started.scale = scale;
					started.lift  = !attach && scale < 1.0f;
					started.keep  = (duration > 0.0f ? duration : 10.0f) + 2.0f;
					const std::scoped_lock lock(s_lock);
					s_started.push_back(started);
				}
			}
			if (!event.empty()) {
				actor->NotifyAnimationGraph(event.c_str());
			}
		});
	}

	void Update(float a_delta)
	{
		const std::scoped_lock lock(s_lock);
		for (auto it = s_started.begin(); it != s_started.end();) {
			it = Find(*it, a_delta) ? s_started.erase(it) : std::next(it);
		}
		for (auto it = s_playing.begin(); it != s_playing.end();) {
			it->left -= a_delta;
			if (it->effect->finished || it->left <= 0.0f) {
				it = s_playing.erase(it);
				continue;
			}
			Step(*it, a_delta);
			++it;
		}
	}

	void Reset()
	{
		const std::scoped_lock lock(s_lock);
		s_started.clear();
		s_playing.clear();
	}
}
