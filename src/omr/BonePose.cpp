#include "omr/BonePose.h"

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <string_view>
#include <unordered_map>

namespace OMR::BonePose
{
	namespace
	{
		constexpr std::size_t kMaxChain   = 32;
		constexpr int         kRescanTicks = 15;  // a piece whose chains are not found yet is looked at again this often
		constexpr int         kGiveUpTicks = 600; // about 10 s: then it is logged once and only looked at on re-equip

		struct Chain
		{
			std::vector<RE::NiPointer<RE::NiAVObject>> bones;  // root first
			std::vector<std::string>                   names;  // their own names (without Faster HDT-SMP's prefix)
		};

		struct Tracked
		{
			RE::NiPointer<RE::NiAVObject> root;  // the part clone (one attach)
			std::string                   what;
			std::string                   chainName;
			std::vector<Chain>            chains;
			Definitions::BonePose         applied;  // set = false: straight
			bool                          found  = false;
			int                           ticks  = 0;
			bool                          logged = false;
		};

		struct Rest
		{
			RE::NiPointer<RE::NiAVObject> node;
			RE::NiMatrix3                 rotate;
		};

		std::vector<Tracked>                        s_tracked;
		std::unordered_map<RE::NiAVObject*, Rest>   s_rest;  // each bone's rotation before OMR touched it
		int                                         s_tailBender = -1;

		std::string_view Name(const RE::NiAVObject* a_object)
		{
			const char* name = a_object ? a_object->name.c_str() : nullptr;
			return name ? std::string_view(name) : std::string_view{};
		}

		std::size_t At(const RE::NiAVObject* a_object, std::string_view a_chain) { return Name(a_object).find(a_chain); }

		bool Same(const RE::NiAVObject* a_object, std::string_view a_chain, std::string_view a_prefix)
		{
			const auto at = At(a_object, a_chain);
			return at != std::string_view::npos && Name(a_object).substr(0, at) == a_prefix;
		}

		bool Owned(const RE::NiAVObject* a_bone, const Tracked* a_except)
		{
			return std::ranges::any_of(s_tracked, [&](const Tracked& t) {
				return &t != a_except && std::ranges::any_of(t.chains, [&](const Chain& c) { return !c.bones.empty() && c.bones.front().get() == a_bone; });
			});
		}

		// The chain roots: from each matching skin bone up to the node the chains hang on. Only chains a shape is skinned
		// to: every GR Inari NIF carries all 10 chains as nodes, but a 1-tail mesh is skinned to one of them (the others
		// move nothing and have no physics).
		std::vector<RE::NiAVObject*> Roots(const std::vector<RE::BSGeometry*>& a_geometries, std::string_view a_chain)
		{
			std::vector<RE::NiAVObject*> roots;
			for (auto* geometry : a_geometries) {
				auto* skin = geometry ? geometry->GetGeometryRuntimeData().skinInstance.get() : nullptr;
				auto* data = skin ? skin->skinData.get() : nullptr;
				if (!data || !skin->bones) {
					continue;
				}
				for (std::uint32_t i = 0; i < data->bones; ++i) {
					RE::NiAVObject* bone = skin->bones[i];
					const auto      at   = At(bone, a_chain);
					if (at == std::string_view::npos) {
						continue;
					}
					const std::string prefix(Name(bone).substr(0, at));
					RE::NiAVObject*   root   = bone;
					RE::NiNode*       anchor = bone->parent;
					while (anchor && Same(anchor, a_chain, prefix)) {
						root   = anchor;
						anchor = anchor->parent;
					}
					if (anchor && std::ranges::find(roots, root) == roots.end()) {
						roots.push_back(root);
					}
				}
			}
			return roots;
		}

		Chain MakeChain(RE::NiAVObject* a_root, std::string_view a_chain)
		{
			Chain             chain;
			const auto        at = At(a_root, a_chain);
			const std::string prefix(Name(a_root).substr(0, at));
			for (RE::NiAVObject* bone = a_root; bone && chain.bones.size() < kMaxChain;) {
				chain.bones.emplace_back(bone);
				chain.names.emplace_back(Name(bone).substr(prefix.size()));
				RE::NiAVObject* next = nullptr;
				if (auto* node = bone->AsNode()) {
					for (auto& child : node->GetChildren()) {
						if (child && Same(child.get(), a_chain, prefix)) {
							next = child.get();
							break;
						}
					}
				}
				bone = next;
			}
			return chain;
		}

		const RE::NiMatrix3& RestOf(RE::NiAVObject* a_bone)
		{
			auto [it, inserted] = s_rest.try_emplace(a_bone);
			if (inserted) {
				it->second = { RE::NiPointer<RE::NiAVObject>(a_bone), a_bone->local.rotate };
			}
			return it->second.rotate;
		}

		RE::NiMatrix3 Mul(const RE::NiMatrix3& a, const RE::NiMatrix3& b)
		{
			RE::NiMatrix3 r;
			for (int i = 0; i < 3; ++i) {
				for (int j = 0; j < 3; ++j) {
					r.entry[i][j] = a.entry[i][0] * b.entry[0][j] + a.entry[i][1] * b.entry[1][j] + a.entry[i][2] * b.entry[2][j];
				}
			}
			return r;
		}

		// v in the frame m maps to: m^T v (rotation matrices, column vectors as in a NIF)
		std::array<float, 3> MulTransposed(const RE::NiMatrix3& m, const std::array<float, 3>& v)
		{
			std::array<float, 3> r{};
			for (int i = 0; i < 3; ++i) {
				r[i] = m.entry[0][i] * v[0] + m.entry[1][i] * v[1] + m.entry[2][i] * v[2];
			}
			return r;
		}

		RE::NiMatrix3 AxisRotation(const std::array<float, 3>& a, float r)
		{
			const float   x = a[0], y = a[1], z = a[2];
			const float   c = std::cos(r), s = std::sin(r), t = 1.0f - c;
			RE::NiMatrix3 m;
			m.entry[0][0] = t * x * x + c, m.entry[0][1] = t * x * y - s * z, m.entry[0][2] = t * x * z + s * y;
			m.entry[1][0] = t * x * y + s * z, m.entry[1][1] = t * y * y + c, m.entry[1][2] = t * y * z - s * x;
			m.entry[2][0] = t * x * z - s * y, m.entry[2][1] = t * y * z + s * x, m.entry[2][2] = t * z * z + c;
			return m;
		}

