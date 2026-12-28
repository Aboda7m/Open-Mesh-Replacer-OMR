#include "omr/SkinRestore.h"
#include "omr/HairCover.h"
#include "omr/Compat.h"

#include "omr/Settings.h"

#include <algorithm>
#include <format>
#include <string>
#include <unordered_map>
#include <vector>

namespace OMR::SkinRestore
{
	namespace
	{
		using Feature = RE::BSShaderMaterial::Feature;

		struct PartitionRecord
		{
			RE::NiPointer<RE::BSGeometry> geometry;
			std::uint16_t                 slot = 0;
		};

		struct Attached
		{
			RE::NiPointer<RE::NiAVObject> clone;
			RE::NiPointer<RE::NiNode>     parent;
		};

		struct SkinCulled
		{
			RE::NiPointer<RE::NiAVObject> shape;
			RE::NiAVObject*               root = nullptr;  // the piece it belongs to
		};

		// 0.4.5: everything this file changed, per actor (until 0.4.4 there was one set: the player's). The functions
		// below work on S, the state of the actor the public function was called for (main thread only).
		struct State
		{
			std::vector<PartitionRecord>               partitions;  // partitions this file switched on
			std::vector<RE::NiPointer<RE::NiAVObject>> unculled;    // face node / head shapes this file un-culled
			std::vector<SkinCulled>                    skinCulled;  // armor skin shapes replaced by the race skin
			RE::NiColor                                tint{ 1.0f, 1.0f, 1.0f };
			bool                                       haveTint = false;
			bool                                       partsCovered = false;  // CoverAttached switched parts off
			std::uint32_t                              reshows  = 0;      // partitions someone else switched off again
			bool                                       reported = false;
			std::unordered_map<RE::FormID, Attached>   attached;          // skin addon form id -> attached model
			std::vector<RE::NiPointer<RE::NiAVObject>> hairCulled;        // hair culled by SetHair(kHide)
			std::vector<RE::NiPointer<RE::NiAVObject>> hairShown;         // hair / face chain un-culled by SetHair(kShow)
			std::vector<PartitionRecord>               hairParts;         // hair partitions switched on by SetHair(kShow)
			std::uint32_t                              hairFights = 0;
			Hair                                       hairMode   = Hair::kGame;  // OMR's hair decision
			Hair                                       hairLast   = Hair::kGame;  // the last decision that was logged
			std::vector<RE::NiAVObject*>               hairNodes;         // hair objects / shapes while OMR decides
		};
		constexpr RE::FormID                  kPlayerID = 0x14;
		std::unordered_map<RE::FormID, State> s_states;      // by the actor's form id
		State*                                S = nullptr;   // set by Select
		void Select(const RE::Actor* a_actor) { S = &s_states[a_actor ? a_actor->GetFormID() : kPlayerID]; }

		std::unordered_map<std::string, RE::NiPointer<RE::NiNode>> s_models;  // loaded skin models (path -> template)
		std::unordered_map<RE::NiAVObject*, bool>            s_compatible;  // piece root -> its body can be replaced

		// While OMR decides the hair, the head / face restore must not touch hair nodes (it would un-cull a hidden hair,
		// and later cull it again for good as if the engine had culled it).
		bool HairManaged(const RE::NiAVObject* a_object)
		{
			return S->hairMode != Hair::kGame && std::ranges::find(S->hairNodes, a_object) != S->hairNodes.end();
		}

		// slot bits of slots 30 (head), 31 (hair), 41 (long hair), 42 (circlet), 43 (ears)
		constexpr std::uint32_t kHeadSlots = (1u << 0) | (1u << 1) | (1u << 11) | (1u << 12) | (1u << 13);

		// partition / body-part number -> biped slot bit (30..61 -> bit 0..31). 130 / 230 etc. map like 30.
		std::uint32_t SlotBit(std::uint16_t a_partition)
		{
			const int base = a_partition % 100;
			return (base >= 30 && base <= 61) ? (1u << (base - 30)) : 0u;
		}


		RE::BSDismemberSkinInstance* Dismember(RE::BSGeometry* a_geometry)
		{
			auto* skin = a_geometry->GetGeometryRuntimeData().skinInstance.get();
			return skin ? netimmerse_cast<RE::BSDismemberSkinInstance*>(skin) : nullptr;
		}

