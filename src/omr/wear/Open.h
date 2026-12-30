#pragma once

#include "omr/Overlap.h"  // the copies of the engine's shapes, their skinning, and the tree of triangles (game-free)

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// 0.5.7: where a tear may be a real opening. No game types in here, so it can be tested outside the game.
//
// The wear filter paints into textures and knows nothing of what lies behind them. So the worn shapes are looked at once, all in the pose they were made in (Lay), so
// that how the actor stands at that moment does not matter: from every corner and the middle of every triangle straight inwards. Something that faces outwards (skin, another layer, or nothing at all: a hanging cloth) may show. The
// inside of the far wall may not: there the armour's author has left the body out, and an opening would show an empty shell.
// Kept covered (a setting): an opening whose first thing behind it is the skin of the chest or the hips stays closed. The layer under the outermost one is not skin,
// so an outer layer may tear there; only the last one stays whole.
// The answer is a small map over the texture (the filter's fourth texture). A texture is shared by shapes and by left and right: closed for one is closed for all.
namespace OMR::Wear
{
	struct Part
	{
		Overlap::Mesh                     mesh;     // laid into the common rest pose
		std::vector<std::pair<float, float>> uv;       // per vertex
		std::vector<char>                 covered;  // skin only, per vertex: chest or hips
		bool                              skin  = false;
		bool                              thin  = false;  // it has transparency of its own (lace, a cut-out): it does not count as covering what is behind it
		int                               group = -1;  // shapes with the same colour texture; -1: not asked for, only in the way
		bool                              repeats = false;  // its texture lies on it more than once: a hole in the texture would be everywhere
		std::vector<std::pair<std::uint32_t, std::uint32_t>> source;  // per triangle of the mesh: its partition, and its number there
	};

	// A shape whose texture repeats (lace, stockings) tears in its mesh: triangles are left out. One spot a triangle, by partition.
	struct Spot
	{
		Overlap::Vec3 at;          // rest pose
		float         free = 0.0f;  // 0: must stay; rising to 1 away from what must stay
	};
	using Spots = std::vector<std::vector<Spot>>;

	inline constexpr int kMap = 256;  // the map's pixels a side

	struct Openings
	{
		struct Map
		{
			std::vector<std::uint8_t> may;  // kMap * kMap: 0: closed; rising to 255 away from that
			bool                      any = false;
		};
		std::map<int, Map>         maps;    // by group
		std::vector<char>          opens;   // per part: some of it may open
		std::map<int, Spots>       spots;   // by part: the ones whose texture repeats
		std::vector<std::set<int>> relies;  // per part: these other parts keep the chest and hips behind its openings covered
		std::size_t                rays = 0;
	};