		// Turns the bones of a chain, with an angle per bone (degrees;
		// bones past the list stay as they were made). The axes are fixed in the frame the chain hangs on.
		void PoseChain(const Chain& a_chain, const std::vector<Definitions::BoneAngle>& a_angles, const std::array<float, 3>& a_sideAxis,
			const std::array<float, 3>& a_upAxis)
		{
			RE::NiMatrix3 toAnchor;  // identity
			for (std::size_t i = 0; i < a_chain.bones.size(); ++i) {
				auto*       bone  = a_chain.bones[i].get();
				const auto  rest  = RestOf(bone);
				toAnchor          = Mul(toAnchor, rest);  // unbent: the anchor's axes as this bone sees them
				const float side  = i < a_angles.size() ? a_angles[i].side : 0.0f;
				const float up    = i < a_angles.size() ? a_angles[i].up : 0.0f;
				const float angle = std::hypot(side, up);
				if (angle < 1e-3f) {
					bone->local.rotate = rest;
					continue;
				}
				std::array<float, 3> axis{};
				float                len = 0.0f;
				for (int k = 0; k < 3; ++k) {
					axis[k] = side * a_sideAxis[k] + up * a_upAxis[k];
					len += axis[k] * axis[k];
				}
				len = std::sqrt(len);
				if (len < 1e-6f) {
					bone->local.rotate = rest;
					continue;
				}
				for (auto& v : axis) {
					v /= len;
				}
				bone->local.rotate = Mul(rest, AxisRotation(MulTransposed(toAnchor, axis), angle * 3.14159265f / 180.0f));
			}
			if (!a_chain.bones.empty()) {
				RE::NiUpdateData update;
				a_chain.bones.front()->Update(update);  // seen at once where the physics does not write the bone
			}
		}

		// "bonePose": the first "bones" bones share the chain's angle, "perBone" adds its own
		void Pose(const std::vector<Chain>& a_chains, const Definitions::BonePose& a_pose)
		{
			for (const auto& chain : a_chains) {
				const bool bend = a_pose.set && (a_pose.only.empty() || (!chain.names.empty() &&
					std::ranges::find(a_pose.only, chain.names.front()) != a_pose.only.end()));
				std::vector<Definitions::BoneAngle> angles(chain.bones.size());
				for (std::size_t i = 0; bend && i < chain.bones.size(); ++i) {
					if (static_cast<int>(i) < a_pose.bones) {
						angles[i].side += a_pose.side / static_cast<float>(a_pose.bones);
						angles[i].up += a_pose.up / static_cast<float>(a_pose.bones);
					}
					if (const auto it = std::ranges::find(a_pose.perBone, chain.names[i], &std::pair<std::string, Definitions::BoneAngle>::first);
						it != a_pose.perBone.end()) {
						angles[i].side += it->second.side;
						angles[i].up += it->second.up;
					}
				}
				PoseChain(chain, angles, a_pose.sideAxis, a_pose.upAxis);
			}
		}

		void GiveBack(Tracked& a_tracked)
		{
			Pose(a_tracked.chains, {});
			for (const auto& chain : a_tracked.chains) {
				for (const auto& bone : chain.bones) {
					s_rest.erase(bone.get());
				}
			}
		}

		bool TailBenderLoaded()
		{
			if (s_tailBender < 0) {
				s_tailBender = GetModuleHandleW(L"TailBender.dll") ? 1 : 0;
				if (s_tailBender) {
					logger::warn("[BonePose] TailBender.dll is loaded: it bends the same bones, so OMR's \"bonePose\" stays off.");
				}
			}
			return s_tailBender == 1;
		}

		std::string Describe(const Definitions::BonePose& a_pose)
		{
			if (!a_pose.set) {
				return "straight";
			}
			return std::format("side {:.0f}, up {:.0f} over {} bone(s){}{}", a_pose.side, a_pose.up, a_pose.bones,
				a_pose.perBone.empty() ? "" : std::format(", {} bone(s) of their own", a_pose.perBone.size()),
				a_pose.only.empty() ? "" : std::format(", only {} chain(s)", a_pose.only.size()));
		}
	}

