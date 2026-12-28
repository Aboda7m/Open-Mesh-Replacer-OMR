#pragma once

#include "Overlap.h"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

// Underlayers: the body's weights for an underlayer shape.
//
// An underlayer follows the body only as far as its own weights say. Lace authored on an armour's private bones, or on
// the spine where the body under it hangs on breast or butt bones, stays put while the body moves, and the body comes
// through it. Here every underlayer vertex takes the weights of the point of the body surface closest to it (the
// three corners of that body triangle, blended by where the point lies in it), so it moves exactly as the skin under
// it moves, whatever moves the skin: animation, physics, or nothing at all under an armour whose own body is rigid.
// "Physics" needs no copy of its own: physics moves bones, and the vertex is now on the same bones.
//
// Both shapes are compared at rest (their skin space, as in the files), not in the current pose. The underlayer's skin
// space is carried into each body shape's through a bone the two share. A vertex with no body within reach keeps its
// authored weights. The result is a new bone list (the bones still used, in their old order, then the body's) and a
// new vertex block that differs from the old one in the twelve skinning bytes of each vertex only.
//
// No game types in here, so it can be tested outside the game. Underlayer.cpp turns the plan into
// engine data on a private copy of the underlayer.
namespace OMR::Reskin
{
	using Overlap::RawShape;
	using Overlap::Vec3;
	using Overlap::Xf;
	using Overlap::XfD;

	struct Params
	{
		float         reach    = 3.0f;  // a body surface farther than this from a vertex (at rest) leaves it as authored
		std::uint32_t maxBones = 80;    // the most bones the new list may have
	};

	struct Bone
	{
		std::string name;
		Xf          skinToBone;           // from the underlayer's skin space
		Vec3        boundCenter;          // around the vertices it moves now, bone space
		float       boundRadius = 0.0f;
		int         own         = -1;     // its index in the underlayer's old bone list, or -1: a bone of the body
	};

	struct Plan
	{
		bool                      ok = false;
		std::string               why;    // when not ok: nothing is to be changed
		std::vector<Bone>         bones;
		std::vector<std::uint8_t> block;  // the new vertex block
		// facts for the logs
		std::uint32_t vertices = 0, fromBody = 0, kept = 0;
		std::uint32_t bonesBefore = 0, bonesAdded = 0, bonesUnused = 0, bonesCut = 0;
		float         weightCut = 0.0f;       // share of all weight that sat on bones cut to stay under maxBones
		float         restMismatch = 0.0f;    // how far the two rigs' rest poses disagree (units), over the shared bones
		std::vector<std::string> notes;
	};

	namespace detail
	{
		struct Source
		{
			Overlap::Layout                          layout;
			std::vector<Vec3>                        p;
			std::vector<std::array<float, 4>>        w;
			std::vector<std::array<std::uint8_t, 4>> i;
			std::vector<std::uint32_t>               tri;
		};

		// the shape as the file has it: positions in skin space, the four weights and bone indices of each vertex
		inline bool Read(const RawShape& a_raw, Source& a_out, std::string& a_why)
		{
			if (!a_raw.unread.empty()) {
				a_why = a_raw.unread;
				return false;
			}
			if (a_raw.partitions.empty() || a_raw.vertexCount == 0 || a_raw.bones.empty()) {
				a_why = "no partitions, vertices or bones";
				return false;
			}
			a_out.layout = Overlap::ReadLayout(a_raw.partitions[0].vertexDesc);
			if (!a_out.layout.ok) {
				a_why = a_out.layout.why;
				return false;
			}
			const std::size_t count = a_raw.vertexCount, size = a_out.layout.size;
			if (a_raw.block.size() != count * size) {
				a_why = "the vertex block has another size than its vertices need";
				return false;
			}
			a_out.p.resize(count);
			a_out.w.resize(count);
			a_out.i.resize(count);
			for (std::size_t v = 0; v < count; ++v) {
				const auto* at = a_raw.block.data() + v * size;
				std::memcpy(&a_out.p[v], at, sizeof(float) * 3);
				std::uint16_t half[4];
				std::memcpy(half, at + a_out.layout.skinOffset, sizeof(half));
				std::memcpy(a_out.i[v].data(), at + a_out.layout.skinOffset + 8, 4);
				for (int k = 0; k < 4; ++k) {
					const float weight = Overlap::PF::HalfToFloat(half[k]);
					a_out.w[v][k]      = std::isfinite(weight) && weight > 0.0f ? weight : 0.0f;
					if (a_out.w[v][k] > 0.0f && a_out.i[v][k] >= a_raw.bones.size()) {
						a_why = "a weighted bone index is outside the bone list";
						return false;
					}
				}
				if (!Overlap::Finite(a_out.p[v])) {
					a_why = "a position is not a number";
					return false;
				}
			}
			for (const auto& part : a_raw.partitions) {
				if (part.sameBlock == 0 || part.vertexDesc != a_raw.partitions[0].vertexDesc) {
					continue;
				}
				for (std::size_t t = 0; t + 2 < part.triList.size(); t += 3) {
					const std::uint32_t a = part.triList[t], b = part.triList[t + 1], c = part.triList[t + 2];
					if (a < count && b < count && c < count && a != b && b != c && a != c) {
						a_out.tri.insert(a_out.tri.end(), { a, b, c });
					}
				}
			}
			return true;
		}

