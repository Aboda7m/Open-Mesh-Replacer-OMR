#pragma once

// 0.5.6: laying a piece into a basket by hand. No game types: omr/Carry.cpp runs it in the game, and it can be run outside of it.
//
// It starts when the hands take a piece off (the premade clip's "take", or no clip at all) and runs on top of whatever the animation does: both hands carry the
// piece to its place in the basket, the hips and the trunk go down as far as the arms need, the feet stay where they stand, the hands let go, and the body
// comes up again. Before the first piece the actor can be brought to the basket, its feet stepping along as far as it really gets.
// The undress and dress motions themselves can be played here too (Clips.h): the same keys as the premade clips, on whatever the actor is doing.
//
// Spaces: World is the game's (or the test's); the body frame is Rig.h's (origin on the floor under the actor, +X right, +Y forward, +Z up, scale 1).
#include "omr/motion/Clips.h"
#include "omr/motion/Rig.h"

namespace OMR::Motion
{
	struct CarryTimes  // seconds after the take
	{
		float carry, let, next;  // on the pile; the hands let go; the next step may begin
	};
	// Not gloves and boots: from over the head (headgear, tops) it is a longer way, and the clip for bottoms is still straightening up
	[[nodiscard]] inline CarryTimes TimesOf(bool a_slow)
	{
		const float carry = a_slow ? 1.15f : 0.85f;
		return { carry, carry + 0.10f, carry + 0.50f };
	}

	// How far from the actor (level, world units at scale 1) the middle of the basket may be. Tested in 5-unit steps with real outfits: under 30 the basket stands
	// on the feet, over 52 the arms come short. Best: where Walk brings it.
	inline constexpr float kReachLeast = 30.0f, kReachMost = 52.0f, kReachBest = 44.0f, kReachSide = 15.0f, kWalkMost = 90.0f;

	// The same for a basket of any size: that was measured with one of scale 1.5. a_half: from its middle to its outside, on the side the actor comes from (world units).
	struct Stand  // world units
	{
		float least, most, best;
	};
	[[nodiscard]] inline Stand StandAt(float a_half, float a_scale)
	{
		const float best = (std::max)(kReachBest * a_scale, a_half + 14.0f * a_scale);
		return { (std::max)(kReachLeast * a_scale, a_half + 7.0f * a_scale), (std::max)(kReachMost * a_scale, best + 6.0f * a_scale), best };
	}
	// Where the hands let go of a piece whose place is a_end: there, or as near to it as they get. The middle of a big basket is out of reach and its floor far below
	// its rim, a small one is lower than the hands go; the piece goes the rest of the way by itself. a_feet: the actor's place, a_rim: height of the rim (world).
	[[nodiscard]] inline Vec3 InReach(Vec3 a_end, const Vec3& a_feet, float a_rim, float a_scale)
	{
		const Vec3  way{ a_end.x - a_feet.x, a_end.y - a_feet.y, 0.0f };
		const float gone = Len(way), most = 54.0f * a_scale;
		if (gone > most) {
			a_end.x = a_feet.x + way.x * most / gone, a_end.y = a_feet.y + way.y * most / gone;
		}
		a_end.z = (std::max)({ a_end.z, a_rim - 19.0f * a_scale, a_feet.z + 20.0f * a_scale });
		return a_end;
	}

	inline constexpr float kAhead = 0.35f;  // seconds

	// Dressing out of the basket: seconds of the dress motion at which the piece is on the body (the hands have it there); until then it goes with the hands
	[[nodiscard]] inline float WornAt(std::string_view a_part)
	{
		return a_part == "bottom" ? 2.3f : a_part == "top" ? 2.2f : a_part == "feet" ? 1.5f : a_part == "hands" ? 1.6f : a_part == "head" ? 2.0f : 2.0f;
	}

	struct CarryJob  // world
	{
		Vec3  end;             // where the middle of the piece lies in the basket
		Vec3  centre;          // of the basket, on its floor
		float radius = 34.0f;  // hands this near to the centre stay over the rim
		float rim    = 0.0f;   // its height
		float half   = 8.0f;   // from the middle of the piece out to each hand
		bool  slow   = false;  // TimesOf
	};

	class CarryMotion
	{
	public:
		enum class Phase
		{
			kIdle,
			kWalk,
			kClip,
			kCarry,
			kRise
		};
		[[nodiscard]] Phase Now() const { return _phase; }
		[[nodiscard]] bool  Idle() const { return _phase == Phase::kIdle; }
		void                Reset() { *this = CarryMotion(); }