	// Skin of the chest and the hips: by the bones' names, and by its place in the body's own rest pose (vanilla bodies have no breast bones). a_rest: rest positions;
	// a_pelvis, a_chest: the rest places of "NPC Pelvis" and "NPC Spine2" there, null when the shape does not have them. Forward is +y, up +z.
	inline std::vector<char> CoveredSkin(const Overlap::Mesh& a_mesh, const std::vector<Overlap::Vec3>& a_rest, const Overlap::Vec3* a_pelvis, const Overlap::Vec3* a_chest)
	{
		std::vector<char> bones(a_mesh.boneNames.size(), 0);
		for (std::size_t i = 0; i < bones.size(); ++i) {
			std::string name = a_mesh.boneNames[i];
			std::ranges::transform(name, name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			static constexpr std::string_view kWords[] = { "breast", "nipple", "pelvis", "butt", "genital", "pussy", "vagina", "clitoral", "anus", "pubic", "scrotum" };
			bones[i] = std::ranges::any_of(kWords, [&](std::string_view a_word) { return name.contains(a_word); });
		}
		std::vector<char> out(a_mesh.p.size(), 0);
		for (std::size_t v = 0; v < out.size(); ++v) {
			out[v] = v < a_mesh.bone.size() && a_mesh.bone[v] < bones.size() && bones[a_mesh.bone[v]];
			if (v >= a_rest.size()) {
				continue;
			}
			const auto& p = a_rest[v];
			if (a_pelvis && p.z > a_pelvis->z - 9.0f && p.z < a_pelvis->z + 6.0f && std::fabs(p.x - a_pelvis->x) < 14.0f) {
				out[v] = 1;
			}
			if (a_chest && p.y > a_chest->y + 1.0f && p.z > a_chest->z - 3.0f && p.z < a_chest->z + 13.0f && std::fabs(p.x - a_chest->x) < 12.0f) {
				out[v] = 1;
			}
		}
		return out;
	}

	using Rest = std::map<std::string, Overlap::XfD>;  // where each bone is in the common rest pose

	// Moves a copied shape into the rest pose of those before it, by a bone they share (files are made in spaces of their own), and notes its other bones. The first
	// one sets the pose. False: it shares no bone with them.
	inline bool Lay(Overlap::RawShape& a_raw, Rest& a_rest)
	{
		using namespace Overlap;
		XfD  toRest;
		bool found = a_rest.empty() && !a_raw.bones.empty();
		for (const auto& bone : a_raw.bones) {
			if (const auto it = a_rest.find(bone.name); !found && it != a_rest.end()) {
				toRest = Compose(it->second, ToD(bone.skinToBone));
				found  = true;
			}
		}
		if (!found) {
			return false;
		}
		for (auto& bone : a_raw.bones) {
			const XfD at = Compose(toRest, Inverse(ToD(bone.skinToBone)));
			a_rest.try_emplace(bone.name, at);
			for (int i = 0; i < 3; ++i) {
				for (int j = 0; j < 3; ++j) {
					bone.world.r[i][j] = static_cast<float>(at.r[i][j]);
				}
			}
			bone.world.t = { static_cast<float>(at.t[0]), static_cast<float>(at.t[1]), static_cast<float>(at.t[2]) };
			bone.world.s = static_cast<float>(at.s);
		}
		a_raw.boundRadius = 0.0f;  // the engine's bound belongs to the pose it is drawn in
		return true;
	}

	// A copied shape, laid, as a part. False: it could not be read (a_out.mesh.problems says why).
	inline bool ReadPart(const Overlap::RawShape& a_raw, const Rest& a_rest, bool a_skin, Part& a_out)
	{
		Overlap::Decode(a_raw, {}, a_out.mesh);
		a_out.skin = a_skin;
		if (!a_out.mesh.usable) {
			return false;
		}
		const std::size_t count = a_out.mesh.p.size(), size = a_out.mesh.vertexSize;
		if (Overlap::PF::DescFlags(a_raw.partitions[0].vertexDesc) & (1u << 1)) {  // two halves after the position
			a_out.uv.resize(count);
			for (std::size_t v = 0; v < count; ++v) {
				std::uint16_t half[2];
				std::memcpy(half, a_raw.block.data() + v * size + 16, sizeof(half));
				a_out.uv[v] = { Overlap::PF::HalfToFloat(half[0]), Overlap::PF::HalfToFloat(half[1]) };
				if (!std::isfinite(a_out.uv[v].first) || !std::isfinite(a_out.uv[v].second)) {
					a_out.uv.clear();
					break;
				}
			}
		}
		if (!a_out.uv.empty()) {
			float lo[2] = { 1e30f, 1e30f }, hi[2] = { -1e30f, -1e30f };
			for (const auto& [u, v] : a_out.uv) {
				lo[0] = (std::min)(lo[0], u), hi[0] = (std::max)(hi[0], u), lo[1] = (std::min)(lo[1], v), hi[1] = (std::max)(hi[1], v);
			}
			a_out.repeats = hi[0] - lo[0] > 1.05f || hi[1] - lo[1] > 1.05f;
		}
		for (std::uint32_t i = 0; i < a_raw.partitions.size(); ++i) {  // the same ones, in the same order, as Decode takes
			const auto& part = a_raw.partitions[i];
			for (std::size_t t = 0; part.sameBlock != 0 && t + 2 < part.triList.size(); t += 3) {
				const std::uint32_t a = part.triList[t], b = part.triList[t + 1], c = part.triList[t + 2];
				if (a < count && b < count && c < count && a != b && b != c && a != c) {
					a_out.source.emplace_back(i, static_cast<std::uint32_t>(t / 3));
				}
			}
		}
		if (a_skin) {
			Overlap::Vec3 place[2];
			bool          have[2]{};
			for (const auto& [name, at] : a_rest) {
				const int which = name.starts_with("NPC Pelvis") ? 0 : name.starts_with("NPC Spine2") ? 1 : -1;
				if (which >= 0) {
					place[which] = Overlap::Apply(at, {});
					have[which]  = Overlap::Finite(place[which]);
				}
			}
			a_out.covered = CoveredSkin(a_out.mesh, a_out.mesh.p, have[0] ? &place[0] : nullptr, have[1] ? &place[1] : nullptr);
		}
		return true;
	}

	// a_pause: called now and then, to let others work (or, by throwing, to stop it)
	inline Openings FindOpenings(const std::vector<Part>& a_parts, bool a_keepCovered, const std::function<void()>& a_pause = {})
	{
		using namespace Overlap;
		Openings out;
		out.opens.assign(a_parts.size(), 0);
		out.relies.resize(a_parts.size());
		Tree tree;
		for (std::size_t m = 0; m < a_parts.size(); ++m) {
			const auto& mesh = a_parts[m].mesh;
			for (std::size_t t = 0; t + 2 < mesh.tri.size(); t += 3) {
				tree.Add({ mesh.p[mesh.tri[t]], mesh.p[mesh.tri[t + 1]], mesh.p[mesh.tri[t + 2]], static_cast<std::uint32_t>(m), static_cast<std::uint32_t>(t / 3) });
			}
		}
		tree.Build();

		constexpr float kFar = 30.0f;  // further than a body is thick
		std::set<int>   over;          // of one ray: the layers that keep the skin behind covered
		// a_in: straight inwards. True: an opening here shows something that belongs there.
		const auto free = [&](std::size_t a_part, Vec3 a_point, Vec3 a_in) {
			if (++out.rays % 64 == 0 && a_pause) {
				a_pause();
			}
			over.clear();
			float went  = 0.02f;
			bool  shown = false;  // another layer lies behind and covers: what follows is only asked for a_keepCovered
			bool  seen  = false;  // something that belongs there lies behind
			int   layer = -1;     // a layer just met. It counts once it is not the lining of a wall right behind it
			float met   = 0.0f;
			const auto count = [&] {
				if (layer >= 0) {
					seen = true;
					if (!a_parts[static_cast<std::size_t>(layer)].thin) {
						shown = true;
						over.insert(layer);
					}
					layer = -1;
				}
			};
			for (int step = 0; step < 12 && went < kFar; ++step) {
				Tree::Hit hit;
				if (!tree.Ray(a_point + a_in * went, a_in, kFar - went, hit)) {
					break;
				}
				went += hit.distance + 0.01f;
				const auto& triangle = tree.Triangles()[hit.triangle];
				const auto& part     = a_parts[triangle.mesh];
				const bool  outward  = Dot(Cross(triangle.b - triangle.a, triangle.c - triangle.a), a_in) < 0.0f;
				if (!part.skin && !outward && went - met < 2.0f) {
					layer = -1;
				}
				count();
				if (seen && !a_keepCovered) {
					return true;
				}
				if (part.skin) {
					if (!outward) {
						return seen;
					}
					if (a_keepCovered) {
						const auto* corner = &part.mesh.tri[std::size_t{ triangle.index } * 3];
						if (part.covered.size() == part.mesh.p.size() && (part.covered[corner[0]] || part.covered[corner[1]] || part.covered[corner[2]])) {
							return shown;
						}
					}
					over.clear();  // skin that may show
					return true;
				}
				if (!outward) {  // a wall seen from inside: its own thickness or lining, or the far side of an empty shell
					if (went < 2.0f || seen) {
						continue;
					}
					return false;
				}
				if (triangle.mesh != a_part) {
					layer = static_cast<int>(triangle.mesh), met = went;
				} else if (went > 3.0f && !seen) {
					return false;  // the lining of its own far side
				}
			}
			over.clear();
			return true;  // nothing behind: a hanging cloth
		};

		for (std::size_t m = 0; m < a_parts.size(); ++m) {
			const auto& part = a_parts[m];
			const auto& mesh = part.mesh;
			if (part.skin || part.group < 0 || part.uv.size() != mesh.p.size() || mesh.tri.empty()) {
				continue;
			}
			auto& map = out.maps[part.group];
			if (map.may.empty()) {
				map.may.assign(std::size_t{ kMap } * kMap, 255);
			}
			// inwards at each corner; corners at the same place count as one (a seam in the texture)
			std::vector<std::uint32_t> order(mesh.p.size()), place(mesh.p.size());
			std::iota(order.begin(), order.end(), 0u);
			const auto less = [&](std::uint32_t l, std::uint32_t r) {
				const auto &a = mesh.p[l], &b = mesh.p[r];
				return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.z < b.z;
			};
			std::ranges::sort(order, less);
			std::uint32_t places = 0;
			for (std::size_t k = 0; k < order.size(); ++k) {
				places += k > 0 && less(order[k - 1], order[k]) ? 1u : 0u;
				place[order[k]] = places;
			}
			std::vector<Vec3> sums(std::size_t{ places } + 1);
			std::vector<char> asked(sums.size(), -1);
			for (std::size_t t = 0; t + 2 < mesh.tri.size(); t += 3) {
				const Vec3 n = Cross(mesh.p[mesh.tri[t + 1]] - mesh.p[mesh.tri[t]], mesh.p[mesh.tri[t + 2]] - mesh.p[mesh.tri[t]]);
				for (int k = 0; k < 3; ++k) {
					auto& sum = sums[place[mesh.tri[t + k]]];
					sum       = sum + n;
				}
			}
			const auto corner = [&](std::uint32_t a_vertex) {
				auto& answer = asked[place[a_vertex]];
				if (answer < 0) {
					answer = free(m, mesh.p[a_vertex], Normalized(sums[place[a_vertex]]) * -1.0f) ? 1 : 0;
					out.relies[m].insert(over.begin(), over.end());
				}
				return answer != 0;
			};
			std::vector<char> stays;  // of a repeating one, per triangle
			if (part.repeats) {
				std::ranges::fill(map.may, std::uint8_t{ 0 });
				stays.assign(mesh.tri.size() / 3, 0);
			}
			for (std::size_t t = 0; t + 2 < mesh.tri.size(); t += 3) {
				const std::uint32_t i[3] = { mesh.tri[t], mesh.tri[t + 1], mesh.tri[t + 2] };
				bool                open = corner(i[0]) && corner(i[1]) && corner(i[2]);
				if (open) {
					const Vec3 in = Normalized(Cross(mesh.p[i[1]] - mesh.p[i[0]], mesh.p[i[2]] - mesh.p[i[0]])) * -1.0f;
					open          = free(m, (mesh.p[i[0]] + mesh.p[i[1]] + mesh.p[i[2]]) * (1.0f / 3.0f), in);
					out.relies[m].insert(over.begin(), over.end());
				}
				if (open) {
					out.opens[m] = 1, map.any = true;
					continue;
				}
				if (part.repeats) {
					stays[t / 3] = 1;
					continue;
				}
				// closed: every pixel the triangle touches, and one round it (the graphics card reads between pixels)
				float x[3], y[3];
				for (int k = 0; k < 3; ++k) {
					x[k] = part.uv[i[k]].first * kMap - 0.5f, y[k] = part.uv[i[k]].second * kMap - 0.5f;
				}
				const float x0 = (std::min)({ x[0], x[1], x[2] }) - 1.5f, x1 = (std::max)({ x[0], x[1], x[2] }) + 1.5f;
				const float y0 = (std::min)({ y[0], y[1], y[2] }) - 1.5f, y1 = (std::max)({ y[0], y[1], y[2] }) + 1.5f;
				if (x1 - x0 > 2.0f * kMap || y1 - y0 > 2.0f * kMap) {
					std::ranges::fill(map.may, std::uint8_t{ 0 });  // a texture that repeats on one triangle
					continue;
				}
				const float turn = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]) < 0.0f ? -1.0f : 1.0f;
				float       ex[3], ey[3];
				for (int k = 0; k < 3; ++k) {
					const float dx = x[(k + 1) % 3] - x[k], dy = y[(k + 1) % 3] - y[k], l = std::sqrt(dx * dx + dy * dy);
					ex[k] = l > 1e-6f ? -dy / l * turn : 0.0f, ey[k] = l > 1e-6f ? dx / l * turn : 0.0f;
				}
				for (int py = static_cast<int>(std::ceil(y0)); py <= static_cast<int>(std::floor(y1)); ++py) {
					for (int px = static_cast<int>(std::ceil(x0)); px <= static_cast<int>(std::floor(x1)); ++px) {
						bool touched = true;
						for (int k = 0; k < 3 && touched; ++k) {
							touched = (static_cast<float>(px) - x[k]) * ex[k] + (static_cast<float>(py) - y[k]) * ey[k] > -1.5f;
						}
						if (touched) {
							map.may[static_cast<std::size_t>(((py % kMap) + kMap) % kMap) * kMap + static_cast<std::size_t>(((px % kMap) + kMap) % kMap)] = 0;
						}
					}
				}
			}
			if (part.repeats && out.opens[m] && part.source.size() == stays.size()) {
				constexpr int    kRings = 5;  // corners away from what stays: there it begins
				std::vector<int> ring(sums.size(), kRings);
				for (std::size_t t = 0; t < stays.size(); ++t) {
					for (int k = 0; stays[t] && k < 3; ++k) {
						ring[place[mesh.tri[t * 3 + k]]] = 0;
					}
				}
				for (int round = 0; round < kRings; ++round) {
					for (std::size_t t = 0; t < stays.size(); ++t) {
						const auto a = place[mesh.tri[t * 3]], b = place[mesh.tri[t * 3 + 1]], c = place[mesh.tri[t * 3 + 2]];
						const int  next = (std::min)({ ring[a], ring[b], ring[c] }) + 1;
						ring[a] = (std::min)(ring[a], next), ring[b] = (std::min)(ring[b], next), ring[c] = (std::min)(ring[c], next);
					}
				}
				auto& spots = out.spots[static_cast<int>(m)];
				for (std::size_t t = 0; t < stays.size(); ++t) {
					const auto [partition, number] = part.source[t];
					if (spots.size() <= partition) {
						spots.resize(std::size_t{ partition } + 1);
					}
					if (spots[partition].size() <= number) {
						spots[partition].resize(std::size_t{ number } + 1);
					}
					const auto a = mesh.tri[t * 3], b = mesh.tri[t * 3 + 1], c = mesh.tri[t * 3 + 2];
					spots[partition][number] = { (mesh.p[a] + mesh.p[b] + mesh.p[c]) * (1.0f / 3.0f),
						stays[t] ? 0.0f : static_cast<float>((std::min)({ ring[place[a]], ring[place[b]], ring[place[c]] })) / kRings };
				}
			}
		}
		for (std::size_t m = 0; m < a_parts.size(); ++m) {  // (see below: closed for one shape is closed for all with the texture)
			if (a_parts[m].repeats && a_parts[m].group >= 0 && out.maps.contains(a_parts[m].group)) {
				std::ranges::fill(out.maps[a_parts[m].group].may, std::uint8_t{ 0 });
			}
		}
		for (auto& [group, map] : out.maps) {
			map.any = map.any && std::ranges::any_of(map.may, [](std::uint8_t a_pixel) { return a_pixel != 0; });
			if (!map.any) {
				continue;
			}
			// rising over some pixels from what is closed, so that a tear ends in a point there and not along a straight line
			constexpr int kRise = 10;
			for (int round = 0; round < 2; ++round) {  // the texture repeats: its borders need the second one
				for (int k = 0; k < kMap * kMap; ++k) {
					auto&      here = map.may[static_cast<std::size_t>(k)];
					const auto left = map.may[static_cast<std::size_t>((k / kMap) * kMap + (k + kMap - 1) % kMap)], up = map.may[static_cast<std::size_t>((k + kMap * kMap - kMap) % (kMap * kMap))];
					here            = static_cast<std::uint8_t>((std::min)(static_cast<int>(here), (std::min)(left, up) + 255 / kRise));
				}
				for (int k = kMap * kMap - 1; k >= 0; --k) {
					auto&      here  = map.may[static_cast<std::size_t>(k)];
					const auto right = map.may[static_cast<std::size_t>((k / kMap) * kMap + (k + 1) % kMap)], down = map.may[static_cast<std::size_t>((k + kMap) % (kMap * kMap))];
					here             = static_cast<std::uint8_t>((std::min)(static_cast<int>(here), (std::min)(right, down) + 255 / kRise));
				}
			}
		}
		return out;
	}

	// ── tears in the mesh ──
	inline float Hash(int x, int y, int z, int a_seed)
	{
		std::uint32_t h = static_cast<std::uint32_t>(x) * 374761393u + static_cast<std::uint32_t>(y) * 668265263u + static_cast<std::uint32_t>(z) * 2147483647u + static_cast<std::uint32_t>(a_seed) * 1274126177u;
		h               = (h ^ (h >> 13)) * 1274126177u;
		h               = (h ^ (h >> 16)) * 2246822519u;
		return static_cast<float>((h ^ (h >> 13)) & 0xFFFFFFu) / 16777215.0f;
	}
	inline float Cloud(Overlap::Vec3 a_at, float a_size, int a_seed)
	{
		const float x = a_at.x / a_size, y = a_at.y / a_size, z = a_at.z / a_size;
		const float fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
		const int   ix = static_cast<int>(fx), iy = static_cast<int>(fy), iz = static_cast<int>(fz);
		const auto  ease = [](float t) { return t * t * (3.0f - 2.0f * t); };
		const float u = ease(x - fx), v = ease(y - fy), w = ease(z - fz);
		const auto  mix = [](float a, float b, float t) { return a + (b - a) * t; };
		const auto  side = [&](int k) {
            return mix(mix(Hash(ix, iy, iz + k, a_seed), Hash(ix + 1, iy, iz + k, a_seed), u), mix(Hash(ix, iy + 1, iz + k, a_seed), Hash(ix + 1, iy + 1, iz + k, a_seed), u), v);
		};
		return mix(side(0), side(1), w);
	}
	// How soon each triangle goes, for one pattern: the highest first. 0: never.
	using Order = std::vector<std::vector<std::uint8_t>>;
	inline Order OrderOf(const Spots& a_spots, int a_pattern)
	{
		Order out(a_spots.size());
		for (std::size_t p = 0; p < a_spots.size(); ++p) {
			out[p].resize(a_spots[p].size());
			for (std::size_t t = 0; t < a_spots[p].size(); ++t) {
				const auto& spot = a_spots[p][t];
				if (spot.free <= 0.0f) {
					continue;
				}
				Overlap::Vec3 at = spot.at;
				at.z *= 0.6f;  // longer than wide
				const float cloud = 0.44f * Cloud(at, 4.2f, a_pattern) + 0.32f * Cloud(at, 1.9f, a_pattern + 101) + 0.24f * Cloud(at, 0.8f, a_pattern + 202) - 0.35f * (1.0f - spot.free);
				out[p][t]         = static_cast<std::uint8_t>(std::clamp(cloud * 254.0f, 0.0f, 254.0f) + 1.0f);
			}
		}
		return out;
	}
	// Those above this are gone. a_look: the filter's wear; from kTears on.
	inline constexpr float kTears = 0.45f;
	inline int             GoneAbove(float a_look) { return static_cast<int>(255.0f * (0.74f - 0.235f * std::clamp((a_look - kTears) / (1.0f - kTears), 0.0f, 1.0f))); }
}