	void Update(const std::vector<Want>& a_wants, const std::vector<RE::NiAVObject*>& a_worn, std::vector<Physics::Rebuild>& a_rebuild)
	{
		// taken off, or no longer listed (definition off, reloaded without "bonePose"): its bones get their own pose back
		std::erase_if(s_tracked, [&](Tracked& t) {
			const bool listed = std::ranges::any_of(a_wants, [&](const Want& w) { return w.root == t.root.get(); });
			if (listed) {
				return false;
			}
			if (t.found) {
				GiveBack(t);
				logger::info("[BonePose] {}: {}; its bones have their own pose again", t.what,
					std::ranges::find(a_worn, t.root.get()) == a_worn.end() ? "taken off" : "no longer posed by OMR");
			}
			return true;
		});
		if (a_wants.empty() || TailBenderLoaded()) {
			return;
		}
		for (const auto& want : a_wants) {
			if (!want.root || !want.geometries) {
				continue;
			}
			auto it = std::ranges::find_if(s_tracked, [&](const Tracked& t) { return t.root.get() == want.root; });
			if (it == s_tracked.end()) {
				Tracked t;
				t.root.reset(want.root);
				t.what = std::format("{} / {:08X}", want.armor ? want.armor->GetName() : "?", want.addon ? want.addon->GetFormID() : 0u);
				s_tracked.push_back(std::move(t));
				it = std::prev(s_tracked.end());
			}
			auto&                        tracked = *it;
			const Definitions::BonePose  none{};
			const Definitions::BonePose& wanted  = want.pose ? *want.pose : none;
			const std::string            chainName = want.pose ? want.pose->chain : tracked.chainName;

			// the chains: found once per attach (and again when another chain name is wanted)
			if (!chainName.empty() && (!tracked.found || chainName != tracked.chainName)) {
				if (tracked.found) {
					GiveBack(tracked);
					tracked.chains.clear();
					tracked.found   = false;
					tracked.applied = {};
				}
				if (tracked.ticks++ % kRescanTicks != 0) {
					continue;
				}
				auto roots = Roots(*want.geometries, chainName);
				std::erase_if(roots, [&](const RE::NiAVObject* r) { return Owned(r, &tracked); });
				if (roots.empty()) {
					if (tracked.ticks > kGiveUpTicks && !tracked.logged) {
						tracked.logged = true;
						logger::warn("[BonePose] {}: no bone named '*{}*' in the skin of its shapes; component {} is not posed.",
							tracked.what, chainName, want.component);
					}
					continue;
				}
				tracked.chainName = chainName;
				for (auto* root : roots) {
					tracked.chains.push_back(MakeChain(root, chainName));
				}
				tracked.found = true;
				const auto& first = tracked.chains.front();
				logger::info("[BonePose] {}: {} chain(s) of '{}', the first '{}' with {} bone(s) on '{}'", tracked.what,
					tracked.chains.size(), chainName, first.names.front(), first.bones.size(),
					Name(first.bones.front()->parent));
			}
			if (!tracked.found || wanted == tracked.applied) {
				continue;
			}
			Pose(tracked.chains, wanted);
			logger::info("[BonePose] {}: {} -> {}{}", tracked.what, Describe(tracked.applied), Describe(wanted),
				want.component.empty() ? "" : std::format(" (component {})", want.component));
			tracked.applied = wanted;
			a_rebuild.push_back({ want.root, want.addon, want.armor });
		}
	}

	// ── 0.4.2 Body page: tails OMR finds by itself, without a definition ─────────────────────────────────────────────
	// Worn armour (also the race's skin) and RaceMenu head parts whose shapes are skinned to a chain ("HDT TailBone" by
	// default). The player's pose is kept in User/Tails.json. Read in Faster HDT-SMP 4.1.1's source:
	//  - a bone with mass is moved by the physics (it writes the node's WORLD transform); a held bone (kinematic,
	//    DynamicHDT.TogglePhysics) follows its node, i.e. the LOCAL pose OMR writes: exact, at once, no joint limits;
	//  - a joint's rest pose is the two bones' pose when the system is built, and a build works the world transforms out
	//    from the local ones first (createOrUpdateSystem: skeleton->Update). GR Inari's joints then allow about 6 to 17
	//    degrees around that rest pose, so a bend must be part of the rest pose or sit on held bones.
	// So a tail's pose is: a direction on the first bone and a curl spread over the others (plus single bones' own
	// angles); the first "hold" bones are held in it; the others swing around it once the system has been built again
	// (worn armour: ReloadPhysicsFile through Physics::Rebuild; head parts: ResetPhysics, every system of the actor).
	// While the pose is being changed the whole tail is held, so the shape shows at once; the rebuild follows when the
	// controls rest. Without TogglePhysics (older Faster HDT-SMP) nothing is held and the direction turns the node the
	// chains hang on.
	namespace
	{
		constexpr auto kTailsFile     = "Data/SKSE/Plugins/OpenMeshReplacer/User/Tails.json";
		constexpr int  kBodyScanTicks = 30;  // worn pieces and head parts are looked at again this often
		constexpr int  kRebuildTicks  = 20;  // a changed rest shape is built this long after the last change
		constexpr int  kAfterTicks    = 10;  // after the rebuild was asked for: then the holds are set on the new system
		constexpr int  kRehold        = 60;  // held bones are asked to be held again this often (a rebuild or reset lets go)
		constexpr int  kMaxHold       = 32;

		struct BodySetting
		{
			float                                                     side = 0.0f;      // direction: on the first bone
			float                                                     up   = 0.0f;
			float                                                     curlSide = 0.0f;  // curl: spread over the other bones
			float                                                     curlUp   = 0.0f;
			int                                                       hold     = 1;     // bones held in the pose, from the base
			std::vector<std::pair<std::string, Definitions::BoneAngle>> perBone;      // added to the above
			std::array<float, 3>                                      sideAxis{ 0.0f, 0.894427f, 0.447214f };
			std::array<float, 3>                                      upAxis{ -1.0f, 0.0f, 0.0f };
			bool                                                      axesSet = false;  // "axes" in Tails.json: used as written
			bool operator==(const BodySetting&) const = default;
		};

		// what the bones are given: built from a BodySetting for one tail
		struct TailPose
		{
			std::vector<std::vector<Definitions::BoneAngle>> angles;  // per chain, per bone
			int                                              hold = 0;  // bones held, from the base (0: none)
			float                                            anchorSide = 0.0f;  // without TogglePhysics: the direction, on
			float                                            anchorUp   = 0.0f;  // the node the chains hang on
			std::array<float, 3>                             sideAxis{ 0.0f, 0.894427f, 0.447214f };
			std::array<float, 3>                             upAxis{ -1.0f, 0.0f, 0.0f };
			bool operator==(const TailPose&) const = default;
		};

		struct BodyTail
		{
			std::string                   key;
			std::string                   label;
			std::string                   kind;  // "armor" (worn, or the race's skin) | "headPart" (RaceMenu)
			RE::NiPointer<RE::NiAVObject> source;  // armour: its part clone; head part: its first shape
			RE::TESObjectARMA*            addon = nullptr;
			RE::TESObjectARMO*            armor = nullptr;
			RE::NiPointer<RE::NiAVObject> anchor;
			std::vector<Chain>            chains;
			TailPose                      applied;   // what the bones' local pose is now
			bool                          posed = false;  // applied was written once
			std::vector<std::vector<Definitions::BoneAngle>> built;  // the angles the physics' joints were last built around
			RE::NiMatrix3                 written;   // the anchor's rotation as OMR left it
			std::array<float, 3>          sideAxis{ 0.0f, 0.894427f, 0.447214f };  // worked out from the tail's direction (Reconcile)
			int                           rebuildAt = -1;  // the rest shape changed: built again at this tick (s_bodyTicks)
			int                           holdAt    = -1;  // after a rebuild: the holds are set at this tick
			int                           heldCount = 0;   // bones per chain asked to be held (-1: to be asked again)
			bool                          allHeld   = false;  // the whole tail is held while its rest shape waits for a rebuild
			bool                          told      = false;
		};