		// ── the way to the basket ───────────────────────────────────────────────────────────────────────────────
		// From where the actor stands (its root, a_from) to a_to. Returns the seconds the body is under way. Whoever moves the actor says each frame where it
		// really is (Went): the feet step by that, so an actor that is held up does not walk on the spot. Place: where it should be after so many seconds.
		float Walk(const Feedback& a_fb, const Vec3& a_from, const Vec3& a_to)
		{
			Measure(a_fb);
			const Vec3  way = { a_to.x - a_from.x, a_to.y - a_from.y, 0.0f };
			const float dist = Len(way) / (std::max)(a_fb.body.scale, 0.01f);
			_from = a_from, _way = way;
			_steps = std::clamp(static_cast<int>(std::ceil(dist / 20.0f)), 1, 5) + 1;  // the last one closes up
			_beat  = 0.30f;
			_t     = 0.0f;
			_went  = 0.0f;
			_since = 0.0f;
			_there = false;
			_phase = Phase::kWalk;
			// the foot that is farther back goes first
			const float back0 = Dot(a_fb.foot[0], a_fb.body.DirToBody(way)), back1 = Dot(a_fb.foot[1], a_fb.body.DirToBody(way));
			_first = back0 <= back1 ? 0 : 1;
			for (int s = 0; s < 2; ++s) {
				_home[s] = _plant[s] = _was[s] = a_fb.body.ToWorld(a_fb.foot[s]);
			}
			_step = -1;
			_planted = true;
			return Under();
		}
		[[nodiscard]] Vec3 Place(float a_seconds) const { return _from + _way * Gone(a_seconds); }
		float              Went(const Vec3& a_at)  // returns the share of the way that is behind it
		{
			const float all = Dot(_way, _way);
			const Vec3  gone{ a_at.x - _from.x, a_at.y - _from.y, 0.0f };
			if (_there) {
				return 1.0f;
			}
			_went           = all > 1e-4f ? std::clamp(Dot(gone, _way) / all, 0.0f, 1.0f) : 1.0f;
			return _went;
		}
		// As near as it gets (never quite the spot itself): the last step closes up and the walk is over
		void Arrived() { _there = true; }

		// ── an undress or dress motion ──────────────────────────────────────────────────────────────────────────
		// a_late: seconds of it that are over already
		void Play(const Feedback& a_fb, const LiveClip& a_clip, float a_late = 0.0f)
		{
			Measure(a_fb);
			Plant(a_fb);
			_clip  = &a_clip;
			_fetch = false;
			_clipT = _t = a_late;
			_phase = Phase::kClip;
		}

		// ── one piece ───────────────────────────────────────────────────────────────────────────────────────────
		void Begin(const Feedback& a_fb, const CarryJob& a_job)
		{
			Measure(a_fb);
			Plant(a_fb);
			_job   = a_job;
			_start = a_fb.body.ToWorld((a_fb.hand[0] + a_fb.hand[1]) * 0.5f);
			_t     = 0.0f;
			_over  = TimesOf(a_job.slow).carry;
			_fetch = false;
			_phase = Phase::kCarry;
		}
		// The way back: what lies at a_job.end (InReach) is taken out of the basket. The hands are there a_grab seconds from now; then they go on into the motion
		// being played (Play first), or are let go into whatever the animation does (a premade clip, or none).
		void Fetch(const Feedback& a_fb, const CarryJob& a_job, float a_grab)
		{
			Measure(a_fb);
			Plant(a_fb);
			if (_phase != Phase::kClip) {
				_clip  = nullptr;
				_t     = 0.0f;
				_phase = Phase::kClip;
			}
			_job   = a_job;
			_start = a_fb.body.ToWorld((a_fb.hand[0] + a_fb.hand[1]) * 0.5f);
			_grab = _over = _t + a_grab;
			_fetch        = true;
		}
		void Release()
		{
			if (_phase == Phase::kCarry) {
				_phase = Phase::kRise;
				_t     = 0.0f;
			}
		}
		// Everything is let go at once: a fight, the actor is carried off
		void Stop()
		{
			if (_phase != Phase::kIdle) {
				_phase = Phase::kRise;
				_t     = 9.0f;
			}
		}

