#include "omr/Drop.h"
#include "omr/BasketFit.h"
#include "omr/Compat.h"
#include "omr/Overlap.h"
#include "omr/Underlayer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <cmath>
#include <unordered_map>

namespace OMR::Drop
{
	namespace
	{
		struct Bone
		{
			RE::NiPointer<RE::NiNode> node;
			RE::NiTransform           rest;    // pile space, as worn at the take
			RE::NiTransform           folded;  // pile space, folded for the floor
			std::vector<std::string>  chain;   // its name and its ancestors' names in the skeleton at the take
		};

		// a frozen copy's skin: which of its bone slots OMR pointed at which frozen node
		struct Skin
		{
			RE::NiPointer<RE::BSGeometry>  copy;
			RE::NiPointer<RE::NiSkinInstance> skin;
			std::vector<RE::NiNode*>       nodes;  // per bone slot (null = slot left alone)
		};

		struct Item
		{
			int                       id = 0;
			std::vector<std::string>  keys;
			std::string               part;
			RE::NiPointer<RE::NiNode> root;     // in the hand, then in the cell's 3D
			std::vector<Bone>         bones;    // frozen copies only
			std::vector<Skin>         skins;    // re-checked every tick (something else may re-point them)
			bool                      repointLogged = false;
			RE::NiPointer<RE::NiAVObject> hand;      // while held: the pile follows this node, from outside the skeleton
			RE::NiTransform           handOffset;    // pile world = hand world * handOffset
			std::vector<RE::NiPoint3> extent;   // pile-space points that bound it (bones, model origins)
			RE::NiNode*               cell3D = nullptr;  // where it lies (to notice a cell change)
			bool                      falling = false;
			float                     t       = 0.0f;
			RE::NiTransform           from, to;  // root local in cell3D, start / end of the fall
			bool                      folding = false;  // the bones go from "rest" to "folded" (once; a pile can move again later)
			float                     foldT   = 0.0f;
			// 0.4.1 basket: it lies in this basket; its root follows the basket's 3D (world = basket 3D world * inBasket)
			RE::ObjectRefHandle       basket;
			RE::NiTransform           inBasket;
			// 0.5.1: folded for a basket; what it measures as it lies there (lay * pile space, at the size it is worn)
			bool                      toBasket = false;
			std::string               file;     // its armour definition ("" none)
			RE::FormID                who = 0;  // whose it is
			RE::NiPoint3              lo, hi;
			// 0.5.6: carried by both hands (CarryTo)
			bool                      carried = false;
			bool                      flip    = false;  // it lies the other way round (half a turn), so that it need not turn round on the way
			RE::NiTransform           taken, goal;      // world: its root at the take, and in the basket
			RE::NiPoint3              worn, packed;     // pile space: its middle as it was worn, and folded
			// taken out of the basket again (Grab, FetchTo)
			int                       grab  = 0;
			bool                      moved = false;    // FetchTo was called since the last Update
			RE::NiPoint3              offset;           // from between the hands to its middle, at the grab
		};

		std::vector<Item> s_items;
		int               s_nextId    = 1;
		int               s_dropIndex = 0;  // spreads the pieces of one undress side by side
		SizeSource        s_size;                // SetSizeSource
		bool              s_rearrange = false;   // a piece came out of a basket, or a wished size changed
		constexpr float   kFall       = 0.45f;

		// ── maths: NiMatrix3 entry[row][col], v' = M * v (Gamebryo) ───────────────────────────────────────────────
		RE::NiPoint3 Mul(const RE::NiMatrix3& m, const RE::NiPoint3& v)
		{
			return { m.entry[0][0] * v.x + m.entry[0][1] * v.y + m.entry[0][2] * v.z,
				m.entry[1][0] * v.x + m.entry[1][1] * v.y + m.entry[1][2] * v.z,
				m.entry[2][0] * v.x + m.entry[2][1] * v.y + m.entry[2][2] * v.z };
		}

		RE::NiMatrix3 AxisAngle(RE::NiPoint3 a, float r)
		{
			const float len = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
			a.x /= len, a.y /= len, a.z /= len;
			const float   c = std::cos(r), s = std::sin(r), t = 1.0f - c;
			RE::NiMatrix3 m;
			m.entry[0][0] = t * a.x * a.x + c, m.entry[0][1] = t * a.x * a.y - s * a.z, m.entry[0][2] = t * a.x * a.z + s * a.y;
			m.entry[1][0] = t * a.x * a.y + s * a.z, m.entry[1][1] = t * a.y * a.y + c, m.entry[1][2] = t * a.y * a.z - s * a.x;
			m.entry[2][0] = t * a.x * a.z - s * a.y, m.entry[2][1] = t * a.y * a.z + s * a.x, m.entry[2][2] = t * a.z * a.z + c;
			return m;
		}

		// rotation r about the point p, as a transform
		RE::NiTransform About(const RE::NiMatrix3& r, const RE::NiPoint3& p)
		{
			RE::NiTransform t;
			t.rotate          = r;
			const auto rp     = Mul(r, p);
			t.translate       = { p.x - rp.x, p.y - rp.y, p.z - rp.z };
			t.scale           = 1.0f;
			return t;
		}

		struct Quat
		{
			float x, y, z, w;
		};

		Quat ToQuat(const RE::NiMatrix3& m)
		{
			const auto& e  = m.entry;
			const float tr = e[0][0] + e[1][1] + e[2][2];
			Quat        q{};
			if (tr > 0) {
				const float s = std::sqrt(tr + 1.0f) * 2;
				q             = { (e[2][1] - e[1][2]) / s, (e[0][2] - e[2][0]) / s, (e[1][0] - e[0][1]) / s, 0.25f * s };
			} else if (e[0][0] > e[1][1] && e[0][0] > e[2][2]) {
				const float s = std::sqrt(1.0f + e[0][0] - e[1][1] - e[2][2]) * 2;
				q             = { 0.25f * s, (e[0][1] + e[1][0]) / s, (e[0][2] + e[2][0]) / s, (e[2][1] - e[1][2]) / s };
			} else if (e[1][1] > e[2][2]) {
				const float s = std::sqrt(1.0f + e[1][1] - e[0][0] - e[2][2]) * 2;
				q             = { (e[0][1] + e[1][0]) / s, 0.25f * s, (e[1][2] + e[2][1]) / s, (e[0][2] - e[2][0]) / s };
			} else {
				const float s = std::sqrt(1.0f + e[2][2] - e[0][0] - e[1][1]) * 2;
				q             = { (e[0][2] + e[2][0]) / s, (e[1][2] + e[2][1]) / s, 0.25f * s, (e[1][0] - e[0][1]) / s };
			}
			return q;
		}

