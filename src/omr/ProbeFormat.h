#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

// Vertex layout helpers, and the format of a file that carries a new shape for an underlayer, with every check to make before
// a single byte of geometry is changed. The plugin does not load such a file today: omr/Overlap.h and omr/Underlayer.cpp
// use the helpers only.
//
// No game types in here, so it can be tested outside the game.
namespace OMR::ProbeFormat
{
	// ── vertex layout (the 64-bit BSGraphics::VertexDesc value, read raw) ─────────────────────────
	inline constexpr std::uint32_t kAttrPosition = 0;
	inline constexpr std::uint32_t kAttrSkinning = 6;
	inline constexpr std::uint32_t kFlagVertex   = 1u << 0;
	inline constexpr std::uint32_t kFlagSkinned  = 1u << 6;
	inline constexpr std::uint32_t kPositionBytes = 16;  // float x, y, z + one more float that is not ours
	inline constexpr std::uint32_t kSkinningBytes = 12;  // 4 half-float weights, then 4 bone indices (bytes)

	[[nodiscard]] constexpr std::uint32_t DescVertexSize(std::uint64_t a_desc) noexcept { return static_cast<std::uint32_t>(a_desc & 0xF) * 4; }
	[[nodiscard]] constexpr std::uint32_t DescOffset(std::uint64_t a_desc, std::uint32_t a_attribute) noexcept
	{
		return static_cast<std::uint32_t>((a_desc >> (4 * a_attribute + 2)) & 0x3C);
	}
	[[nodiscard]] constexpr std::uint32_t DescFlags(std::uint64_t a_desc) noexcept { return static_cast<std::uint32_t>(a_desc >> 44) & 0xFFFF; }

	// ── small helpers ─────────────────────────────────────────────────────────────────────────────
	[[nodiscard]] inline std::uint64_t Fnv1a(const void* a_data, std::size_t a_size, std::uint64_t a_seed = 0xCBF29CE484222325ull) noexcept
	{
		const auto*   p = static_cast<const std::uint8_t*>(a_data);
		std::uint64_t h = a_seed;
		for (std::size_t i = 0; i < a_size; ++i) {
			h ^= p[i];
			h *= 0x100000001B3ull;
		}
		return h;
	}

	[[nodiscard]] inline float HalfToFloat(std::uint16_t a_half) noexcept
	{
		const std::uint32_t sign = (a_half >> 15) & 1u;
		const std::uint32_t exp  = (a_half >> 10) & 0x1Fu;
		const std::uint32_t man  = a_half & 0x3FFu;
		std::uint32_t       bits = 0;
		if (exp == 0) {
			if (man == 0) {
				bits = sign << 31;
			} else {  // subnormal
				std::uint32_t e = 0, m = man;
				while (!(m & 0x400u)) {
					m <<= 1;
					++e;
				}
				bits = (sign << 31) | ((127 - 15 - e + 1) << 23) | ((m & 0x3FFu) << 13);
			}
		} else if (exp == 31) {
			bits = (sign << 31) | 0x7F800000u | (man << 13);
		} else {
			bits = (sign << 31) | ((exp + 127 - 15) << 23) | (man << 13);
		}
		float out;
		std::memcpy(&out, &bits, sizeof(out));
		return out;
	}