		// How far along the way the piece is (0 to 1), and where its middle is (world)
		[[nodiscard]] float Along() const { return Smooth(_t / _over); }
		[[nodiscard]] float Age() const { return _t; }
		[[nodiscard]] Vec3  Hand(int a_side) const { return _wanted[a_side]; }  // world: where that hand should be by now
		[[nodiscard]] Vec3  Middle(const BodyFrame& a_body, float a_ahead = 0.0f) const
		{
			const float u   = Smooth((_t + a_ahead) / _over);
			const Vec3  end = _job.end + Vec3{ 0, 0, 1.5f };
			// past the front of the body, not through it
			const Vec3 ahead = a_body.ToBody(end);
			const Vec3 way  = a_body.ToWorld({ ahead.x * 0.5f, (std::max)(24.0f, ahead.y * 0.6f), _hips + 5.0f });
			return _start * ((1 - u) * (1 - u)) + way * (2 * u * (1 - u)) + end * (u * u);
		}

		// Every frame, for the solver. a_fb: what the last frame was like. a_command keeps modelToWorld, hasFloor and floorZ, which are the caller's.
		void Update(float a_dt, const Feedback& a_fb, Command& a_command)
		{
			const auto keep = a_command;
			a_command              = Command{};
			a_command.modelToWorld = keep.modelToWorld;
			a_command.hasFloor     = keep.hasFloor;
			a_command.floorZ       = keep.floorZ;
			a_command.faceHips     = false;
			a_command.pitchSpeed   = 14.0f;
			a_command.shiftRate    = 60.0f;
			a_command.limits       = _limits;
			a_command.tableSeq     = _table;
			if (_phase == Phase::kIdle) {
				return;
			}
			if ((++_frame & 3) == 0) {
				++_table;  // the clip below goes on: how far the trunk bends is measured again
			}
			if (_phase == Phase::kWalk) {  // no farther than the body has come
				_t = (std::max)(_t, (std::min)(_t + a_dt * 1.5f, _there || _went > 0.97f ? _t + a_dt : _went * Under()));
				_since += a_dt;
				if (_since > Under() * 3.0f + 3.0f) {  // whoever moves the actor has forgotten it
					_t = 1.0e6f;
				}
			} else {
				_t += a_dt;
			}
			Measure(a_fb);
			const auto& body = a_fb.body;
			float       need = 0.0f;
			if (_phase == Phase::kWalk) {
				StepFeet();
				need = 0.10f;  // (knees that give a little: a leg out straight cannot step)
				if (_t >= static_cast<float>(_steps) * _beat) {
					_phase = Phase::kRise;
					_t     = 0.0f;
				}
			} else if (_phase == Phase::kClip) {
				_clipT = _t;
				if (_t >= (_clip ? _clip->duration : _grab + kInto + 0.05f)) {
					_phase = Phase::kRise;
					_fetch = false;
					_t     = 0.0f;
				} else {
					for (int s = 0; s < 2; ++s) {
						auto& hand = a_command.hand[s];
						if (_clip) {
							PoseHand(a_fb, s, hand);
						}
						if (!_fetch) {
							continue;
						}
						// out of the basket: the hands go to the piece, and from there on into the motion
						if (_t < _grab + kInto) {
							const auto moved = hand;
							Grip(body, s, hand);
							hand.curl = _t < _grab ? 0.1f : 0.5f;
							if (_t < _grab) {
								need = (std::max)(need, ReachFor(body.ToBody(Place(body, s, kAhead)), s));
							} else {
								auto own = moved;
								if (!own.drive) {  // no motion of its own to go on into: up and out of the basket, in front of the body
									own          = hand;
									own.target   = body.ToWorld({ (s == 0 ? -1.0f : 1.0f) * _job.half, 17.0f, _hips + 16.0f });
								}
								const float u = Smooth((_t - _grab) / kInto);
								Vec3        at = Lerp(hand.target, own.target, u);
								if (own.target.z < hand.target.z) {
									at.z = hand.target.z + (own.target.z - hand.target.z) * u * u * u * u;  // out over the rim first, then down
								}
								hand.target = Lerp(OverRim(body, at), at, u * u * u * u);
								hand.fingers  = Norm(Lerp(hand.fingers, own.fingers, u));
								hand.palm     = Norm(Lerp(hand.palm, own.palm, u));
								hand.pole     = Norm(Lerp(hand.pole, own.pole, u));
								hand.rotBlend = 1.0f + (own.rotBlend - 1.0f) * u;
							}
							_wanted[s] = hand.target;
						}
						if (hand.drive) {
							need = (std::max)(need, ReachFor(body.ToBody(hand.target), s));
						}
					}
				}
			} else if (_phase == Phase::kCarry) {
				for (int s = 0; s < 2; ++s) {
					auto& hand = a_command.hand[s];
					Grip(body, s, hand);
					_wanted[s] = hand.target;
					// hips and trunk are slower than hands: they go by where the hands will be
					need = (std::max)({ need, ReachFor(body.ToBody(hand.target), s), ReachFor(body.ToBody(Place(body, s, kAhead)), s) });
				}
			}
			_reach += (need - _reach) * EaseShare(0.11f, a_dt);
			// The hips and the trunk: from the clip's own place (whatever it does just now) to where the reach wants them
			// ... or the motion being played: its own curves, let go gently when the hands go on to the basket or it is over
			_share += ((_phase == Phase::kClip && (!_fetch || _t > _grab + 0.3f) ? 1.0f : 0.0f) - _share) * EaseShare(0.10f, a_dt);
			const float drop = _clip ? _share * At(_clip->drop, _clipT) : 0.0f, set = _clip ? _share * At(_clip->back, _clipT) : 0.0f;
			const float lean = _clip ? _share * At(_clip->bend, _clipT) : 0.0f, neck = _clip ? _share * At(_clip->neck, _clipT) : 0.0f;
			const float w    = Smooth((std::max)({ _reach / 0.12f, drop / 4.0f, lean / 6.0f }));
			const float down = (std::max)(34.0f * _reach, drop * _size), back = (std::max)(9.0f * _reach, set * _size), bend = Rad((std::max)(70.0f * _reach, 0.8f * lean));
			a_command.tuck   = Rad(neck + 0.3f * lean);
			const Vec3  own = a_fb.clipPelvis - a_fb.shift;  // the clip's hips
			a_command.shift = Vec3{ 0.0f, (_hipsY - back - own.y) * w, (_hips - down - own.z) * w };
			const float shoulders = (a_fb.clipShoulder[0].z + a_fb.clipShoulder[1].z) * 0.5f - a_fb.shift.z + a_command.shift.z;
			a_command.shoulderGoal = w > 0.001f;
			a_command.shoulderZ    = shoulders + (_hips - down + _up * std::cos(bend) - shoulders) * w;
			a_command.active       = true;
			// the feet stay planted until the hips are up again: let go before that, they go through the floor
			const bool done = _phase == Phase::kRise && _t > 0.35f && _reach < 0.02f && _share < 0.02f && std::fabs(a_fb.shift.z) < 0.7f;
			if (done || (_phase == Phase::kRise && _t > 9.0f)) {
				a_command.active = false;
				a_command.shift  = {};
				a_command.shoulderGoal = false;
				a_command.tuck   = 0.0f;
				_reach           = 0.0f;
				_share           = 0.0f;
				_clip            = nullptr;
				_planted         = false;
				_phase           = Phase::kIdle;
				return;
			}
			for (int s = 0; s < 2; ++s) {
				auto& leg   = a_command.leg[s];
				leg.drive   = true;
				leg.target  = _plant[s];
				leg.hasPole = true;
				leg.pole    = Norm({ s == 0 ? -0.3f : 0.3f, 0.95f, 0.0f });
			}
		}