		struct Found
		{
			std::string                                          key;
			std::string                                          label;
			std::string                                          kind;
			RE::NiAVObject*                                      source = nullptr;
			RE::TESObjectARMA*                                   addon  = nullptr;
			RE::TESObjectARMO*                                   armor  = nullptr;
			RE::NiAVObject*                                      anchor = nullptr;
			std::vector<std::pair<RE::NiAVObject*, std::string>> roots;  // chain root, the chain name that found it
			std::vector<std::string>                             shapes;
		};

		std::vector<BodyTail>              s_body;
		std::map<std::string, BodySetting> s_bodySettings;
		std::vector<std::string>           s_bodyChains{ "HDT TailBone" };
		bool                               s_bodyLoaded = false;
		int                                s_bodyTicks  = 0;

		bool SameRotate(const RE::NiMatrix3& a, const RE::NiMatrix3& b)
		{
			for (int i = 0; i < 3; ++i) {
				for (int j = 0; j < 3; ++j) {
					if (a.entry[i][j] != b.entry[i][j]) {
						return false;
					}
				}
			}
			return true;
		}

		// Left / right for a whole tail: across the tail and across the up / down axis. The tail's direction is where its
		// chains end, from the bones' own (unbent) local transforms, in the frame of the node they hang on; the result has
		// TailBender's sign (its default axis is this for a tail pointing (0, 0.447, -0.894)).
		std::array<float, 3> SideAxis(const std::vector<Chain>& a_chains, const std::array<float, 3>& a_up)
		{
			std::array<float, 3> d{};
			for (const auto& chain : a_chains) {
				std::array<float, 3> p{};
				for (std::size_t i = chain.bones.size(); i-- > 0;) {
					auto*       bone = chain.bones[i].get();
					const auto& r    = RestOf(bone);
					const auto& t    = bone->local.translate;
					std::array<float, 3> q{ t.x, t.y, t.z };
					for (int k = 0; k < 3; ++k) {
						q[k] += r.entry[k][0] * p[0] + r.entry[k][1] * p[1] + r.entry[k][2] * p[2];
					}
					p = q;
				}
				const float len = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
				if (len > 1e-4f) {
					for (int k = 0; k < 3; ++k) {
						d[k] += p[k] / len;
					}
				}
			}
			std::array<float, 3> s{ d[1] * a_up[2] - d[2] * a_up[1], d[2] * a_up[0] - d[0] * a_up[2], d[0] * a_up[1] - d[1] * a_up[0] };
			const float          len = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
			if (len < 1e-4f) {
				return { 0.0f, 0.894427f, 0.447214f };  // along the up / down axis: TailBender's
			}
			return { s[0] / len, s[1] / len, s[2] / len };
		}

		std::string FormKey(const RE::TESForm* a_form)
		{
			if (!a_form) {
				return "?";
			}
			const auto* file = a_form->GetFile(0);
			const auto  id   = a_form->GetFormID();
			if (!file) {
				return std::format("{:08X}", id);
			}
			return std::format("{}|{:X}", file->fileName, file->IsLight() ? (id & 0xFFF) : (id & 0xFFFFFF));
		}

		float Number(const nlohmann::json& a_value)
		{
			if (a_value.is_number()) {
				return a_value.get<float>();
			}
			if (a_value.is_string()) {
				try {
					return std::stof(a_value.get<std::string>());
				} catch (...) {
				}
			}
			return 0.0f;
		}

		bool ReadAxis(const nlohmann::json& a_axes, const char* a_key, std::array<float, 3>& a_out)
		{
			const auto v = a_axes.find(a_key);
			if (v == a_axes.end() || !v->is_array() || v->size() != 3) {
				return false;
			}
			const std::array<float, 3> in{ Number((*v)[0]), Number((*v)[1]), Number((*v)[2]) };
			const float                len = std::sqrt(in[0] * in[0] + in[1] * in[1] + in[2] * in[2]);
			if (len < 1e-4f) {
				return false;
			}
			a_out = { in[0] / len, in[1] / len, in[2] / len };
			return true;
		}

		void LoadBody()
		{
			if (s_bodyLoaded) {
				return;
			}
			s_bodyLoaded = true;
			std::ifstream in(kTailsFile);
			if (!in) {
				return;
			}
			try {
				const auto j = nlohmann::json::parse(in, nullptr, true, true);  // comments allowed
				if (const auto c = j.find("chains"); c != j.end() && c->is_array()) {
					std::vector<std::string> chains;
					for (const auto& v : *c) {
						if (v.is_string() && !v.get<std::string>().empty()) {
							chains.push_back(v.get<std::string>());
						}
					}
					if (!chains.empty()) {
						s_bodyChains = std::move(chains);
					}
				}
				const auto tails = j.value("tails", nlohmann::json::object());  // kept: items() refers to it
				for (const auto& [key, t] : tails.items()) {
					if (!t.is_object()) {
						continue;
					}
					BodySetting s;
					s.side = Number(t.value("side", nlohmann::json(0)));
					s.up   = Number(t.value("up", nlohmann::json(0)));
					if (const auto curl = t.value("curl", nlohmann::json::object()); curl.is_object()) {
						s.curlSide = Number(curl.value("side", nlohmann::json(0)));
						s.curlUp   = Number(curl.value("up", nlohmann::json(0)));
					}
					s.hold = std::clamp(static_cast<int>(Number(t.value("hold", nlohmann::json(1)))), 0, kMaxHold);
					const auto perBone = t.value("perBone", nlohmann::json::object());
					for (const auto& [bone, a] : perBone.items()) {
						if (a.is_object()) {
							s.perBone.emplace_back(bone, Definitions::BoneAngle{ Number(a.value("side", nlohmann::json(0))), Number(a.value("up", nlohmann::json(0))) });
						}
					}
					const auto axes = t.value("axes", nlohmann::json::object());
					s.axesSet = ReadAxis(axes, "side", s.sideAxis) | ReadAxis(axes, "up", s.upAxis);
					s_bodySettings[key] = std::move(s);
				}
				logger::info("[BonePose] {}: {} tail(s), chains {}", kTailsFile, s_bodySettings.size(), nlohmann::json(s_bodyChains).dump());
			} catch (const std::exception& e) {
				logger::warn("[BonePose] {}: not read ({}); tails start straight.", kTailsFile, e.what());
			}
		}