	// round to nearest even; values a weight can take (0..1) are all exactly representable as normal or zero halves
	[[nodiscard]] inline std::uint16_t FloatToHalf(float a_value) noexcept
	{
		std::uint32_t bits;
		std::memcpy(&bits, &a_value, sizeof(bits));
		const std::uint32_t sign = (bits >> 16) & 0x8000u;
		const std::int32_t  exp  = static_cast<std::int32_t>((bits >> 23) & 0xFF) - 127 + 15;
		std::uint32_t       man  = bits & 0x7FFFFFu;
		if (((bits >> 23) & 0xFF) == 0xFF) {
			return static_cast<std::uint16_t>(sign | 0x7C00u | (man ? 0x200u : 0u));
		}
		if (exp >= 31) {
			return static_cast<std::uint16_t>(sign | 0x7C00u);
		}
		if (exp <= 0) {
			if (exp < -10) {
				return static_cast<std::uint16_t>(sign);
			}
			man |= 0x800000u;
			const std::uint32_t shift = static_cast<std::uint32_t>(14 - exp);
			std::uint32_t       half  = man >> shift;
			const std::uint32_t rem   = man & ((1u << shift) - 1);
			const std::uint32_t mid   = 1u << (shift - 1);
			if (rem > mid || (rem == mid && (half & 1u))) {
				++half;
			}
			return static_cast<std::uint16_t>(sign | half);
		}
		std::uint32_t       half = (static_cast<std::uint32_t>(exp) << 10) | (man >> 13);
		const std::uint32_t rem  = man & 0x1FFFu;
		if (rem > 0x1000u || (rem == 0x1000u && (half & 1u))) {
			++half;  // may carry into the exponent, which is the right result
		}
		return static_cast<std::uint16_t>(sign | half);
	}

	// "key = value" lines; [sections] and lines starting with ; or # are skipped; keys are case-sensitive
	[[nodiscard]] inline std::map<std::string, std::string> ParseIni(const std::string& a_text)
	{
		std::map<std::string, std::string> out;
		std::size_t                        pos = 0;
		auto trim = [](std::string s) {
			const auto b = s.find_first_not_of(" \t\r\n");
			const auto e = s.find_last_not_of(" \t\r\n");
			return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
		};
		while (pos <= a_text.size()) {
			const auto  end  = a_text.find('\n', pos);
			std::string line = trim(a_text.substr(pos, end == std::string::npos ? std::string::npos : end - pos));
			pos              = end == std::string::npos ? a_text.size() + 1 : end + 1;
			if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') {
				continue;
			}
			const auto eq = line.find('=');
			if (eq == std::string::npos) {
				continue;
			}
			out[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
		}
		return out;
	}

	// ── the result file ───────────────────────────────────────────────────────────────────────────
	// Little-endian. Layout:
	//   char[8] "OMRPRES1" | u32 version (1) | u32 level (1..3) | u32 flags | u32 shapeCount | u64 dumpHash | char[64] label
	//   per shape:
	//     u16 nameLength, name
	//     u32 vertexCount | u32 vertexSize | u32 positionOffset | u32 skinningOffset | u64 vertexDesc
	//     u32 partitionCount | u32 originalBoneCount | u32 boneCount | u32 hasSkinning | f32 maxDisplacement
	//     per bone: u16 nameLength, name, f32[13] skin-to-bone (rotation rows, translation, scale)
	//     per partition: u64 originalHash | u32 paletteCount | u16[paletteCount] | (hasSkinning) u8[vertexCount * 4] bone indices
	//     f32[vertexCount * 3] positions | (hasSkinning) f32[vertexCount * 4] weights
	//   u64 FNV-1a of everything before it
	// Levels: 1 = positions only; 2 = also weights, indices and palettes, bones unchanged; 3 = also bones added at the end.
	inline constexpr char          kMagic[8]             = { 'O', 'M', 'R', 'P', 'R', 'E', 'S', '1' };
	inline constexpr std::uint32_t kVersion              = 1;
	inline constexpr std::uint32_t kFlagPaletteRelative  = 1u << 0;  // vertex bone indices point into the partition's palette
	inline constexpr std::uint32_t kMaxShapes            = 64;
	inline constexpr std::uint32_t kMaxBones             = 255;      // one byte per index
	inline constexpr std::uint32_t kMaxVertices          = 65535;    // the engine's index type
	inline constexpr std::uint32_t kMaxPartitions        = 64;

	struct Bone
	{
		std::string name;
		float       skinToBone[13]{};
	};

	struct ResultPartition
	{
		std::uint64_t              originalHash = 0;
		std::vector<std::uint16_t> palette;
		std::vector<std::uint8_t>  indices;  // vertexCount * 4, empty without skinning
	};

