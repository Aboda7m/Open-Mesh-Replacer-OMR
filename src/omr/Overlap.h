#pragma once

#include "ProbeFormat.h"  // the vertex descriptor helpers and the half-float reader (game-free, already tested)

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

// Underlayer overlap inspection: everything that is arithmetic.
//
// Underlayer.cpp copies what the engine holds for the worn shapes and the attached underlayer (vertex blocks, triangle
// lists, bones) into the plain structures below. This header turns those copies into the geometry the game is drawing,
// measures the underlayer against the worn armour, and writes the report text. Nothing in here is changed in the game.
//
// What the layout reading rests on:
//  - CommonLibSSE-NG, RE/V/VertexDesc.h: attribute order and sizes (GetSize), flags at bit 44, offsets in 4-byte units.
//  - Faster HDT-SMP, hdtSkyrimSystem.cpp generateMeshBody / readPerTriangleShape: the block of partition 0 holds every
//    vertex of the shape; a position is three floats at the start of a vertex; the skinning data is four half-float
//    weights followed by four bytes that index the SHAPE's bone list (NiSkinInstance::bones); triangles are
//    Partition::triList, indexing that same block.
//  - nifly, Skin.cpp / NifFile.cpp: in Skyrim SE files the indices are not mapped through a partition (bMappedIndices
//    false for BSTriShape).
// Every shape is checked against those statements before it is used (ReadLayout, Decode); a shape that fails is left out
// of the measurements and named under PROBLEMS.
//
// No game types in here, so it can be tested outside the game.
namespace OMR::Overlap
{
	namespace PF = ProbeFormat;