		bool SaveBody()
		{
			auto j        = nlohmann::json::object();
			j["omrTails"] = 1;
			j["chains"]   = s_bodyChains;
			auto& tails   = j["tails"] = nlohmann::json::object();
			const BodySetting defaults{};
			for (const auto& [key, s] : s_bodySettings) {
				auto& t = tails[key] = nlohmann::json::object();
				if (const auto it = std::ranges::find_if(s_body, [&](const BodyTail& b) { return b.key == key; }); it != s_body.end()) {
					t["label"] = it->label;
				}
				t["side"] = s.side;
				t["up"]   = s.up;
				t["curl"] = { { "side", s.curlSide }, { "up", s.curlUp } };
				t["hold"] = s.hold;
				if (!s.perBone.empty()) {
					auto& p = t["perBone"] = nlohmann::json::object();
					for (const auto& [bone, a] : s.perBone) {
						p[bone] = { { "side", a.side }, { "up", a.up } };
					}
				}
				if (s.axesSet) {
					t["axes"] = { { "side", s.sideAxis }, { "up", s.upAxis } };
				}
			}
			std::error_code ec;
			std::filesystem::create_directories(std::filesystem::path(kTailsFile).parent_path(), ec);
			std::ofstream out(kTailsFile, std::ios::trunc);
			if (!out) {
				logger::warn("[BonePose] {}: could not be written.", kTailsFile);
				return false;
			}
			out << j.dump(2);
			return static_cast<bool>(out);
		}

		std::string Join(const std::vector<std::string>& a_list, std::string_view a_with)
		{
			std::string out;
			for (const auto& s : a_list) {
				if (!out.empty()) {
					out += a_with;
				}
				out += s;
			}
			return out;
		}

