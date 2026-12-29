#pragma once

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

// When the pieces of another actor (NPCs, omr/Actors) go and come back (0.5.0). Until then they switched at once.
//
// A unit is what goes as one: a component of an armour definition, or a whole worn item without one. Every time the actor
// is evaluated, Apply is told what each unit should be; what it is now (hidden) follows in one of three ways:
//   - a transition (the definition's "onShow" / "onHide"): the portal plays, the unit switches after its delay;
//   - an undress step (a basket or script session, or the definition's "undress" block): the units of a body part go
//     together, one part after another, with the undress clip; "take" is when they leave the body;
//   - a dress step: what a session took off comes back part by part, in the reverse order, with the dress clips.
// Everything else (rule files, first sight, a load, a menu that pauses the game, combat) switches at once.
//
// NPCs do not fade: the material of an armour may be shared by everyone who wears it. A unit switches inside the portal.
//
// No game types in here, so it can be tested outside the game.
namespace OMR::Timeline
{
	struct Want
	{
		bool        hide       = false;
		bool        own        = false;   // hidden also without the session (its own rules)
		bool        session    = false;   // an undress session hides it
		bool        undress    = false;   // its definition's "undress" applies now
		float       wait       = 0.0f;    // the new state must hold this long first ("delays", fSwitchDelay)
		bool        transition = false;   // it has one for this switch
		float       delay      = 0.0f;    // seconds between the portal's start and the switch
		std::string part;                 // undress part; "none": in no step
	};

	struct Unit
	{
		bool        hidden  = false;  // now
		bool        target  = false;  // where it is going
		float       left    = -1.0f;  // seconds until it gets there (a transition); < 0: no transition runs
		float       pending = 0.0f;   // how long another state has been wanted
		bool        step    = false;  // a step will switch it
		bool        off     = false;  // a session took it off: it comes back with a dress step
		std::string part;
	};

	struct Step
	{
		bool                     dress = false;
		std::string              part;
		std::vector<std::string> keys;
		// set by the host when the step begins
		std::string event;
		bool        animated = false;
		float       take = 0.0f, drop = 0.0f, duration = 0.0f;
		bool        real   = false;   // 0.5.4: its keys are items to be equipped again (Track::Dress), not units
		int         place  = -1;      // in the basket
		unsigned    basket = 0;
		// state
		bool  begun = false, taken = false, dropped = false;
		float waited = 0.0f, t = 0.0f;
		int   dropId = -1;
	};

	struct Outcome
	{
		std::vector<std::pair<std::string, bool>> transitions;  // (unit, shown) that starts one now
		std::vector<std::string>                  gone;         // units whose copy in the hand / basket / on the floor goes
		bool                                      stop = false; // clips were running and are over: back to the idle
	};

	class Track
	{
	public:
		// null: not seen yet
		[[nodiscard]] const Unit* Find(const std::string& a_key) const
		{
			const auto it = _units.find(a_key);
			return it != _units.end() ? &it->second : nullptr;
		}
		[[nodiscard]] bool Hidden(const std::string& a_key) const
		{
			const auto* unit = Find(a_key);
			return unit && unit->hidden;
		}
		[[nodiscard]] const std::map<std::string, Unit>& Units() const { return _units; }
		[[nodiscard]] const std::vector<Step>&           Steps() const { return _steps; }
		[[nodiscard]] bool Busy() const
		{
			return !_steps.empty() || std::ranges::any_of(_units, [](const auto& u) { return u.second.left >= 0.0f; });
		}

		// a_seconds: since the last call. a_instant: jump to the state, nothing plays. a_order: the undress order.
		Outcome Apply(const std::map<std::string, Want>& a_wants, float a_seconds, bool a_instant, const std::vector<std::string>& a_order)
		{
			Outcome out;
			if (a_instant) {
				_steps.clear();
				out.stop  = _animated;
				_animated = false;
			}
			std::map<std::string, std::vector<std::string>> undress, dress;
			for (const auto& [key, want] : a_wants) {
				const auto [it, added] = _units.try_emplace(key);
				auto& unit             = it->second;
				if (a_instant || (added && !want.session)) {
					unit      = {};
					unit.hidden = unit.target = want.hide;
					unit.off  = want.hide && want.session;
					unit.part = want.part;
					if (!want.hide) {
						out.gone.push_back(key);
					}
					continue;
				}
				if (added) {  // a session starts with the actor's first look: it wore this until now, unless its rules hide it
					unit.hidden = unit.target = want.own;
				}
				if (unit.off && !unit.step && want.hide && !want.session) {
					unit.off = false;  // the session is over, but its own rules hide it: no dressing, and nothing in the basket
					out.gone.push_back(key);
				}
				if (want.hide == unit.target) {
					unit.pending = 0.0f;
					continue;
				}
				if (want.wait > 0.0f && (unit.pending += a_seconds) < want.wait) {
					continue;
				}
				unit.pending = 0.0f;
				unit.target  = want.hide;
				unit.left    = -1.0f;
				if (unit.step) {
					Leave(key);
					unit.step = false;
				}
				if (unit.hidden == want.hide) {  // turned round before it happened
					unit.off = unit.off && want.hide;
					continue;
				}
				if (want.hide && (want.session || want.undress)) {
					unit.off  = want.session;
					unit.part = want.part;
					if (want.part == "none") {
						unit.hidden = true;
					} else {
						unit.step = true;
						undress[want.part].push_back(key);
					}
					continue;
				}
				if (!want.hide && unit.off && unit.part != "none") {
					unit.step = true;
					dress[unit.part].push_back(key);
					continue;
				}
				if (!want.hide) {
					unit.off = false;
					out.gone.push_back(key);
				}
				if (want.transition) {
					out.transitions.emplace_back(key, !want.hide);
				}
				if (want.transition && want.delay > 0.0f) {
					unit.left = want.delay;
				} else {
					unit.hidden = want.hide;
				}
			}
			for (auto it = _units.begin(); it != _units.end();) {  // no longer worn
				if (a_wants.contains(it->first)) {
					++it;
				} else {
					Leave(it->first);
					out.gone.push_back(it->first);
					it = _units.erase(it);
				}
			}
			Queue(undress, a_order, false);
			Queue(dress, a_order, true);
			return out;
		}