	// ── small maths ─────────────────────────────────────────────────────────────────────────────────────────────
	struct Vec3
	{
		float x = 0.0f, y = 0.0f, z = 0.0f;
	};
	[[nodiscard]] inline Vec3  operator+(Vec3 a, Vec3 b) noexcept { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
	[[nodiscard]] inline Vec3  operator-(Vec3 a, Vec3 b) noexcept { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	[[nodiscard]] inline Vec3  operator*(Vec3 a, float s) noexcept { return { a.x * s, a.y * s, a.z * s }; }
	[[nodiscard]] inline float Dot(Vec3 a, Vec3 b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
	[[nodiscard]] inline Vec3  Cross(Vec3 a, Vec3 b) noexcept { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
	[[nodiscard]] inline float Length(Vec3 a) noexcept { return std::sqrt(Dot(a, a)); }
	[[nodiscard]] inline Vec3  Normalized(Vec3 a) noexcept
	{
		const float l = Length(a);
		return l > 1e-20f ? a * (1.0f / l) : Vec3{};
	}
	[[nodiscard]] inline bool Finite(Vec3 a) noexcept { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }

	// NiTransform: p' = rotate * p * scale + translate (rotate row-major)
	struct Xf
	{
		float r[3][3] = { { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } };
		Vec3  t;
		float s = 1.0f;
	};

	// the same in double precision: world coordinates are large (a cell is 4096 units, the map far more), the distances
	// measured here are hundredths of a unit
	struct XfD
	{
		double r[3][3] = { { 1.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 }, { 0.0, 0.0, 1.0 } };
		double t[3]    = { 0.0, 0.0, 0.0 };
		double s       = 1.0;
	};
	[[nodiscard]] inline XfD ToD(const Xf& a) noexcept
	{
		XfD out;
		for (int i = 0; i < 3; ++i) {
			for (int j = 0; j < 3; ++j) {
				out.r[i][j] = a.r[i][j];
			}
		}
		out.t[0] = a.t.x;
		out.t[1] = a.t.y;
		out.t[2] = a.t.z;
		out.s    = a.s;
		return out;
	}
	// a ∘ b: first b, then a
	[[nodiscard]] inline XfD Compose(const XfD& a, const XfD& b) noexcept
	{
		XfD out;
		for (int i = 0; i < 3; ++i) {
			for (int j = 0; j < 3; ++j) {
				out.r[i][j] = a.r[i][0] * b.r[0][j] + a.r[i][1] * b.r[1][j] + a.r[i][2] * b.r[2][j];
			}
			out.t[i] = (a.r[i][0] * b.t[0] + a.r[i][1] * b.t[1] + a.r[i][2] * b.t[2]) * a.s + a.t[i];
		}
		out.s = a.s * b.s;
		return out;
	}
	[[nodiscard]] inline XfD Inverse(const XfD& a) noexcept
	{
		XfD          out;
		const double inv = a.s != 0.0 ? 1.0 / a.s : 0.0;
		for (int i = 0; i < 3; ++i) {
			for (int j = 0; j < 3; ++j) {
				out.r[i][j] = a.r[j][i];
			}
		}
		for (int i = 0; i < 3; ++i) {
			out.t[i] = -(out.r[i][0] * a.t[0] + out.r[i][1] * a.t[1] + out.r[i][2] * a.t[2]) * inv;
		}
		out.s = inv;
		return out;
	}
	[[nodiscard]] inline Vec3 Apply(const XfD& a, Vec3 p) noexcept
	{
		const double q[3] = { p.x, p.y, p.z };
		double       o[3];
		for (int i = 0; i < 3; ++i) {
			o[i] = (a.r[i][0] * q[0] + a.r[i][1] * q[1] + a.r[i][2] * q[2]) * a.s + a.t[i];
		}
		return { static_cast<float>(o[0]), static_cast<float>(o[1]), static_cast<float>(o[2]) };
	}
	[[nodiscard]] inline bool Finite(const Xf& a) noexcept
	{
		bool ok = Finite(a.t) && std::isfinite(a.s);
		for (int i = 0; i < 3; ++i) {
			for (int j = 0; j < 3; ++j) {
				ok = ok && std::isfinite(a.r[i][j]);
			}
		}
		return ok;
	}
	[[nodiscard]] inline bool IsIdentity(const Xf& a, float a_tolerance = 1e-4f) noexcept
	{
		bool same = std::fabs(a.s - 1.0f) <= a_tolerance && Length(a.t) <= a_tolerance;
		for (int i = 0; i < 3; ++i) {
			for (int j = 0; j < 3; ++j) {
				same = same && std::fabs(a.r[i][j] - (i == j ? 1.0f : 0.0f)) <= a_tolerance;
			}
		}
		return same;
	}

#if defined(__GNUC__)
	[[nodiscard]] inline std::string Text(const char* a_format, ...) __attribute__((format(printf, 1, 2)));  // the offline test build checks the arguments
#endif
	[[nodiscard]] inline std::string Text(const char* a_format, ...)
	{
		char         buffer[1024];
		std::va_list args;
		va_start(args, a_format);
		const int n = std::vsnprintf(buffer, sizeof(buffer), a_format, args);
		va_end(args);
		return n > 0 ? std::string(buffer, (std::min)(static_cast<std::size_t>(n), sizeof(buffer) - 1)) : std::string();
	}

	// ── what Underlayer.cpp copies out of the engine ────────────────────────────────────────────────────────────────
	enum class Kind
	{
		kUnderlayer,
		kArmour,  // a worn shape that is not skin
		kBody     // a worn skin shape (race skin, or the body inside an armour piece)
	};

	struct RawBone
	{
		std::string name;
		Xf          skinToBone;          // NiSkinData::BoneData::skinToBone
		Xf          world;               // *NiSkinInstance::boneWorldTransforms[i] (what the renderer reads)
		Vec3        boundCenter;         // NiSkinData::BoneData::bound, bone space
		float       boundRadius = 0.0f;
		bool        loose       = false;  // underlayer: the actor's skeleton has no bone of this name (it stays on the model's own node)
		bool        carried     = false;  // underlayer: such a bone, hung by OMR on the skeleton bone its NIF parent is named after
	};

	struct RawPartition
	{
		std::uint64_t              vertexDesc = 0;
		std::vector<std::uint16_t> triList;  // Partition::triList, 3 per triangle
		std::vector<std::uint16_t> palette;  // Partition::bones
		int                        sameBlock = -1;  // its vertex block equals partition 0's: 1 yes, 0 no, -1 not compared
		int                        sameIndex = -1;  // triList equals the buffer's own CPU index copy: 1 yes, 0 no, -1 no copy
	};

	struct RawShape
	{
		std::string               name;
		std::string               owner;  // the worn item or the underlayer it belongs to (report text)
		Kind                      kind = Kind::kArmour;
		std::uint32_t             vertexCount = 0;  // NiSkinPartition::vertexCount
		std::vector<std::uint8_t> block;            // partition 0's CPU vertex copy, vertexCount * vertex size bytes
		std::vector<RawBone>      bones;
		std::vector<RawPartition> partitions;
		Vec3                      boundCenter;        // the engine's own world bound of the shape
		float                     boundRadius = 0.0f;
		bool                      rootParentToSkinIdentity = true;
		std::vector<std::string>  notes;  // facts noticed while copying
		std::string               unread; // why nothing could be copied (the shape is then only listed)
	};

	// ── the vertex layout ───────────────────────────────────────────────────────────────────────────────────────
	struct Layout
	{
		bool          ok         = false;
		std::uint32_t size       = 0;
		std::uint32_t skinOffset = 0;
		std::string   why;   // when not ok
		std::string   note;  // an oddity that does not stop the reading
	};

	// Attribute order and sizes as CommonLibSSE-NG's VertexDesc::GetSize adds them up (Faster HDT-SMP walks the same
	// order to find the skinning data). The descriptor's own size field must give the same vertex size.
	[[nodiscard]] inline Layout ReadLayout(std::uint64_t a_desc)
	{
		Layout              out;
		const std::uint32_t flags = PF::DescFlags(a_desc);
		if (!(flags & (1u << 0))) {
			out.why = "the vertices have no position attribute (a dynamic shape keeps positions elsewhere)";
			return out;
		}
		if (!(flags & (1u << 6))) {
			out.why = "the vertices have no skinning attribute";
			return out;
		}
		if (flags & (1u << 7)) {
			out.why = "land data in the vertices: a layout this reader does not know";
			return out;
		}
		std::uint32_t size = 16;                          // position: float x, y, z and one more float
		size += (flags & (1u << 1)) ? 4u : 0u;            // UV: two halves
		size += (flags & (1u << 2)) ? 4u : 0u;            // second UV
		if (flags & (1u << 3)) {
			size += 4;                                     // normal
			size += (flags & (1u << 4)) ? 4u : 0u;         // tangent
		}
		size += (flags & (1u << 5)) ? 4u : 0u;            // colours
		out.skinOffset = size;
		size += 12;                                       // four half weights, four index bytes
		size += (flags & (1u << 8)) ? 4u : 0u;            // eye data
		out.size = size;
		if (PF::DescVertexSize(a_desc) != size) {
			out.why = Text("the descriptor says %u bytes per vertex, its attributes add up to %u", PF::DescVertexSize(a_desc), size);
			return out;
		}
		if (PF::DescOffset(a_desc, PF::kAttrPosition) != 0) {
			out.why = "the descriptor puts the position at a non-zero offset (a dynamic shape)";
			return out;
		}
		if (PF::DescOffset(a_desc, PF::kAttrSkinning) != out.skinOffset) {
			out.note = Text("the descriptor's skinning offset field says %u, the attribute order gives %u (the attribute order is used)",
				PF::DescOffset(a_desc, PF::kAttrSkinning), out.skinOffset);
		}
		out.ok = true;
		return out;
	}

	// ── a shape as the game draws it ──────────────────────────────────────────────────────────────────────────────
	struct Mesh
	{
		std::string                name;
		std::string                owner;
		Kind                       kind = Kind::kArmour;
		bool                       usable = false;
		std::vector<Vec3>          p;     // skinned, relative to the actor
		std::vector<std::uint32_t> tri;   // 3 per triangle
		std::vector<std::uint16_t> bone;  // per vertex: the bone with the largest weight
		std::vector<float>         boneWeight;
		std::vector<std::string>   boneNames;
		// facts
		std::uint32_t vertexCount = 0, vertexSize = 0, partitions = 0, boneCount = 0;
		std::uint32_t weightSumOff = 0, droppedTriangles = 0, degenerate = 0;
		float         boundAgree = -1.0f, boundAgreePalette = -1.0f;  // share of influences inside their bone's bound
		bool          paletteReading = false;
		float         insideEngineBound = -1.0f;
		std::vector<std::string> problems;  // why it is not usable, or what is doubtful
		std::vector<std::string> notes;
	};

	// Reads one copied shape. a_worldToActor: the inverse of the actor's root world transform.
	inline void Decode(const RawShape& a_raw, const XfD& a_worldToActor, Mesh& a_out)
	{
		a_out             = Mesh{};
		a_out.name        = a_raw.name;
		a_out.owner       = a_raw.owner;
		a_out.kind        = a_raw.kind;
		a_out.vertexCount = a_raw.vertexCount;
		a_out.partitions  = static_cast<std::uint32_t>(a_raw.partitions.size());
		a_out.boneCount   = static_cast<std::uint32_t>(a_raw.bones.size());
		a_out.notes       = a_raw.notes;
		const auto fail = [&](std::string a_why) { a_out.problems.push_back(std::move(a_why)); };

		if (!a_raw.unread.empty()) {
			fail(a_raw.unread);
			return;
		}
		if (a_raw.partitions.empty() || a_raw.vertexCount == 0 || a_raw.bones.empty()) {
			fail("no partitions, vertices or bones");
			return;
		}
		const auto layout = ReadLayout(a_raw.partitions[0].vertexDesc);
		if (!layout.ok) {
			fail(layout.why);
			return;
		}
		if (!layout.note.empty()) {
			a_out.notes.push_back(layout.note);
		}
		a_out.vertexSize = layout.size;
		const std::size_t count = a_raw.vertexCount;
		if (a_raw.block.size() != count * layout.size) {
			fail(Text("the vertex block is %zu bytes, %zu vertices of %u bytes need %zu", a_raw.block.size(), count, layout.size, count * layout.size));
			return;
		}
		for (std::size_t i = 1; i < a_raw.partitions.size(); ++i) {
			if (a_raw.partitions[i].vertexDesc != a_raw.partitions[0].vertexDesc) {
				fail(Text("partition %zu has another vertex layout than partition 0", i));
				return;
			}
		}

		// bones: where each one is relative to the actor, and the matrix a vertex goes through
		const std::size_t bones = a_raw.bones.size();
		std::vector<XfD>  skinToActor(bones);
		a_out.boneNames.resize(bones);
		for (std::size_t i = 0; i < bones; ++i) {
			const auto& b = a_raw.bones[i];
			a_out.boneNames[i] = b.loose ? b.name + " *" : (b.carried ? b.name + " +" : b.name);
			if (!Finite(b.world) || !Finite(b.skinToBone)) {
				fail(Text("bone %zu '%s' has a transform that is not a number", i, b.name.c_str()));
				return;
			}
			skinToActor[i] = Compose(Compose(a_worldToActor, ToD(b.world)), ToD(b.skinToBone));
		}

		// vertices
		std::vector<Vec3>                         skin(count);
		std::vector<std::array<float, 4>>         weight(count);
		std::vector<std::array<std::uint8_t, 4>>  index(count);
		std::uint32_t                             notFinite = 0;
		for (std::size_t v = 0; v < count; ++v) {
			const auto* at = a_raw.block.data() + v * layout.size;
			std::memcpy(&skin[v], at, sizeof(float) * 3);
			std::uint16_t half[4];
			std::memcpy(half, at + layout.skinOffset, sizeof(half));
			std::memcpy(index[v].data(), at + layout.skinOffset + 8, 4);
			float sum = 0.0f;
			for (int k = 0; k < 4; ++k) {
				weight[v][k] = PF::HalfToFloat(half[k]);
				sum += weight[v][k];
			}
			notFinite += Finite(skin[v]) && std::isfinite(sum) ? 0u : 1u;
			a_out.weightSumOff += std::fabs(sum - 1.0f) > 0.02f ? 1u : 0u;
		}
		if (notFinite) {
			fail(Text("%u vertices have a position or weight that is not a number", notFinite));
			return;
		}
		if (a_out.weightSumOff * 50 > count) {  // more than 2 %: this is not skinning data
			fail(Text("the weights of %u of %zu vertices do not add up to 1: the skinning data is not where the layout says", a_out.weightSumOff, count));
			return;
		}

		// triangles (every partition indexes the one block)
		std::vector<std::uint16_t> vertexPartition(count, 0xFFFF);
		for (std::size_t i = 0; i < a_raw.partitions.size(); ++i) {
			const auto& part = a_raw.partitions[i];
			if (part.sameBlock == 0) {
				a_out.droppedTriangles += static_cast<std::uint32_t>(part.triList.size() / 3);
				a_out.problems.push_back(Text("partition %zu holds a vertex block that differs from partition 0's: its %zu triangles are left out", i, part.triList.size() / 3));
				continue;
			}
			if (part.sameIndex == 0) {
				a_out.notes.push_back(Text("partition %zu: the triangle list and the buffer's CPU index copy differ (the triangle list is used)", i));
			}
			for (std::size_t t = 0; t + 2 < part.triList.size(); t += 3) {
				const std::uint32_t a = part.triList[t], b = part.triList[t + 1], c = part.triList[t + 2];
				if (a >= count || b >= count || c >= count) {
					++a_out.droppedTriangles;
					continue;
				}
				if (a == b || b == c || a == c) {
					++a_out.degenerate;
					continue;
				}
				a_out.tri.insert(a_out.tri.end(), { a, b, c });
				for (const auto vertex : { a, b, c }) {
					if (vertexPartition[vertex] == 0xFFFF) {
						vertexPartition[vertex] = static_cast<std::uint16_t>(i);
					}
				}
			}
		}
		if (a_out.droppedTriangles && a_out.tri.empty()) {
			fail("every triangle index is outside the vertex block");
			return;
		}
		if (a_out.droppedTriangles) {
			a_out.problems.push_back(Text("%u triangles left out (index outside the vertex block, or a differing partition)", a_out.droppedTriangles));
		}

		// what the index bytes mean. Stated by the sources above: an index into the shape's bone list. Checked here with
		// the file's own bone bounds (the sphere, in bone space, around the vertices a bone moves): a vertex taken to its
		// bone with the right index lands inside that sphere, with a wrong index it does not.
		const auto resolve = [&](std::size_t v, int k, bool a_palette) -> int {
			const std::uint32_t raw = index[v][k];
			if (!a_palette) {
				return raw < bones ? static_cast<int>(raw) : -1;
			}
			const auto part = vertexPartition[v];
			if (part == 0xFFFF || raw >= a_raw.partitions[part].palette.size()) {
				return -1;
			}
			const std::uint32_t mapped = a_raw.partitions[part].palette[raw];
			return mapped < bones ? static_cast<int>(mapped) : -1;
		};
		std::vector<XfD> skinToBone(bones);
		bool             haveBounds = false;
		for (std::size_t i = 0; i < bones; ++i) {
			skinToBone[i] = ToD(a_raw.bones[i].skinToBone);
			haveBounds    = haveBounds || a_raw.bones[i].boundRadius > 0.0f;
		}
		const auto agreement = [&](bool a_palette, std::uint32_t& a_invalid) -> float {
			std::uint64_t inside = 0, total = 0;
			a_invalid = 0;
			for (std::size_t v = 0; v < count; ++v) {
				for (int k = 0; k < 4; ++k) {
					if (weight[v][k] <= 0.0f) {
						continue;
					}
					const int b = resolve(v, k, a_palette);
					if (b < 0) {
						++a_invalid;
						continue;
					}
					const auto& bone = a_raw.bones[static_cast<std::size_t>(b)];
					if (bone.boundRadius <= 0.0f || weight[v][k] < 0.05f) {
						continue;
					}
					++total;
					const Vec3 q = Apply(skinToBone[static_cast<std::size_t>(b)], skin[v]);
					inside += Length(q - bone.boundCenter) <= bone.boundRadius * 1.25f + 1.0f ? 1u : 0u;
				}
			}
			return total ? static_cast<float>(static_cast<double>(inside) / static_cast<double>(total)) : -1.0f;
		};
		bool paletteDiffers = false;
		for (const auto& part : a_raw.partitions) {
			paletteDiffers = paletteDiffers || part.palette.size() != bones;
			for (std::size_t i = 0; i < part.palette.size() && !paletteDiffers; ++i) {
				paletteDiffers = part.palette[i] != i;
			}
		}
		std::uint32_t invalidGlobal = 0, invalidPalette = 0;
		a_out.boundAgree = agreement(false, invalidGlobal);
		if (paletteDiffers) {
			a_out.boundAgreePalette = agreement(true, invalidPalette);
		}
		if (!haveBounds) {
			a_out.notes.push_back("the bone bounds are empty: the meaning of the bone index bytes could not be checked on this shape");
		}
		if (paletteDiffers && haveBounds && invalidPalette == 0 && a_out.boundAgreePalette >= 0.98f &&
			(invalidGlobal != 0 || a_out.boundAgreePalette > a_out.boundAgree + 0.05f)) {
			a_out.paletteReading = true;
			a_out.problems.push_back(Text("the bone index bytes fit the partition palette (%.1f %% inside the bone bounds) and not the shape's bone list (%.1f %%): "
				"read through the palette here, against what the sources say - please report this shape",
				a_out.boundAgreePalette * 100.0f, a_out.boundAgree * 100.0f));
		} else if (invalidGlobal != 0) {
			fail(Text("%u weighted bone indices are outside the shape's %zu bones", invalidGlobal, bones));
			return;
		} else if (haveBounds && a_out.boundAgree >= 0.0f && a_out.boundAgree < 0.5f) {
			fail(Text("only %.1f %% of the vertices lie inside the bounds of the bones they are weighted to: the bone indices or the layout are not as read",
				a_out.boundAgree * 100.0f));
			return;
		} else if (haveBounds && a_out.boundAgree >= 0.0f && a_out.boundAgree < 0.98f) {
			a_out.problems.push_back(Text("%.1f %% of the vertices lie inside the bounds of their bones (stale bone bounds in the file, or a doubtful reading)",
				a_out.boundAgree * 100.0f));
		}

		// skinning, as the vertex shader does it: sum of weight * (bone world * skin-to-bone) * position
		a_out.p.resize(count);
		a_out.bone.resize(count);
		a_out.boneWeight.resize(count);
		for (std::size_t v = 0; v < count; ++v) {
			double acc[3] = { 0.0, 0.0, 0.0 };
			int    best   = 0;
			float  bestW  = -1.0f;
			for (int k = 0; k < 4; ++k) {
				const float w = weight[v][k];
				if (w <= 0.0f) {
					continue;
				}
				const int b = resolve(v, k, a_out.paletteReading);
				if (b < 0) {
					continue;
				}
				const Vec3 q = Apply(skinToActor[static_cast<std::size_t>(b)], skin[v]);
				acc[0] += static_cast<double>(w) * q.x;
				acc[1] += static_cast<double>(w) * q.y;
				acc[2] += static_cast<double>(w) * q.z;
				if (w > bestW) {
					bestW = w;
					best  = b;
				}
			}
			a_out.p[v]          = { static_cast<float>(acc[0]), static_cast<float>(acc[1]), static_cast<float>(acc[2]) };
			a_out.bone[v]       = static_cast<std::uint16_t>(best);
			a_out.boneWeight[v] = (std::max)(bestW, 0.0f);
		}

		// against the engine's own bound of the shape
		if (a_raw.boundRadius > 0.0f) {
			const Vec3    centre = Apply(a_worldToActor, a_raw.boundCenter);
			const float   radius = a_raw.boundRadius * static_cast<float>(a_worldToActor.s) * 1.05f + 1.0f;
			std::uint32_t inside = 0;
			for (const auto& q : a_out.p) {
				inside += Length(q - centre) <= radius ? 1u : 0u;
			}
			a_out.insideEngineBound = static_cast<float>(inside) / static_cast<float>(count);
			if (a_out.insideEngineBound < 0.9f) {
				a_out.problems.push_back(Text("only %.1f %% of the skinned vertices are inside the engine's own bound of the shape", a_out.insideEngineBound * 100.0f));
			}
		}
		a_out.usable = !a_out.tri.empty();
		if (!a_out.usable) {
			fail("no triangles");
		}
	}

	// ── triangles in a tree ─────────────────────────────────────────────────────────────────────────────────────
	struct Box
	{
		Vec3 lo{ 1e30f, 1e30f, 1e30f };
		Vec3 hi{ -1e30f, -1e30f, -1e30f };
		void Add(Vec3 a) noexcept
		{
			lo = { (std::min)(lo.x, a.x), (std::min)(lo.y, a.y), (std::min)(lo.z, a.z) };
			hi = { (std::max)(hi.x, a.x), (std::max)(hi.y, a.y), (std::max)(hi.z, a.z) };
		}
		[[nodiscard]] bool Touches(const Box& b) const noexcept
		{
			return lo.x <= b.hi.x && hi.x >= b.lo.x && lo.y <= b.hi.y && hi.y >= b.lo.y && lo.z <= b.hi.z && hi.z >= b.lo.z;
		}
		[[nodiscard]] float DistanceSquared(Vec3 a) const noexcept
		{
			const float dx = (std::max)({ lo.x - a.x, 0.0f, a.x - hi.x });
			const float dy = (std::max)({ lo.y - a.y, 0.0f, a.y - hi.y });
			const float dz = (std::max)({ lo.z - a.z, 0.0f, a.z - hi.z });
			return dx * dx + dy * dy + dz * dz;
		}
	};

	struct Triangle
	{
		Vec3          a, b, c;
		std::uint32_t mesh  = 0;  // index into the mesh list
		std::uint32_t index = 0;  // triangle number in that mesh
	};

	[[nodiscard]] inline Vec3 ClosestOnTriangle(Vec3 p, const Triangle& t) noexcept  // Ericson, Real-Time Collision Detection 5.1.5
	{
		const Vec3  ab = t.b - t.a, ac = t.c - t.a, ap = p - t.a;
		const float d1 = Dot(ab, ap), d2 = Dot(ac, ap);
		if (d1 <= 0.0f && d2 <= 0.0f) {
			return t.a;
		}
		const Vec3  bp = p - t.b;
		const float d3 = Dot(ab, bp), d4 = Dot(ac, bp);
		if (d3 >= 0.0f && d4 <= d3) {
			return t.b;
		}
		const float vc = d1 * d4 - d3 * d2;
		if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
			return t.a + ab * (d1 / (d1 - d3));
		}
		const Vec3  cp = p - t.c;
		const float d5 = Dot(ab, cp), d6 = Dot(ac, cp);
		if (d6 >= 0.0f && d5 <= d6) {
			return t.c;
		}
		const float vb = d5 * d2 - d1 * d6;
		if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
			return t.a + ac * (d2 / (d2 - d6));
		}
		const float va = d3 * d6 - d5 * d4;
		if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
			return t.b + (t.c - t.b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
		}
		const float denom = 1.0f / (va + vb + vc);
		return t.a + ab * (vb * denom) + ac * (vc * denom);
	}

	// both faces count; a_t: distance along the (unit) direction
	[[nodiscard]] inline bool RayTriangle(Vec3 o, Vec3 d, const Triangle& t, float& a_t) noexcept
	{
		const Vec3  e1 = t.b - t.a, e2 = t.c - t.a, h = Cross(d, e2);
		const float det = Dot(e1, h);
		if (std::fabs(det) < 1e-12f) {
			return false;
		}
		const float inv = 1.0f / det;
		const Vec3  s   = o - t.a;
		const float u   = Dot(s, h) * inv;
		if (u < 0.0f || u > 1.0f) {
			return false;
		}
		const Vec3  q = Cross(s, e1);
		const float v = Dot(d, q) * inv;
		if (v < 0.0f || u + v > 1.0f) {
			return false;
		}
		a_t = Dot(e2, q) * inv;
		return a_t >= 0.0f;
	}

	// Where two triangles cross: false when they do not; a_from / a_to are the ends of the line they share.
	[[nodiscard]] inline bool TrianglesCross(const Triangle& s, const Triangle& t, Vec3& a_from, Vec3& a_to) noexcept
	{
		Vec3 points[6];
		int  found = 0;
		const auto edges = [&](const Triangle& a_edges, const Triangle& a_face) {
			const Vec3 corner[3] = { a_edges.a, a_edges.b, a_edges.c };
			for (int i = 0; i < 3; ++i) {
				const Vec3  from = corner[i], along = corner[(i + 1) % 3] - from;
				const float length = Length(along);
				float       at     = 0.0f;
				if (length > 1e-12f && RayTriangle(from, along * (1.0f / length), a_face, at) && at <= length) {
					points[found++] = from + along * (at / length);
				}
			}
		};
		edges(s, t);
		edges(t, s);
		if (found == 0) {
			return false;
		}
		a_from = a_to = points[0];
		float longest = 0.0f;
		for (int i = 0; i < found; ++i) {
			for (int j = i + 1; j < found; ++j) {
				if (const float d = Length(points[i] - points[j]); d > longest) {
					longest = d;
					a_from  = points[i];
					a_to    = points[j];
				}
			}
		}
		return true;
	}

	class Tree
	{
	public:
		struct Hit
		{
			float         distance = 0.0f;
			Vec3          point;
			std::uint32_t triangle = 0;  // index into Triangles()
		};

		void Add(const Triangle& a_triangle) { _triangles.push_back(a_triangle); }
		[[nodiscard]] const std::vector<Triangle>& Triangles() const noexcept { return _triangles; }
		[[nodiscard]] bool                         Empty() const noexcept { return _triangles.empty(); }

		void Build()
		{
			_nodes.clear();
			_order.resize(_triangles.size());
			std::iota(_order.begin(), _order.end(), 0u);
			_centre.resize(_triangles.size());
			for (std::size_t i = 0; i < _triangles.size(); ++i) {
				_centre[i] = (_triangles[i].a + _triangles[i].b + _triangles[i].c) * (1.0f / 3.0f);
			}
			if (!_triangles.empty()) {
				_nodes.reserve(_triangles.size());
				Split(0, static_cast<std::uint32_t>(_triangles.size()));
			}
		}

		// the closest point of any triangle within a_reach
		[[nodiscard]] bool Closest(Vec3 a_point, float a_reach, Hit& a_hit) const
		{
			if (_nodes.empty()) {
				return false;
			}
			float         best  = a_reach * a_reach;
			bool          found = false;
			std::uint32_t stack[64];
			int           top = 0;
			stack[top++]      = 0;
			while (top > 0) {
				const auto& node = _nodes[stack[--top]];
				if (node.box.DistanceSquared(a_point) > best) {
					continue;
				}
				if (node.count) {
					for (std::uint32_t i = node.first; i < node.first + node.count; ++i) {
						const Vec3  q = ClosestOnTriangle(a_point, _triangles[_order[i]]);
						const float d = Dot(q - a_point, q - a_point);
						if (d <= best) {
							best           = d;
							found          = true;
							a_hit.point    = q;
							a_hit.triangle = _order[i];
						}
					}
					continue;
				}
				const float dl = _nodes[node.left].box.DistanceSquared(a_point);
				const float dr = _nodes[node.right].box.DistanceSquared(a_point);
				if (top + 2 > 64) {
					continue;
				}
				if (dl < dr) {  // nearer child last on the stack: looked at first
					stack[top++] = node.right;
					stack[top++] = node.left;
				} else {
					stack[top++] = node.left;
					stack[top++] = node.right;
				}
			}
			a_hit.distance = std::sqrt(best);
			return found;
		}

		// the first triangle a ray meets within a_reach (either face)
		[[nodiscard]] bool Ray(Vec3 a_origin, Vec3 a_direction, float a_reach, Hit& a_hit) const
		{
			if (_nodes.empty() || a_reach <= 0.0f) {
				return false;
			}
			const Vec3 inverse{ 1.0f / (std::fabs(a_direction.x) > 1e-20f ? a_direction.x : 1e-20f), 1.0f / (std::fabs(a_direction.y) > 1e-20f ? a_direction.y : 1e-20f),
				1.0f / (std::fabs(a_direction.z) > 1e-20f ? a_direction.z : 1e-20f) };
			float         best  = a_reach;
			bool          found = false;
			std::uint32_t stack[64];
			int           top = 0;
			stack[top++]      = 0;
			while (top > 0) {
				const auto& node = _nodes[stack[--top]];
				if (!Slab(node.box, a_origin, inverse, best)) {
					continue;
				}
				if (node.count) {
					for (std::uint32_t i = node.first; i < node.first + node.count; ++i) {
						float at = 0.0f;
						if (RayTriangle(a_origin, a_direction, _triangles[_order[i]], at) && at <= best) {
							best           = at;
							found          = true;
							a_hit.triangle = _order[i];
						}
					}
					continue;
				}
				if (top + 2 <= 64) {
					stack[top++] = node.left;
					stack[top++] = node.right;
				}
			}
			a_hit.distance = best;
			a_hit.point    = a_origin + a_direction * best;
			return found;
		}

		template <class F>
		void Touching(const Box& a_box, F&& a_each) const
		{
			if (_nodes.empty()) {
				return;
			}
			std::uint32_t stack[64];
			int           top = 0;
			stack[top++]      = 0;
			while (top > 0) {
				const auto& node = _nodes[stack[--top]];
				if (!node.box.Touches(a_box)) {
					continue;
				}
				if (node.count) {
					for (std::uint32_t i = node.first; i < node.first + node.count; ++i) {
						a_each(_order[i]);
					}
				} else if (top + 2 <= 64) {
					stack[top++] = node.left;
					stack[top++] = node.right;
				}
			}
		}

	private:
		struct Node
		{
			Box           box;
			std::uint32_t left = 0, right = 0, first = 0, count = 0;
		};

		static bool Slab(const Box& a_box, Vec3 o, Vec3 inv, float a_reach) noexcept
		{
			float t0 = 0.0f, t1 = a_reach;
			const float lo[3] = { a_box.lo.x, a_box.lo.y, a_box.lo.z }, hi[3] = { a_box.hi.x, a_box.hi.y, a_box.hi.z };
			const float org[3] = { o.x, o.y, o.z }, slope[3] = { inv.x, inv.y, inv.z };
			for (int i = 0; i < 3; ++i) {
				float enter = (lo[i] - org[i]) * slope[i], leave = (hi[i] - org[i]) * slope[i];  // (not "near" / "far": macros in the Windows headers)
				if (enter > leave) {
					std::swap(enter, leave);
				}
				t0 = (std::max)(t0, enter);
				t1 = (std::min)(t1, leave);
				if (t0 > t1) {
					return false;
				}
			}
			return true;
		}

		std::uint32_t Split(std::uint32_t a_first, std::uint32_t a_count)
		{
			const auto id = static_cast<std::uint32_t>(_nodes.size());
			_nodes.emplace_back();
			Box box, centres;
			for (std::uint32_t i = a_first; i < a_first + a_count; ++i) {
				const auto& t = _triangles[_order[i]];
				box.Add(t.a);
				box.Add(t.b);
				box.Add(t.c);
				centres.Add(_centre[_order[i]]);
			}
			_nodes[id].box = box;
			const Vec3 size = centres.hi - centres.lo;
			if (a_count <= 4 || (std::max)({ size.x, size.y, size.z }) <= 0.0f) {
				_nodes[id].first = a_first;
				_nodes[id].count = a_count;
				return id;
			}
			const int  axis = size.x >= size.y && size.x >= size.z ? 0 : (size.y >= size.z ? 1 : 2);
			const auto key  = [&](std::uint32_t a_index) {
				const auto& c = _centre[a_index];
				return axis == 0 ? c.x : (axis == 1 ? c.y : c.z);
			};
			const std::uint32_t half = a_count / 2;
			std::nth_element(_order.begin() + a_first, _order.begin() + a_first + half, _order.begin() + a_first + a_count,
				[&](std::uint32_t l, std::uint32_t r) { return key(l) < key(r); });
			const auto left  = Split(a_first, half);
			const auto right = Split(a_first + half, a_count - half);
			_nodes[id].left  = left;
			_nodes[id].right = right;
			return id;
		}

		std::vector<Triangle>      _triangles;
		std::vector<std::uint32_t> _order;
		std::vector<Vec3>          _centre;
		std::vector<Node>          _nodes;
	};

	// ── the measurement ───────────────────────────────────────────────────────────────────────────────────────
	struct Params
	{
		float clearance = 0.05f;  // a covered vertex closer to the armour than this is "tight"
		float floor     = 0.03f;  // the smallest gap the planned fit keeps
		float reachOut  = 8.0f;   // armour this far outside a vertex still covers it
		float reachIn   = 3.0f;   // armour this far beneath a vertex is what it sticks out of
		float bodyReach = 2.0f;   // a body surface this close gives the outward direction
		int   samples   = 8;
	};

	enum class Side : std::uint8_t
	{
		kOpen,      // no armour within reach, inside or outside
		kClear,     // armour outside, gap >= clearance
		kTight,     // armour outside, gap < clearance
		kThrough,   // armour beneath and nothing outside: this vertex shows outside the armour
		kEnclosed   // armour beneath and outside: above one armour surface, under another
	};

	struct Totals
	{
		std::uint32_t vertices = 0, through = 0, enclosed = 0, tight = 0, clear = 0, open = 0, crossing = 0, triangles = 0;
		float         deepest = 0.0f, crossingLength = 0.0f;  // deepest: 'through' vertices only
		std::uint32_t unusable = 0;
	};

	struct Header
	{
		std::string              title;     // "OMR overlap report #3   <date> <time>   trigger: key"
		std::vector<std::string> lines;     // actor, equipment and attachment facts
		std::vector<std::string> problems;  // from copying
	};

	namespace detail
	{
		[[nodiscard]] inline float Percentile(std::vector<float>& a_sorted, float a_share)
		{
			if (a_sorted.empty()) {
				return 0.0f;
			}
			const auto at = static_cast<std::size_t>(a_share * static_cast<float>(a_sorted.size() - 1) + 0.5f);
			return a_sorted[(std::min)(at, a_sorted.size() - 1)];
		}
		[[nodiscard]] inline std::string Quote(const std::string& a_name) { return "'" + a_name + "'"; }
		[[nodiscard]] inline std::string Where(Vec3 a_point) { return Text("(%7.2f, %7.2f, %7.2f)", a_point.x, a_point.y, a_point.z); }
		[[nodiscard]] inline float       Share(std::size_t a_part, std::size_t a_whole) { return a_whole ? 100.0f * static_cast<float>(a_part) / static_cast<float>(a_whole) : 0.0f; }
		[[nodiscard]] inline const char* KindName(Kind a_kind) { return a_kind == Kind::kUnderlayer ? "under " : (a_kind == Kind::kBody ? "body  " : "armour"); }
	}

	// The report for one moment. a_meshes: every decoded shape (underlayer, armour, body).
	inline std::string Analyse(const std::vector<Mesh>& a_meshes, const Header& a_header, const Params& a_params, Totals& a_totals)
	{
		using namespace detail;
		a_totals = Totals{};
		std::string out;
		const auto  line = [&](const std::string& a_text) { out += a_text + "\n"; };

		line(std::string(100, '='));
		line(a_header.title);
		line("Units: Skyrim units (1 unit = 1.43 cm). Positions are relative to the actor: x across, y front (+) / back (-), z up from the feet.");
		line("Geometry: the engine's CPU copy of each shape's vertices, skinned here with the bone transforms held when the report was asked for.");
		for (const auto& text : a_header.lines) {
			line(text);
		}

		// ── what was read ──
		line("");
		line("SHAPES");
		std::string                last;
		std::vector<std::string>   problems = a_header.problems;
		for (const auto& mesh : a_meshes) {
			if (mesh.owner != last) {
				line("  " + mesh.owner);
				last = mesh.owner;
			}
			std::string facts;
			if (mesh.vertexSize) {
				facts = Text("%6u v %6zu t  %u part  %3u bones  %2u B/v", mesh.vertexCount, mesh.tri.size() / 3, mesh.partitions, mesh.boneCount, mesh.vertexSize);
				facts += mesh.boundAgree >= 0.0f ? Text("  in bone bounds %5.1f %%", (mesh.paletteReading ? mesh.boundAgreePalette : mesh.boundAgree) * 100.0f) : "  bone bounds: none";
				facts += mesh.insideEngineBound >= 0.0f ? Text("  in engine bound %5.1f %%", mesh.insideEngineBound * 100.0f) : "";
				facts += mesh.weightSumOff ? Text("  weights off: %u v", mesh.weightSumOff) : "";
				facts += mesh.degenerate ? Text("  degenerate: %u t", mesh.degenerate) : "";
			}
			line(Text("    %s %-28s %s%s", KindName(mesh.kind), Quote(mesh.name).c_str(), facts.c_str(), mesh.usable ? "" : "  NOT READ"));
			for (const auto& note : mesh.notes) {
				line("           note: " + note);
			}
			for (const auto& problem : mesh.problems) {
				problems.push_back(Quote(mesh.name) + " [" + mesh.owner + "]: " + problem);
			}
			a_totals.unusable += mesh.usable ? 0u : 1u;
		}
		line("");
		line("PROBLEMS");
		if (problems.empty()) {
			line("  none");
		}
		for (const auto& problem : problems) {
			line("  " + problem);
		}

		// ── the trees ──
		Tree armour, body;
		for (std::uint32_t m = 0; m < a_meshes.size(); ++m) {
			const auto& mesh = a_meshes[m];
			if (!mesh.usable || mesh.kind == Kind::kUnderlayer) {
				continue;
			}
			auto& tree = mesh.kind == Kind::kBody ? body : armour;
			for (std::uint32_t t = 0; t + 2 < mesh.tri.size(); t += 3) {
				tree.Add({ mesh.p[mesh.tri[t]], mesh.p[mesh.tri[t + 1]], mesh.p[mesh.tri[t + 2]], m, t / 3 });
			}
		}
		armour.Build();
		body.Build();

		// which way a body triangle faces: the body is all but closed, so the sign of its volume tells the winding
		double volume = 0.0;
		if (!body.Empty()) {
			Vec3 centre;
			for (const auto& t : body.Triangles()) {
				centre = centre + (t.a + t.b + t.c) * (1.0f / 3.0f);
			}
			centre = centre * (1.0f / static_cast<float>(body.Triangles().size()));
			for (const auto& t : body.Triangles()) {
				volume += static_cast<double>(Dot(t.a - centre, Cross(t.b - centre, t.c - centre)));
			}
		}
		const float winding = volume < 0.0 ? -1.0f : 1.0f;

		line("");
		line(Text("MEASURED AGAINST  armour: %zu triangles   body: %zu triangles%s", armour.Triangles().size(), body.Triangles().size(),
			body.Empty() ? "" : (winding > 0.0f ? "   (triangle fronts face outward)" : "   (triangle fronts face INWARD: directions flipped)")));
		if (armour.Empty()) {
			line("  no worn armour geometry could be read: nothing to measure against");
		}

		for (std::uint32_t m = 0; m < a_meshes.size(); ++m) {
			const auto& mesh = a_meshes[m];
			if (mesh.kind != Kind::kUnderlayer || !mesh.usable) {
				continue;
			}
			const std::size_t count     = mesh.p.size();
			const std::size_t triangles = mesh.tri.size() / 3;

			// own normals and the area each vertex stands for
			std::vector<Vec3>  normal(count);
			std::vector<float> area(count, 0.0f);
			float              total = 0.0f;
			for (std::size_t t = 0; t < triangles; ++t) {
				const auto a = mesh.tri[t * 3], b = mesh.tri[t * 3 + 1], c = mesh.tri[t * 3 + 2];
				const Vec3 n = Cross(mesh.p[b] - mesh.p[a], mesh.p[c] - mesh.p[a]);
				const float third = Length(n) / 6.0f;
				for (const auto v : { a, b, c }) {
					normal[v] = normal[v] + n;
					area[v] += third;
				}
				total += third * 3.0f;
			}

			struct Vertex
			{
				Side          side    = Side::kOpen;
				float         depth   = 0.0f;   // through / enclosed: how far above the armour beneath
				float         gap     = -1.0f;  // covered: distance to the armour outside
				float         nearest = -1.0f;  // closest armour surface, any direction
				std::uint32_t over    = 0;      // triangle (in the armour tree) it is measured against
				float         skin    = 1e9f;   // height above the body surface (negative: under the skin)
				bool          byBody  = false;
				bool          crossing = false;
			};
			std::vector<Vertex> vertex(count);
			std::uint32_t       byBody = 0;
			for (std::size_t v = 0; v < count; ++v) {
				auto&      info    = vertex[v];
				const Vec3 point   = mesh.p[v];
				Vec3       outward = Normalized(normal[v]) * winding;
				float      inward  = a_params.reachIn;
				Tree::Hit  hit;
				if (body.Closest(point, a_params.bodyReach, hit)) {
					const auto& t = body.Triangles()[hit.triangle];
					const Vec3  n = Normalized(Cross(t.b - t.a, t.c - t.a)) * winding;
					if (Length(n) > 0.5f) {
						outward     = n;
						info.skin   = Dot(point - hit.point, n);
						info.byBody = true;
						inward      = (std::min)(inward, (std::max)(info.skin, 0.0f));  // armour under the skin is not looked for
						++byBody;
					}
				}
				if (armour.Empty() || Length(outward) < 0.5f) {
					continue;
				}
				if (armour.Closest(point, a_params.reachIn, hit)) {
					info.nearest = hit.distance;
					info.over    = hit.triangle;
				}
				Tree::Hit  above, beneath;
				const bool covered = armour.Ray(point + outward * 0.002f, outward, a_params.reachOut, above);
				const bool under   = armour.Ray(point - outward * 0.002f, outward * -1.0f, inward, beneath);
				if (under) {
					info.side  = covered ? Side::kEnclosed : Side::kThrough;
					info.depth = beneath.distance + 0.002f;
					info.over  = beneath.triangle;
					if (covered) {
						info.gap = above.distance + 0.002f;
					}
				} else if (covered) {
					info.gap  = above.distance + 0.002f;
					info.side = info.gap < a_params.clearance ? Side::kTight : Side::kClear;
					info.over = above.triangle;
				}
			}

			// triangles that cross armour triangles
			struct Crossing
			{
				std::uint32_t triangle = 0, armour = 0;
				Vec3          at;
				float         length = 0.0f;
			};
			std::vector<Crossing>                   crossings;  // the longest one of each underlayer triangle
			std::vector<std::uint8_t>               crosses(triangles, 0);
			std::map<std::uint32_t, std::vector<std::uint32_t>> armourCrossed;  // armour mesh -> its triangles
			struct Pair
			{
				std::uint32_t nearest = 0, through = 0, enclosed = 0, tight = 0, crossing = 0, pairs = 0;
				float         deepest = 0.0f, deepestEnclosed = 0.0f, tightest = 1e9f, length = 0.0f;
			};
			std::map<std::uint32_t, Pair> pairs;  // by armour mesh
			float                         crossingLength = 0.0f;
			for (std::uint32_t t = 0; t < triangles && !armour.Empty(); ++t) {
				const Triangle own{ mesh.p[mesh.tri[t * 3]], mesh.p[mesh.tri[t * 3 + 1]], mesh.p[mesh.tri[t * 3 + 2]], m, t };
				Box            box;
				box.Add(own.a);
				box.Add(own.b);
				box.Add(own.c);
				Crossing                   longest;
				std::vector<std::uint32_t> seen;
				armour.Touching(box, [&](std::uint32_t a_other) {
					const auto& other = armour.Triangles()[a_other];
					Vec3        from, to;
					if (!TrianglesCross(own, other, from, to)) {
						return;
					}
					const float length = Length(to - from);
					auto&       pair   = pairs[other.mesh];
					++pair.pairs;
					pair.length += length;
					crossingLength += length;
					armourCrossed[other.mesh].push_back(other.index);
					if (std::find(seen.begin(), seen.end(), other.mesh) == seen.end()) {
						seen.push_back(other.mesh);
						++pair.crossing;
					}
					if (!crosses[t] || length > longest.length) {
						longest = { t, a_other, (from + to) * 0.5f, length };
					}
					crosses[t] = 1;
				});
				if (crosses[t]) {
					crossings.push_back(longest);
					for (int k = 0; k < 3; ++k) {
						vertex[mesh.tri[t * 3 + k]].crossing = true;
					}
				}
			}

			// ── totals of this shape ──
			std::array<std::uint32_t, 5> sideCount{};
			std::array<float, 5>         sideArea{};
			std::vector<float>           depths, enclosedDepths, gaps, nearest;
			std::uint32_t                underSkin = 0, belowFloor = 0;
			float                        deepestSkin = 0.0f;
			const float                  steps[4]  = { a_params.floor, a_params.clearance, 0.10f, 0.25f };
			std::uint32_t                closer[4] = { 0, 0, 0, 0 };
			for (std::size_t v = 0; v < count; ++v) {
				const auto& info = vertex[v];
				const auto  side = static_cast<std::size_t>(info.side);
				++sideCount[side];
				sideArea[side] += area[v];
				if (info.side == Side::kThrough) {
					depths.push_back(info.depth);
				} else if (info.side == Side::kEnclosed) {
					enclosedDepths.push_back(info.depth);
				}
				if (info.side == Side::kTight || info.side == Side::kClear) {
					gaps.push_back(info.gap);
					belowFloor += info.gap < a_params.floor ? 1u : 0u;
				}
				if (info.nearest >= 0.0f) {
					nearest.push_back(info.nearest);
					for (int i = 0; i < 4; ++i) {
						closer[i] += info.nearest < steps[i] ? 1u : 0u;
					}
				}
				if (info.byBody && info.skin < 0.0f) {
					++underSkin;
					deepestSkin = (std::max)(deepestSkin, -info.skin);
				}
				if (info.side != Side::kOpen || info.nearest >= 0.0f) {
					auto& pair = pairs[armour.Triangles()[info.over].mesh];
					pair.nearest += 1;
					pair.through += info.side == Side::kThrough ? 1u : 0u;
					pair.enclosed += info.side == Side::kEnclosed ? 1u : 0u;
					pair.tight += info.side == Side::kTight ? 1u : 0u;
					if (info.side == Side::kThrough) {
						pair.deepest = (std::max)(pair.deepest, info.depth);
					} else if (info.side == Side::kEnclosed) {
						pair.deepestEnclosed = (std::max)(pair.deepestEnclosed, info.depth);
					}
					if (info.gap >= 0.0f) {
						pair.tightest = (std::min)(pair.tightest, info.gap);
					}
				}
			}
			std::sort(depths.begin(), depths.end());
			std::sort(enclosedDepths.begin(), enclosedDepths.end());
			std::sort(gaps.begin(), gaps.end());
			std::sort(nearest.begin(), nearest.end());
			const auto row = [&](Side a_side, const char* a_label) {
				const auto i = static_cast<std::size_t>(a_side);
				return Text("    %-58s %6u v  %5.1f %%  area %5.1f %%", a_label, sideCount[i], Share(sideCount[i], count), total > 0.0f ? 100.0f * sideArea[i] / total : 0.0f);
			};
			const auto crossingCount = static_cast<std::uint32_t>(crossings.size());

			line("");
			line(std::string(100, '-'));
			line(Text("UNDERLAYER %s [%s]   %zu vertices, %zu triangles, area %.1f", Quote(mesh.name).c_str(), mesh.owner.c_str(), count, triangles, total));
			line(Text("  outward direction: body surface for %.1f %% of the vertices, the shape's own triangles for the rest", Share(byBody, count)));
			line(Text("  sides (armour looked for %.1f outward and %.1f inward of each vertex):", a_params.reachOut, a_params.reachIn));
			const auto depthFacts = [](std::vector<float>& a_depths) {
				return a_depths.empty() ? std::string() : Text("   depth median %.3f  p95 %.3f  max %.3f", Percentile(a_depths, 0.5f), Percentile(a_depths, 0.95f), a_depths.back());
			};
			const auto above = sideCount[static_cast<std::size_t>(Side::kThrough)] + sideCount[static_cast<std::size_t>(Side::kEnclosed)];
			line(row(Side::kThrough, "through   armour beneath, nothing outside: shows outside it") + depthFacts(depths));
			line(row(Side::kEnclosed, "enclosed  armour beneath and outside: over one layer, under another") + depthFacts(enclosedDepths));
			line(row(Side::kTight, Text("tight     covered, gap under %.2f", a_params.clearance).c_str()) + Text("   of them under %.2f: %u", a_params.floor, belowFloor));
			line(row(Side::kClear, Text("clear     covered, gap %.2f or more", a_params.clearance).c_str()) +
				 (gaps.empty() ? "" : Text("   gap p5 %.3f  median %.3f", Percentile(gaps, 0.05f), Percentile(gaps, 0.5f))));
			line(row(Side::kOpen, "open      no armour within reach"));
			line(Text("    above an armour surface (through + enclosed): %u v  %.1f %%   closer to armour than %.2f, or above it (+ tight): %u v  %.1f %%", above, Share(above, count),
				a_params.clearance, above + sideCount[static_cast<std::size_t>(Side::kTight)], Share(above + sideCount[static_cast<std::size_t>(Side::kTight)], count)));
			if (nearest.empty()) {
				line(Text("  separation: no armour surface within %.1f of any vertex", a_params.reachIn));
			} else {
				line(Text("  separation (closest armour surface in any direction; %zu vertices within %.1f):", nearest.size(), a_params.reachIn));
				line(Text("    min %.4f   p1 %.4f   p5 %.4f   p25 %.3f   median %.3f", nearest.front(), Percentile(nearest, 0.01f), Percentile(nearest, 0.05f),
					Percentile(nearest, 0.25f), Percentile(nearest, 0.5f)));
				line(Text("    closer than %.2f: %u   %.2f: %u   %.2f: %u   %.2f: %u", steps[0], closer[0], steps[1], closer[1], steps[2], closer[2], steps[3], closer[3]));
			}
			line(Text("  triangles crossing armour triangles: %u of %zu (%.1f %%)   length of the crossing lines: %.1f", crossingCount, triangles, Share(crossingCount, triangles),
				crossingLength));
			if (body.Empty()) {
				line("  body: no skin shape was read, so nothing is known about the skin under this shape");
			} else {
				line(Text("  body: %u of the %u vertices with skin within %.1f are under it (deepest %.3f)", underSkin, byBody, a_params.bodyReach, deepestSkin));
			}

			if (!pairs.empty()) {
				line("  by armour shape:");
				line("    shape                                 near v  through     max  enclosed     max  tight  min gap  crossing t   pairs  length  armour t");
				for (auto& [other, pair] : pairs) {
					auto& list = armourCrossed[other];
					std::sort(list.begin(), list.end());
					list.erase(std::unique(list.begin(), list.end()), list.end());
					line(Text("    %-36s %7u  %7u  %6.3f  %8u  %6.3f  %5u  %7s  %10u  %6u  %6.1f  %8zu", (Quote(a_meshes[other].name) + " [" + a_meshes[other].owner + "]").substr(0, 36).c_str(),
						pair.nearest, pair.through, pair.deepest, pair.enclosed, pair.deepestEnclosed, pair.tight, pair.tightest < 1e8f ? Text("%.4f", pair.tightest).c_str() : "-", pair.crossing,
						pair.pairs, pair.length, list.size()));
				}
			}

			// ── where: by the bone that moves the vertex ──
			struct Region
			{
				std::uint32_t vertices = 0, through = 0, enclosed = 0, tight = 0, crossing = 0;
				float         deepest = 0.0f, sum = 0.0f, low = 1e9f, high = -1e9f;
			};
			std::vector<Region> regions(mesh.boneNames.size());
			for (std::size_t v = 0; v < count; ++v) {
				auto&       region = regions[mesh.bone[v]];
				const auto& info   = vertex[v];
				++region.vertices;
				region.tight += info.side == Side::kTight ? 1u : 0u;
				region.enclosed += info.side == Side::kEnclosed ? 1u : 0u;
				if (info.side == Side::kThrough) {
					++region.through;
					region.sum += info.depth;
					region.deepest = (std::max)(region.deepest, info.depth);
				}
				if (info.side == Side::kThrough || info.crossing) {
					region.low  = (std::min)(region.low, mesh.p[v].z);
					region.high = (std::max)(region.high, mesh.p[v].z);
				}
			}
			for (const auto& crossing : crossings) {
				const auto a = mesh.tri[crossing.triangle * 3];
				++regions[mesh.bone[a]].crossing;
			}
			std::vector<std::size_t> order;
			for (std::size_t i = 0; i < regions.size(); ++i) {
				if (regions[i].through || regions[i].crossing || regions[i].tight || regions[i].enclosed) {
					order.push_back(i);
				}
			}
			std::sort(order.begin(), order.end(), [&](std::size_t l, std::size_t r) {
				return regions[l].through + regions[l].crossing > regions[r].through + regions[r].crossing;
			});
			if (!order.empty()) {
				line("  where (by the bone that moves the vertex most; + = a bone of the NIF hung on the skeleton by OMR, no physics; * = one left at the actor's root):");
				line("    bone                              vertices  through     max    mean  enclosed  tight  crossing t   height z");
				for (std::size_t i = 0; i < order.size() && i < 14; ++i) {
					const auto& region = regions[order[i]];
					line(Text("    %-32s  %8u  %7u  %6.3f  %6.3f  %8u  %5u  %10u   %s", mesh.boneNames[order[i]].substr(0, 32).c_str(), region.vertices, region.through, region.deepest,
						region.through ? region.sum / static_cast<float>(region.through) : 0.0f, region.enclosed, region.tight, region.crossing,
						region.low <= region.high ? Text("%.1f .. %.1f", region.low, region.high).c_str() : "-"));
				}
				if (order.size() > 14) {
					line(Text("    ... and %zu more bones", order.size() - 14));
				}
			}

			// ── patches of 'through' vertices joined by the underlayer's own triangles ──
			std::vector<std::uint32_t> parent(count);
			std::iota(parent.begin(), parent.end(), 0u);
			const auto find = [&](std::uint32_t a_vertex) {
				while (parent[a_vertex] != a_vertex) {
					parent[a_vertex] = parent[parent[a_vertex]];
					a_vertex         = parent[a_vertex];
				}
				return a_vertex;
			};
			for (std::size_t t = 0; t < triangles; ++t) {
				for (int k = 0; k < 3; ++k) {
					const auto a = mesh.tri[t * 3 + k], b = mesh.tri[t * 3 + (k + 1) % 3];
					if (vertex[a].side == Side::kThrough && vertex[b].side == Side::kThrough) {
						parent[find(a)] = find(b);
					}
				}
			}
			struct Patch
			{
				std::uint32_t vertices = 0, worst = 0;
				float         area = 0.0f, deepest = -1.0f, sum = 0.0f, low = 1e9f, high = -1e9f;
				Vec3          centre;
			};
			std::map<std::uint32_t, Patch> patches;
			for (std::uint32_t v = 0; v < count; ++v) {
				if (vertex[v].side != Side::kThrough) {
					continue;
				}
				auto& patch = patches[find(v)];
				++patch.vertices;
				patch.area += area[v];
				patch.sum += vertex[v].depth;
				patch.centre = patch.centre + mesh.p[v];
				patch.low    = (std::min)(patch.low, mesh.p[v].z);
				patch.high   = (std::max)(patch.high, mesh.p[v].z);
				if (vertex[v].depth > patch.deepest) {
					patch.deepest = vertex[v].depth;
					patch.worst   = v;
				}
			}
			std::vector<Patch> sorted;
			for (const auto& entry : patches) {
				sorted.push_back(entry.second);
			}
			std::sort(sorted.begin(), sorted.end(), [](const Patch& l, const Patch& r) { return l.area > r.area; });
			const auto over = [&](std::uint32_t a_triangle) {
				const auto& t = armour.Triangles()[a_triangle];
				return Text("%s t %u", Quote(a_meshes[t.mesh].name).c_str(), t.index);
			};
			if (!sorted.empty()) {
				line(Text("  patches of 'through' (vertices joined by the underlayer's triangles): %zu, largest first:", sorted.size()));
				for (std::size_t i = 0; i < sorted.size() && i < static_cast<std::size_t>(a_params.samples); ++i) {
					const auto& patch = sorted[i];
					line(Text("    #%-2zu %5u v  area %7.2f  depth max %.3f mean %.3f  centre %s  z %.1f .. %.1f  %s  over %s", i + 1, patch.vertices, patch.area, patch.deepest,
						patch.sum / static_cast<float>(patch.vertices), Where(patch.centre * (1.0f / static_cast<float>(patch.vertices))).c_str(), patch.low, patch.high,
						mesh.boneNames[mesh.bone[patch.worst]].c_str(), over(vertex[patch.worst].over).c_str()));
				}
			}

			// ── samples, spread out: never two within 2 units of each other ──
			const auto spread = [&](std::vector<std::uint32_t>& a_candidates, const auto& a_position, const auto& a_print) {
				std::vector<Vec3> taken;
				for (const auto candidate : a_candidates) {
					const Vec3 at = a_position(candidate);
					if (std::any_of(taken.begin(), taken.end(), [&](Vec3 a_other) { return Length(a_other - at) < 2.0f; })) {
						continue;
					}
					taken.push_back(at);
					a_print(candidate);
					if (taken.size() >= static_cast<std::size_t>(a_params.samples)) {
						break;
					}
				}
			};
			std::vector<std::uint32_t> candidates;
			for (std::uint32_t v = 0; v < count; ++v) {
				if (vertex[v].side == Side::kThrough) {
					candidates.push_back(v);
				}
			}
			std::sort(candidates.begin(), candidates.end(), [&](std::uint32_t l, std::uint32_t r) { return vertex[l].depth > vertex[r].depth; });
			if (!candidates.empty()) {
				line("  deepest 'through' vertices (no two within 2 units):");
				spread(candidates, [&](std::uint32_t v) { return mesh.p[v]; }, [&](std::uint32_t v) {
					line(Text("    v %-6u %s  depth %.3f  %s (weight %.2f)  over %s%s", v, Where(mesh.p[v]).c_str(), vertex[v].depth, mesh.boneNames[mesh.bone[v]].c_str(),
						mesh.boneWeight[v], over(vertex[v].over).c_str(), vertex[v].byBody ? Text("  %.3f above the skin", vertex[v].skin).c_str() : ""));
				});
			}
			candidates.clear();
			for (std::uint32_t v = 0; v < count; ++v) {
				if (vertex[v].side == Side::kEnclosed) {
					candidates.push_back(v);
				}
			}
			std::sort(candidates.begin(), candidates.end(), [&](std::uint32_t l, std::uint32_t r) { return vertex[l].depth > vertex[r].depth; });
			if (!candidates.empty()) {
				line("  'enclosed' vertices highest above the layer beneath them (no two within 2 units):");
				spread(candidates, [&](std::uint32_t v) { return mesh.p[v]; }, [&](std::uint32_t v) {
					line(Text("    v %-6u %s  %.3f above %s, %.3f under the next surface  %s", v, Where(mesh.p[v]).c_str(), vertex[v].depth, over(vertex[v].over).c_str(), vertex[v].gap,
						mesh.boneNames[mesh.bone[v]].c_str()));
				});
			}
			candidates.resize(crossings.size());
			std::iota(candidates.begin(), candidates.end(), 0u);
			std::sort(candidates.begin(), candidates.end(), [&](std::uint32_t l, std::uint32_t r) { return crossings[l].length > crossings[r].length; });
			if (!candidates.empty()) {
				line("  crossing triangles (longest crossing lines, no two within 2 units):");
				spread(candidates, [&](std::uint32_t i) { return crossings[i].at; }, [&](std::uint32_t i) {
					const auto& crossing = crossings[i];
					line(Text("    t %-6u %s  line %.3f  %s  crosses %s", crossing.triangle, Where(crossing.at).c_str(), crossing.length,
						mesh.boneNames[mesh.bone[mesh.tri[crossing.triangle * 3]]].c_str(), over(crossing.armour).c_str()));
				});
			}
			candidates.clear();
			for (std::uint32_t v = 0; v < count; ++v) {
				if (vertex[v].side == Side::kTight) {
					candidates.push_back(v);
				}
			}
			std::sort(candidates.begin(), candidates.end(), [&](std::uint32_t l, std::uint32_t r) { return vertex[l].gap < vertex[r].gap; });
			if (!candidates.empty()) {
				line("  tightest covered vertices (no two within 2 units):");
				spread(candidates, [&](std::uint32_t v) { return mesh.p[v]; }, [&](std::uint32_t v) {
					line(Text("    v %-6u %s  gap %.4f  %s  under %s", v, Where(mesh.p[v]).c_str(), vertex[v].gap, mesh.boneNames[mesh.bone[v]].c_str(), over(vertex[v].over).c_str()));
				});
			}

			a_totals.vertices += static_cast<std::uint32_t>(count);
			a_totals.triangles += static_cast<std::uint32_t>(triangles);
			a_totals.through += sideCount[static_cast<std::size_t>(Side::kThrough)];
			a_totals.enclosed += sideCount[static_cast<std::size_t>(Side::kEnclosed)];
			a_totals.tight += sideCount[static_cast<std::size_t>(Side::kTight)];
			a_totals.clear += sideCount[static_cast<std::size_t>(Side::kClear)];
			a_totals.open += sideCount[static_cast<std::size_t>(Side::kOpen)];
			a_totals.crossing += crossingCount;
			a_totals.crossingLength += crossingLength;
			a_totals.deepest = (std::max)(a_totals.deepest, depths.empty() ? 0.0f : depths.back());
		}

		line("");
		line(Text("TOTAL  underlayer %u v %u t:  through %u (%.1f %%, deepest %.3f)  enclosed %u  tight %u  clear %u  open %u  crossing triangles %u (lines %.1f)%s",
			a_totals.vertices, a_totals.triangles, a_totals.through, Share(a_totals.through, a_totals.vertices), a_totals.deepest, a_totals.enclosed, a_totals.tight,
			a_totals.clear, a_totals.open, a_totals.crossing, a_totals.crossingLength, a_totals.unusable ? Text("  SHAPES NOT READ: %u", a_totals.unusable).c_str() : ""));
		line("");
		return out;
	}
}