		std::vector<Found> Scan(RE::Actor* a_actor, const std::vector<RE::NiAVObject*>& a_posed)
		{
			std::vector<Found> found;
			const auto add = [&](const Found& a_base, RE::NiAVObject* a_root, const std::string& a_chain, const std::string& a_shape) {
				RE::NiAVObject* anchor = a_root ? a_root->parent : nullptr;
				if (!anchor || Owned(a_root, nullptr)) {
					return;
				}
				// one tail per piece and node the chains hang on (a worn tail and a RaceMenu tail hang on the same node)
				auto it = std::ranges::find_if(found, [&](const Found& f) {
					return f.anchor == anchor && f.kind == a_base.kind && (a_base.kind != "armor" || f.source == a_base.source);
				});
				if (it == found.end()) {
					found.push_back(a_base);
					it         = std::prev(found.end());
					it->anchor = anchor;
				}
				if (std::ranges::none_of(it->roots, [&](const auto& r) { return r.first == a_root; })) {
					it->roots.emplace_back(a_root, a_chain);
				}
				if (!a_shape.empty() && std::ranges::find(it->shapes, a_shape) == it->shapes.end()) {
					it->shapes.push_back(a_shape);
				}
			};

			// worn armour, the race's skin included (third person)
			if (const auto& biped = a_actor->GetBiped(false)) {
				std::vector<RE::NiAVObject*> seen;
				for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal; ++slot) {
					auto& object = biped->objects[slot];
					if (!object.item || !object.partClone) {
						continue;
					}
					auto* root = object.partClone.get();
					if (std::ranges::find(seen, root) != seen.end() || std::ranges::find(a_posed, root) != a_posed.end()) {
						continue;
					}
					seen.push_back(root);
					std::vector<RE::BSGeometry*> geometries;
					RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geometry) {
						geometries.push_back(a_geometry);
						return RE::BSVisit::BSVisitControl::kContinue;
					});
					auto*       armor = object.item->As<RE::TESObjectARMO>();
					const char* name  = armor ? armor->GetName() : nullptr;
					Found       base;
					base.key    = "armor:" + FormKey(armor ? static_cast<const RE::TESForm*>(armor) : object.item);
					base.label  = name && *name ? std::string(name) : base.key;
					base.kind   = "armor";
					base.source = root;
					base.addon  = object.addon;
					base.armor  = armor;
					for (const auto& chain : s_bodyChains) {
						for (auto* r : Roots(geometries, chain)) {
							add(base, r, chain, {});
						}
					}
				}
			}

			// RaceMenu head parts (the face node's shapes; each is named after its head part)
			if (auto* face = a_actor->GetFaceNodeSkinned()) {
				const std::size_t first = found.size();
				RE::BSVisit::TraverseScenegraphGeometries(face, [&](RE::BSGeometry* a_geometry) {
					const std::string shape(Name(a_geometry));
					Found             base;
					base.kind   = "headPart";
					base.source = a_geometry;
					for (const auto& chain : s_bodyChains) {
						for (auto* r : Roots({ a_geometry }, chain)) {
							add(base, r, chain, shape);
						}
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
				for (std::size_t i = first; i < found.size(); ++i) {
					auto& f = found[i];
					std::ranges::sort(f.shapes);
					f.key   = "headPart:" + Join(f.shapes, "+");
					f.label = "RaceMenu: " + Join(f.shapes, ", ");
				}
			}
			return found;
		}

		// the names Faster HDT-SMP knows the bones by (the nodes' own names): bones [a_from, a_to) of every chain
		std::vector<std::string> BoneNames(const BodyTail& a_tail, std::size_t a_from, std::size_t a_to)
		{
			std::vector<std::string> names;
			for (const auto& chain : a_tail.chains) {
				for (std::size_t i = a_from; i < a_to && i < chain.bones.size(); ++i) {
					names.emplace_back(Name(chain.bones[i].get()));
				}
			}
			return names;
		}

		// held (a_on = false) or moved by the physics again; true also when there is no such bone
		bool Hold(const BodyTail& a_tail, std::size_t a_from, std::size_t a_to, bool a_on)
		{
			const auto names = BoneNames(a_tail, a_from, a_to);
			return names.empty() || Physics::Toggle(RE::PlayerCharacter::GetSingleton(), names, a_on);
		}

		std::size_t Longest(const BodyTail& a_tail)
		{
			std::size_t longest = 0;
			for (const auto& chain : a_tail.chains) {
				longest = (std::max)(longest, chain.bones.size());  // in brackets: Windows.h's max macro is defined here
			}
			return longest;
		}

		void GiveBackBody(BodyTail& a_tail)
		{
			if (a_tail.heldCount != 0 || a_tail.allHeld) {
				Hold(a_tail, 0, kMaxChain, true);  // the physics again
			}
			Pose(a_tail.chains, {});
			for (const auto& chain : a_tail.chains) {
				for (const auto& bone : chain.bones) {
					s_rest.erase(bone.get());
				}
			}
			if (auto* anchor = a_tail.anchor.get()) {
				if (const auto it = s_rest.find(anchor); it != s_rest.end()) {
					anchor->local.rotate = it->second.rotate;
					s_rest.erase(it);
				}
				RE::NiUpdateData update;
				anchor->Update(update);
			}
		}

		bool Bent(const Definitions::BoneAngle& a_angle) { return a_angle.side != 0.0f || a_angle.up != 0.0f; }

		// the direction on the first bone, the curl in equal parts on the others, single bones' own angles on top
		TailPose Build(const BodyTail& a_tail, const BodySetting& a_s, bool a_canHold)
		{
			TailPose pose;
			pose.sideAxis = a_s.axesSet ? a_s.sideAxis : a_tail.sideAxis;  // left / right: across the tail (along it would twist)
			pose.upAxis   = a_s.upAxis;
			bool any      = false;
			for (const auto& chain : a_tail.chains) {
				const std::size_t                   n = chain.bones.size();
				std::vector<Definitions::BoneAngle> angles(n);
				for (std::size_t i = 0; i < n; ++i) {
					if (i == 0) {
						if (a_canHold) {
							angles[i] = { a_s.side, a_s.up };
						}
					} else {
						angles[i] = { a_s.curlSide / static_cast<float>(n - 1), a_s.curlUp / static_cast<float>(n - 1) };
					}
					if (const auto it = std::ranges::find(a_s.perBone, chain.names[i], &std::pair<std::string, Definitions::BoneAngle>::first);
						it != a_s.perBone.end()) {
						angles[i].side += it->second.side;
						angles[i].up += it->second.up;
					}
					any = any || Bent(angles[i]);
				}
				pose.angles.push_back(std::move(angles));
			}
			if (!a_canHold) {
				pose.anchorSide = a_s.side;
				pose.anchorUp   = a_s.up;
			}
			pose.hold = (a_canHold && any) ? std::clamp(a_s.hold, 0, static_cast<int>(Longest(a_tail))) : 0;
			return pose;
		}

		// A swinging bone's joint rests where the bone's local pose was when its system was built: such a bone whose angle
		// is not the built one needs the system built again. Held bones need nothing.
		bool NeedsRebuild(const BodyTail& a_tail)
		{
			for (std::size_t c = 0; c < a_tail.applied.angles.size(); ++c) {
				const auto& angles = a_tail.applied.angles[c];
				for (std::size_t i = static_cast<std::size_t>((std::max)(a_tail.applied.hold, 0)); i < angles.size(); ++i) {
					const Definitions::BoneAngle built = (c < a_tail.built.size() && i < a_tail.built[c].size()) ? a_tail.built[c][i] :
					                                                                                             Definitions::BoneAngle{};
					if (!(angles[i] == built)) {
						return true;
					}
				}
			}
			return false;
		}

		std::string DescribeBody(const BodySetting& a_s)
		{
			return std::format("direction side {:.0f} up {:.0f}, curl side {:.0f} up {:.0f}, {} bone(s) held{}", a_s.side, a_s.up,
				a_s.curlSide, a_s.curlUp, a_s.hold,
				a_s.perBone.empty() ? "" : std::format(", {} bone(s) with their own angles", a_s.perBone.size()));
		}

		// a_log: the tick / a saved change (not every step of a control)
		void ApplyBodyTail(BodyTail& a_tail, bool a_log)
		{
			auto* anchor = a_tail.anchor.get();
			if (!anchor) {
				return;
			}
			const auto        it      = s_bodySettings.find(a_tail.key);
			const BodySetting setting = it != s_bodySettings.end() ? it->second : BodySetting{};
			const bool        canHold = Physics::CanToggle();
			TailPose          wanted  = Build(a_tail, setting, canHold);
			const bool        atAnchor = wanted.anchorSide != 0.0f || wanted.anchorUp != 0.0f;
			if (a_tail.posed && wanted == a_tail.applied) {
				// something else turned the anchor back (an animation?): written again, quietly
				if (atAnchor && !SameRotate(anchor->local.rotate, a_tail.written)) {
					anchor->local.rotate = a_tail.written;
				}
				return;
			}
			// without TogglePhysics: the direction on the node the chains hang on (the physics follows that node)
			const auto    rest   = RestOf(anchor);
			RE::NiMatrix3 rotate = rest;
			if (atAnchor) {
				std::array<float, 3> axis{};
				float                len = 0.0f;
				for (int k = 0; k < 3; ++k) {
					axis[k] = wanted.anchorSide * wanted.sideAxis[k] + wanted.anchorUp * wanted.upAxis[k];
					len += axis[k] * axis[k];
				}
				len = std::sqrt(len);
				if (len >= 1e-6f) {
					for (auto& v : axis) {
						v /= len;
					}
					rotate = Mul(rest, AxisRotation(axis, std::hypot(wanted.anchorSide, wanted.anchorUp) * 3.14159265f / 180.0f));
				}
			}
			anchor->local.rotate = rotate;
			a_tail.written       = rotate;
			for (std::size_t c = 0; c < a_tail.chains.size() && c < wanted.angles.size(); ++c) {
				PoseChain(a_tail.chains[c], wanted.angles[c], wanted.sideAxis, wanted.upAxis);
			}
			RE::NiUpdateData update;
			anchor->Update(update);

			const bool first = !a_tail.posed;
			a_tail.applied   = std::move(wanted);
			a_tail.posed     = true;
			if (NeedsRebuild(a_tail)) {
				a_tail.rebuildAt = s_bodyTicks + kRebuildTicks;  // once the controls rest, not on every step
				a_tail.holdAt    = -1;
				if (canHold && !a_tail.allHeld) {
					// meanwhile the whole tail follows its nodes: the shape shows at once, and the new system starts in it
					a_tail.allHeld = Hold(a_tail, 0, kMaxChain, false);
				}
			} else if (a_tail.rebuildAt >= 0) {
				a_tail.rebuildAt = -1;  // back at the shape the joints were built around
				a_tail.heldCount = -1;  // the holds are set again
			}
			if (a_log && !(first && it == s_bodySettings.end())) {
				logger::info("[BonePose] Body: {}: {}{}", a_tail.label, DescribeBody(setting),
					canHold ? "" : " (nothing can be held: direction on the node the tail hangs on)");
			}
		}

		void Reconcile(RE::Actor* a_actor, const std::vector<RE::NiAVObject*>& a_posed)
		{
			auto found = Scan(a_actor, a_posed);
			const auto same = [](const BodyTail& t, const Found& f) {
				if (f.anchor != t.anchor.get() || f.key != t.key || f.roots.size() != t.chains.size()) {
					return false;
				}
				return std::ranges::all_of(f.roots, [&](const auto& r) {
					return std::ranges::any_of(t.chains, [&](const Chain& c) { return !c.bones.empty() && c.bones.front().get() == r.first; });
				});
			};
			std::erase_if(s_body, [&](BodyTail& t) {
				if (std::ranges::any_of(found, [&](const Found& f) { return same(t, f); })) {
					return false;
				}
				GiveBackBody(t);
				logger::info("[BonePose] Body: {}: gone (taken off, changed or re-attached)", t.label);
				return true;
			});
			for (auto& f : found) {
				if (std::ranges::any_of(s_body, [&](const BodyTail& t) { return same(t, f); })) {
					continue;
				}
				BodyTail t;
				t.key   = f.key;
				t.label = f.label;
				t.kind  = f.kind;
				t.source.reset(f.source);
				t.addon = f.addon;
				t.armor = f.armor;
				t.anchor.reset(f.anchor);
				t.written = f.anchor->local.rotate;
				for (const auto& [root, chain] : f.roots) {
					t.chains.push_back(MakeChain(root, chain));
				}
				t.sideAxis = SideAxis(t.chains, { -1.0f, 0.0f, 0.0f });
				logger::info("[BonePose] Body: {} ({}): {} chain(s) on '{}', the first '{}' with {} bone(s); left / right axis ({:.2f}, {:.2f}, {:.2f})",
					t.label, t.kind, t.chains.size(), Name(f.anchor), t.chains.front().names.front(), t.chains.front().bones.size(),
					t.sideAxis[0], t.sideAxis[1], t.sideAxis[2]);
				s_body.push_back(std::move(t));
			}
		}
	}

	void UpdateBody(RE::Actor* a_actor, const std::vector<RE::NiAVObject*>& a_posed, std::vector<Physics::Rebuild>& a_rebuild)
	{
		if (!a_actor || TailBenderLoaded()) {
			return;
		}
		LoadBody();
		// a piece a definition now poses itself ("bonePose") is handed over at once
		std::erase_if(s_body, [&](BodyTail& t) {
			if (t.kind == "armor" && std::ranges::find(a_posed, t.source.get()) != a_posed.end()) {
				GiveBackBody(t);
				return true;
			}
			return false;
		});
		if (s_bodyTicks++ % kBodyScanTicks == 0) {
			Reconcile(a_actor, a_posed);
		}
		const bool canHold = Physics::CanToggle();
		bool       reset   = false;  // a soft reset was asked for this tick: every system of the actor loses its holds
		for (auto& t : s_body) {
			ApplyBodyTail(t, true);
			if (t.rebuildAt >= 0) {
				if (s_bodyTicks < t.rebuildAt) {
					continue;
				}
				// the rest shape: the system is built again around the bones' local pose
				t.rebuildAt = -1;
				bool asked  = false;
				if (t.kind == "armor" && t.addon) {
					a_rebuild.push_back({ t.source.get(), t.addon, t.armor });  // logged by Physics
					asked = true;
				} else if (reset || Physics::ResetSoft(a_actor)) {
					asked = reset = true;
					logger::info("[BonePose] Body: {}: physics built again around the new rest shape (soft reset of the player's "
								 "physics; a head part has no reload of its own)", t.label);
				} else if (!t.told) {
					t.told = true;
					logger::warn("[BonePose] Body: {}: its physics cannot be built again here (needs Faster HDT-SMP 4.1's "
								 "DynamicHDT.ResetPhysics): only held bones keep the pose, the others swing around their own shape.", t.label);
				}
				if (asked) {
					t.built = t.applied.angles;
				}
				t.holdAt = s_bodyTicks + kAfterTicks;
				continue;
			}
			if (t.holdAt >= 0) {
				if (s_bodyTicks < t.holdAt) {
					continue;
				}
				if (t.kind == "armor" && Physics::Pending(t.source.get())) {
					t.holdAt = s_bodyTicks + kAfterTicks;  // the reload has not gone out yet (Faster HDT-SMP is asked for its file first)
					continue;
				}
				t.holdAt    = -1;
				t.heldCount = -1;
			}
			if (!canHold) {
				continue;
			}
			const int want = t.applied.hold;
			if (t.heldCount != want || t.allHeld) {
				// the new system has every bone swinging; so does a tail whose rebuild did not happen, once this went out
				bool ok = true;
				if (t.allHeld || t.heldCount < 0 || t.heldCount > want) {
					ok = Hold(t, static_cast<std::size_t>(want), kMaxChain, true);
				}
				if (want > 0) {
					ok = Hold(t, 0, static_cast<std::size_t>(want), false) && ok;
				}
				if (ok) {
					if (t.heldCount != want && t.heldCount >= 0) {
						logger::info("[BonePose] Body: {}: {} bone(s) of each chain held, the others swing", t.label, want);
					}
					t.heldCount = want;
					t.allHeld   = false;
				}
			} else if (want > 0 && s_bodyTicks % kRehold == 0) {
				Hold(t, 0, static_cast<std::size_t>(want), false);  // again: "smp reset", an equip or a reload lets go
			}
		}
		if (reset) {
			for (auto& t : s_body) {
				if (t.rebuildAt < 0 && t.holdAt < 0) {
					t.holdAt = s_bodyTicks + kAfterTicks;
				}
			}
		}
	}

	nlohmann::json BodyState()
	{
		LoadBody();
		auto j     = nlohmann::json::object();
		j["off"]   = TailBenderLoaded() ? "TailBender.dll is loaded: it bends the same bones, so OMR leaves tails alone." : "";
		j["file"]  = kTailsFile;
		j["chains"] = s_bodyChains;
		j["canHold"] = Physics::CanToggle();
		auto& list = j["tails"] = nlohmann::json::array();
		for (const auto& t : s_body) {
			const auto        it = s_bodySettings.find(t.key);
			const BodySetting s  = it != s_bodySettings.end() ? it->second : BodySetting{};
			auto              o  = nlohmann::json::object();
			o["key"]      = t.key;
			o["label"]    = t.label;
			o["kind"]     = t.kind;
			o["anchor"]   = std::string(Name(t.anchor.get()));
			// how the swinging part gets its rest shape: "reload" (this addon), "reset" (all of the player's physics), ""
			o["rebuild"]  = (t.kind == "armor" && t.addon) ? "reload" : Physics::CanReset() ? "reset" : "";
			o["saved"]    = it != s_bodySettings.end();
			o["side"]     = s.side;
			o["up"]       = s.up;
			o["curlSide"] = s.curlSide;
			o["curlUp"]   = s.curlUp;
			o["hold"]     = s.hold;
			o["bones"]    = Longest(t);
			auto& p       = o["perBone"] = nlohmann::json::object();
			for (const auto& [bone, a] : s.perBone) {
				p[bone] = { { "side", a.side }, { "up", a.up } };
			}
			auto& chains = o["chains"] = nlohmann::json::array();
			for (const auto& c : t.chains) {
				chains.push_back(c.names);
			}
			list.push_back(std::move(o));
		}
		return j;
	}

	nlohmann::json ApplyBody(const nlohmann::json& a_command)
	{
		LoadBody();
		const auto cmd   = a_command.value("cmd", std::string());
		const auto key   = a_command.value("key", std::string());
		auto       reply = nlohmann::json::object();
		reply["type"]    = "tail";
		reply["key"]     = key;
		if (key.empty()) {
			reply["ok"] = false;
			return reply;
		}
		const auto angle = [](const nlohmann::json& a_value) { return std::clamp(Number(a_value), -180.0f, 180.0f); };
		const auto set   = [&](BodySetting& a_s, const std::string& a_field, const nlohmann::json& a_value) {
			if (a_field == "side") {
				a_s.side = angle(a_value);
			} else if (a_field == "up") {
				a_s.up = angle(a_value);
			} else if (a_field == "curlSide") {
				a_s.curlSide = angle(a_value);
			} else if (a_field == "curlUp") {
				a_s.curlUp = angle(a_value);
			} else if (a_field == "hold") {
				a_s.hold = std::clamp(static_cast<int>(std::lround(Number(a_value))), 0, kMaxHold);
			}
		};
		if (cmd == "tailReset") {
			s_bodySettings.erase(key);
		} else if (cmd == "tail") {
			// one value ("field", "value") or several at once ("set": { field: value }; a pad moves two)
			auto& s = s_bodySettings[key];
			if (const auto f = a_command.find("field"); f != a_command.end() && f->is_string()) {
				set(s, f->get<std::string>(), a_command.value("value", nlohmann::json(0)));
			}
			if (const auto several = a_command.find("set"); several != a_command.end() && several->is_object()) {
				for (const auto& [field, value] : several->items()) {
					set(s, field, value);
				}
			}
		} else if (cmd == "tailBone") {
			auto&      s     = s_bodySettings[key];
			const auto bone  = a_command.value("bone", std::string());
			const auto field = a_command.value("field", std::string());
			auto       it    = std::ranges::find(s.perBone, bone, &std::pair<std::string, Definitions::BoneAngle>::first);
			if (it == s.perBone.end()) {
				s.perBone.emplace_back(bone, Definitions::BoneAngle{});
				it = std::prev(s.perBone.end());
			}
			(field == "up" ? it->second.up : it->second.side) = angle(a_command.value("value", nlohmann::json(0)));
			if (it->second.side == 0.0f && it->second.up == 0.0f) {
				s.perBone.erase(it);
			}
		}
		const bool save = a_command.value("save", true);
		for (auto& t : s_body) {
			if (t.key == key) {
				ApplyBodyTail(t, save);  // at once, also while the game is paused; holds and rebuilds follow in the tick
			}
		}
		reply["ok"] = true;
		if (save) {
			reply["saved"] = SaveBody();
		}
		return reply;
	}

	void Reset()
	{
		s_tracked.clear();
		s_rest.clear();
		s_body.clear();
		s_bodyTicks = 0;
	}
}
