#pragma once

// 0.5.7: the wear filter itself, a pixel shader, and what it is told of a shape. No game types: the plugin runs this text on the graphics card
// (omr/WearLook.cpp).
//
// What a pixel is made of is judged on the card from the shape's own textures (colour, shine, reflection mask), a little blurred, with a start in favour of what
// the names say. Where that is not sure the materials' wear is mixed, so every one of them is weak: that is the failsafe. Edges and hollows are read off the
// normal map: edges are rubbed bare, hollows keep dirt and rust.
#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>

namespace OMR::Wear
{
	struct Values  // the shader's cbuffer
	{
		float wear = 0, pattern = 0, holes = 0, ownAlpha = 0;                 // wear 0 to 1; holes 1: where the map says, 2: painted in the tears' colour instead, anywhere; ownAlpha 1: the texture's alpha is a cut-out already
		float hasNormal = 0, hasMask = 0, reflects = 0, tiles = 1;            // tiles: how often the texture repeats on the shape, about; 0: the simple look (PSSimple)
		float metal = 0, leather = 0, cloth = 0, fur = 0;                     // the names' say
		float rust[3]{ 0.33f, 0.165f, 0.078f }, rusts = 1;                    // the colour of its corrosion, and how much of it there is
		float toward[3]{}, much = 0;                                          // an author's colour the surface moves towards, and how far at the end
		float thread[3]{}, ownThread = 0;                                     // ownThread 1: an author's colour for the edges of tears
	};
	static_assert(sizeof(Values) == 96);