	struct ResultShape
	{
		std::string                  name;
		std::uint32_t                vertexCount       = 0;
		std::uint32_t                vertexSize        = 0;
		std::uint32_t                positionOffset    = 0;
		std::uint32_t                skinningOffset    = 0;
		std::uint64_t                vertexDesc        = 0;
		std::uint32_t                originalBoneCount = 0;
		bool                         hasSkinning       = false;
		float                        maxDisplacement   = 0.0f;
		std::vector<Bone>            bones;
		std::vector<ResultPartition> partitions;
		std::vector<float>           positions;  // vertexCount * 3
		std::vector<float>           weights;    // vertexCount * 4, empty without skinning
	};

	struct Result
	{
		std::uint32_t            level           = 0;
		bool                     paletteRelative = true;
		std::uint64_t            dumpHash        = 0;
		std::string              label;
		std::vector<ResultShape> shapes;
	};

	namespace detail
	{
		struct Reader
		{
			const std::uint8_t* data;
			std::size_t         size;
			std::size_t         pos = 0;
			bool                ok  = true;

			template <class T>
			T Get()
			{
				T v{};
				if (!ok || size - pos < sizeof(T)) {
					ok = false;
					return v;
				}
				std::memcpy(&v, data + pos, sizeof(T));
				pos += sizeof(T);
				return v;
			}
			template <class T>
			bool GetArray(std::vector<T>& a_out, std::size_t a_count)
			{
				if (!ok || a_count > (size - pos) / sizeof(T)) {
					ok = false;
					return false;
				}
				a_out.resize(a_count);
				if (a_count) {
					std::memcpy(a_out.data(), data + pos, a_count * sizeof(T));
				}
				pos += a_count * sizeof(T);
				return true;
			}
			bool GetString(std::string& a_out)
			{
				const auto n = Get<std::uint16_t>();
				if (!ok || n > size - pos || n > 512) {
					ok = false;
					return false;
				}
				a_out.assign(reinterpret_cast<const char*>(data + pos), n);
				pos += n;
				return true;
			}
		};

		[[nodiscard]] inline bool Finite(const float* a_values, std::size_t a_count) noexcept
		{
			for (std::size_t i = 0; i < a_count; ++i) {
				if (!std::isfinite(a_values[i])) {
					return false;
				}
			}
			return true;
		}
	}