		[[nodiscard]] inline Xf ToF(const XfD& a)
		{
			Xf out;
			for (int i = 0; i < 3; ++i) {
				for (int j = 0; j < 3; ++j) {
					out.r[i][j] = static_cast<float>(a.r[i][j]);
				}
			}
			out.t = { static_cast<float>(a.t[0]), static_cast<float>(a.t[1]), static_cast<float>(a.t[2]) };
			out.s = static_cast<float>(a.s);
			return out;
		}

		// how far two transforms put a point one unit off the origin apart, at most
		[[nodiscard]] inline float Apart(const XfD& a, const XfD& b)
		{
			double rotation = 0.0, translation = 0.0;
			for (int i = 0; i < 3; ++i) {
				for (int j = 0; j < 3; ++j) {
					rotation = (std::max)(rotation, std::fabs(a.r[i][j] * a.s - b.r[i][j] * b.s));
				}
				translation += (a.t[i] - b.t[i]) * (a.t[i] - b.t[i]);
			}
			return static_cast<float>(std::sqrt(translation) + rotation);
		}

		// where a_point lies in a triangle, as three shares that add up to 1
		inline void Shares(Vec3 a_point, const Overlap::Triangle& t, float a_out[3])
		{
			const Vec3  v0 = t.b - t.a, v1 = t.c - t.a, v2 = a_point - t.a;
			const float d00 = Overlap::Dot(v0, v0), d01 = Overlap::Dot(v0, v1), d11 = Overlap::Dot(v1, v1);
			const float d20 = Overlap::Dot(v2, v0), d21 = Overlap::Dot(v2, v1), denom = d00 * d11 - d01 * d01;
			if (std::fabs(denom) < 1e-20f) {
				a_out[0] = 1.0f;
				a_out[1] = a_out[2] = 0.0f;
				return;
			}
			const float v = std::clamp((d11 * d20 - d01 * d21) / denom, 0.0f, 1.0f);
			const float w = std::clamp((d00 * d21 - d01 * d20) / denom, 0.0f, 1.0f - v);
			a_out[0]      = 1.0f - v - w;
			a_out[1]      = v;
			a_out[2]      = w;
		}

		struct Influence
		{
			std::uint32_t bone   = 0;  // an id in the registry below
			float         weight = 0.0f;
		};
	}