	// a_shape: the shape's name. a_texture: the path of its colour texture. a_item: the item's name and keywords, as far as they are known.
	// The names of the shape and the file say what it is made of, and only a little: an "iron" cuirass has cloth and leather on it. The folder and the item only
	// say how its metal corrodes.
	inline void Tell(std::string_view a_shape, std::string_view a_texture, std::string_view a_item, Values& a_out)
	{
		const auto lower = [](std::string_view a_text) {
			std::string t(a_text);
			std::ranges::transform(t, t.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return t;
		};
		const auto path = lower(a_texture);
		const auto file = path.find_last_of("\\/") == std::string::npos ? path : path.substr(path.find_last_of("\\/") + 1);
		struct Word { std::string_view word; int of; float by; };  // of: 0 metal, 1 leather, 2 cloth, 3 fur
		static constexpr Word kWords[] = { { "plate", 0, 0.25f }, { "metal", 0, 1.0f }, { "buckle", 0, 1.0f }, { "chain", 0, 0.8f }, { "steel", 0, 0.4f }, { "sabaton", 0, 0.8f }, { "greave", 0, 0.6f }, { "vambrace", 0, 0.5f },
			{ "helm", 0, 0.2f }, { "leather", 1, 1.0f }, { "strap", 1, 1.0f }, { "belt", 1, 0.5f }, { "hide", 1, 0.6f }, { "studded", 1, 0.4f }, { "glove", 1, 0.3f }, { "bodice", 1, 0.5f }, { "corset", 1, 0.4f },
			{ "cloth", 2, 0.5f }, { "robe", 2, 0.8f }, { "cloak", 2, 1.0f }, { "cape", 2, 1.0f }, { "skirt", 2, 0.6f }, { "rag", 2, 0.5f }, { "shirt", 2, 0.8f }, { "hood", 2, 0.5f }, { "lace", 2, 1.2f }, { "sash", 2, 0.8f },
			{ "dress", 2, 0.7f }, { "fur", 3, 1.6f }, { "pelt", 3, 1.6f } };
		float* const say[] = { &a_out.metal, &a_out.leather, &a_out.cloth, &a_out.fur };
		for (auto text : { lower(a_shape), file }) {
			for (const std::string_view name : { "stormcloak", "dragon", "ragged", "fragment" }) {  // words that only hold another one
				for (auto at = text.find(name); at != std::string::npos; at = text.find(name)) {
					text.erase(at, name.size());
				}
			}
			for (const auto& w : kWords) {
				if (text.contains(w.word)) {
					*say[w.of] = (std::min)(1.6f, *say[w.of] + w.by);
				}
			}
		}
		const auto all  = lower(a_shape) + ' ' + path + ' ' + lower(a_item);
		const auto any  = [&](std::initializer_list<std::string_view> a_words) { return std::ranges::any_of(a_words, [&](std::string_view a_word) { return all.contains(a_word); }); };
		if (any({ "\\clothes\\", "/clothes/", "armorclothing" })) {
			a_out.metal -= 1.4f, a_out.cloth += 0.2f;  // clothes: only what clearly is one, a buckle
		}
		const auto tint = [&](float r, float g, float b, float a_much) { a_out.rust[0] = r, a_out.rust[1] = g, a_out.rust[2] = b, a_out.rusts = a_much; };
		if (any({ "dwarven", "dwemer", "bronze", "copper" })) {
			tint(0.17f, 0.34f, 0.265f, 0.95f);  // verdigris
		} else if (any({ "ebony", "daedric", "nightingale", "dragonplate", "dragonscale", "falmer" })) {
			tint(0.50f, 0.44f, 0.365f, 0.95f);  // does not rust, and is dark already: a pale crust, like ash
		} else if (any({ "gold", "elven", "glass", "stalhrim", "stahlrim", "silver", "dragonbone", "ivory", "chitin", "bonemold" })) {
			tint(0.075f, 0.055f, 0.035f, 0.90f);  // does not rust, and is bright: it tarnishes dark brown
		}
	}

	// What an armour's author says of a shape (Wear/*.json, read by omr/WearRules). Nothing written: as OMR sees it by itself.
	struct Guide
	{
		int   material = -1;  // 0 metal, 1 leather, 2 cloth, 3 fur
		int   tears    = -1;  // 0 never, 1 yes
		float toward[3]{}, much = 0;
		float thread[3]{};
		bool  ownThread = false;
	};
	inline void Follow(const Guide& a_guide, Values& a_out)
	{
		if (a_guide.material >= 0) {
			float* const say[] = { &a_out.metal, &a_out.leather, &a_out.cloth, &a_out.fur };
			for (int i = 0; i < 4; ++i) {
				*say[i] = i == a_guide.material ? 4.0f : 0.0f;  // more than the textures can say against it
			}
		}
		std::ranges::copy(a_guide.toward, a_out.toward), a_out.much = a_guide.much;
		std::ranges::copy(a_guide.thread, a_out.thread), a_out.ownThread = a_guide.ownThread ? 1.0f : 0.0f;
	}
	// The simple look (iWearStyle = 1): the colour texture moves towards one colour, and that is all. a_own: the player's colour, or null; then the author's; then
	// one by what the names say. Its wear goes in steps of an eighth: each is painted once.
	inline Values Simple(const Values& a_said, float a_look, bool a_reflects, const float* a_own)
	{
		Values out;
		out.rusts = 0, out.rust[0] = out.rust[1] = out.rust[2] = 0;
		out.tiles = 0;
		out.wear  = std::clamp(static_cast<float>(static_cast<int>(a_look * 8.0f + 0.5f)), 1.0f, 8.0f) / 8.0f;
		out.much  = 0.7f;
		const float soft = (std::max)({ a_said.leather, a_said.cloth, a_said.fur });
		const auto  to   = [&](float r, float g, float b) { out.toward[0] = r, out.toward[1] = g, out.toward[2] = b; };
		if (a_own) {
			to(a_own[0], a_own[1], a_own[2]);
		} else if (a_said.much > 0) {
			std::ranges::copy(a_said.toward, out.toward), out.much = a_said.much;
		} else if (a_said.metal > soft || (a_reflects && soft < 0.5f && a_said.metal > -0.5f)) {
			std::ranges::copy(a_said.rust, out.toward);
		} else if (a_said.leather > a_said.cloth) {
			to(0.33f, 0.25f, 0.17f);
		} else {
			to(0.36f, 0.32f, 0.25f);  // cloth, and what is not known: dust
		}
		return out;
	}
	// "#RRGGBB" or "RRGGBB"
	inline bool Colour(std::string_view a_text, float (&a_out)[3])
	{
		a_text.remove_prefix(a_text.starts_with('#') ? 1 : 0);
		if (a_text.size() != 6 || !std::ranges::all_of(a_text, [](unsigned char c) { return std::isxdigit(c) != 0; })) {
			return false;
		}
		for (std::size_t i = 0; i < 3; ++i) {
			a_out[i] = static_cast<float>(std::stoi(std::string(a_text.substr(i * 2, 2)), nullptr, 16)) / 255.0f;
		}
		return true;
	}

	// Things that do not tear: metal more than anything else, and what is cut or cast. Rust and scratches only.
	inline bool Hard(std::string_view a_shape, const Values& a_said)
	{
		std::string name(a_shape);
		std::ranges::transform(name, name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return (a_said.metal >= 1.0f && a_said.metal > a_said.leather && a_said.metal > a_said.cloth) ||
		       std::ranges::any_of(std::initializer_list<std::string_view>{ "gem", "jewel", "buckle", "clasp", "brooch", "pendant", "amulet", "rivet", "crystal" }, [&](std::string_view a_word) { return name.contains(a_word); });
	}

	// At most this many texture reads and noises a pixel are the filter's whole cost; it runs once for each texture, not each frame.
	inline constexpr std::string_view kFilter = R"(
cbuffer Wear : register(b0)
{
	float wear, pattern, holes, ownAlpha;
	float hasNormal, hasMask, reflects, tiles;
	float4 say;       // metal, leather, cloth, fur
	float3 rustColour;
	float rusts;
	float4 toward;    // an author's colour, and how far
	float4 thread_;   // of torn edges; w 1: given
};
Texture2D colourMap : register(t0);
Texture2D normalMap : register(t1);
Texture2D maskMap : register(t2);
Texture2D openMap : register(t3);  // 0: closed, rising to 1: a tear may be an opening (Open.h)
SamplerState wrapped : register(s0);

struct Corner
{
	float4 position : SV_Position;
	float2 uv : TEXCOORD0;
};
Corner VSMain(uint id : SV_VertexID)
{
	Corner c;
	c.uv = float2((id << 1) & 2, id & 2);
	c.position = float4(c.uv * float2(2, -2) + float2(-1, 1), 0, 1);
	return c;
}

// ---- noise that repeats where the texture does
float3 Rand3(float2 cell, float layer)
{
	float3 q = frac(float3(cell.xyx) * float3(0.1031, 0.1030, 0.0973) + layer * 0.137 + pattern * 0.0719);
	q += dot(q, q.yzx + 33.33);
	return frac((q.xxy + q.yzz) * q.zyx);
}
float Rand(float2 cell, float layer) { return Rand3(cell, layer).x; }
float Noise(float2 uv, float cells, float layer)
{
	float2 p = uv * cells;
	float2 i = floor(p);
	float2 f = p - i;
	f = f * f * (3 - 2 * f);
	float2 a = fmod(i + cells, cells);
	float2 b = fmod(i + 1 + cells, cells);
	return lerp(lerp(Rand(a, layer), Rand(float2(b.x, a.y), layer), f.x), lerp(Rand(float2(a.x, b.y), layer), Rand(b, layer), f.x), f.y);
}
float Rough(float2 uv, float cells, float layer)
{
	return 0.5 * Noise(uv, cells, layer) + 0.25 * Noise(uv, cells * 2, layer + 1) + 0.15 * Noise(uv, cells * 4, layer + 2) + 0.10 * Noise(uv, cells * 8, layer + 3);
}
// fine lines at all angles, one in about every second cell: how much of one is here
float Scratches(float2 uv, float cells, float layer, float width, float share)
{
	float2 p = uv * cells;
	float2 i = floor(p);
	float  most = 0;
	[unroll] for (int k = 0; k < 4; ++k) {
		float2 c = i + float2(k & 1, k >> 1) - step(frac(p), 0.5);
		float3 r = Rand3(fmod(c + cells, cells), layer);
		float  angle = (r.x + 0.35 * floor(r.z * 3)) * 3.14159;
		float2 way = float2(cos(angle), sin(angle));
		float2 d = p - c - 0.5;
		float  along = dot(d, way);
		float  off = abs(dot(d, float2(-way.y, way.x)) + 0.06 * sin(along * 5 + r.y * 6));
		float  half_ = 0.25 + 0.25 * r.y;
		most = max(most, step(r.z, share) * smoothstep(width, 0, off) * smoothstep(half_, half_ * 0.4, abs(along)));
	}
	return most;
}
// blows: x, y how the surface leans, z how deep (0 to 1)
float3 Dents(float2 uv, float cells, float layer, float share)
{
	float2 p = uv * cells;
	float2 i = floor(p);
	float3 sum = 0;
	[unroll] for (int k = 0; k < 9; ++k) {
		float2 c = i + float2(k % 3, k / 3) - 1;
		float3 r = Rand3(fmod(c + cells, cells), layer);
		float2 d = p - c - 0.2 - 0.6 * r.xy;
		float  angle = r.x * 6.28;
		d = float2(d.x * cos(angle) + d.y * sin(angle), (d.y * cos(angle) - d.x * sin(angle)) * (1.0 + 0.8 * r.y));
		float  size = 0.20 + 0.22 * frac(r.z * 7.3);
		float  q = dot(d, d) / (size * size);
		if (r.z < share && q < 1) {
			float2 w = float2(d.x * cos(angle) - d.y * sin(angle), d.x * sin(angle) + d.y * cos(angle)) / size;
			sum += float3(w * 2.0 * smoothstep(0.02, 0.45, q) * (1 - smoothstep(0.70, 1.0, q)), 1 - smoothstep(0.35, 0.95, q));  // a flat floor, steep walls
		}
	}
	return sum;
}
// torn slits, wide in the middle and ragged: 0 to 1
float Rips(float2 uv, float cells, float layer, float width, float share)
{
	float2 p = uv * cells;
	float2 i = floor(p);
	float  most = 0;
	float  ragged = (Noise(uv, cells * 14, layer + 1) - 0.5) * 0.10 + (Noise(uv, cells * 34, layer + 2) - 0.5) * 0.05;
	[unroll] for (int k = 0; k < 9; ++k) {
		float2 c = i + float2(k % 3, k / 3) - 1;
		float3 r = Rand3(fmod(c + cells, cells), layer);
		r.z /= 0.12 + 1.7 * smoothstep(0.32, 0.62, Noise((c + 0.5) / cells, max(2, round(cells * 0.4)), layer + 5));  // in groups, with whole cloth between them
		float  angle = 0.7 + 1.7 * r.x;  // rather down than across
		float2 way = float2(cos(angle), sin(angle));
		float2 d = p - c - 0.2 - 0.6 * r.yx;
		float  along = dot(d, way) / (0.22 + 0.62 * frac(r.x * 5.1));
		float  off = abs(dot(d, float2(-way.y, way.x)) + ragged * 0.6);
		float  open = width * (1 - along * along) * (0.6 + 0.9 * r.y) + ragged * 0.25;
		most = max(most, step(r.z, share) * step(abs(along), 1) * smoothstep(-0.045, 0.012, open - off));
	}
	return most;
}
// the borders between cells: dry leather
float Cracks(float2 uv, float cells, float layer)
{
	float2 p = uv * cells;
	float2 i = floor(p);
	float  first = 9, second = 9;
	[unroll] for (int k = 0; k < 9; ++k) {
		float2 c = i + float2(k % 3, k / 3) - 1;
		float2 d = c + 0.15 + 0.7 * Rand3(fmod(c + cells, cells), layer).xy - p;
		float  l = dot(d, d);
		second = min(second, max(first, l));
		first = min(first, l);
	}
	return smoothstep(0.10, 0.0, sqrt(second) - sqrt(first));
}

// ---- what is there
float2 Bump(float2 uv, float lod) { return normalMap.SampleLevel(wrapped, uv, lod).xy; }
// above 0: an edge that stands out; below: a hollow
float Edge(float2 uv, float2 size, float lod)
{
	float2 e = exp2(lod) / size;
	return Bump(uv + float2(e.x, 0), lod).x - Bump(uv - float2(e.x, 0), lod).x + Bump(uv + float2(0, e.y), lod).y - Bump(uv - float2(0, e.y), lod).y;
}
float4 Material(float2 uv, float lod)
{
	float3 c = colourMap.SampleLevel(wrapped, uv, lod).rgb;
	float  shine = hasNormal > 0.5 ? normalMap.SampleLevel(wrapped, uv, lod).a : 0.3;
	float  high = max(c.r, max(c.g, c.b)), low = min(c.r, min(c.g, c.b));
	float  strong = high > 0.02 ? (high - low) / high : 0;
	bool   warm = c.r >= c.g && c.g >= c.b;
	float4 s = say;
	if (reflects > 0.5) {
		float3 m = maskMap.SampleLevel(wrapped, uv, lod).rgb;
		s.x += 1.8 * smoothstep(0.04, 0.35, hasMask > 0.5 ? max(m.r, max(m.g, m.b)) : 0.3);
	} else {
		s.x -= 0.2 + 0.7 * smoothstep(0.50, 0.75, low);  // bright and grey and no reflection: linen rather than steel
	}
	s.x += 0.9 * smoothstep(0.20, 0.60, shine) - 0.2 + 0.8 * (1 - smoothstep(0.10, 0.28, strong)) * smoothstep(0.10, 0.25, high);
	s.y += warm ? 1.2 * smoothstep(0.20, 0.45, strong) * (1 - smoothstep(0.60, 0.85, high)) : -0.3;
	s.z += 0.5 * (1 - smoothstep(0.05, 0.3, shine)) + (warm ? 0 : 0.6 * smoothstep(0.15, 0.4, strong));
	return s;
}

)"
R"(
// the simple look: two texture reads and one colour
float4 PSSimple(Corner c) : SV_Target0
{
	float2 size;
	float  levels;
	colourMap.GetDimensions(0, size.x, size.y, levels);
	float4 own = colourMap.SampleLevel(wrapped, c.uv, 0);
	float  grey = dot(own.rgb, float3(0.30, 0.59, 0.11));
	float  round_ = dot(colourMap.SampleLevel(wrapped, c.uv, max(0, log2(max(size.x, size.y)) - 7)).rgb, float3(0.30, 0.59, 0.11));
	float3 there = toward.rgb * min(1.25, 0.35 + 0.65 * clamp(grey / max(round_, 0.03), 0.3, 1.7));  // its light and dark stay
	return float4(lerp(own.rgb, there, saturate(toward.w * wear)), own.a);
}

struct Painted
{
	float4 colour : SV_Target0;
	float4 normal : SV_Target1;
};
Painted PSMain(Corner c)
{
	Painted o;
	float2 uv = c.uv;
	float2 size;
	float  levels;
	colourMap.GetDimensions(0, size.x, size.y, levels);
	float  wide = max(0, log2(max(size.x, size.y)) - 7.5);  // the smaller copy whose pixel is about a finger wide
	float4 own = colourMap.SampleLevel(wrapped, uv, 0);
	float4 bump = hasNormal > 0.5 ? normalMap.SampleLevel(wrapped, uv, 0) : float4(0.5, 0.5, 1, 1);
	float  grey = dot(own.rgb, float3(0.30, 0.59, 0.11));
	float  round_ = dot(colourMap.SampleLevel(wrapped, uv, wide + 0.5).rgb, float3(0.30, 0.59, 0.11));

	// what it is made of
	float4 s = Material(uv, wide);
	float  soft = max(s.y, max(s.z, s.w));
	float  metal = smoothstep(-0.30, 0.30, s.x - soft);
	float  fur = (1 - metal) * smoothstep(-0.2, 0.2, s.w - max(s.y, s.z));
	float  leather = (1 - metal - fur) * smoothstep(-0.2, 0.2, s.y - s.z);
	float  cloth = saturate(1 - metal - fur - leather);  // MATERIALS

	// edges and hollows: from the normal map, fine and wide, and from the light painted into the colour
	float2 bumps = 1;
	if (hasNormal > 0.5) {
		normalMap.GetDimensions(0, bumps.x, bumps.y, levels);
	}
	float bend = hasNormal > 0.5 ? 1.4 * Edge(uv, bumps, 1) + 2.0 * Edge(uv, bumps, 3) : 0;
	bend += 1.2 * (grey - round_);
	float ridge = smoothstep(0.10, 0.55, bend);
	float hollow = smoothstep(0.05, 0.50, -bend);

	float cells = max(2, round(7 * tiles));
	// bent a little, or the noise's own squares would show
	float2 bent = uv + (float2(Noise(uv, cells * 9, 70), Noise(uv, cells * 9, 71)) - 0.5) * (0.10 / cells) + (float2(Noise(uv, cells * 3, 72), Noise(uv, cells * 3, 73)) - 0.5) * (0.20 / cells);
	float grain = Noise(uv, cells * 53, 34);
	float cloud = Rough(bent, cells, 1);
	float fine = 0.45 * Noise(bent, cells * 17, 30) + 0.30 * Noise(bent.yx, cells * 37, 31) + 0.25 * grain;

	// How much of the surface each stage takes is set by where these limits lie in the noise: about 5, 20, 45 and 70 of a hundred.
	float grown = smoothstep(0.20, 1.0, wear);

	// what the surface looks like without how dark it is: rust on black steel is as bright as on white
	float relief = clamp(grey / max(round_, 0.03), 0.35, 1.7);

	// ---- metal: dull, scratched, dented, bare edges, and rust that spreads out of the hollows
	float3 dent = Dents(uv, max(2, round(cells * 2.0)), 60, 0.06 + 0.42 * wear) * smoothstep(0.25, 0.75, wear);
	float rustAt = 0.62 * Rough(bent, cells, 10) + 0.28 * hollow + 0.18 * fine - 0.08 * ridge + 0.05 * dent.z;
	float begin = lerp(0.575, 0.325, grown);
	float rust = smoothstep(begin, begin + 0.055, rustAt) * smoothstep(0.15, 0.40, wear) * rusts;
	float stain = smoothstep(begin - 0.10, begin + 0.02, rustAt) * smoothstep(0.15, 0.45, wear) * rusts;  // round the rust
	float lines_ = max(Scratches(uv, cells * 3, 20, 0.030, 0.30 + 0.60 * wear), 0.8 * Scratches(uv, cells * 7, 21, 0.045, 0.25 + 0.6 * wear)) * smoothstep(0.08, 0.40, wear) * (1 - 0.8 * rust);
	float bare = ridge * smoothstep(0.30, 0.60, Noise(uv, cells * 5, 22) + 0.35 * wear) * smoothstep(0.05, 0.4, wear) * (1 - 0.75 * rust);
	float3 m = lerp(own.rgb, dot(own.rgb, float3(0.30, 0.59, 0.11)) * float3(1.03, 1.0, 0.93), 0.45 * wear) * (1 - 0.38 * wear);
	m *= 1 - 0.60 * hollow * saturate(1.3 * wear);
	m = lerp(m, rustColour * (0.30 + 0.45 * relief), 0.70 * stain);
	float deep = smoothstep(begin + 0.06, begin + 0.16, rustAt);  // old rust in the middle: darker, and flaking
	float3 crust = rustColour * lerp(1.20, 0.45, deep) * lerp(0.55, 1.50, fine) * (0.45 + 0.50 * relief);
	crust = lerp(crust, rustColour * float3(1.35, 1.50, 1.70), 0.45 * smoothstep(0.60, 0.85, grain) * (1 - deep));
	m = lerp(m, crust, 0.95 * rust);
	m = lerp(m, own.rgb * 1.35 + 0.08, saturate(0.70 * bare + 0.65 * lines_));
	// the light a blow catches, painted in, so that it shows from afar: its upper wall dark, its lower one bright
	float caught = dent.y - 0.45 * dent.x;
	m = m * (1 - 0.58 * saturate(-caught * 1.2 - 0.06)) + (own.rgb * 0.60 + 0.20) * saturate(caught * 1.2 - 0.06) * (1 - 0.40 * rust);
	float mShine = lerp(1, 0.30, wear) * (1 - 0.92 * rust) * (1 - 0.45 * stain) + 0.35 * bare + 0.25 * lines_;

	// ---- what cloth and leather share: stains with a rim, places worn thin, rips
	float soil = 0.66 * Rough(bent, max(2, round(cells * 0.8)), 1) + 0.28 * hollow + 0.10 * fine;
	float soilAt = lerp(0.56, 0.335, grown);
	float dirt = (0.70 * smoothstep(soilAt - 0.02, soilAt + 0.10, soil) + 0.30 * smoothstep(soilAt + 0.03, soilAt + 0.05, soil)) * lerp(0.75, 1.1, fine) * smoothstep(0.12, 0.45, wear);
	float tide = 0.6 * smoothstep(0.022, 0.0, abs(soil - soilAt - 0.035)) * smoothstep(0.2, 0.6, wear);
	float thinAt = Rough(bent, cells, 46) + 0.10 * ridge + 0.09 * (fine - 0.5);
	float worn = smoothstep(lerp(0.69, 0.47, grown), lerp(0.72, 0.50, grown), thinAt) * smoothstep(0.12, 0.40, wear);
	float peel = smoothstep(0.022, 0.0, abs(thinAt - lerp(0.69, 0.47, grown))) * smoothstep(0.3, 0.7, wear);  // the edge of what has come off
	float rip = Rips(uv, max(2, round(cells * 1.1)), 48, lerp(0.02, 0.085, wear), 0.62 * smoothstep(0.45, 1.0, wear));
	rip *= 1 - leather * (1 - smoothstep(0.42, 0.46, Noise(uv, max(2, round(cells * 0.5)), 57) + 0.06 * wear));  // leather cracks and scuffs first: few rips
	// filth is dark on what is light, and dried mud on what is dark: seen either way
	float black = 1 - smoothstep(0.07, 0.22, round_);
	float3 mud = float3(0.36, 0.30, 0.225) * (0.35 + 0.55 * relief) * lerp(0.75, 1.25, fine);

	// ---- leather: dries out, its surface peels off pale, cracks, scuffs, dirt
	float crack = Cracks(bent, cells * 6, 40) * smoothstep(0.35, 0.80, wear) * smoothstep(0.40, 0.55, Rough(uv, cells, 42) + 0.18 * wear);
	float scuff = saturate(ridge * smoothstep(0.25, 0.55, Noise(uv, cells * 6, 43) + 0.4 * wear) + 0.8 * Scratches(uv, cells * 4, 44, 0.06, 0.25 + 0.65 * wear)) * smoothstep(0.08, 0.45, wear);
	float3 l = lerp(own.rgb, grey * float3(1.15, 1.02, 0.86), 0.45 * wear);
	l = lerp(l, lerp(l * float3(0.38, 0.32, 0.26), mud, 0.8 * black), 0.85 * dirt);
	float3 raw = float3(0.47, 0.35, 0.225) * (0.30 + 0.55 * relief) * (0.80 + 0.5 * grey) * lerp(0.80, 1.20, fine);  // what lies under the dyed surface
	l = lerp(l, raw, 0.80 * worn);
	l = lerp(l, raw * 1.35 + 0.03, 0.70 * scuff);
	l *= (1 - 0.55 * peel) * (1 - 0.80 * crack);
	float lShine = lerp(1, 0.15, wear) * (1 - 0.7 * dirt) * (1 - 0.6 * worn);

	// ---- cloth: fades, stains in rings, goes threadbare, rips
	float  bleach = 0.75 * wear * (0.6 + 0.8 * cloud);
	float3 k = lerp(own.rgb, grey * float3(1.20, 1.12, 0.95) + 0.05, saturate(bleach));
	float2 weave = frac(uv * cells * 38);
	float  threads = 0.86 + 0.28 * abs(weave.x - 0.5) + 0.28 * abs(weave.y - 0.5);
	k = lerp(k, (k * 0.70 + float3(0.24, 0.215, 0.175) * (0.5 + 0.5 * relief)) * threads, 0.65 * worn);
	k = lerp(k, lerp(k * float3(0.50, 0.38, 0.24) + float3(0.02, 0.012, 0.0), mud, 0.8 * black), 0.85 * dirt);
	k = lerp(k, k * float3(0.42, 0.32, 0.22), 0.75 * tide);
	float kShine = lerp(1, 0.2, wear);

	// ---- fur: dirty and matted
	float3 f = lerp(own.rgb, grey.xxx * float3(1.0, 0.92, 0.78), 0.45 * wear);
	f = lerp(f, lerp(f * float3(0.42, 0.33, 0.24), mud, 0.7 * black), 0.85 * dirt);

	// a rip is an opening with pale threads along it; where nothing belongs behind it, only the upper layer is torn and a coarse one shows
	float may = holes > 1.5 ? 1 : holes > 0.5 ? openMap.SampleLevel(wrapped, uv, 0).r : 0;
	float slit = smoothstep(0.45, 0.75, rip);
	float edge = smoothstep(0.05, 0.40, rip) * (1 - slit);
	// on what is black the threads are pale, or nobody would see it
	float3 kEdge = lerp(k * 1.15 + 0.10, float3(0.47, 0.42, 0.335) * lerp(0.7, 1.2, fine), black);
	float3 kSlit = lerp((0.55 * grey + 0.10) * float3(0.80, 0.70, 0.55), float3(0.36, 0.31, 0.24), black);
	float3 lEdge = raw * (1.2 + 0.6 * black), lSlit = raw * (0.55 + 0.35 * black);
	if (thread_.w > 0.5) {
		kEdge = lEdge = thread_.rgb * lerp(0.75, 1.20, fine);
		kSlit = lSlit = thread_.rgb;
	}
	// the author's colour takes the surface in patches, and keeps its light and dark
	float  far_ = toward.w * smoothstep(0.10, 1.0, wear) * lerp(smoothstep(0.62, 0.38, cloud + 0.10 * (fine - 0.5) - 0.12 * wear), 1, wear * wear);
	float3 there = toward.rgb * min(1.15, 0.40 + 0.60 * relief);
	m = lerp(m, there, far_ * (1 - 0.6 * rust)), l = lerp(l, there, far_), k = lerp(k, there, far_), f = lerp(f, there, far_);
	kSlit *= threads * lerp(lerp(0.6, 0.85, thread_.w), 1.1, fine), lSlit *= lerp(lerp(0.7, 0.85, thread_.w), 1.2, fine);
	k = lerp(lerp(k, kEdge, 0.75 * edge), kSlit, lerp(0.85, 0.97, thread_.w) * slit);
	l = lerp(lerp(l, lEdge, 0.70 * edge), lSlit, lerp(0.85, 0.97, thread_.w) * slit);

	float3 colour = m * metal + l * leather + k * cloth + f * fur;
	float  shine = mShine * metal + lShine * leather + kShine * cloth + kShine * fur;

	// ---- holes: in leather and cloth alone, a worn thin border first
	float cut = 1;
	if (may > 0.08 && wear > 0.45) {
		float softness = saturate(leather + cloth);
		float thin = 0.75 * Rough(bent, cells, 50) + 0.25 * Noise(bent, cells * 16, 54) - 0.10 * ridge;
		float gone = thin - lerp(0.72, 0.555, pow(saturate((wear - 0.45) / 0.55), 1.6)) - 0.30 * saturate(1.6 * (metal + fur)) - 0.02 * leather - 0.25 * (1 - may) - (holes > 1.5 ? 0.085 : 0);
		float thread = 0.035 * (Noise(uv, cells * 60, 55) - 0.5) * cloth;
		cut = min(smoothstep(0.004, -0.004, gone + thread), 1 - smoothstep(0.35, 0.65, smoothstep(0.45, 0.75, rip - 0.6 * (1 - may)) * softness));
		float rim = smoothstep(-0.07, 0.0, gone);
		colour = lerp(colour, thread_.w > 0.5 || black > 0.5 ? lerp(colour, kEdge, 0.8) : colour * float3(0.45, 0.38, 0.30), 0.85 * rim);
		if (holes > 1.5) {  // no opening: what would be one is painted
			colour = lerp(lerp(kSlit, lSlit, leather / max(softness, 0.01)), colour, max(cut, 1 - softness));
			cut = 1;
		}
	}
	o.colour = float4(saturate(colour), ownAlpha > 0.5 ? min(own.a, cut) : holes > 0.5 && holes < 1.5 ? cut : own.a);  // MATERIALS

	// ---- light: dents and pits in metal, cracks in leather
	float2 lean = bump.xy;
	if (hasNormal > 0.5) {
		float2 e = float2(1.5 / max(size.x, size.y), 0);
		float2 pits = float2(Noise(bent + e.xy, cells * 22, 30) - Noise(bent - e.xy, cells * 22, 30), Noise(bent + e.yx, cells * 22, 30) - Noise(bent - e.yx, cells * 22, 30));
		lean += dent.xy * 0.55 * metal + pits * 0.9 * rust * metal;
		lean += (lean - 0.5) * 0.35 * worn * leather;
	}
	o.normal = float4(saturate(lean), bump.z, saturate(bump.w * shine));
	return o;
}
)";
}