		// 0.5.4: items that were really unequipped are no units any more (nothing of them is worn). They come back with dress
		// steps too: by part, their keys. The host equips an item as soon as no step holds its key (Holds).
		void Dress(std::map<std::string, std::vector<std::string>> a_parts, const std::vector<std::string>& a_order)
		{
			const auto before = _steps.size();
			Queue(a_parts, a_order, true);
			for (auto i = before; i < _steps.size(); ++i) {
				_steps[i].real = true;
			}
		}
		// A dress step that has not come to its "take" yet has this key.
		[[nodiscard]] bool Holds(const std::string& a_key) const
		{
			return std::ranges::any_of(_steps, [&](const Step& a_step) { return a_step.dress && !a_step.taken && std::ranges::find(a_step.keys, a_key) != a_step.keys.end(); });
		}

		// These were put on a moment ago ("onEquip"): the shown ones are hidden until the portal is open. True: any.
		bool Equip(const std::vector<std::string>& a_keys, float a_delay)
		{
			bool any = false;
			for (const auto& key : a_keys) {
				const auto it = _units.find(key);
				if (it == _units.end() || it->second.target || it->second.step) {
					continue;
				}
				any = true;
				if (a_delay > 0.0f) {
					it->second.hidden = true;
					it->second.left   = a_delay;
				}
			}
			return any;
		}

		// Every frame the game runs. True: something is hidden or shown now that was not. The host:
		//   bool Begin(Step&, float a_delta)   sets the step's clip and times; false: not yet, ask again next frame
		//   int  Take(const Step&)             the hands take what the step takes off (before it is hidden); -1: nothing made
		//   void Drop(const Step&)             they let go of it
		//   void Shown(const std::string&)     a unit was put back on
		//   void Playing(const Step&, float)   while a clip runs
		//   void Idle()                        after the last clip
		template <class Host>
		bool Advance(float a_delta, Host& a_host)
		{
			bool changed = false;
			for (auto& [key, unit] : _units) {
				if (unit.left >= 0.0f && (unit.left -= a_delta) <= 0.0f) {
					unit.left   = -1.0f;
					unit.hidden = unit.target;
					changed     = true;
				}
			}
			while (!_steps.empty()) {
				auto& step = _steps.front();
				if (!step.begun) {
					if (step.keys.empty()) {
						_steps.erase(_steps.begin());
						continue;
					}
					if (!a_host.Begin(step, a_delta)) {
						return changed;
					}
					step.begun = true;
					_animated  = _animated || step.animated;
				} else {
					step.t += a_delta;
				}
				if (step.animated) {
					a_host.Playing(step, a_delta);
				}
				if (!step.taken && step.t >= step.take) {
					step.taken = true;
					if (!step.dress && !step.keys.empty()) {
						step.dropId = a_host.Take(step);
					}
					for (const auto& key : step.keys) {
						if (const auto it = _units.find(key); it != _units.end()) {
							it->second.hidden = !step.dress;
							it->second.step   = false;
							changed           = true;
							if (step.dress) {
								it->second.off = false;
								a_host.Shown(key);
							}
						}
					}
				}
				if (step.taken && !step.dropped && step.dropId >= 0 && step.t >= step.drop) {
					step.dropped = true;
					a_host.Drop(step);
				}
				if (step.t < step.duration || !step.taken || (step.dropId >= 0 && !step.dropped)) {
					return changed;
				}
				_steps.erase(_steps.begin());
			}
			if (_animated) {
				_animated = false;
				a_host.Idle();
			}
			return changed;
		}

	private:
		// the unit is not part of its step any more (one whose hands have it already plays on)
		void Leave(const std::string& a_key)
		{
			for (auto& step : _steps) {
				if (!step.taken) {
					std::erase(step.keys, a_key);
				}
			}
		}

		void Queue(std::map<std::string, std::vector<std::string>>& a_parts, const std::vector<std::string>& a_order, bool a_dress)
		{
			std::vector<std::string> order;
			for (const auto& part : a_order) {
				if (a_parts.contains(part)) {
					order.push_back(part);
				}
			}
			for (const auto& [part, keys] : a_parts) {
				if (std::ranges::find(order, part) == order.end()) {
					order.push_back(part);
				}
			}
			if (a_dress) {
				std::ranges::reverse(order);
			}
			for (const auto& part : order) {
				if (a_dress) {  // a part that is partly an item to be equipped, partly only hidden pieces: one clip
					const auto same = std::ranges::find_if(_steps, [&](const Step& a_step) { return a_step.real && !a_step.begun && a_step.part == part; });
					if (same != _steps.end()) {
						same->keys.insert(same->keys.end(), a_parts[part].begin(), a_parts[part].end());
						continue;
					}
				}
				Step step;
				step.dress = a_dress;
				step.part  = part;
				step.keys  = std::move(a_parts[part]);
				_steps.push_back(std::move(step));
			}
		}

		std::map<std::string, Unit> _units;
		std::vector<Step>           _steps;  // the front one runs
		bool                        _animated = false;
	};
}