	private:
		[[nodiscard]] static float Smooth(float a_x)
		{
			a_x = std::clamp(a_x, 0.0f, 1.0f);
			return a_x * a_x * (3.0f - 2.0f * a_x);
		}

		// What this body measures, standing. Lengths of bones, so it does not matter what the animation does; the longest seen counts (a bent back is shorter).
		void Measure(const Feedback& a_fb)
		{
			if (a_fb.frames == 0) {
				return;
			}
			const float leg = Len(a_fb.knee[0] - a_fb.hip[0]) + Len(a_fb.foot[0] - a_fb.knee[0]);
			_hips           = K::kAnkle + leg * 0.985f;
			_up             = (std::max)(_up, Len((a_fb.clipShoulder[0] + a_fb.clipShoulder[1]) * 0.5f - a_fb.clipPelvis));
			_size           = _hips / 68.0f;  // (what the keys were made for)
			_out            = Len(a_fb.clipShoulder[1] - a_fb.clipShoulder[0]) * 0.5f;
			_arm            = (std::max)(a_fb.armLength[0], 1.0f);
			if (_phase == Phase::kIdle) {
				_hipsY  = std::clamp(a_fb.clipPelvis.y, -6.0f, 6.0f);
				_head   = a_fb.clipHead.z - a_fb.shift.z;
				_limits = { a_fb.posture.raiseRoom, a_fb.posture.foldRoom, a_fb.posture.spineFlex };
			}
		}
		// While over the basket, the hands stay above its rim
		[[nodiscard]] Vec3 OverRim(const BodyFrame& a_body, Vec3 a_at) const
		{
			const float past = (std::max)(0.0f, Len(Vec3{ a_at.x - _job.centre.x, a_at.y - _job.centre.y, 0.0f }) - _job.radius);
			a_at.z           = (std::max)(a_at.z, _job.rim + 3.0f * a_body.scale - 3.0f * past);  // (no step at the edge: a hand would jump there)
			return a_at;
		}
		// Where a hand is that holds the piece on its way (Middle)
		[[nodiscard]] Vec3 Place(const BodyFrame& a_body, int a_side, float a_ahead) const
		{
			return OverRim(a_body, Middle(a_body, a_ahead) + a_body.Right() * ((a_side == 0 ? -1.0f : 1.0f) * _job.half));
		}
		void Grip(const BodyFrame& a_body, int a_side, HandCommand& a_hand) const
		{
			const float out = a_side == 0 ? -1.0f : 1.0f;
			a_hand          = {};
			a_hand.drive    = true;
			a_hand.target   = Place(a_body, a_side, 0.0f);
			a_hand.pole     = { out, -0.5f, -0.4f };
			a_hand.curl     = 0.35f;
			a_hand.rot      = HandRot::kFacing;
			a_hand.palm     = a_body.Right() * -out;
			a_hand.fingers  = Norm(a_body.forward * 0.75f + Vec3{ 0, 0, -0.65f });
		}