	// Strict: every count bounded, the file consumed exactly, the checksum right. Nothing is guessed or cut short.
	[[nodiscard]] inline bool ReadResult(const std::vector<std::uint8_t>& a_bytes, Result& a_out, std::string& a_error)
	{
		a_out = Result{};
		auto fail = [&](const std::string& a_why) {
			a_error = a_why;
			return false;
		};
		if (a_bytes.size() < 8 + 4 * 4 + 8 + 64 + 8) {
			return fail("file too short for a header");
		}
		if (std::memcmp(a_bytes.data(), kMagic, 8) != 0) {
			return fail("not a probe result file (magic)");
		}
		const std::size_t body = a_bytes.size() - 8;
		std::uint64_t     stored;
		std::memcpy(&stored, a_bytes.data() + body, 8);
		if (stored != Fnv1a(a_bytes.data(), body)) {
			return fail("checksum mismatch: the file is damaged or incomplete");
		}
		detail::Reader r{ a_bytes.data(), body, 8 };
		if (r.Get<std::uint32_t>() != kVersion) {
			return fail("unsupported result version");
		}
		a_out.level           = r.Get<std::uint32_t>();
		const auto flags      = r.Get<std::uint32_t>();
		const auto shapeCount = r.Get<std::uint32_t>();
		a_out.dumpHash        = r.Get<std::uint64_t>();
		a_out.paletteRelative = (flags & kFlagPaletteRelative) != 0;
		if (flags & ~kFlagPaletteRelative) {
			return fail("unknown flags");
		}
		if (a_out.level < 1 || a_out.level > 3) {
			return fail("level must be 1, 2 or 3");
		}
		if (shapeCount == 0 || shapeCount > kMaxShapes) {
			return fail("shape count out of range");
		}
		{
			char label[65]{};
			if (r.size - r.pos < 64) {
				return fail("file too short (label)");
			}
			std::memcpy(label, r.data + r.pos, 64);
			r.pos += 64;
			a_out.label = label;
		}
		for (std::uint32_t s = 0; s < shapeCount; ++s) {
			ResultShape shape;
			const auto  where = [&] { return "shape " + std::to_string(s) + (shape.name.empty() ? "" : " '" + shape.name + "'") + ": "; };
			if (!r.GetString(shape.name) || shape.name.empty()) {
				return fail(where() + "bad name");
			}
			shape.vertexCount       = r.Get<std::uint32_t>();
			shape.vertexSize        = r.Get<std::uint32_t>();
			shape.positionOffset    = r.Get<std::uint32_t>();
			shape.skinningOffset    = r.Get<std::uint32_t>();
			shape.vertexDesc        = r.Get<std::uint64_t>();
			const auto partitions   = r.Get<std::uint32_t>();
			shape.originalBoneCount = r.Get<std::uint32_t>();
			const auto boneCount    = r.Get<std::uint32_t>();
			const auto hasSkinning  = r.Get<std::uint32_t>();
			shape.maxDisplacement   = r.Get<float>();
			if (!r.ok) {
				return fail(where() + "file ends inside the shape header");
			}
			if (shape.vertexCount == 0 || shape.vertexCount > kMaxVertices) {
				return fail(where() + "vertex count out of range");
			}
			if (partitions == 0 || partitions > kMaxPartitions) {
				return fail(where() + "partition count out of range");
			}
			if (boneCount == 0 || boneCount > kMaxBones || shape.originalBoneCount == 0 || shape.originalBoneCount > boneCount) {
				return fail(where() + "bone counts out of range");
			}
			if (hasSkinning > 1) {
				return fail(where() + "bad skinning flag");
			}
			shape.hasSkinning = hasSkinning == 1;
			if (!std::isfinite(shape.maxDisplacement) || shape.maxDisplacement < 0.0f) {
				return fail(where() + "bad displacement bound");
			}
			if (a_out.level == 1 && shape.hasSkinning) {
				return fail(where() + "a level 1 file must not carry weights");
			}
			if (a_out.level >= 2 && !shape.hasSkinning) {
				return fail(where() + "a level 2 or 3 file must carry weights");
			}
			if (a_out.level < 3 && boneCount != shape.originalBoneCount) {
				return fail(where() + "only a level 3 file may add bones");
			}
			shape.bones.resize(boneCount);
			for (auto& bone : shape.bones) {
				if (!r.GetString(bone.name)) {
					return fail(where() + "bad bone name");
				}
				for (auto& v : bone.skinToBone) {
					v = r.Get<float>();
				}
				if (!r.ok || !detail::Finite(bone.skinToBone, 13)) {
					return fail(where() + "bad skin-to-bone transform for bone '" + bone.name + "'");
				}
			}
			shape.partitions.resize(partitions);
			for (std::uint32_t p = 0; p < partitions; ++p) {
				auto& part        = shape.partitions[p];
				part.originalHash = r.Get<std::uint64_t>();
				const auto count  = r.Get<std::uint32_t>();
				if (!r.ok || count == 0 || count > boneCount) {
					return fail(where() + "partition " + std::to_string(p) + ": palette size out of range");
				}
				if (!r.GetArray(part.palette, count)) {
					return fail(where() + "file ends inside a palette");
				}
				if (shape.hasSkinning && !r.GetArray(part.indices, static_cast<std::size_t>(shape.vertexCount) * 4)) {
					return fail(where() + "file ends inside the bone indices");
				}
			}
			if (!r.GetArray(shape.positions, static_cast<std::size_t>(shape.vertexCount) * 3)) {
				return fail(where() + "file ends inside the positions");
			}
			if (shape.hasSkinning && !r.GetArray(shape.weights, static_cast<std::size_t>(shape.vertexCount) * 4)) {
				return fail(where() + "file ends inside the weights");
			}
			a_out.shapes.push_back(std::move(shape));
		}
		if (!r.ok || r.pos != r.size) {
			return fail("the file has " + std::to_string(r.size - r.pos) + " byte(s) the format does not account for");
		}
		for (std::size_t i = 0; i < a_out.shapes.size(); ++i) {
			for (std::size_t j = i + 1; j < a_out.shapes.size(); ++j) {
				if (a_out.shapes[i].name == a_out.shapes[j].name) {
					return fail("shape '" + a_out.shapes[i].name + "' appears twice");
				}
			}
		}
		return true;
	}

