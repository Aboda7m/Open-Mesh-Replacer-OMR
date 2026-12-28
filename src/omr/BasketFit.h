#pragma once

// 0.5.1: how the pieces lie in a basket: folding (which limb swings where) and the pile (how big each piece is and where
// it lies). No game types: it can be tested outside the game; omr/Drop does what this says.
//
// Until 0.5.1 every part had a place of its own, 4 to 9 units high, and was scaled down until it fitted in there: the
// height decided, and a bodice ended at a tenth of its size (a skirt at 0.09). Now the pieces lie on each other as clothes
// do: the basket's width and depth decide the size, the pile may stand out over the rim, and it is worked out again
// whenever a piece comes or goes.
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

namespace OMR::BasketFit
{
	struct Vec
	{
		float x = 0.0f, y = 0.0f, z = 0.0f;
	};
	using Mat = std::array<std::array<float, 3>, 3>;  // [row][column], v' = M * v

	[[nodiscard]] inline Vec   Add(const Vec& a, const Vec& b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
	[[nodiscard]] inline Vec   Sub(const Vec& a, const Vec& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	[[nodiscard]] inline float Dot(const Vec& a, const Vec& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	[[nodiscard]] inline Vec   Cross(const Vec& a, const Vec& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
	[[nodiscard]] inline Vec   Unit(const Vec& a, const Vec& a_else)
	{
		const float n = std::sqrt(Dot(a, a));
		return n > 1.0e-4f ? Vec{ a.x / n, a.y / n, a.z / n } : a_else;
	}
	[[nodiscard]] inline Vec Turn(const Mat& m, const Vec& v)
	{
		return { m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z, m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z, m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z };
	}

	// The shortest turn from one direction to another. Straight back (no shortest one): about a_axis.
	[[nodiscard]] inline Mat Between(const Vec& a_from, const Vec& a_to, const Vec& a_axis)
	{
		const Vec   a = Unit(a_from, { 0, 0, -1 }), b = Unit(a_to, { 0, 0, -1 });
		const float c = std::clamp(Dot(a, b), -1.0f, 1.0f);
		const Vec   k = c > -0.999f ? Unit(Cross(a, b), a_axis) : Unit(a_axis, { 1, 0, 0 });
		const float s = std::sqrt((std::max)(0.0f, 1.0f - c * c)), t = 1.0f - c;
		return { { { t * k.x * k.x + c, t * k.x * k.y - s * k.z, t * k.x * k.z + s * k.y }, { t * k.x * k.y + s * k.z, t * k.y * k.y + c, t * k.y * k.z - s * k.x },
			{ t * k.x * k.z - s * k.y, t * k.y * k.z + s * k.x, t * k.z * k.z + c } } };
	}

	// ── folding ─────────────────────────────────────────────────────────────────────────────────────────────────
	// Everything that hangs on a_limb (the bone, and whatever has it among its ancestors) turns by "turn" about "pivot",
	// then moves by "move". Done in order: a later one starts from what the earlier ones made.
	struct Swing
	{
		std::string limb;
		Mat         turn{};
		Vec         pivot, move;
	};
	// Where a skeleton bone is when the piece is taken, in the piece's space (+X right, +Y forward, +Z up); false: no such bone.
	using Where = std::function<bool(const std::string& a_bone, Vec& a_out)>;

	constexpr const char* kUpperArm[2] = { "NPC R UpperArm [RUar]", "NPC L UpperArm [LUar]" };
	constexpr const char* kForearm[2]  = { "NPC R Forearm [RLar]", "NPC L Forearm [LLar]" };
	constexpr const char* kHand[2]     = { "NPC R Hand [RHnd]", "NPC L Hand [LHnd]" };
	constexpr const char* kThigh[2]    = { "NPC R Thigh [RThg]", "NPC L Thigh [LThg]" };
	constexpr const char* kCalf[2]     = { "NPC R Calf [RClf]", "NPC L Calf [LClf]" };
	constexpr const char* kFoot[2]     = { "NPC R Foot [Rft ]", "NPC L Foot [Lft ]" };

	// a_skirt: cloth that hangs off the pelvis, not off the legs. It is not folded: it would stay while the legs swing up.
	[[nodiscard]] inline std::vector<Swing> Folds(const std::string& a_part, bool a_skirt, const Where& a_where)
	{
		std::vector<Swing> out;
		for (int side = 0; side < 2; ++side) {
			const float o = side == 0 ? 1.0f : -1.0f;  // outward
			Vec         root, middle, end;
			const auto  limb = [&](const char* a_root, const char* a_middle, const char* a_end) { return a_where(a_root, root) && a_where(a_middle, middle) && a_where(a_end, end); };
			// the upper bone points to a_first, the lower one to a_second: a sleeve or a trouser leg folded in two
			const auto fold = [&](const char* a_root, const char* a_middle, const Vec& a_first, const Vec& a_second, const Vec& a_axis) {
				const auto first = Between(Sub(middle, root), a_first, a_axis);
				out.push_back({ a_root, first, root, {} });
				const Vec elbow = Add(root, Turn(first, Sub(middle, root)));
				out.push_back({ a_middle, Between(Turn(first, Sub(end, middle)), a_second, a_axis), elbow, {} });
			};
			if (a_part == "top" && limb(kUpperArm[side], kForearm[side], kHand[side])) {
				// a sleeve lies across the chest and comes back: as wide as the shoulders, whatever the arms were doing
				fold(kUpperArm[side], kForearm[side], { -o * 0.80f, 0.45f, -0.40f }, { o * 0.95f, 0.10f, -0.30f }, { 0, 1, 0 });
			} else if (a_part == "hands" && limb(kUpperArm[side], kForearm[side], kHand[side])) {
				// a pair of gloves, side by side (each one as a whole: nothing bends)
				out.push_back({ kUpperArm[side], Between(Sub(end, middle), { 0, 0, -1 }, { 0, 1, 0 }), middle, Sub({ o * 6.0f, 0, 0 }, middle) });
			} else if (a_part == "feet" && limb(kThigh[side], kCalf[side], kFoot[side])) {
				out.push_back({ kThigh[side], Between(Sub(end, middle), { 0, 0, -1 }, { 1, 0, 0 }), end, Sub({ o * 6.0f, 0, 0 }, end) });  // a pair of boots, standing
			} else if (a_part == "bottom" && limb(kThigh[side], kCalf[side], kFoot[side])) {
				if (a_skirt) {  // what is under it (stockings): the lower legs come up
					out.push_back({ kCalf[side], Between(Sub(end, middle), { 0, 0.25f, 0.97f }, { 1, 0, 0 }), middle, {} });
				} else {
					fold(kThigh[side], kCalf[side], { 0, 0.35f, 0.94f }, { 0, 0.10f, -0.99f }, { 1, 0, 0 });
				}
			}
		}
		return out;
	}

	// ── the pile ────────────────────────────────────────────────────────────────────────────────────────────────
	// The inside of FlowerBasket.nif, in the model's own space (before the reference's scale).
	constexpr float kMiddleY = -1.0f, kFloor = 2.0f, kRim = 20.0f;
	constexpr float kInsideW = 36.0f, kInsideD = 22.0f;  // between the walls
	constexpr float kOverW = 46.0f, kOverD = 31.0f;      // over the rim: the edges of a piece hang over
	constexpr float kPileTop = 44.0f;                    // a pile up to here keeps its pieces' full size
	constexpr float kSettle  = 0.55f;                    // how much of its thickness a piece adds to the pile (cloth gives)
	constexpr float kLeast   = 0.65f;                    // a full basket shrinks its pieces to this much of what would fit, not further
	constexpr int   kSteps   = 12;                       // pieces (undress steps) a basket takes
	constexpr float kSizeMin = 0.25f, kSizeMax = 4.0f;

	struct Piece
	{
		std::string part;
		float       w = 1.0f, d = 1.0f, h = 1.0f;  // as it lies, at the size it is worn: across, front to back, up
		float       size = 1.0f;                   // the author's or the player's wish, on top of what is worked out (1: as it is)
	};
	struct Placed
	{
		float scale = 1.0f;     // basket space
		bool  turned = false;   // a quarter turn about up: its depth lies across the basket
		float x = 0.0f, y = 0.0f, z = 0.0f;  // the middle; z: its lowest point
	};

	// a_basketScale: the anchored reference's scale. A piece is never made bigger than it is worn, unless "size" says so.
	[[nodiscard]] inline std::vector<Placed> Arrange(const std::vector<Piece>& a_pieces, float a_basketScale)
	{
		const auto rank = [](const std::string& a_part) { return a_part == "bottom" ? 0 : a_part == "top" ? 1 : a_part == "feet" ? 3 : a_part == "hands" ? 4 : a_part == "head" ? 5 : 2; };
		std::vector<std::size_t> order(a_pieces.size());
		for (std::size_t i = 0; i < order.size(); ++i) {
			order[i] = i;
		}
		std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return rank(a_pieces[a].part) < rank(a_pieces[b].part); });
		// rows from the floor up: a garment has one to itself, small things share one, two by two
		std::vector<std::vector<std::size_t>> rows;
		for (const auto i : order) {
			const bool little = rank(a_pieces[i].part) >= 3;
			if (little && !rows.empty() && rows.back().size() == 1 && rank(a_pieces[rows.back().front()].part) >= 3) {
				rows.back().push_back(i);
			} else {
				rows.push_back({ i });
			}
		}
		const float worn = 1.0f / (std::max)(0.01f, a_basketScale);
		std::vector<Placed> out(a_pieces.size());
		const auto build = [&](float a_shrink, bool a_sizes) {  // returns where the pile ends
			float z = kFloor, top = kFloor;
			for (const auto& row : rows) {
				const float over = std::clamp((z - 8.0f) / (kRim - 8.0f), 0.0f, 1.0f);  // the higher, the less the walls hold it in
				const float cw = (kInsideW + (kOverW - kInsideW) * over) / static_cast<float>(row.size()), cd = kInsideD + (kOverD - kInsideD) * over;
				float       rise = 0.0f;
				for (std::size_t n = 0; n < row.size(); ++n) {
					const auto& piece = a_pieces[row[n]];
					auto&       placed = out[row[n]];
					const float w = (std::max)(1.0f, piece.w), d = (std::max)(1.0f, piece.d), h = (std::max)(1.0f, piece.h);
					const float straight = (std::min)(cw / w, cd / d), across = (std::min)(cw / d, cd / w);
					placed.turned = across > straight * 1.05f;
					placed.scale  = (std::min)((std::max)(straight, across), worn) * a_shrink * (a_sizes ? std::clamp(piece.size, kSizeMin, kSizeMax) : 1.0f);
					placed.x      = row.size() == 1 ? 0.0f : (n == 0 ? -0.5f : 0.5f) * cw;
					placed.y      = kMiddleY;
					placed.z      = z;
					rise          = (std::max)(rise, placed.scale * h);
				}
				top = (std::max)(top, z + rise);
				z += rise * kSettle;
			}
			return top;
		};
		// how full it is, is decided without anyone's "size": a wish for bigger pieces is not taken back by shrinking them
		float shrink = 1.0f;
		if (build(1.0f, false) > kPileTop) {
			float high = 1.0f;
			shrink     = kLeast;
			for (int i = 0; i < 12; ++i) {
				const float middle = (shrink + high) * 0.5f;
				(build(middle, false) > kPileTop ? high : shrink) = middle;
			}
		}
		build(shrink, true);
		return out;
	}
}