		void Plant(const Feedback& a_fb)
		{
			for (int s = 0; s < 2 && !_planted; ++s) {
				_plant[s] = a_fb.body.ToWorld(a_fb.foot[s]);
			}
			_planted = true;
		}

		[[nodiscard]] static float At(const std::vector<Key>& a_keys, float a_t)
		{
			for (std::size_t i = 0; i < a_keys.size(); ++i) {
				if (a_t <= a_keys[i].t) {
					return i == 0 ? a_keys[0].v : Mix(a_keys[i - 1].v, a_keys[i].v, Smooth((a_t - a_keys[i - 1].t) / (std::max)(1e-4f, a_keys[i].t - a_keys[i - 1].t)));
				}
			}
			return a_keys.empty() ? 0.0f : a_keys.back().v;
		}
		[[nodiscard]] static float Mix(float a_a, float a_b, float a_u) { return a_a + (a_b - a_a) * a_u; }
		// one hand of the motion being played
		void PoseHand(const Feedback& a_fb, int a_side, HandCommand& a_hand) const
		{
			const auto& keys = _clip->hand[a_side];
			std::size_t i    = 0;
			while (i < keys.size() && keys[i].t < _t) {
				++i;
			}
			if (keys.empty()) {
				return;
			}
			const auto  place = [&](const HandKey& a_key) { return Vec3{ a_key.x * _size, a_key.y * _size, a_key.head ? _head + a_key.z : a_key.z * _size }; };
			const auto& b = keys[(std::min)(i, keys.size() - 1)];
			const auto& a = keys[i > 0 ? i - 1 : 0];
			const float u = i == 0 || i == keys.size() ? 1.0f : Smooth((_t - a.t) / (std::max)(1e-4f, b.t - a.t));
			// (a key of weight 0 has no place of its own: the hand goes from, or back to, where the animation has it)
			const Vec3  own  = a_fb.clipHand[a_side], from = a.w > 0.0f ? place(a) : own, to = b.w > 0.0f ? place(b) : own;
			const float w    = Mix(a.w, b.w, u);
			if (w < 0.02f) {
				return;
			}
			const Vec3  at = Lerp(from, to, u);
			const float out = a_side == 0 ? -1.0f : 1.0f;
			const auto& e   = _clip->elbow[a_side];
			a_hand.drive    = true;
			a_hand.target   = a_fb.body.ToWorld(at);
			a_hand.pole     = Norm({ e[0] * out, e[1], e[2] });
			a_hand.curl     = At(_clip->grip[a_side], _t);
			// the hand goes on the way the forearm points, its palm towards the body
			const Vec3  shoulder = a_fb.shoulder[a_side], line = at - shoulder, dir = Norm(line);
			const float half = _arm * 0.5f, along = Len(line) * 0.5f;
			const Vec3  side = Norm(a_hand.pole - dir * Dot(a_hand.pole, dir));
			const Vec3  elbow = shoulder + dir * along + side * std::sqrt((std::max)(0.0f, half * half - along * along));
			const Vec3  fore  = Norm(at - elbow);
			const Vec3  in    = Vec3{ -out, 0.15f, 0.0f };
			a_hand.rot        = HandRot::kFacing;
			a_hand.rotBlend   = 0.8f * w;
			a_hand.fingers    = a_fb.body.DirToWorld(fore);
			a_hand.palm       = a_fb.body.DirToWorld(Norm(in - fore * Dot(in, fore)));
		}