	// ── what the plugin found on the live private copy, as plain data ─────────────────────────────
	struct LivePartition
	{
		std::uint64_t              vertexDesc        = 0;
		std::uint32_t              vertexBufferBytes = 0;        // ByteWidth of the GPU vertex buffer
		const std::uint8_t*        raw               = nullptr;  // vertexCount * vertexSize bytes (the CPU copy)
		std::vector<std::uint16_t> palette;
		bool                       hasCpuWeights     = false;    // the partition carries CPU-side weights
		bool                       hasCpuBonePalette = false;    // ... or CPU-side per-vertex bone indices
	};

	struct LiveShape
	{
		std::string                name;
		std::uint32_t              vertexCount       = 0;  // of the whole shape (NiSkinPartition::vertexCount)
		std::vector<Bone>          bones;                  // the skin instance's bones, in order
		std::vector<LivePartition> partitions;
		bool                       matricesAllocated = false;  // the engine already sized its bone matrix buffer for this copy
	};

	struct Limits
	{
		float maxDisplacement = 3.0f;  // game units a vertex may move; a result asking for more is refused
	};

	struct Plan
	{
		std::vector<std::vector<std::uint8_t>> raw;  // per partition: the complete new vertex block
		float         maxMoved        = 0.0f;
		std::uint32_t movedVertices   = 0;
		std::uint32_t addedBones      = 0;
		bool          palettesChanged = false;
		bool          skinningWritten = false;
	};