		RE::NiMatrix3 ToMatrix(Quat q)
		{
			const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
			q.x /= n, q.y /= n, q.z /= n, q.w /= n;
			RE::NiMatrix3 m;
			m.entry[0][0] = 1 - 2 * (q.y * q.y + q.z * q.z), m.entry[0][1] = 2 * (q.x * q.y - q.z * q.w), m.entry[0][2] = 2 * (q.x * q.z + q.y * q.w);
			m.entry[1][0] = 2 * (q.x * q.y + q.z * q.w), m.entry[1][1] = 1 - 2 * (q.x * q.x + q.z * q.z), m.entry[1][2] = 2 * (q.y * q.z - q.x * q.w);
			m.entry[2][0] = 2 * (q.x * q.z - q.y * q.w), m.entry[2][1] = 2 * (q.y * q.z + q.x * q.w), m.entry[2][2] = 1 - 2 * (q.x * q.x + q.y * q.y);
			return m;
		}

		RE::NiTransform Lerp(const RE::NiTransform& a, const RE::NiTransform& b, float u)
		{
			Quat qa = ToQuat(a.rotate), qb = ToQuat(b.rotate);
			float dot = qa.x * qb.x + qa.y * qb.y + qa.z * qb.z + qa.w * qb.w;
			if (dot < 0) {
				qb  = { -qb.x, -qb.y, -qb.z, -qb.w };
				dot = -dot;
			}
			Quat q;  // nlerp: short steps, smooth enough for a 0.45 s fall
			q = { qa.x + (qb.x - qa.x) * u, qa.y + (qb.y - qa.y) * u, qa.z + (qb.z - qa.z) * u, qa.w + (qb.w - qa.w) * u };
			RE::NiTransform t;
			t.rotate    = ToMatrix(q);
			t.translate = { a.translate.x + (b.translate.x - a.translate.x) * u, a.translate.y + (b.translate.y - a.translate.y) * u,
				a.translate.z + (b.translate.z - a.translate.z) * u };
			t.scale     = a.scale + (b.scale - a.scale) * u;
			return t;
		}