		// One line per face-node object: what keeps the head hidden (logged once per activation and when it changes).
		void ReportFace(RE::BSFaceGenNiNode* a_face, const char* a_when)
		{
			std::string chain;
			for (RE::NiAVObject* p = a_face; p; p = p->parent) {
				chain += std::format("{}'{}'{}", chain.empty() ? "" : " < ", p->name.c_str(), p->GetAppCulled() ? "[CULLED]" : "");
			}
			logger::info("[SkinRestore] face report ({}): {}", a_when, chain);
			RE::BSVisit::TraverseScenegraphGeometries(a_face, [&](RE::BSGeometry* a_geometry) {
				std::string parts;
				if (auto* dismember = Dismember(a_geometry)) {
					auto& rd = dismember->GetRuntimeData();
					for (std::int32_t i = 0; rd.partitions && i < rd.numPartitions && i < 256; ++i) {
						parts += std::format(" {}{}", rd.partitions[i].slot, rd.partitions[i].editorVisible ? "" : "(off)");
					}
				}
				logger::info("[SkinRestore]   '{}' culled {} parent '{}'{} partitions:{}", a_geometry->name.c_str(),
					a_geometry->GetAppCulled(), a_geometry->parent ? a_geometry->parent->name.c_str() : "",
					a_geometry->parent && a_geometry->parent->GetAppCulled() ? "[CULLED]" : "", parts.empty() ? " none" : parts);
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		void Uncull(RE::NiAVObject* a_object)
		{
			if (!a_object || !a_object->GetAppCulled() || HairManaged(a_object)) {
				return;
			}
			a_object->SetAppCulled(false);
			if (std::ranges::none_of(S->unculled, [&](const auto& o) { return o.get() == a_object; })) {
				S->unculled.emplace_back(a_object);
				logger::info("[SkinRestore] '{}' was culled: shown", a_object->name.c_str());
			}
		}

		// ── head: face-node partitions ──────────────────────────────────────────────────────────────────────────
		void ShowCoveredPartitions(RE::Actor* a_actor, std::uint32_t a_covered)
		{
			auto* face = a_actor->GetFaceNodeSkinned();
			if (!face) {
				if (!S->reported) {
					logger::info("[SkinRestore] no skinned face node on the actor");
					S->reported = true;
				}
				return;
			}
			if (!S->reported) {
				ReportFace(face, "hiding started");
				S->reported = true;
			}
			// the face node and its parents up to (not including) the actor's root
			auto* root = a_actor->Get3D(false);
			for (RE::NiAVObject* p = face; p && p != root; p = p->parent) {
				Uncull(p);
			}
			RE::BSVisit::TraverseScenegraphGeometries(face, [&](RE::BSGeometry* a_geometry) {
				auto* dismember = Dismember(a_geometry);
				if (!dismember || HairManaged(a_geometry)) {  // hair: SetHair decides
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				auto& rd = dismember->GetRuntimeData();
				if (!rd.partitions || rd.numPartitions <= 0 || rd.numPartitions >= 256) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				bool covers = false;
				for (std::int32_t i = 0; i < rd.numPartitions; ++i) {
					covers = covers || (SlotBit(rd.partitions[i].slot) & a_covered);
				}
				if (covers) {
					Uncull(a_geometry);  // a covered head shape may also be culled outright
				}
				for (std::int32_t i = 0; i < rd.numPartitions; ++i) {
					auto&      partition = rd.partitions[i];
					const auto bit       = SlotBit(partition.slot);
					if (partition.editorVisible || !(bit & a_covered)) {
						continue;
					}
					dismember->UpdateDismemberPartion(partition.slot, true);
					partition.editorVisible = true;
					const bool known = std::ranges::any_of(S->partitions, [&](const PartitionRecord& r) {
						return r.geometry.get() == a_geometry && r.slot == partition.slot;
					});
					if (!known) {
						S->partitions.push_back({ RE::NiPointer<RE::BSGeometry>(a_geometry), partition.slot });
						logger::info("[SkinRestore] face shape '{}': partition {} shown", a_geometry->name.c_str(), partition.slot);
					} else if (++S->reshows <= 5) {
						logger::info("[SkinRestore] face shape '{}': partition {} was switched off again by something else; shown "
									 "again ({})",
							a_geometry->name.c_str(), partition.slot, S->reshows);
						if (S->reshows == 1) {
							ReportFace(face, "after the re-hide");
						}
					}
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		// Partitions shown for slots that no hidden piece covers any more (that piece is shown again): switch them back
		// off if a worn piece still covers the slot.
		void RestorePartitionsNotIn(std::uint32_t a_hidden, std::uint32_t a_worn)
		{
			for (auto it = S->partitions.begin(); it != S->partitions.end();) {
				if (SlotBit(it->slot) & a_hidden) {
					++it;
					continue;
				}
				if (it->geometry && (SlotBit(it->slot) & a_worn)) {
					if (auto* dismember = Dismember(it->geometry.get())) {
						auto& rd = dismember->GetRuntimeData();
						for (std::int32_t i = 0; rd.partitions && i < rd.numPartitions && i < 256; ++i) {
							if (rd.partitions[i].slot == it->slot && rd.partitions[i].editorVisible) {
								dismember->UpdateDismemberPartion(it->slot, false);
								rd.partitions[i].editorVisible = false;
							}
						}
					}
				}
				it = S->partitions.erase(it);
			}
		}

		void RestorePartitions(std::uint32_t a_stillCovered)
		{
			for (auto& record : S->partitions) {
				if (!record.geometry || !(SlotBit(record.slot) & a_stillCovered)) {
					continue;  // nothing covers the slot any more: the engine would show it too
				}
				auto* dismember = Dismember(record.geometry.get());
				if (!dismember) {
					continue;
				}
				auto& rd = dismember->GetRuntimeData();
				for (std::int32_t i = 0; rd.partitions && i < rd.numPartitions && i < 256; ++i) {
					if (rd.partitions[i].slot == record.slot && rd.partitions[i].editorVisible) {
						dismember->UpdateDismemberPartion(record.slot, false);
						rd.partitions[i].editorVisible = false;
					}
				}
			}
			S->partitions.clear();
			for (auto& object : S->unculled) {
				if (object && (a_stillCovered & kHeadSlots)) {
					object->SetAppCulled(true);  // headgear still worn: put back what the engine had culled
				}
			}
			S->unculled.clear();
			S->reshows  = 0;
			S->reported = false;
		}

		// ── hands / feet: the race skin's addons ────────────────────────────────────────────────────────────────
		RE::NiPointer<RE::NiNode> LoadModel(const char* a_path)
		{
			if (!a_path || !*a_path) {
				return nullptr;
			}
			if (const auto it = s_models.find(a_path); it != s_models.end()) {
				return it->second;
			}
			RE::BSModelDB::DBTraits::ArgsType args;
			RE::NiPointer<RE::NiNode>         model;
			for (const std::string path : { std::string(a_path), "meshes\\" + std::string(a_path) }) {
				if (RE::BSModelDB::Demand(path.c_str(), model, args) == RE::BSResource::ErrorCode::kNone && model) {
					break;
				}
				model.reset();
			}
			s_models.emplace(a_path, model);  // a failed path is remembered too: no retry every frame
			if (!model) {
				logger::warn("[SkinRestore] could not load skin model '{}'", a_path);
			}
			return model;
		}

		// Points the clone's skin at the actor's skeleton (by bone name), the way the engine binds attached armor.
		bool BindToSkeleton(RE::NiAVObject* a_clone, RE::NiNode* a_skeleton, std::uint32_t& a_missing)
		{
			bool any = false;
			RE::BSVisit::TraverseScenegraphGeometries(a_clone, [&](RE::BSGeometry* a_geometry) {
				auto* skin = a_geometry->GetGeometryRuntimeData().skinInstance.get();
				if (!skin || !skin->skinData || !skin->bones || !skin->boneWorldTransforms) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				const auto count = skin->skinData->bones;
				for (std::uint32_t i = 0; i < count; ++i) {
					auto* bone = skin->bones[i];
					if (!bone) {
						continue;
					}
					auto* target = a_skeleton->GetObjectByName(bone->name);
					if (!target) {
						++a_missing;
						continue;
					}
					skin->bones[i]               = target;
					skin->boneWorldTransforms[i] = &target->world;
				}
				skin->rootParent = a_skeleton;
				any              = true;
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return any;
		}

		// The actor's skin tone, read from a skin shape already on the actor (the cuirass's own body), else the NPC record.
		bool FindSkinTint(RE::NiAVObject* a_root, RE::NiColor& a_out)
		{
			bool found = false;
			RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* a_geometry) {
				auto* effect   = Compat::EffectProperty(a_geometry);
				auto* lighting = effect ? netimmerse_cast<RE::BSLightingShaderProperty*>(effect) : nullptr;
				if (lighting && lighting->material && lighting->material->GetFeature() == Feature::kFaceGenRGBTint &&
					!a_geometry->GetAppCulled()) {
					a_out = static_cast<RE::BSLightingShaderMaterialFacegenTint*>(lighting->material)->tintColor;
					found = true;
					return RE::BSVisit::BSVisitControl::kStop;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return found;
		}

		void ApplyTint(RE::NiAVObject* a_clone, const RE::NiColor& a_tint)
		{
			RE::BSVisit::TraverseScenegraphGeometries(a_clone, [&](RE::BSGeometry* a_geometry) {
				auto* effect   = Compat::EffectProperty(a_geometry);
				auto* lighting = effect ? netimmerse_cast<RE::BSLightingShaderProperty*>(effect) : nullptr;
				if (lighting && lighting->material && lighting->material->GetFeature() == Feature::kFaceGenRGBTint) {
					static_cast<RE::BSLightingShaderMaterialFacegenTint*>(lighting->material)->tintColor = a_tint;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		void Detach(Attached& a_attached)
		{
			if (a_attached.clone && a_attached.parent) {
				a_attached.parent->DetachChild2(a_attached.clone.get());
			}
			a_attached.clone.reset();
			a_attached.parent.reset();
		}

		void UpdateSkinParts(RE::Actor* a_actor, std::uint32_t a_uncovered, std::uint32_t a_own)
		{
			auto* root = a_actor->Get3D(false);
			auto* skeleton = root ? root->AsNode() : nullptr;
			auto* skin     = a_actor->GetSkin();
			auto* race     = a_actor->GetRace();
			auto* npc      = a_actor->GetActorBase();
			if (!skeleton || !skin || !race || !npc) {
				return;
			}
			const auto sex = npc->GetSex() == RE::SEX::kFemale ? RE::SEXES::kFemale : RE::SEXES::kMale;

			// which skin addons are wanted now
			std::vector<RE::TESObjectARMA*> wanted;
			for (auto* addon : skin->armorAddons) {
				if (!addon || !addon->IsValidRace(race)) {
					continue;
				}
				const auto mask = Compat::SlotMask(addon);
				// a_uncovered: slots of hidden pieces that need it (also of one that brings its own body, when that is replaced: its
				// skin shapes are culled below once the replacement is attached, so the body is never doubled).
				// a_own: the parts (body, hands, feet) of visible armours that the player wants to be the actor's own
				if ((mask & a_uncovered) || (mask & BodyChoice::kMainSlots & a_own)) {
					wanted.push_back(addon);
				}
			}

			// remove what is no longer wanted (piece unequipped: the engine attaches the real skin again)
			for (auto it = S->attached.begin(); it != S->attached.end();) {
				// a failed attempt (no clone) is kept as a marker so it is not retried every frame
				const bool keep = std::ranges::any_of(wanted, [&](RE::TESObjectARMA* a) { return a->GetFormID() == it->first; }) &&
				                  (!it->second.clone || it->second.parent.get() == skeleton);
				if (!keep) {
					Detach(it->second);
					it = S->attached.erase(it);
				} else {
					++it;
				}
			}

			for (auto* addon : wanted) {
				if (S->attached.contains(addon->GetFormID())) {
					continue;
				}
				const char* path  = addon->bipedModels[sex].GetModel();
				auto        model = LoadModel(path);
				if (!model) {
					S->attached.emplace(addon->GetFormID(), Attached{});  // remembered as "tried": no reload every frame
					continue;
				}
				RE::NiPointer<RE::NiAVObject> clone{ static_cast<RE::NiAVObject*>(model->Clone()) };
				std::uint32_t                 missing = 0;
				if (!clone || !BindToSkeleton(clone.get(), skeleton, missing)) {
					logger::warn("[SkinRestore] skin model '{}' has no skinned shape; not attached.", path);
					S->attached.emplace(addon->GetFormID(), Attached{});
					continue;
				}
				if (!S->haveTint) {
					RE::NiColor tint;
					if (FindSkinTint(skeleton, tint)) {
						S->tint = tint;  // the engine-set tone of the armor's own body, read before it is culled
					} else {
						const auto& c = npc->bodyTintColor;
						S->tint        = RE::NiColor(c.red / 255.0f, c.green / 255.0f, c.blue / 255.0f);
					}
					S->haveTint = true;
				}
				ApplyTint(clone.get(), S->tint);
				clone->name = "OMR_Skin";
				skeleton->AttachChild(clone.get(), true);
				RE::NiUpdateData data{};
				clone->Update(data);
				S->attached.emplace(addon->GetFormID(), Attached{ clone, RE::NiPointer<RE::NiNode>(skeleton) });
				logger::info("[SkinRestore] attached skin addon {:08X} '{}' (slots 0x{:08X}){}", addon->GetFormID(), path,
					Compat::SlotMask(addon), missing ? std::format(", {} bone(s) not found", missing) : "");
			}
		}

		// Cull the skin shapes of pieces whose slots are all covered by an attached race skin part.
		bool IsSkinShape(RE::BSGeometry* a_geometry)
		{
			auto* effect   = Compat::EffectProperty(a_geometry);
			auto* lighting = effect ? netimmerse_cast<RE::BSLightingShaderProperty*>(effect) : nullptr;
			const auto f   = (lighting && lighting->material) ? lighting->material->GetFeature() : Feature::kDefault;
			return f == Feature::kFaceGen || f == Feature::kFaceGenRGBTint;
		}

		// Bone names used by the race skin's models for these slots (what a replacement body can follow).
		std::vector<std::string> RaceBones(RE::Actor* a_actor, std::uint32_t a_slots)
		{
			std::vector<std::string> bones;
			auto*                    skin = a_actor->GetSkin();
			auto*                    race = a_actor->GetRace();
			auto*                    npc  = a_actor->GetActorBase();
			if (!skin || !race || !npc) {
				return bones;
			}
			const auto sex = npc->GetSex() == RE::SEX::kFemale ? RE::SEXES::kFemale : RE::SEXES::kMale;
			for (auto* addon : skin->armorAddons) {
				if (!addon || !addon->IsValidRace(race) || !(Compat::SlotMask(addon) & a_slots)) {
					continue;
				}
				auto model = LoadModel(addon->bipedModels[sex].GetModel());
				if (!model) {
					continue;
				}
				RE::BSVisit::TraverseScenegraphGeometries(model.get(), [&](RE::BSGeometry* a_geometry) {
					auto* si = a_geometry->GetGeometryRuntimeData().skinInstance.get();
					if (si && si->skinData && si->bones) {
						for (std::uint32_t i = 0; i < si->skinData->bones; ++i) {
							if (si->bones[i]) {
								bones.emplace_back(si->bones[i]->name.c_str());
							}
						}
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			return bones;
		}

		// The race skin can stand in for the piece's own body only if that body follows bones the race skin also uses.
		// An armor body weighted to nodes of its own (e.g. a custom SMP chest bone) moves differently from the race skin
		// (skeleton breast bones, CBPC): replacing it would let the body poke through the clothing. Checked once per 3D.
		bool IsReplaceable(const Piece& a_piece, RE::Actor* a_actor)
		{
			if (const auto it = s_compatible.find(a_piece.root); it != s_compatible.end()) {
				return it->second;
			}
			const auto  race   = RaceBones(a_actor, a_piece.slots);
			std::string missing;
			std::string shape;
			RE::BSVisit::TraverseScenegraphGeometries(a_piece.root, [&](RE::BSGeometry* a_geometry) {
				if (!IsSkinShape(a_geometry)) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				auto* si = a_geometry->GetGeometryRuntimeData().skinInstance.get();
				if (!si || !si->skinData || !si->bones) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				for (std::uint32_t i = 0; i < si->skinData->bones; ++i) {
					if (!si->bones[i]) {
						continue;
					}
					const std::string name = si->bones[i]->name.c_str();
					if (std::ranges::find(race, name) == race.end()) {
						missing = name;
						shape   = a_geometry->name.c_str();
						return RE::BSVisit::BSVisitControl::kStop;
					}
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			const bool ok = missing.empty() && !race.empty();
			s_compatible.emplace(a_piece.root, ok);
			if (!ok) {
				logger::info("[SkinRestore] '{}': its own body is kept ({}); head, hands and feet are still restored",
					a_piece.armor ? a_piece.armor->GetName() : "?",
					race.empty() ? "no race skin model for its slots" :
					               std::format("shape '{}' uses bone '{}', which the race skin does not", shape, missing));
			}
			return ok;
		}

		// The race skin parts that a visible piece's built-in body stands for.
		std::uint32_t OwnParts(const Piece& a_piece)
		{
			std::uint32_t slots = 0;
			RE::BSVisit::TraverseScenegraphGeometries(a_piece.root, [&](RE::BSGeometry* a_geometry) {
				if (auto* dismember = IsSkinShape(a_geometry) ? Dismember(a_geometry) : nullptr) {
					auto& rd = dismember->GetRuntimeData();
					for (std::int32_t i = 0; rd.partitions && i < rd.numPartitions && i < 256; ++i) {
						slots |= SlotBit(rd.partitions[i].slot);
					}
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return BodyChoice::OwnParts(slots, a_piece.slots);
		}

		// The attached race skin under visible armour: the parts another visible item covers (34 forearms under gauntlets, 38
		// calves under boots) are switched off, as the engine does with the real skin. a_covered = 0: everything on.
		void CoverAttached(std::uint32_t a_covered)
		{
			for (auto& [id, attached] : S->attached) {
				if (!attached.clone) {
					continue;
				}
				RE::BSVisit::TraverseScenegraphGeometries(attached.clone.get(), [&](RE::BSGeometry* a_geometry) {
					if (auto* dismember = Dismember(a_geometry)) {
						auto& rd = dismember->GetRuntimeData();
						for (std::int32_t i = 0; rd.partitions && i < rd.numPartitions && i < 256; ++i) {
							auto&      partition = rd.partitions[i];
							const bool on        = !(SlotBit(partition.slot) & a_covered & ~BodyChoice::kMainSlots);
							if (static_cast<bool>(partition.editorVisible) != on) {
								dismember->UpdateDismemberPartion(partition.slot, on);
								partition.editorVisible = on;
							}
						}
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
		}

		// The skin shapes of armours that are not drawn: of hidden pieces whose slots are fully covered by attached race skin
		// parts (a_enabled), and what the player chose for visible ones. Everything else is given back.
		void ReplaceArmorSkin(const std::vector<Piece>& a_pieces, RE::Actor* a_actor, bool a_enabled)
		{
			struct Off
			{
				RE::BSGeometry* shape;
				RE::NiAVObject* root;
				const char*     why;
			};
			using Mode = BodyChoice::Mode;
			auto*            skin = a_actor->GetSkin();
			auto*            race = a_actor->GetRace();
			std::vector<Off> off;
			for (const auto& piece : a_pieces) {
				if (!piece.hasSkin || !piece.root) {
					continue;
				}
				const auto mode    = BodyChoice::Now(piece.choice.mode, piece.hidden);
				const bool replace = skin && (mode == Mode::kMine || (piece.hidden && a_enabled && piece.replaceSkin && IsReplaceable(piece, a_actor)));
				bool       all     = mode == Mode::kHidden;
				if (replace) {
					const auto needed = piece.hidden ? piece.slots : OwnParts(piece);
					for (auto* addon : skin->armorAddons) {
						if (!addon || !addon->IsValidRace(race) || !(Compat::SlotMask(addon) & needed)) {
							continue;
						}
						const auto it = S->attached.find(addon->GetFormID());
						if (it == S->attached.end() || !it->second.clone) {
							all = false;  // a needed part is missing: keep the armor's own body
							break;
						}
						all = true;
					}
				}
				if (!all && piece.choice.hide.empty()) {
					continue;
				}
				RE::BSVisit::TraverseScenegraphGeometries(piece.root, [&](RE::BSGeometry* a_geometry) {
					if (IsSkinShape(a_geometry)) {
						if (all) {
							off.push_back({ a_geometry, piece.root, replace ? "replaced by the race skin" : "not drawn (the player's choice)" });
						} else if (piece.choice.hide.contains(a_geometry->name.c_str())) {
							off.push_back({ a_geometry, piece.root, "not drawn (the player's choice for this mesh)" });
						}
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			// give back what is no longer off
			for (auto it = S->skinCulled.begin(); it != S->skinCulled.end();) {
				if (std::ranges::none_of(off, [&](const Off& a_off) { return a_off.shape == it->shape.get(); })) {
					if (it->shape) {
						it->shape->SetAppCulled(false);
					}
					it = S->skinCulled.erase(it);
				} else {
					++it;
				}
			}
			for (const auto& entry : off) {
				if (entry.shape->GetAppCulled()) {
					continue;
				}
				entry.shape->SetAppCulled(true);
				if (std::ranges::none_of(S->skinCulled, [&](const SkinCulled& a_known) { return a_known.shape.get() == entry.shape; })) {
					S->skinCulled.push_back({ RE::NiPointer<RE::NiAVObject>(entry.shape), entry.root });
					logger::info("[SkinRestore] armor body shape '{}' {}", entry.shape->name.c_str(), entry.why);
				}
			}
		}

		void RestoreArmorSkin()
		{
			for (auto& entry : S->skinCulled) {
				if (entry.shape) {
					entry.shape->SetAppCulled(false);
				}
			}
			S->skinCulled.clear();
		}

		void DetachAll()
		{
			for (auto& [id, attached] : S->attached) {
				Detach(attached);
			}
			S->attached.clear();
		}
	}

	void Update(RE::Actor* a_actor, const std::vector<Piece>& a_pieces)
	{
		Select(a_actor);
		// Masks from the slots each part clone fills. A slot still filled by a shown piece is not uncovered, even if
		// another (hidden) part of the same ARMO lists it.
		std::uint32_t worn = 0, hidden = 0, shown = 0, uncovered = 0;
		std::uint32_t own = 0, covered = 0;  // 0.5.1: parts that are the actor's own under visible armour, slots visible items cover
		bool          choices = false;
		const bool    replace = Settings::Get().replaceArmorSkin;
		for (const auto& piece : a_pieces) {
			const auto mask = piece.slots;
			worn |= mask;
			if (!piece.hidden) {
				shown |= mask;
				if (piece.choice.mode == BodyChoice::Mode::kArmour) {
					covered |= mask;
				} else if (a_actor && piece.root && piece.hasSkin && piece.choice.mode == BodyChoice::Mode::kMine) {
					own |= OwnParts(piece);
				}
			}
			choices = choices || (piece.hasSkin && piece.choice.Any());
		}
		for (const auto& piece : a_pieces) {
			if (!piece.hidden) {
				continue;
			}
			const auto mask = piece.slots & ~shown;
			hidden |= mask;
			if (!piece.hasSkin || piece.choice.mode != BodyChoice::Mode::kArmour ||
				(replace && piece.replaceSkin && a_actor && piece.root && IsReplaceable(piece, a_actor))) {
				uncovered |= mask;
			}
		}
		if (!a_actor || (!hidden && !choices)) {
			RestorePartitions(worn);
			RestoreArmorSkin();  // the armor's own body first, then the race skin goes: no frame without a body
			DetachAll();
			S->haveTint = false;
			return;
		}
		if (hidden & kHeadSlots) {
			RestorePartitionsNotIn(hidden, worn);
			ShowCoveredPartitions(a_actor, hidden);
		} else if (!S->partitions.empty() || !S->unculled.empty()) {
			RestorePartitions(worn);  // headgear shown again while other pieces stay hidden
		}
		UpdateSkinParts(a_actor, uncovered, own);
		if (own || S->partsCovered) {
			CoverAttached(own ? covered : 0u);
			S->partsCovered = own != 0;
		}
		ReplaceArmorSkin(a_pieces, a_actor, replace);
	}

	std::vector<std::string> OwnShapes(RE::Actor* a_actor)
	{
		std::vector<std::string> names;
		auto*                    skin = a_actor ? a_actor->GetSkin() : nullptr;
		auto*                    race = a_actor ? a_actor->GetRace() : nullptr;
		auto*                    npc  = a_actor ? a_actor->GetActorBase() : nullptr;
		if (!skin || !race || !npc) {
			return names;
		}
		const auto sex = npc->GetSex() == RE::SEX::kFemale ? RE::SEXES::kFemale : RE::SEXES::kMale;
		for (auto* addon : skin->armorAddons) {
			if (!addon || !addon->IsValidRace(race) || !(Compat::SlotMask(addon) & BodyChoice::kMainSlots)) {
				continue;
			}
			if (auto model = LoadModel(addon->bipedModels[sex].GetModel())) {
				RE::BSVisit::TraverseScenegraphGeometries(model.get(), [&](RE::BSGeometry* a_geometry) {
					names.emplace_back(a_geometry->name.c_str());
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
		}
		return names;
	}

	namespace
	{
		// geometries of the actor's hair head part and its extra parts, found by editor id under the face node
		std::vector<RE::BSGeometry*> HairGeometries(RE::Actor* a_actor, std::vector<RE::NiAVObject*>* a_objects = nullptr)
		{
			std::vector<RE::BSGeometry*> out;
			auto* face = a_actor ? a_actor->GetFaceNodeSkinned() : nullptr;
			auto* npc  = a_actor ? a_actor->GetActorBase() : nullptr;
			auto* hair = npc ? npc->GetCurrentHeadPartByType(RE::BGSHeadPart::HeadPartType::kHair) : nullptr;
			if (!face || !hair) {
				return out;
			}
			std::vector<RE::BGSHeadPart*> parts{ hair };
			for (auto* extra : hair->extraParts) {
				if (extra) {
					parts.push_back(extra);
				}
			}
			for (auto* part : parts) {
				if (part->formEditorID.empty()) {
					continue;
				}
				if (auto* object = face->GetObjectByName(part->formEditorID)) {
					if (a_objects) {
						a_objects->push_back(object);
					}
					RE::BSVisit::TraverseScenegraphGeometries(object, [&](RE::BSGeometry* a_geometry) {
						out.push_back(a_geometry);
						return RE::BSVisit::BSVisitControl::kContinue;
					});
				}
			}
			return out;
		}

		void GiveBackHairCulled()
		{
			for (auto& object : S->hairCulled) {
				if (object) {
					object->SetAppCulled(false);
				}
			}
			S->hairCulled.clear();
		}

		// a_wornSlots: slots of every piece worn now. What OMR switched on goes back to "off" only while a worn piece still
		// covers it (HairCover.h): after the headgear was unequipped the engine shows the hair, and so must this.
		void GiveBackHairShown(std::uint32_t a_wornSlots)
		{
			for (auto& record : S->hairParts) {
				if (!HairCover::SwitchOffOnRelease(record.slot, a_wornSlots)) {
					continue;  // nothing covers the slot any more: the partition stays on
				}
				if (auto* dismember = record.geometry ? Dismember(record.geometry.get()) : nullptr) {
					auto& rd = dismember->GetRuntimeData();
					for (std::int32_t i = 0; rd.partitions && i < rd.numPartitions && i < 256; ++i) {
						if (rd.partitions[i].slot == record.slot && rd.partitions[i].editorVisible) {
							dismember->UpdateDismemberPartion(record.slot, false);
							rd.partitions[i].editorVisible = false;
						}
					}
				}
			}
			S->hairParts.clear();
			for (auto& object : S->hairShown) {
				if (object && HairCover::CullAgainOnRelease(a_wornSlots)) {
					object->SetAppCulled(true);
				}
			}
			S->hairShown.clear();
		}
	}

	void SetHair(RE::Actor* a_actor, Hair a_mode, std::uint32_t a_wornSlots)
	{
		Select(a_actor);
		if (a_mode != S->hairLast) {
			logger::info("[SkinRestore] hair: {}", a_mode == Hair::kHide ? "hidden (a hair-covering component is fully there)" :
			                                       a_mode == Hair::kShow ? "shown (no hair-covering component is fully there)" :
			                                                               "left to the game");
			S->hairLast     = a_mode;
			S->hairFights = 0;
		}
		if (a_mode != Hair::kHide) {
			GiveBackHairCulled();
		}
		if (a_mode != Hair::kShow) {
			GiveBackHairShown(a_wornSlots);
		}
		S->hairMode = a_mode;
		S->hairNodes.clear();
		if (a_mode == Hair::kGame) {
			return;
		}
		const auto geometries = HairGeometries(a_actor, &S->hairNodes);
		S->hairNodes.insert(S->hairNodes.end(), geometries.begin(), geometries.end());
		if (geometries.empty()) {
			return;
		}
		if (a_mode == Hair::kHide) {
			for (auto* geometry : geometries) {
				if (!geometry->GetAppCulled()) {
					geometry->SetAppCulled(true);
					if (std::ranges::none_of(S->hairCulled, [&](const auto& o) { return o.get() == geometry; })) {
						S->hairCulled.emplace_back(geometry);
						logger::info("[SkinRestore] hair '{}' hidden", geometry->name.c_str());
					}
				}
			}
			return;
		}
		// kShow: the hair shapes, their parents up to the actor's root, and every partition of the hair shapes
		auto* root  = a_actor->Get3D(false);
		auto  show  = [&](RE::NiAVObject* a_object) {
            if (a_object && a_object->GetAppCulled()) {
                a_object->SetAppCulled(false);
                if (std::ranges::none_of(S->hairShown, [&](const auto& o) { return o.get() == a_object; })) {
                    S->hairShown.emplace_back(a_object);
                } else if (++S->hairFights <= 5) {
                    logger::info("[SkinRestore] hair '{}' was hidden again by something else (Dynamic Helmet Hair?); shown "
                                 "again ({})", a_object->name.c_str(), S->hairFights);
                }
            }
		};
		for (auto* geometry : geometries) {
			for (RE::NiAVObject* p = geometry; p && p != root; p = p->parent) {
				show(p);
			}
			auto* dismember = Dismember(geometry);
			if (!dismember) {
				continue;
			}
			auto& rd = dismember->GetRuntimeData();
			for (std::int32_t i = 0; rd.partitions && i < rd.numPartitions && i < 256; ++i) {
				auto& partition = rd.partitions[i];
				if (partition.editorVisible) {
					continue;
				}
				dismember->UpdateDismemberPartion(partition.slot, true);
				partition.editorVisible = true;
				const bool known = std::ranges::any_of(S->hairParts, [&](const PartitionRecord& r) {
					return r.geometry.get() == geometry && r.slot == partition.slot;
				});
				if (!known) {
					S->hairParts.push_back({ RE::NiPointer<RE::BSGeometry>(geometry), partition.slot });
					logger::info("[SkinRestore] hair '{}': partition {} shown", geometry->name.c_str(), partition.slot);
				} else if (++S->hairFights <= 5) {
					logger::info("[SkinRestore] hair '{}': partition {} was switched off again by something else; shown "
								 "again ({})", geometry->name.c_str(), partition.slot, S->hairFights);
				}
			}
		}
	}

	bool IsActive(RE::FormID a_actor)
	{
		const auto it = s_states.find(a_actor);
		if (it == s_states.end()) {
			return false;
		}
		const auto& state = it->second;
		return !state.partitions.empty() || !state.attached.empty() || !state.unculled.empty() || !state.skinCulled.empty() ||
		       !state.hairCulled.empty() || !state.hairShown.empty() || !state.hairParts.empty();
	}

	void Forget(RE::FormID a_actor)
	{
		if (const auto it = s_states.find(a_actor); it != s_states.end()) {
			for (auto& [id, attached] : it->second.attached) {
				attached.clone.reset();
				attached.parent.reset();
			}
			if (S == &it->second) {
				S = nullptr;
			}
			s_states.erase(it);
		}
	}

	void Reset()
	{
		for (auto& [actor, state] : s_states) {
			for (auto& [id, attached] : state.attached) {
				attached.clone.reset();
				attached.parent.reset();
			}
		}
		s_states.clear();
		S = nullptr;
		s_compatible.clear();
	}
}