	// Checks one shape of a result against the live copy and, only if every check passes, builds the new vertex blocks.
	// a_boneInSkeleton: does the actor's skeleton have a node of this name (asked for added bones only).
	[[nodiscard]] inline bool Validate(const Result& a_result, const ResultShape& a_shape, const LiveShape& a_live, const Limits& a_limits,
		const std::function<bool(const std::string&)>& a_boneInSkeleton, Plan& a_plan, std::string& a_error)
	{
		a_plan = Plan{};
		auto fail = [&](const std::string& a_why) {
			a_error = "'" + a_shape.name + "': " + a_why;
			a_plan  = Plan{};
			return false;
		};
		if (a_shape.name != a_live.name) {
			return fail("the live shape is '" + a_live.name + "'");
		}
		if (a_live.vertexCount != a_shape.vertexCount) {
			return fail("vertex count " + std::to_string(a_shape.vertexCount) + " in the result, " + std::to_string(a_live.vertexCount) + " live");
		}
		if (a_live.partitions.size() != a_shape.partitions.size()) {
			return fail("partition count " + std::to_string(a_shape.partitions.size()) + " in the result, " + std::to_string(a_live.partitions.size()) + " live");
		}
		// layout
		const std::uint32_t size = DescVertexSize(a_shape.vertexDesc);
		if (size == 0 || size != a_shape.vertexSize) {
			return fail("the vertex size does not follow from the vertex description");
		}
		if (!(DescFlags(a_shape.vertexDesc) & kFlagVertex)) {
			return fail("the vertex description has no position");
		}
		if (a_shape.positionOffset != DescOffset(a_shape.vertexDesc, kAttrPosition) || a_shape.positionOffset + kPositionBytes > size) {
			return fail("the position offset does not follow from the vertex description");
		}
		if (a_shape.hasSkinning) {
			if (!(DescFlags(a_shape.vertexDesc) & kFlagSkinned)) {
				return fail("weights given for a vertex layout without skinning data");
			}
			if (a_shape.skinningOffset != DescOffset(a_shape.vertexDesc, kAttrSkinning) || a_shape.skinningOffset + kSkinningBytes > size) {
				return fail("the skinning offset does not follow from the vertex description");
			}
			if (a_shape.skinningOffset < a_shape.positionOffset + kPositionBytes && a_shape.positionOffset < a_shape.skinningOffset + kSkinningBytes) {
				return fail("position and skinning data overlap");
			}
		}
		const std::size_t blockBytes = static_cast<std::size_t>(a_shape.vertexCount) * size;
		for (std::size_t p = 0; p < a_live.partitions.size(); ++p) {
			const auto& live  = a_live.partitions[p];
			const auto& part  = a_shape.partitions[p];
			const auto  where = "partition " + std::to_string(p) + ": ";
			if (!live.raw) {
				return fail(where + "the engine keeps no CPU copy of the vertices");
			}
			if (live.vertexDesc != a_shape.vertexDesc) {
				return fail(where + "vertex layout differs from the one the result was made for");
			}
			if (live.vertexBufferBytes != blockBytes) {
				return fail(where + "the GPU vertex buffer holds " + std::to_string(live.vertexBufferBytes) + " bytes, expected " + std::to_string(blockBytes));
			}
			if (Fnv1a(live.raw, blockBytes) != part.originalHash) {
				return fail(where + "the live vertices are not the ones that were dumped (stale result, or the mesh changed)");
			}
			if (a_shape.hasSkinning && (live.hasCpuWeights || live.hasCpuBonePalette)) {
				return fail(where + "the partition also keeps weights or bone indices on the CPU, which the probe does not rewrite");
			}
			if (live.palette.empty() || live.palette.size() > kMaxBones) {
				return fail(where + "live palette size out of range");
			}
		}
		// bones
		if (a_live.bones.size() != a_shape.originalBoneCount) {
			return fail("the live skin has " + std::to_string(a_live.bones.size()) + " bones, the result expects " + std::to_string(a_shape.originalBoneCount));
		}
		for (std::size_t i = 0; i < a_live.bones.size(); ++i) {
			if (a_live.bones[i].name != a_shape.bones[i].name) {
				return fail("bone " + std::to_string(i) + " is '" + a_live.bones[i].name + "' live and '" + a_shape.bones[i].name + "' in the result");
			}
			for (int k = 0; k < 13; ++k) {
				if (std::fabs(a_live.bones[i].skinToBone[k] - a_shape.bones[i].skinToBone[k]) > 1e-3f) {
					return fail("the skin-to-bone transform of '" + a_shape.bones[i].name + "' differs from the live one");
				}
			}
		}
		for (std::size_t i = a_shape.originalBoneCount; i < a_shape.bones.size(); ++i) {
			const auto& name = a_shape.bones[i].name;
			if (name.empty()) {
				return fail("an added bone has no name");
			}
			for (std::size_t j = 0; j < i; ++j) {
				if (a_shape.bones[j].name == name) {
					return fail("added bone '" + name + "' is already in the list");
				}
			}
			if (!a_boneInSkeleton || !a_boneInSkeleton(name)) {
				return fail("added bone '" + name + "' is not in the actor's skeleton");
			}
			if (std::fabs(a_shape.bones[i].skinToBone[12]) < 1e-6f) {
				return fail("added bone '" + name + "' has a zero scale");
			}
		}
		a_plan.addedBones = static_cast<std::uint32_t>(a_shape.bones.size() - a_shape.originalBoneCount);
		if (a_plan.addedBones && a_live.matricesAllocated) {
			return fail("bones are to be added, but the engine has already sized this copy's bone matrix buffer");
		}
		// palettes and indices
		for (std::size_t p = 0; p < a_shape.partitions.size(); ++p) {
			const auto& part  = a_shape.partitions[p];
			const auto& live  = a_live.partitions[p];
			const auto  where = "partition " + std::to_string(p) + ": ";
			for (const auto b : part.palette) {
				if (b >= a_shape.bones.size()) {
					return fail(where + "palette entry " + std::to_string(b) + " is not a bone of this shape");
				}
			}
			for (std::size_t i = 0; i < part.palette.size(); ++i) {
				for (std::size_t j = i + 1; j < part.palette.size(); ++j) {
					if (part.palette[i] == part.palette[j]) {
						return fail(where + "the palette lists bone " + std::to_string(part.palette[i]) + " twice");
					}
				}
			}
			const bool same = part.palette == live.palette;
			if (!same) {
				if (a_result.level < 2) {
					return fail(where + "a level 1 result must keep the palette");
				}
				a_plan.palettesChanged = true;
			}
			if (a_shape.hasSkinning) {
				const std::size_t bound = a_result.paletteRelative ? part.palette.size() : a_shape.bones.size();
				for (std::size_t i = 0; i < part.indices.size(); ++i) {
					if (part.indices[i] >= bound) {
						return fail(where + "vertex " + std::to_string(i / 4) + " uses bone index " + std::to_string(part.indices[i]) + ", only " +
									std::to_string(bound) + " are valid");
					}
					if (!a_result.paletteRelative) {
						bool listed = false;
						for (const auto b : part.palette) {
							listed = listed || b == part.indices[i];
						}
						if (!listed && a_shape.weights[i] > 0.0f) {
							return fail(where + "vertex " + std::to_string(i / 4) + " uses a bone the palette does not list");
						}
					}
				}
			}
		}
		// positions and weights
		if (!detail::Finite(a_shape.positions.data(), a_shape.positions.size())) {
			return fail("a position is not a finite number");
		}
		if (a_shape.maxDisplacement > a_limits.maxDisplacement) {
			return fail("the result declares a displacement of " + std::to_string(a_shape.maxDisplacement) + " units, the limit is " +
						std::to_string(a_limits.maxDisplacement));
		}
		if (a_shape.hasSkinning) {
			if (!detail::Finite(a_shape.weights.data(), a_shape.weights.size())) {
				return fail("a weight is not a finite number");
			}
			for (std::uint32_t v = 0; v < a_shape.vertexCount; ++v) {
				float sum = 0.0f;
				for (int k = 0; k < 4; ++k) {
					const float w = a_shape.weights[static_cast<std::size_t>(v) * 4 + k];
					if (w < 0.0f || w > 1.0f) {
						return fail("vertex " + std::to_string(v) + " has a weight outside 0..1");
					}
					sum += w;
				}
				if (std::fabs(sum - 1.0f) > 2e-3f) {
					return fail("the weights of vertex " + std::to_string(v) + " sum to " + std::to_string(sum));
				}
			}
		}
		// build: a full copy of each partition's block with only our fields replaced
		a_plan.raw.resize(a_live.partitions.size());
		for (std::size_t p = 0; p < a_live.partitions.size(); ++p) {
			auto& block = a_plan.raw[p];
			block.assign(a_live.partitions[p].raw, a_live.partitions[p].raw + blockBytes);
			for (std::uint32_t v = 0; v < a_shape.vertexCount; ++v) {
				std::uint8_t* vertex = block.data() + static_cast<std::size_t>(v) * size;
				float         old[3];
				std::memcpy(old, vertex + a_shape.positionOffset, sizeof(old));
				const float* now = a_shape.positions.data() + static_cast<std::size_t>(v) * 3;
				if (p == 0) {
					if (!detail::Finite(old, 3)) {
						return fail("a live position is not a finite number");
					}
					const float dx = now[0] - old[0], dy = now[1] - old[1], dz = now[2] - old[2];
					const float moved = std::sqrt(dx * dx + dy * dy + dz * dz);
					if (moved > a_shape.maxDisplacement + 1e-3f) {
						return fail("vertex " + std::to_string(v) + " moves " + std::to_string(moved) + " units, more than the result declares");
					}
					a_plan.maxMoved = moved > a_plan.maxMoved ? moved : a_plan.maxMoved;
					a_plan.movedVertices += moved > 1e-6f ? 1u : 0u;
				}
				std::memcpy(vertex + a_shape.positionOffset, now, sizeof(float) * 3);  // the fourth float of the position stays
				if (a_shape.hasSkinning) {
					std::uint16_t halves[4];
					for (int k = 0; k < 4; ++k) {
						halves[k] = FloatToHalf(a_shape.weights[static_cast<std::size_t>(v) * 4 + k]);
					}
					std::memcpy(vertex + a_shape.skinningOffset, halves, sizeof(halves));
					std::memcpy(vertex + a_shape.skinningOffset + 8, a_shape.partitions[p].indices.data() + static_cast<std::size_t>(v) * 4, 4);
				}
			}
		}
		a_plan.skinningWritten = a_shape.hasSkinning;
		return true;
	}
}