		RE::NiMatrix3 Transpose(const RE::NiMatrix3& m)
		{
			RE::NiMatrix3 t;
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					t.entry[r][c] = m.entry[c][r];
				}
			}
			return t;
		}

		float Smooth(float x)
		{
			x = std::clamp(x, 0.0f, 1.0f);
			return x * x * (3 - 2 * x);
		}

		void UpdateNode(RE::NiAVObject* a_node)
		{
			RE::NiUpdateData data{};
			a_node->Update(data);
		}

		void StripCollision(RE::NiAVObject* a_object)
		{
			if (!a_object) {
				return;
			}
			a_object->collisionObject.reset();  // a ground model's havok body has no world to live in here
			if (auto* node = a_object->AsNode()) {
				auto& children = node->GetChildren();
				for (decltype(children.capacity()) i = 0; i < children.capacity(); ++i) {
					StripCollision(children[i].get());  // empty slots are null
				}
			}
		}

		void Remove(Item& a_item)
		{
			if (a_item.root && a_item.root->parent) {
				a_item.root->parent->DetachChild(a_item.root.get());
			}
			a_item.root.reset();
		}

		const RE::NiPoint3* BonePos(const Item& a_item, std::string_view a_name)
		{
			for (const auto& b : a_item.bones) {
				if (!b.chain.empty() && b.chain.front() == a_name) {
					return &b.rest.translate;
				}
			}
			return nullptr;
		}

		// a bone moves with a limb when the limb's bone is itself or one of its skeleton ancestors, so physics bones parented
		// under the arm or thigh (sleeves, cloth) move with it instead of staying behind
		bool Under(const Bone& a_bone, std::string_view a_limb)
		{
			return std::ranges::any_of(a_bone.chain, [&](const std::string& n) { return n == a_limb; });
		}

		// cloth bones that are not under a thigh, e.g. SMP skirt bones on the pelvis
		bool IsSkirt(const Item& a_item)
		{
			return std::ranges::any_of(a_item.bones, [&](const Bone& b) {
				const std::string_view n(b.chain.empty() ? std::string_view() : std::string_view(b.chain.front()));
				return !n.empty() && !n.starts_with("NPC ") && !n.starts_with("CME ") && !Under(b, "NPC L Thigh [LThg]") &&
				       !Under(b, "NPC R Thigh [RThg]");
			});
		}

		// 0.5.1: the folded pose for a basket. omr/BasketFit.h says which limb goes where, from where the skeleton's bones
		// are now: an undress clip may hold the arms anywhere.
		void FoldForBasket(Item& a_item, RE::NiAVObject* a_skeleton, const RE::NiTransform& a_toPile)
		{
			for (auto& b : a_item.bones) {
				b.folded = b.rest;
			}
			const auto swings = BasketFit::Folds(a_item.part, IsSkirt(a_item), [&](const std::string& a_name, BasketFit::Vec& a_out) {
				const auto* node = a_skeleton->GetObjectByName(a_name);
				if (!node) {
					return false;
				}
				const auto at = (a_toPile * node->world).translate;
				a_out         = { at.x, at.y, at.z };
				return true;
			});
			for (const auto& swing : swings) {
				RE::NiMatrix3 turn;
				for (std::size_t r = 0; r < 3; ++r) {
					for (std::size_t c = 0; c < 3; ++c) {
						turn.entry[r][c] = swing.turn[r][c];
					}
				}
				auto about = About(turn, { swing.pivot.x, swing.pivot.y, swing.pivot.z });
				about.translate.x += swing.move.x;
				about.translate.y += swing.move.y;
				about.translate.z += swing.move.z;
				for (auto& b : a_item.bones) {
					if (Under(b, swing.limb)) {
						b.folded = about * b.folded;
					}
				}
			}
		}

		// Folded pose of the frozen bones for the floor, in pile space (actor space at the take: +X right, +Y forward, +Z up).
		void Fold(Item& a_item)
		{
			for (auto& b : a_item.bones) {
				b.folded = b.rest;
			}
			const auto rotate = [&](std::string_view a_limb, const RE::NiTransform& a_about) {
				for (auto& b : a_item.bones) {
					if (Under(b, a_limb)) {
						b.folded = a_about * b.folded;
					}
				}
			};
			constexpr float kPi = 3.14159265f;
			if (a_item.part == "top" || a_item.part == "hands") {
				// arms across the chest: each arm swings about its shoulder, down -> across
				for (const char side : { 'R', 'L' }) {
					const std::string ua = side == 'R' ? "NPC R UpperArm [RUar]" : "NPC L UpperArm [LUar]";
					if (const auto* p = BonePos(a_item, ua); p && a_item.part == "top") {
						rotate(ua, About(AxisAngle({ 0, 1, 0 }, side == 'R' ? kPi / 2 : -kPi / 2), *p));
					}
				}
			}
			if (a_item.part == "bottom") {
				// trousers / skirt folded in half: the legs swing up about the hips onto the waist
				// a skirt (cloth bones that are not under a thigh, e.g. SMP skirt bones on the pelvis) is not folded: its
				// cloth would stay down while the leg-weighted parts swing up, stretching it. It only lies down.
				const bool skirt = IsSkirt(a_item);
				const auto* l = BonePos(a_item, "NPC L Thigh [LThg]");
				const auto* r = BonePos(a_item, "NPC R Thigh [RThg]");
				if (skirt) {
					logger::info("[Drop] 'bottom' has cloth bones off the legs (a skirt): laid down unfolded");
				}
				if ((l || r) && !skirt) {
					const RE::NiPoint3 hip = (l && r) ? RE::NiPoint3{ (l->x + r->x) / 2, (l->y + r->y) / 2, (l->z + r->z) / 2 } :
					                                    (l ? *l : *r);
					const auto about = About(AxisAngle({ 1, 0, 0 }, kPi * 0.94f), hip);
					rotate("NPC L Thigh [LThg]", about);
					rotate("NPC R Thigh [RThg]", about);
				}
			}
		}

		// how the pile lies: tops / bottoms / gloves on their back, headgear and boots upright
		RE::NiMatrix3 Lay(const std::string& a_part)
		{
			if (a_part == "head" || a_part == "feet") {
				return RE::NiMatrix3();
			}
			return AxisAngle({ 1, 0, 0 }, 3.14159265f / 2);
		}
		// in a basket boots lie too: standing on the clothes they would tower over the rim
		RE::NiMatrix3 LayOf(const Item& a_item)
		{
			return a_item.toBasket && a_item.part == "feet" ? Lay("") : Lay(a_item.part);
		}

		// What a folded piece measures as it lies in the basket: its own vertices where they can be read (as omr/Underlayer
		// reads them), else its bones with a margin for the cloth around them; a ground model by its bound. The outermost
		// 0.2 % on each side does not count: a loose strap end does not make the whole piece small. Returns how it was
		// measured, for the log.
		std::string Measure(Item& a_item)
		{
			const auto                        lay = LayOf(a_item);
			std::array<std::vector<float>, 3> at;
			const auto                        add = [&](float x, float y, float z) {
				at[0].push_back(x);
				at[1].push_back(y);
				at[2].push_back(z);
			};
			std::size_t vertices = 0, guessed = 0;
			for (const auto& sk : a_item.skins) {
				std::vector<const Bone*> bones(sk.nodes.size(), nullptr);
				for (std::size_t i = 0; i < sk.nodes.size(); ++i) {
					const auto it = std::ranges::find_if(a_item.bones, [&](const Bone& b) { return b.node.get() == sk.nodes[i]; });
					bones[i]      = it != a_item.bones.end() ? &*it : nullptr;
				}
				Overlap::RawShape raw;
				Overlap::Mesh     mesh;
				Underlayer::ReadShape(sk.copy.get(), raw);
				if (raw.unread.empty() && raw.bones.size() == bones.size()) {
					for (std::size_t i = 0; i < bones.size(); ++i) {  // not where the bones are, but where they will be
						RE::NiTransform t;
						t.rotate = lay;
						if (bones[i]) {
							t = t * bones[i]->folded;
						}
						for (std::size_t r = 0; r < 3; ++r) {
							for (std::size_t c = 0; c < 3; ++c) {
								raw.bones[i].world.r[r][c] = t.rotate.entry[r][c];
							}
						}
						raw.bones[i].world.t = { t.translate.x, t.translate.y, t.translate.z };
						raw.bones[i].world.s = t.scale;
					}
					Overlap::Decode(raw, Overlap::XfD{}, mesh);
				}
				if (mesh.usable && !mesh.p.empty()) {
					const std::size_t step = mesh.p.size() / 4000 + 1;
					for (std::size_t i = 0; i < mesh.p.size(); i += step) {
						add(static_cast<float>(mesh.p[i].x), static_cast<float>(mesh.p[i].y), static_cast<float>(mesh.p[i].z));
					}
					vertices += mesh.p.size();
					continue;
				}
				++guessed;
				for (const auto* b : bones) {
					if (b) {
						const auto p = Mul(lay, b->folded.translate);
						add(p.x - 6.0f, p.y - 6.0f, p.z - 6.0f);
						add(p.x + 6.0f, p.y + 6.0f, p.z + 6.0f);
					}
				}
			}
			bool any = !at[0].empty();
			if (any) {
				const auto end = [&](std::size_t k, bool a_high) {
					auto&      list = at[k];
					const auto cut  = list.size() / 500;
					const auto n    = a_high ? list.size() - 1 - cut : cut;
					std::nth_element(list.begin(), list.begin() + static_cast<std::ptrdiff_t>(n), list.end());
					return list[n];
				};
				a_item.lo = { end(0, false), end(1, false), end(2, false) };
				a_item.hi = { end(0, true), end(1, true), end(2, true) };
			}
			for (const auto& b : a_item.bones) {
				if (!b.chain.empty() || !b.node) {
					continue;
				}
				// a ground model: it lies as it does on the floor, flat inside the sphere around it
				const auto&        bound  = b.node->worldBound;
				const auto         centre = Mul(lay, b.folded * (b.node->world.Invert() * bound.center));
				const float        r      = (std::max)(2.0f, bound.radius / (std::max)(0.01f, b.node->world.scale) * b.folded.scale);
				const RE::NiPoint3 lo{ centre.x - r * 0.8f, centre.y - r * 0.8f, centre.z - r * 0.45f };
				const RE::NiPoint3 hi{ centre.x + r * 0.8f, centre.y + r * 0.8f, centre.z + r * 0.45f };
				a_item.lo = any ? RE::NiPoint3{ (std::min)(a_item.lo.x, lo.x), (std::min)(a_item.lo.y, lo.y), (std::min)(a_item.lo.z, lo.z) } : lo;
				a_item.hi = any ? RE::NiPoint3{ (std::max)(a_item.hi.x, hi.x), (std::max)(a_item.hi.y, hi.y), (std::max)(a_item.hi.z, hi.z) } : hi;
				any       = true;
				++guessed;
			}
			return std::format("{} vertices{}", vertices, guessed ? std::format(", {} shape(s) or model(s) by their bounds", guessed) : std::string());
		}

		// The root of a piece in the basket's space, from what BasketFit found for it
		RE::NiTransform InBasket(const Item& a_item, const BasketFit::Placed& a_at)
		{
			const auto      turn   = AxisAngle({ 0, 0, 1 }, (a_at.turned ? 3.14159265f / 2 : 0.0f) + (a_item.flip ? 3.14159265f : 0.0f));
			const auto      middle = Mul(turn, { (a_item.lo.x + a_item.hi.x) / 2, (a_item.lo.y + a_item.hi.y) / 2, 0.0f });
			RE::NiTransform in;
			in.rotate    = turn * LayOf(a_item);
			in.scale     = a_at.scale;
			in.translate = { a_at.x - a_at.scale * middle.x, a_at.y - a_at.scale * middle.y, a_at.z - a_at.scale * a_item.lo.z };
			return in;
		}

		BasketFit::Piece PieceOf(const Item& a_item, RE::TESObjectREFR* a_basket)
		{
			auto* form = a_item.who ? RE::TESForm::LookupByID(a_item.who) : nullptr;
			return { a_item.part, a_item.hi.x - a_item.lo.x, a_item.hi.y - a_item.lo.y, a_item.hi.z - a_item.lo.z,
				s_size ? s_size(a_item.file, a_basket, form ? form->As<RE::Actor>() : nullptr) : 1.0f };
		}

		// The middle of a piece as it was worn (pile space): of the box around its vertices, else of its bones
		RE::NiPoint3 WornMiddle(const Item& a_item)
		{
			RE::NiPoint3 lo{ 1.0e9f, 1.0e9f, 1.0e9f }, hi{ -1.0e9f, -1.0e9f, -1.0e9f };
			const auto   add = [&](float x, float y, float z) {
				lo = { (std::min)(lo.x, x), (std::min)(lo.y, y), (std::min)(lo.z, z) };
				hi = { (std::max)(hi.x, x), (std::max)(hi.y, y), (std::max)(hi.z, z) };
			};
			for (const auto& sk : a_item.skins) {
				Overlap::RawShape raw;
				Overlap::Mesh     mesh;
				Underlayer::ReadShape(sk.copy.get(), raw);
				if (raw.unread.empty() && raw.bones.size() == sk.nodes.size()) {
					for (std::size_t i = 0; i < sk.nodes.size(); ++i) {
						const auto      bone = std::ranges::find_if(a_item.bones, [&](const Bone& b) { return b.node.get() == sk.nodes[i]; });
						RE::NiTransform t;
						if (bone != a_item.bones.end()) {
							t = bone->rest;
						}
						for (std::size_t r = 0; r < 3; ++r) {
							for (std::size_t c = 0; c < 3; ++c) {
								raw.bones[i].world.r[r][c] = t.rotate.entry[r][c];
							}
						}
						raw.bones[i].world.t = { t.translate.x, t.translate.y, t.translate.z };
						raw.bones[i].world.s = t.scale;
					}
					Overlap::Decode(raw, Overlap::XfD{}, mesh);
				}
				if (mesh.usable) {
					const std::size_t step = mesh.p.size() / 2000 + 1;
					for (std::size_t i = 0; i < mesh.p.size(); i += step) {
						add(static_cast<float>(mesh.p[i].x), static_cast<float>(mesh.p[i].y), static_cast<float>(mesh.p[i].z));
					}
				}
			}
			if (lo.x > hi.x) {  // not readable, or a ground model
				for (const auto& b : a_item.bones) {
					add(b.rest.translate.x, b.rest.translate.y, b.rest.translate.z);
				}
			}
			return lo.x > hi.x ? RE::NiPoint3{} : RE::NiPoint3{ (lo.x + hi.x) / 2, (lo.y + hi.y) / 2, (lo.z + hi.z) / 2 };
		}

		// Pile space: the middle of it as it lies folded
		RE::NiPoint3 PackedMiddle(const Item& a_item)
		{
			return Mul(Transpose(LayOf(a_item)), { (a_item.lo.x + a_item.hi.x) / 2, (a_item.lo.y + a_item.hi.y) / 2, (a_item.lo.z + a_item.hi.z) / 2 });
		}

		// Everything in one basket finds its size and place again; what has to move goes there smoothly.
		void ArrangeBasket(RE::TESObjectREFR* a_basket, RE::NiNode* a_cell3D)
		{
			auto* basket3D = a_basket ? a_basket->Get3D() : nullptr;
			if (!basket3D || !a_cell3D) {
				return;
			}
			const auto                    handle = a_basket->GetHandle();
			std::vector<Item*>            items;
			std::vector<BasketFit::Piece> pieces;
			for (auto& item : s_items) {
				if (!item.basket || item.basket != handle || !item.root) {
					continue;
				}
				items.push_back(&item);
				pieces.push_back(PieceOf(item, a_basket));
			}
			const auto placed = BasketFit::Arrange(pieces, basket3D->world.scale);
			const auto toCell = a_cell3D->world.Invert();
			for (std::size_t i = 0; i < items.size(); ++i) {
				auto&      item = *items[i];
				const auto in   = InBasket(item, placed[i]);
				const bool fresh = item.folding && item.foldT <= 0.0f;
				const bool moves = fresh || in.translate.GetDistance(item.inBasket.translate) > 0.05f || std::abs(in.scale - item.inBasket.scale) > 0.001f;
				item.inBasket    = in;
				if (moves) {
					item.from    = item.root->local;
					item.to      = toCell * (basket3D->world * in);
					item.falling = true;
					item.t       = 0.0f;
				}
			}
		}

		RE::NiNode* Cell3D(RE::Actor* a_actor)
		{
			// 0.5.0: what another actor takes off hangs in the player's cell too (outdoors the two can stand in different
			// ones): Update looks after everything from there
			if (a_actor && !a_actor->IsPlayerRef()) {
				a_actor = RE::PlayerCharacter::GetSingleton();
			}
			auto* cell   = a_actor ? a_actor->GetParentCell() : nullptr;
			auto* loaded = cell ? cell->GetRuntimeData().loadedData : nullptr;
			return loaded ? loaded->cell3D.get() : nullptr;
		}
	}

	int Take(RE::Actor* a_actor, const TakeRequest& a_request)
	{
		auto* root3D = a_actor ? a_actor->Get3D(false) : nullptr;
		auto* hand   = root3D ? root3D->GetObjectByName("NPC R Hand [RHnd]") : nullptr;
		auto* cell3D = Cell3D(a_actor);
		if (!root3D || !hand || !cell3D) {
			return -1;
		}
		Item item;
		item.id   = s_nextId++;
		item.keys = a_request.keys;
		item.part = a_request.part;
		item.file     = a_request.file;
		item.who      = a_actor->GetFormID();
		item.toBasket = a_request.toBasket;
		item.root = RE::NiPointer<RE::NiNode>(RE::NiNode::Create(0));
		item.root->name = "OMR_UndressDrop";
		const auto toPile = root3D->world.Invert();  // pile space = actor space at this moment

		// frozen copies: the shapes, their skin pointed at OMR's bone nodes frozen at this pose
		std::unordered_map<RE::NiAVObject*, RE::NiNode*> frozen;
		std::size_t                                    copies = 0;
		std::string                                    names;  // for the log: which shapes were copied
		for (auto* geometry : a_request.freeze) {
			auto* skin = geometry ? geometry->GetGeometryRuntimeData().skinInstance.get() : nullptr;
			if (!skin || !skin->skinData || !skin->bones || !skin->boneWorldTransforms) {
				continue;
			}
			RE::NiPointer<RE::NiObject> object(Compat::Clone(geometry));
			auto* copy  = object ? netimmerse_cast<RE::BSGeometry*>(object.get()) : nullptr;
			auto* cskin = copy ? copy->GetGeometryRuntimeData().skinInstance.get() : nullptr;
			// the copy must have its own skin instance and arrays, or writing them would move the worn shape too
			if (!cskin || cskin == skin || cskin->bones == skin->bones || cskin->boneWorldTransforms == skin->boneWorldTransforms) {
				logger::warn("[Drop] '{}': the clone shares its skin with the worn shape; no frozen copy.", geometry->name.c_str());
				continue;
			}
			const std::uint32_t n = skin->skinData->bones;
			Skin skinRecord{ RE::NiPointer<RE::BSGeometry>(copy), RE::NiPointer<RE::NiSkinInstance>(cskin),
				std::vector<RE::NiNode*>(n, nullptr) };
			for (std::uint32_t i = 0; i < n; ++i) {
				auto* bone = skin->bones[i];
				if (!bone) {
					continue;
				}
				auto [it, inserted] = frozen.try_emplace(bone, nullptr);
				if (inserted) {
					auto* node  = RE::NiNode::Create(0);
					// never the bone's own name: physics / overlay plugins find bones by name and must not find these
					node->name  = std::format("OMR_Frozen:{}", bone->name.c_str());
					node->local = toPile * bone->world;
					item.root->AttachChild(node);
					it->second = node;
					Bone frozenBone{ RE::NiPointer<RE::NiNode>(node), node->local, node->local, {} };
					for (auto* up = static_cast<RE::NiAVObject*>(bone); up && up != root3D; up = up->parent) {
						frozenBone.chain.emplace_back(up->name.c_str());
					}
					item.bones.push_back(std::move(frozenBone));
					item.extent.push_back(node->local.translate);
				}
				cskin->bones[i]               = it->second;
				cskin->boneWorldTransforms[i] = &it->second->world;
				skinRecord.nodes[i]           = it->second;
			}
			item.skins.push_back(std::move(skinRecord));
			cskin->rootParent = item.root.get();
			copy->SetAppCulled(false);
			copy->local = RE::NiTransform();
			item.root->AttachChild(copy);
			++copies;
			names += names.empty() ? "" : ", ";
			names += std::format("{} ({} bones)", geometry->name.c_str(), n);
		}

		if (item.toBasket) {  // the frozen bones only (ground models below are not bones)
			FoldForBasket(item, root3D, toPile);
		} else {
			Fold(item);
		}

		// ground models (rigid), held at the hand; on the floor they lie as authored (a ground model's own floor pose)
		std::size_t models = 0;
		for (const auto& path : a_request.models) {
			RE::NiPointer<RE::NiNode> model;
			RE::BSModelDB::DBTraits::ArgsType args{};
			if (RE::BSModelDB::Demand(path.c_str(), model, args) != RE::BSResource::ErrorCode::kNone || !model) {
				const auto withMeshes = "meshes\\" + path;
				if (RE::BSModelDB::Demand(withMeshes.c_str(), model, args) != RE::BSResource::ErrorCode::kNone || !model) {
					logger::warn("[Drop] ground model '{}' could not be loaded.", path);
					continue;
				}
			}
			RE::NiPointer<RE::NiObject> object(Compat::Clone(model.get()));
			auto* clone = object ? object->AsNode() : nullptr;
			if (!clone) {
				continue;
			}
			StripCollision(clone);
			clone->local = toPile * hand->world;  // at the hand
			item.extent.push_back(clone->local.translate);
			item.root->AttachChild(clone);
			RE::NiTransform floor = clone->local;
			floor.rotate          = Transpose(LayOf(item));  // undoes the pile's lay: the model ends in its own pose
			item.bones.push_back({ RE::NiPointer<RE::NiNode>(clone), clone->local, floor });
			++models;
		}
		if (!copies && !models) {
			return -1;
		}

		// in the right hand: the pile keeps exactly the pose it had on the body this frame, then follows the hand. It is
		// never put inside the actor's 3D (a physics rebuild there would bind the actor's shapes to the frozen bones);
		// it lives in the cell's 3D and copies the hand's transform every tick.
		item.hand        = RE::NiPointer<RE::NiAVObject>(hand);
		item.handOffset  = hand->world.Invert() * root3D->world;
		item.root->local = cell3D->world.Invert() * (hand->world * item.handOffset);
		cell3D->AttachChild(item.root.get());
		item.cell3D = cell3D;
		UpdateNode(item.root.get());
		logger::info("[Drop] '{}' taken: {} frozen shape(s), {} ground model(s){}{}", item.part, copies, models,
			names.empty() ? "" : ": ", names);
		const int id = item.id;
		s_items.push_back(std::move(item));
		return id;
	}

	void Drop(RE::Actor* a_actor, int a_id)
	{
		const auto it = std::ranges::find_if(s_items, [&](const Item& i) { return i.id == a_id; });
		if (it == s_items.end() || !it->root) {
			return;
		}
		auto& item   = *it;
		auto* cell3D = Cell3D(a_actor);
		if (!cell3D) {
			Remove(item);
			s_items.erase(it);
			return;
		}
		const auto worldNow = item.root->world;
		item.hand.reset();
		if (item.root->parent) {
			item.root->parent->DetachChild(item.root.get());
		}

		// where it lies: in front of the actor, pieces of one undress side by side, lowest point on the floor
		const float   yaw     = a_actor->GetAngleZ();
		const RE::NiPoint3 fwd{ std::sin(yaw), std::cos(yaw), 0.0f };
		const RE::NiPoint3 right{ std::cos(yaw), -std::sin(yaw), 0.0f };
		static const float kSide[] = { -14.0f, 14.0f, 0.0f, -28.0f, 28.0f };
		const float        side    = kSide[s_dropIndex++ % 5];
		const auto         pos     = a_actor->GetPosition();
		const auto         lay     = LayOf(item);
		std::vector<RE::NiPoint3> points;
		for (const auto& b : item.bones) {
			points.push_back(Mul(lay, b.folded.translate));
		}
		for (const auto& p : item.extent) {
			points.push_back(Mul(lay, p));
		}
		float minZ = 0.0f, cx = 0.0f, cy = 0.0f;
		if (!points.empty()) {
			minZ = points.front().z;
			for (const auto& p : points) {
				minZ = (std::min)(minZ, p.z);
				cx += p.x;
				cy += p.y;
			}
			const float count = static_cast<float>(points.size());
			cx /= count, cy /= count;
		}
		RE::NiTransform target;
		target.rotate    = AxisAngle({ 0, 0, 1 }, -yaw);  // face the way the actor faces
		const auto c     = Mul(target.rotate, RE::NiPoint3{ cx, cy, 0.0f });
		target.translate = { pos.x + fwd.x * 24.0f + right.x * side - c.x, pos.y + fwd.y * 24.0f + right.y * side - c.y,
			pos.z - minZ + 1.5f };
		RE::NiTransform layT;
		layT.rotate = lay;
		target      = target * layT;

		const auto toCell = cell3D->world.Invert();
		item.from         = toCell * worldNow;
		item.to           = toCell * target;
		item.root->local  = item.from;
		cell3D->AttachChild(item.root.get());
		item.cell3D  = cell3D;
		item.falling = item.folding = true;
		item.t = item.foldT = 0.0f;
		UpdateNode(item.root.get());
	}

	void DropInto(RE::Actor* a_actor, int a_id, RE::TESObjectREFR* a_basket, bool a_atOnce)
	{
		const auto it = std::ranges::find_if(s_items, [&](const Item& i) { return i.id == a_id; });
		if (it == s_items.end() || !it->root) {
			return;
		}
		auto* basket3D = a_basket ? a_basket->Get3D() : nullptr;
		auto* cell3D   = Cell3D(a_actor);
		if (!basket3D || !cell3D) {
			logger::info("[Drop] '{}': the basket has no 3D now; it goes to the floor instead", it->part);
			return Drop(a_actor, a_id);
		}
		auto&      item     = *it;
		const auto start    = std::chrono::steady_clock::now();
		const auto how      = item.carried ? std::string("carried") : Measure(item);
		const auto worldNow = item.root->world;
		item.hand.reset();
		if (item.root->parent) {
			item.root->parent->DetachChild(item.root.get());
		}
		item.basket      = a_basket->GetHandle();
		item.root->local = cell3D->world.Invert() * worldNow;
		cell3D->AttachChild(item.root.get());
		item.cell3D  = cell3D;
		if (!item.carried) {  // (what was carried is folded already, or nearly: CarryTo left foldT where it was)
			item.folding = true;
			item.foldT   = 0.0f;
		}
		item.carried = false;
		ArrangeBasket(a_basket, cell3D);
		if (a_atOnce) {
			item.t = item.foldT = kFall;
		}
		UpdateNode(item.root.get());
		std::string pile;
		for (const auto& other : s_items) {
			if (other.basket == item.basket) {
				pile += std::format("{}{} {:.2f}", pile.empty() ? "" : ", ", other.part, other.inBasket.scale);
			}
		}
		logger::info("[Drop] '{}' into basket {:08X}: {:.0f} x {:.0f} x {:.0f} units folded ({}, {:.1f} ms), at {:.0f} % of the size it is worn. In the basket now: {} "
					 "(times the basket's own scale {:.2f})",
			item.part, a_basket->GetFormID(), item.hi.x - item.lo.x, item.hi.y - item.lo.y, item.hi.z - item.lo.z, how,
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(), item.inBasket.scale * basket3D->world.scale * 100.0f, pile,
			basket3D->world.scale);
	}

	bool PlanCarry(int a_id, RE::TESObjectREFR* a_basket, const RE::NiPoint3& a_across, CarryPlan& a_out)
	{
		const auto it       = std::ranges::find_if(s_items, [&](const Item& i) { return i.id == a_id; });
		auto*      basket3D = a_basket ? a_basket->Get3D() : nullptr;
		if (it == s_items.end() || !it->root || !basket3D) {
			return false;
		}
		auto& item = *it;
		Measure(item);
		// where it will lie once it is in there: what lies there already does not move before that
		const auto                    handle = a_basket->GetHandle();
		std::vector<BasketFit::Piece> pieces;
		std::size_t                   mine = 0;
		for (const auto& other : s_items) {
			if (&other == &item) {
				mine = pieces.size();
				pieces.push_back(PieceOf(other, a_basket));
			} else if (other.basket && other.basket == handle && other.root) {
				pieces.push_back(PieceOf(other, a_basket));
			}
		}
		const auto at = BasketFit::Arrange(pieces, basket3D->world.scale)[mine];
		// of its two ways to lie there, the one that is nearer to how it is held
		item.flip = false;
		{
			const auto held  = item.root->world.rotate;  // the actor's own turn at the take
			const auto there = basket3D->world.rotate * AxisAngle({ 0, 0, 1 }, at.turned ? 3.14159265f / 2 : 0.0f);
			const auto a = Mul(held, { 0.0f, 1.0f, 0.0f }), b = Mul(there, { 0.0f, 1.0f, 0.0f });
			item.flip = a.x * b.x + a.y * b.y < 0.0f;
		}
		item.goal    = basket3D->world * InBasket(item, at);
		item.taken   = item.root->world;
		item.carried = true;
		item.hand.reset();
		item.packed  = PackedMiddle(item);
		item.worn    = WornMiddle(item);
		a_out.middle = item.goal * item.packed;
		const auto  side  = Mul(basket3D->world.rotate * AxisAngle({ 0, 0, 1 }, at.turned ? 3.14159265f / 2 : 0.0f), { 1.0f, 0.0f, 0.0f });
		const bool  along = std::fabs(side.x * a_across.x + side.y * a_across.y) > 0.7f;
		a_out.width       = (along ? item.hi.x - item.lo.x : item.hi.y - item.lo.y) * item.goal.scale;
		return true;
	}

	void CarryTo(int a_id, const RE::NiPoint3& a_middle, const RE::NiPoint3& a_forward, float a_along, float a_age)
	{
		const auto it = std::ranges::find_if(s_items, [&](const Item& i) { return i.id == a_id; });
		if (it == s_items.end() || !it->carried || !it->root || !it->cell3D || it->root->parent != it->cell3D) {
			return;
		}
		auto&           item = *it;
		RE::NiTransform held;
		held.rotate    = AxisAngle({ 0, 0, 1 }, -std::atan2(a_forward.x, a_forward.y)) * LayOf(item);
		held           = Lerp(held, item.goal, a_along);
		// the fold, on DropInto's clock: what is left of it at the end goes on there
		item.foldT    = kFall * a_age / 0.6f;
		const float f = Smooth(item.foldT / kFall);
		// Its middle goes from where it was worn into the hands. It is the middle that is moved, not the root: folding takes the piece far from where it was
		// worn, and turned about the root (the actor's feet) it would swing round behind the back.
		const float u  = Smooth(a_age / 0.45f);
		held.translate = {};
		held           = Lerp(item.taken, held, u);
		held.scale     = item.taken.scale + (item.goal.scale - item.taken.scale) * f;
		held.translate = {};
		const RE::NiPoint3 middle{ item.worn.x + (item.packed.x - item.worn.x) * f, item.worn.y + (item.packed.y - item.worn.y) * f, item.worn.z + (item.packed.z - item.worn.z) * f };
		const auto         start = item.taken * item.worn;
		const RE::NiPoint3 at{ start.x + (a_middle.x - start.x) * u, start.y + (a_middle.y - start.y) * u, start.z + (a_middle.z - start.z) * u };
		held.translate    = at - held * middle;
		item.root->local  = item.cell3D->world.Invert() * held;
		for (auto& b : item.bones) {
			b.node->local = Lerp(b.rest, b.folded, f);
		}
		item.folding = f < 1.0f;
		UpdateNode(item.root.get());
	}

	bool InBasketOf(RE::TESObjectREFR* a_basket, RE::FormID a_who, const std::string& a_part)
	{
		const auto handle = a_basket ? a_basket->GetHandle() : RE::ObjectRefHandle{};
		return a_basket && std::ranges::any_of(s_items, [&](const Item& i) { return i.basket && i.basket == handle && i.who == a_who && i.part == a_part && i.root; });
	}

	bool PlanFetch(RE::TESObjectREFR* a_basket, RE::FormID a_who, const std::string& a_part, const RE::NiPoint3& a_across, CarryPlan& a_out)
	{
		const auto handle = a_basket ? a_basket->GetHandle() : RE::ObjectRefHandle{};
		int        count  = 0;
		a_out             = {};
		for (const auto& item : s_items) {
			if (!a_basket || !item.basket || item.basket != handle || item.who != a_who || item.part != a_part || !item.root) {
				continue;
			}
			const auto& world  = item.root->world;
			const auto  middle = world * PackedMiddle(item);
			const auto  side   = Mul(world.rotate * Transpose(LayOf(item)), { 1.0f, 0.0f, 0.0f });  // the way its width lies
			const bool  along  = std::fabs(side.x * a_across.x + side.y * a_across.y) > 0.7f;
			a_out.middle       = a_out.middle + middle;
			a_out.width        = (std::max)(a_out.width, (along ? item.hi.x - item.lo.x : item.hi.y - item.lo.y) * world.scale);
			++count;
		}
		if (count == 0) {
			return false;
		}
		a_out.middle = a_out.middle / static_cast<float>(count);
		return true;
	}

	int Grab(RE::TESObjectREFR* a_basket, RE::FormID a_who, const std::string& a_part, const RE::NiPoint3& a_hands)
	{
		static int next   = 0;
		const auto handle = a_basket ? a_basket->GetHandle() : RE::ObjectRefHandle{};
		int        grab   = 0;
		for (auto& item : s_items) {
			if (!a_basket || !item.basket || item.basket != handle || item.who != a_who || item.part != a_part || !item.root) {
				continue;
			}
			grab         = grab ? grab : ++next;
			item.grab    = grab;
			item.moved   = true;
			item.basket  = {};  // not in the pile any more
			item.falling = item.folding = false;
			item.taken   = item.root->world;
			item.packed  = PackedMiddle(item);
			item.worn    = WornMiddle(item);
			item.offset  = item.taken * item.packed - a_hands;
			s_rearrange  = true;
			logger::info("[Drop] '{}' is taken out of basket {:08X}: {}", item.part, a_basket->GetFormID(), item.skins.empty() ? "a ground model" : "unfolds on the way");
		}
		return grab;
	}

	void FetchTo(int a_grab, const FetchStep& a_step)
	{
		for (auto& item : s_items) {
			if (!a_grab || item.grab != a_grab || !item.root || !item.cell3D || item.root->parent != item.cell3D) {
				continue;
			}
			item.moved         = true;
			const bool      cloth = !item.skins.empty();  // (a ground model is stiff: it only goes along)
			const float     u     = Smooth(a_step.age / 0.4f);
			const float     v     = 1.0f - Smooth(a_step.left / 0.5f);
			RE::NiTransform held;
			held.rotate = AxisAngle({ 0, 0, 1 }, -std::atan2(a_step.forward.x, a_step.forward.y)) * LayOf(item);
			held        = Lerp(item.taken, held, u);
			held.scale  = item.taken.scale;
			RE::NiPoint3 middle = item.packed;
			if (cloth) {
				held.translate       = {};
				RE::NiTransform worn = a_step.actor;
				worn.translate       = {};
				held                 = Lerp(held, worn, v);
				middle               = item.packed + (item.worn - item.packed) * v;
				for (auto& b : item.bones) {
					b.node->local = Lerp(b.folded, b.rest, v);
				}
			}
			const auto goal   = cloth ? a_step.actor * item.worn : a_step.spot;
			const auto along  = a_step.hands + item.offset * (1.0f - Smooth(a_step.age / 0.35f));
			const auto at     = along + (goal - along) * v;
			held.translate    = {};
			held.translate    = at - held * middle;
			item.root->local  = item.cell3D->world.Invert() * held;
			UpdateNode(item.root.get());
		}
	}

	bool Where(const std::string& a_key, RE::NiPoint3& a_out)
	{
		for (const auto& item : s_items) {
			if (item.root && std::ranges::find(item.keys, a_key) != item.keys.end()) {
				a_out = item.root->world.translate;
				return true;
			}
		}
		return false;
	}

	void Shown(const std::string& a_key)
	{
		for (auto it = s_items.begin(); it != s_items.end();) {
			if (std::ranges::find(it->keys, a_key) != it->keys.end()) {
				s_rearrange = s_rearrange || static_cast<bool>(it->basket);  // what lies on it settles
				Remove(*it);
				it = s_items.erase(it);
			} else {
				++it;
			}
		}
	}

	void SetSizeSource(SizeSource a_source) { s_size = std::move(a_source); }
	void Rearrange() { s_rearrange = true; }

	void Update(RE::Actor* a_actor, float a_delta)
	{
		if (s_items.empty()) {
			s_dropIndex = 0;
			return;
		}
		auto* cell3D = Cell3D(a_actor);
		if (s_rearrange) {
			s_rearrange = false;
			std::vector<RE::ObjectRefHandle> baskets;
			for (const auto& item : s_items) {
				if (item.basket && std::ranges::find(baskets, item.basket) == baskets.end()) {
					baskets.push_back(item.basket);
				}
			}
			for (const auto& handle : baskets) {
				const auto ref = handle.get();
				ArrangeBasket(ref.get(), cell3D);
			}
		}
		for (auto it = s_items.begin(); it != s_items.end();) {
			auto& item = *it;
			if (!item.root || item.cell3D != cell3D || !item.root->parent || (item.hand && !item.hand->parent)) {
				Remove(item);  // another cell, or the hand's 3D went away
				it = s_items.erase(it);
				continue;
			}
			// keep the frozen copies on OMR's bones: if something else (e.g. a physics plugin) pointed a slot back at
			// the actor's bones, that part of the copy would follow the actor
			std::size_t repointed = 0;
			for (auto sk = item.skins.begin(); sk != item.skins.end();) {
				if (sk->copy->GetGeometryRuntimeData().skinInstance.get() != sk->skin.get()) {
					if (!item.repointLogged) {
						logger::warn("[Drop] '{}': shape '{}' got another skin instance; it is removed from the pile",
							item.part, sk->copy->name.c_str());
					}
					sk->copy->SetAppCulled(true);
					sk = item.skins.erase(sk);
					++repointed;
					continue;
				}
				for (std::size_t i = 0; i < sk->nodes.size(); ++i) {
					auto* node = sk->nodes[i];
					if (node && (sk->skin->bones[i] != node || sk->skin->boneWorldTransforms[i] != &node->world)) {
						sk->skin->bones[i]               = node;
						sk->skin->boneWorldTransforms[i] = &node->world;
						++repointed;
					}
				}
				++sk;
			}
			if (repointed && !item.repointLogged) {
				item.repointLogged = true;
				logger::warn("[Drop] '{}': {} bone slot(s) of the frozen copy were pointed elsewhere by something else; put back "
							 "(logged once per drop)", item.part, repointed);
			}
			if (item.grab) {  // out of the basket, in the hands of someone getting dressed (FetchTo)
				item.root->SetAppCulled(!std::exchange(item.moved, false));
			}
			if (item.hand) {  // held: follow the hand
				item.root->local = cell3D->world.Invert() * (item.hand->world * item.handOffset);
				UpdateNode(item.root.get());
			}
			if (item.basket) {  // in a basket: follow its 3D (a reloaded 3D is followed too); no 3D, no piece
				const auto ref      = item.basket.get();
				auto*      basket3D = ref ? ref->Get3D() : nullptr;
				if (!basket3D) {
					logger::info("[Drop] '{}': its basket's 3D is gone; the piece in it goes", item.part);
					Remove(item);
					it = s_items.erase(it);
					continue;
				}
				item.to = cell3D->world.Invert() * (basket3D->world * item.inBasket);
				if (!item.falling) {
					item.root->local = item.to;
					UpdateNode(item.root.get());
				}
			}
			if (item.falling) {
				item.t += a_delta;
				const float u    = Smooth(item.t / kFall);
				item.root->local = Lerp(item.from, item.to, u);
				if (item.folding) {
					item.foldT += a_delta;
					const float f = Smooth(item.foldT / kFall);
					for (auto& b : item.bones) {
						b.node->local = Lerp(b.rest, b.folded, f);
					}
					item.folding = f < 1.0f;
				}
				UpdateNode(item.root.get());
				item.falling = u < 1.0f;
			}
			++it;
		}
	}

	void Reset()
	{
		for (auto& item : s_items) {
			Remove(item);
		}
		s_items.clear();
		s_dropIndex = 0;
		s_rearrange = false;
	}
}