	// a_under: the underlayer shape. a_bodies: every skin shape worn now (the race skin, an armour's own body).
	inline Plan Make(const RawShape& a_under, const std::vector<const RawShape*>& a_bodies, const Params& a_params)
	{
		using namespace detail;
		Plan   plan;
		Source under;
		if (!Read(a_under, under, plan.why)) {
			return plan;
		}
		const std::size_t count = under.p.size();
		plan.vertices           = static_cast<std::uint32_t>(count);
		plan.bonesBefore        = static_cast<std::uint32_t>(a_under.bones.size());

		// ── every bone that may end up in the list: the underlayer's own first (id = old index), then the body's ──
		struct Entry
		{
			std::string name;
			XfD         skinToBone;  // from the underlayer's skin space
			int         own = -1;
		};
		std::vector<Entry>                   registry;
		std::map<std::string, std::uint32_t> byName;
		for (std::size_t i = 0; i < a_under.bones.size(); ++i) {
			registry.push_back({ a_under.bones[i].name, Overlap::ToD(a_under.bones[i].skinToBone), static_cast<int>(i) });
			byName.emplace(a_under.bones[i].name, static_cast<std::uint32_t>(i));  // a repeated name keeps its first index
		}

		// ── the body shapes, at rest, in the underlayer's skin space ──
		struct Body
		{
			Source                     source;
			std::vector<std::uint32_t> bone;  // its bone index -> registry id
		};
		std::vector<Body> bodies;
		Overlap::Tree     all, largest;
		std::size_t       most = 0, mostTriangles = 0;
		for (const auto* raw : a_bodies) {
			Body        body;
			std::string why;
			if (!raw || !Read(*raw, body.source, why)) {
				if (raw) {
					plan.notes.push_back("body shape '" + raw->name + "' not used: " + why);
				}
				continue;
			}
			// the underlayer's skin space -> this body's, through each bone both have; they must agree
			bool  have = false;
			XfD   toBody;
			float apart = 0.0f;
			for (const auto& theirs : raw->bones) {
				const auto mine = byName.find(theirs.name);
				if (mine == byName.end() || registry[mine->second].own < 0) {
					continue;
				}
				const XfD through = Overlap::Compose(Overlap::Inverse(Overlap::ToD(theirs.skinToBone)), registry[mine->second].skinToBone);
				if (!have) {
					toBody = through;
					have   = true;
				} else {
					apart = (std::max)(apart, Apart(toBody, through));
				}
			}
			if (!have) {
				plan.notes.push_back("body shape '" + raw->name + "' not used: it shares no bone with the underlayer, so the two cannot be laid over each other");
				continue;
			}
			if (apart > 1.0f) {
				plan.notes.push_back(Overlap::Text("body shape '%s' not used: its rest pose and the underlayer's disagree by %.2f units", raw->name.c_str(), apart));
				continue;
			}
			plan.restMismatch = (std::max)(plan.restMismatch, apart);
			const XfD toUnder = Overlap::Inverse(toBody);
			for (auto& point : body.source.p) {
				point = Overlap::Apply(toUnder, point);
			}
			body.bone.resize(raw->bones.size());
			for (std::size_t i = 0; i < raw->bones.size(); ++i) {
				const auto found = byName.find(raw->bones[i].name);
				if (found != byName.end()) {
					body.bone[i] = found->second;
				} else {
					body.bone[i] = static_cast<std::uint32_t>(registry.size());
					byName.emplace(raw->bones[i].name, body.bone[i]);
					registry.push_back({ raw->bones[i].name, Overlap::Compose(Overlap::ToD(raw->bones[i].skinToBone), toBody), -1 });
				}
			}
			if (body.source.tri.size() / 3 > mostTriangles) {
				mostTriangles = body.source.tri.size() / 3;
				most          = bodies.size();
			}
			bodies.push_back(std::move(body));
		}
		if (bodies.empty()) {
			plan.why = "no body shape to take weights from";
			return plan;
		}
		for (std::uint32_t b = 0; b < bodies.size(); ++b) {
			const auto& source = bodies[b].source;
			for (std::uint32_t t = 0; t + 2 < source.tri.size(); t += 3) {
				const Overlap::Triangle triangle{ source.p[source.tri[t]], source.p[source.tri[t + 1]], source.p[source.tri[t + 2]], b, t / 3 };
				all.Add(triangle);
				if (b == most) {
					largest.Add(triangle);
				}
			}
		}
		all.Build();
		largest.Build();

		// ── the weights of each vertex ──
		std::vector<std::array<Influence, 4>> influence(count);
		for (std::size_t v = 0; v < count; ++v) {
			std::array<Influence, 12> found{};
			int                       used = 0;
			const auto                add  = [&](std::uint32_t a_bone, float a_weight) {
                if (a_weight <= 0.0f) {
                    return;
                }
                for (int k = 0; k < used; ++k) {
                    if (found[static_cast<std::size_t>(k)].bone == a_bone) {
                        found[static_cast<std::size_t>(k)].weight += a_weight;
                        return;
                    }
                }
                if (used < 12) {
                    found[static_cast<std::size_t>(used++)] = { a_bone, a_weight };
                }
			};
			Overlap::Tree::Hit   hit;
			const Overlap::Tree* tree = &all;
			if (all.Closest(under.p[v], a_params.reach, hit)) {
				// the outer body before a small shape lying just inside it (the shapes around the body's openings)
				Overlap::Tree::Hit outer;
				if (all.Triangles()[hit.triangle].mesh != most && largest.Closest(under.p[v], hit.distance + 0.1f, outer)) {
					hit  = outer;
					tree = &largest;
				}
				const auto& triangle = tree->Triangles()[hit.triangle];
				const auto& body     = bodies[triangle.mesh];
				float       share[3];
				Shares(hit.point, triangle, share);
				for (int corner = 0; corner < 3; ++corner) {
					const auto vertex = body.source.tri[triangle.index * 3 + static_cast<std::uint32_t>(corner)];
					for (int k = 0; k < 4; ++k) {
						add(body.bone[body.source.i[vertex][k]], share[corner] * body.source.w[vertex][k]);
					}
				}
			}
			if (used > 0) {
				++plan.fromBody;
			} else {
				++plan.kept;
				for (int k = 0; k < 4; ++k) {
					if (under.w[v][k] > 0.0f) {  // (an unused slot's index byte may be anything)
						add(byName[a_under.bones[under.i[v][k]].name], under.w[v][k]);
					}
				}
			}
			std::sort(found.begin(), found.begin() + used, [](const Influence& l, const Influence& r) { return l.weight > r.weight; });
			float sum = 0.0f;
			for (int k = 0; k < 4 && k < used; ++k) {
				sum += found[static_cast<std::size_t>(k)].weight;
			}
			for (int k = 0; k < 4 && k < used && sum > 0.0f; ++k) {
				influence[v][static_cast<std::size_t>(k)] = { found[static_cast<std::size_t>(k)].bone, found[static_cast<std::size_t>(k)].weight / sum };
			}
		}
		if (plan.fromBody == 0) {
			plan.why = Overlap::Text("no body surface within %.1f units of any vertex", a_params.reach);
			return plan;
		}

		// ── which bones are used; cut the lightest while there are too many ──
		std::vector<double> total(registry.size(), 0.0);
		const auto          tally = [&] {
            std::fill(total.begin(), total.end(), 0.0);
            for (const auto& four : influence) {
                for (const auto& one : four) {
                    total[one.bone] += one.weight;
                }
            }
		};
		tally();
		std::vector<std::uint8_t> barred(registry.size(), 0);  // cutting it would leave a vertex without any bone to go to
		const auto                usedCount = [&] { return static_cast<std::uint32_t>(std::count_if(total.begin(), total.end(), [](double a_weight) { return a_weight > 0.0; })); };
		while (usedCount() > (std::max)(a_params.maxBones, 1u)) {
			std::size_t lightest = registry.size();
			for (std::size_t b = 0; b < registry.size(); ++b) {
				if (total[b] > 0.0 && !barred[b] && (lightest == registry.size() || total[b] < total[lightest])) {
					lightest = b;
				}
			}
			if (lightest == registry.size()) {
				plan.why = Overlap::Text("the shape needs more than %u bones and none can be left out", a_params.maxBones);
				return plan;
			}
			// a vertex that hangs on this bone alone goes to the bone that most often shares vertices with it
			bool                alone = false;
			std::vector<double> shared(registry.size(), 0.0);
			for (const auto& four : influence) {
				float mine = 0.0f;
				for (const auto& one : four) {
					mine += one.bone == lightest ? one.weight : 0.0f;
				}
				if (mine <= 0.0f) {
					continue;
				}
				alone = alone || mine >= 0.999f;
				for (const auto& one : four) {
					if (one.bone != lightest && one.weight > 0.0f) {
						shared[one.bone] += static_cast<double>((std::min)(mine, one.weight));
					}
				}
			}
			std::size_t partner = registry.size();
			for (std::size_t b = 0; b < registry.size(); ++b) {
				if (shared[b] > 0.0 && (partner == registry.size() || shared[b] > shared[partner])) {
					partner = b;
				}
			}
			if (alone && partner == registry.size()) {
				barred[lightest] = 1;
				continue;
			}
			for (auto& four : influence) {
				float rest = 0.0f;
				bool  hit  = false;
				for (auto& one : four) {
					if (one.bone == lightest && one.weight > 0.0f) {
						one = Influence{};
						hit = true;
					}
					rest += one.weight;
				}
				if (hit && rest <= 0.0f) {
					four[0] = { static_cast<std::uint32_t>(partner), 1.0f };
				} else if (hit) {
					std::sort(four.begin(), four.end(), [](const Influence& l, const Influence& r) { return l.weight > r.weight; });
					for (auto& one : four) {
						one.weight = one.weight / rest;
					}
				}
			}
			plan.weightCut += static_cast<float>(total[lightest] / static_cast<double>(count));
			++plan.bonesCut;
			tally();
		}

		// ── the new list: the bones still used in their old order, then the body's ──
		std::vector<int> slot(registry.size(), -1);
		for (std::size_t b = 0; b < registry.size(); ++b) {
			if (total[b] <= 0.0) {
				plan.bonesUnused += registry[b].own >= 0 ? 1u : 0u;
				continue;
			}
			slot[b] = static_cast<int>(plan.bones.size());
			Bone bone;
			bone.name       = registry[b].name;
			bone.skinToBone = ToF(registry[b].skinToBone);
			bone.own        = registry[b].own;
			plan.bonesAdded += bone.own < 0 ? 1u : 0u;
			plan.bones.push_back(std::move(bone));
		}
		if (plan.bones.empty() || plan.bones.size() > 255) {
			plan.why = "the new bone list is empty or too long for a byte index";
			return plan;
		}

		// ── bone bounds (the engine places and culls the shape by them) and the new block ──
		std::vector<Vec3>          low(plan.bones.size(), Vec3{ 1e30f, 1e30f, 1e30f }), high(plan.bones.size(), Vec3{ -1e30f, -1e30f, -1e30f });
		std::vector<std::uint8_t>  moves(plan.bones.size(), 0);
		const auto                 inBone = [&](std::size_t a_registry, Vec3 a_point) { return Overlap::Apply(registry[a_registry].skinToBone, a_point); };
		for (std::size_t v = 0; v < count; ++v) {
			for (const auto& one : influence[v]) {
				if (one.weight <= 0.0f) {
					continue;
				}
				const auto s = static_cast<std::size_t>(slot[one.bone]);
				const Vec3 q = inBone(one.bone, under.p[v]);
				low[s]       = { (std::min)(low[s].x, q.x), (std::min)(low[s].y, q.y), (std::min)(low[s].z, q.z) };
				high[s]      = { (std::max)(high[s].x, q.x), (std::max)(high[s].y, q.y), (std::max)(high[s].z, q.z) };
				moves[s]     = 1;
			}
		}
		for (std::size_t s = 0; s < plan.bones.size(); ++s) {
			if (moves[s]) {
				plan.bones[s].boundCenter = (low[s] + high[s]) * 0.5f;
			}
		}
		for (std::size_t v = 0; v < count; ++v) {
			for (const auto& one : influence[v]) {
				if (one.weight > 0.0f) {
					const auto s              = static_cast<std::size_t>(slot[one.bone]);
					plan.bones[s].boundRadius = (std::max)(plan.bones[s].boundRadius, Overlap::Length(inBone(one.bone, under.p[v]) - plan.bones[s].boundCenter));
				}
			}
		}

		// Weights are written as 2048ths: every such value is exact as a half float, and the four of a vertex then add up to
		// exactly 1 (rounded one by one they miss 1 by up to 0.00024, which moves a vertex by that share of its distance
		// from the origin of the space it is skinned in).
		plan.block = a_under.block;
		for (std::size_t v = 0; v < count; ++v) {
			std::uint16_t half[4]  = { 0, 0, 0, 0 };
			std::uint8_t  index[4] = { 0, 0, 0, 0 };
			int           parts[4] = { 0, 0, 0, 0 }, others = 0;
			for (int k = 1; k < 4; ++k) {
				parts[k] = static_cast<int>(influence[v][static_cast<std::size_t>(k)].weight * 2048.0f + 0.5f);
				others += parts[k];
			}
			parts[0] = (std::max)(2048 - others, 0);
			for (int k = 0; k < 4; ++k) {
				const auto& one = influence[v][static_cast<std::size_t>(k)];
				if (parts[k] <= 0 || (one.weight <= 0.0f && k > 0)) {
					continue;
				}
				half[k]  = Overlap::PF::FloatToHalf(static_cast<float>(parts[k]) / 2048.0f);
				index[k] = static_cast<std::uint8_t>(slot[one.bone] < 0 ? 0 : slot[one.bone]);
			}
			auto* at = plan.block.data() + v * under.layout.size + under.layout.skinOffset;
			std::memcpy(at, half, sizeof(half));
			std::memcpy(at + 8, index, sizeof(index));
		}
		plan.ok = true;
		return plan;
	}
}