		// 0 standing, 1 as far down as it goes: the least with which this shoulder has a_target (body frame) in reach
		[[nodiscard]] float ReachFor(const Vec3& a_target, int a_side) const
		{
			float best = 0.0f, nearest = 1.0e9f;
			for (int i = 0; i <= 40; ++i) {
				const float s = static_cast<float>(i) / 40.0f, a = Rad(70.0f * s);
				const Vec3  shoulder{ a_side == 0 ? -_out : _out, _hipsY - 9.0f * s + _up * std::sin(a), _hips - 34.0f * s + _up * std::cos(a) };
				const float d = Len(a_target - shoulder);
				if (d <= 0.86f * _arm) {
					return s;
				}
				if (d < nearest) {
					nearest = d;
					best    = s;
				}
			}
			return best;
		}

		// the body is under way for all but the last step
		[[nodiscard]] float Under() const { return (static_cast<float>(_steps) - 0.5f) * _beat; }
		[[nodiscard]] float Gone(float a_t) const { return std::clamp(a_t / Under(), 0.0f, 1.0f); }
		void                StepFeet()
		{
			const int now = (std::min)(static_cast<int>(_t / _beat), _steps - 1);
			for (; _step < now; ++_step) {
				if (_step >= 0) {
					_plant[Side(_step)] = Landing(_step);
				}
				_was[Side(_step + 1)] = _plant[Side(_step + 1)];
			}
			const int   s = Side(now);
			const float v = std::clamp(_t / _beat - static_cast<float>(now), 0.0f, 1.0f);
			_plant[s]     = Lerp(_was[s], Landing(now), Smooth(v)) + Vec3{ 0, 0, 5.0f * std::sin(kPi * v) };
			if (v >= 1.0f) {
				_plant[s] = Landing(now);
			}
		}
		[[nodiscard]] int  Side(int a_step) const { return (_first + a_step) & 1; }
		[[nodiscard]] Vec3 Landing(int a_step) const  // ahead of the body, by half of what it goes until this foot is lifted again
		{
			return _home[Side(a_step)] + _way * (a_step >= _steps - 2 ? 1.0f : Gone((static_cast<float>(a_step) + 2.0f) * _beat));
		}

		static constexpr float kInto = 0.45f;  // seconds from the basket into the motion
		Phase         _phase = Phase::kIdle;
		bool          _fetch = false;
		float         _grab = 0.0f, _over = 1.0f;
		float         _t     = 0.0f, _reach = 0.0f, _went = 0.0f, _since = 0.0f;
		bool          _there = false;
		CarryJob      _job;
		const LiveClip* _clip = nullptr;  // (LiveClips lives as long as the program)
		float         _clipT = 0.0f, _share = 0.0f, _size = 1.0f, _head = 110.0f;
		Vec3          _start, _from, _way, _home[2], _plant[2], _was[2], _wanted[2];
		int           _steps = 0, _step = -1, _first = 0;
		float         _beat    = 0.30f;
		bool          _planted = false;
		float         _hips = 68.0f, _hipsY = 0.0f, _up = 0.0f, _out = 13.0f, _arm = 38.0f;
		PostureLimits _limits;
		std::uint32_t _table = 1, _frame = 0;
	};
}
