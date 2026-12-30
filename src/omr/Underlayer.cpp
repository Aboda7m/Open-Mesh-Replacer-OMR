#include "omr/Underlayer.h"

#include "omr/Actors.h"
#include "omr/ArmorFade.h"
#include "omr/Compat.h"
#include "omr/Conditions.h"
#include "omr/Definitions.h"
#include "omr/Hotkeys.h"
#include "omr/Menu.h"
#include "omr/Overlap.h"
#include "omr/Real.h"
#include "omr/Reskin.h"
#include "omr/Settings.h"

#include <nlohmann/json.hpp>
#include <REX/W32/D3D11.h>  // the device and buffer calls of BuildSkin (already pulled in by RE/Skyrim.h; named because this file depends on it)

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// See Underlayer.h. The engine is read here and nowhere else; what is read and why it may be read that way:
//
//  vertices    NiSkinPartition::partitions[0].buffData->rawVertexData: the CPU copy the engine keeps of the vertex
//              buffer. It holds every vertex of the shape (NiSkinPartition::vertexCount of them), UNSKINNED: the positions
//              are the file's, in skin space. Faster HDT-SMP builds its collision bodies from this block
//              (hdtSkyrimSystem.cpp, generateMeshBody), RaceMenu writes its morphs into it (BodyMorphInterface.cpp).
//  skinning    done by the GPU, so nothing in memory holds the drawn positions. They are computed in Overlap.h the way
//              the vertex shader does: sum over the four weights of weight * boneWorld * skinToBone * position, with
//              boneWorld = *NiSkinInstance::boneWorldTransforms[i] and skinToBone = NiSkinData::boneData[i].skinToBone.
//              Faster HDT-SMP uses the same product (hdtSkinnedMeshBody.cpp, internalUpdate) for what it collides.
//  triangles   Partition::triList, 3 * Partition::triangles 16-bit indices into that one block (readPerTriangleShape).
//  one space   every bone transform is a world transform of this frame; the actor's root world transform is taken off
//              in double precision, so all shapes meet in actor space whatever cell the actor stands in.
//  partitions  all partitions share the block and differ in triangles and bone palette; each partition's block is
//              compared with partition 0's and its triangles are left out, and reported, when it differs.
//
// Not read (listed in the report, left out of the measurements): shapes without a skin (rigid pieces), dynamic shapes
// (face geometry), shapes whose layout or indices fail the checks in Overlap.h.
namespace OMR::Underlayer
{
	namespace
	{
		using Feature = RE::BSShaderMaterial::Feature;
		using Clock   = std::chrono::steady_clock;

		constexpr auto        kFolder       = "Data/SKSE/Plugins/OpenMeshReplacer/Underlayers";
		constexpr auto        kCloneName    = "OMR_Underlayer";
		constexpr auto        kSkinName     = "OMR_Skin";  // SkinRestore's race skin clones (skin, not armour)
		constexpr std::string_view kCarried = "OMR_UL ";   // name prefix of a NIF bone OMR hung into the skeleton (see Attach)
		constexpr auto        kLogName      = "OpenMeshReplacerOverlap.log";
		constexpr auto        kPhysicsData  = "HDT Skinned Mesh Physics Object";
		constexpr int         kSettleFrames = 30;          // frames the worn set must stay the same before an automatic report
		constexpr std::size_t kMaxBlock     = 64u << 20;   // bytes of one vertex block
		constexpr int         kRetireFrames = 30;          // frames a taken-off underlayer is kept before its data is freed
		constexpr int         kBodyCheck    = 15;          // frames between two looks at which body is drawn
		constexpr int         kDecideFrames = 3;           // frames between two looks at which underlayers are worn ("when", "conditions")
		constexpr int         kKeptGrace    = 60;          // frames a kept piece waits for the 3D of its item, which is equipped again
		constexpr std::uint32_t kMaxBones   = 80;          // bones one skinned shape may have in this game

		struct Config
		{
			std::string              id;
			std::string              file;  // the JSON it came from
			std::string              nif;
			std::vector<std::string> shapes;
			bool                     enabled  = true;   // "enabled": false keeps the entry and attaches nothing
			bool                     menuMade = false;  // the file was written by the menu (it may switch it off or remove it)
			bool                     bodyWeights = true;  // "weights": "body" (default) or "authored" (the NIF's own)
			// When it is worn (both must hold; Decide):
			bool                     underArmour = false;  // "when": "armour" (default "always"): only while an armour piece is drawn
			std::shared_ptr<const Conditions::ConditionList> conditions;  // "conditions": OMR's conditions, on the wearer (null: none)
			nlohmann::json           conditionsJson = nlohmann::json::array();  // as written, for the menu
			// 0.4.5: an entry of an armour definition's own "underlayers" list (file = definition = that definition's file).
			// It is worn by everyone the definition acts on while an armour of the definition is drawn on them ("layer":
			// while that layer of it is drawn). Empty: an entry of Underlayers/*.json, the player's alone.
			std::string              definition;
			std::string              layer;
			// 0.5.5: pieces of a really unequipped item that stay visible, of one actor. Not from a file: SyncKept makes them.
			RE::FormID               keptBy   = 0;
			RE::FormID               keptItem = 0;
		};

		// What Decide found for one s_configs entry (same index).
		struct Decision
		{
			bool           wanted = false;
			std::string    why    = "not decided yet";  // when not wanted
			nlohmann::json truth;                        // per condition, for the menu (only filled while it is open)
		};

		using NodeMap = std::unordered_map<std::string, RE::NiAVObject*>;  // bone name -> the node a worn body shape is bound to

		// The data of one underlayer shape that OMR made itself (BuildSkin): a skin partition with its own vertex buffers,
		// skin data with the new bone list, the bone arrays. The engine never destroys any of it: every block is counted by
		// OMR (reference count held at 1), the clone gets its engine-made pointers back (UnwindSkin) before it is released,
		// and the blocks are freed only then, and only when nothing else holds them.
		struct PrivateSkin
		{
			std::string                            name;
			RE::NiSkinInstance*                    skin = nullptr;  // on the clone: valid while the clone lives
			RE::NiPointer<RE::NiSkinPartition>     originalPartition;
			RE::NiPointer<RE::NiSkinData>          originalData;
			RE::NiAVObject**                       originalBones       = nullptr;
			const RE::NiTransform**                originalWorld       = nullptr;
			std::uint32_t                          originalNumMatrices = 0;
			std::uint32_t                          originalBoneCount   = 0;
			std::uint32_t                          boneCount           = 0;
			bool                                   installed           = false;
			std::uint8_t*                          partition = nullptr;  // a NiSkinPartition
			std::uint8_t*                          table     = nullptr;  // its partition table: [count][Partition...]
			std::vector<std::uint16_t*>            palettes;
			std::vector<RE::BSGraphics::TriShape*> triShapes;
			std::vector<std::uint8_t*>             blocks;
			std::vector<REX::W32::ID3D11Buffer*>   vertexBuffers;  // created here
			std::vector<REX::W32::ID3D11Buffer*>   indexBuffers;   // the originals, with one reference of ours
			std::uint8_t*                          data     = nullptr;  // a NiSkinData
			std::uint8_t*                          boneData = nullptr;
			RE::NiAVObject**                       bones    = nullptr;
			const RE::NiTransform**                world    = nullptr;
		};

		struct Attached
		{
			Config                        config;
			std::size_t                   index    = 0;     // its entry in s_configs (the list only changes after DetachAll)
			bool                          shown    = true;  // false: culled by its "when" / "conditions" (Tick), still attached
			std::uint64_t                 builtFor = 0;     // S->equipment when it was made (the body its weights came from)
			RE::NiPointer<RE::NiAVObject> clone;
			RE::NiPointer<RE::NiNode>     parent;
			std::vector<RE::BSGeometry*>  shapes;   // the listed shapes on the clone (alive as long as the clone)
			std::set<std::string>         loose;    // bones the skeleton does not have and that could not be hung on it
			std::vector<RE::NiPointer<RE::NiAVObject>> carried;  // NIF bones hung on a skeleton bone (taken off again in DetachAll)
			std::vector<RE::NiPointer<RE::NiAVObject>> held;     // every node the skins point at: kept alive while attached
			std::vector<PrivateSkin>      skins;    // shapes that carry the body's weights
			std::string                   state;    // one line for the logs
		};

		struct Retired
		{
			Attached attached;
			int      frames = kRetireFrames;
		};

		bool                                                        s_enabled = false;
		std::vector<Config>                                         s_configs;
		nlohmann::json                                              s_menuWorn = nlohmann::json::array();  // the armours worn now { name, plugin, formID }
		nlohmann::json                                              s_menuHere = nlohmann::json::array();  // where the player is, innermost first (same fields)
		std::vector<std::string>                                    s_configProblems;
		std::uint64_t                                               s_stamp = 0;     // the folder as it was when read
		std::unordered_map<std::string, RE::NiPointer<RE::NiNode>>  s_models;        // path -> template (null: failed)
		std::atomic<int>                                            s_request{ 0 };  // a report is wanted: 1 key, 2 menu
		bool                                                        s_reloadDue = false;  // the menu changed a file
		std::string                                                 s_lastReport;    // one line, for the menu
		std::string                                                 s_logPath;       // for the logs and the menu
		std::vector<Retired>                                        s_retired;       // taken off, not yet freed
		std::uint32_t                                               s_reports   = 0;
		std::map<std::string, std::string>                          s_lastPieces;    // key -> label, of the last report

		// 0.4.5: what one actor wears of the underlayers. Until 0.4.4 these were the player's and file-wide; an armour
		// definition's own underlayers are worn by everyone who wears the armour, so each wearer has its own.
		struct State
		{
			std::vector<Decision> decisions;     // per s_configs entry: worn now or not, and why
			std::vector<Attached> attached;
			bool                  attachDue  = true;
			std::uint64_t         body       = 0;  // which body shapes are drawn (BodySignature)
			int                   bodyWait   = 0;
			int                   decideWait = 0;
			std::uint64_t         equipment  = 0;
			int                   settle     = 0;
			std::vector<Real::KeptItem>    kept;       // 0.5.5: items that are off and leave pieces on (SyncKept)
			std::map<RE::FormID, int>      keptGrace;  // item -> frames it has been on its way back
			std::string           who;             // "" for the player, else "<name> <id>: " for the logs
		};
		constexpr RE::FormID                  kPlayerId = 0x14;
		std::unordered_map<RE::FormID, State> s_states;                 // (references to its entries stay valid when one is added)
		State*                                S = nullptr;              // the actor at work; set by Select at every entry point
		bool                                  s_anyBound       = false; // some armour definition has underlayers of its own
		std::set<std::string>                 s_boundFiles;             // those definitions' files, lower case
		bool                                  s_othersAttached = false; // another actor's underlayers were made in this frame

		State& PlayerState()
		{
			return s_states[kPlayerId];
		}

		void Select(RE::Actor* a_actor)
		{
			const auto id          = a_actor->GetFormID();
			const auto [it, added] = s_states.try_emplace(id);
			S                      = &it->second;
			if (added && !a_actor->IsPlayerRef()) {
				const char* name = a_actor->GetDisplayFullName();
				S->who           = std::format("{} {:08X}: ", name && *name ? name : "(no name)", id);
			}
		}

		// ── small things ────────────────────────────────────────────────────────────────────────────────────────
		// (no C++ objects in here: structured exception handling)
		bool SafeCopy(void* a_to, const void* a_from, std::size_t a_size) noexcept
		{
			__try {
				std::memcpy(a_to, a_from, a_size);
				return true;
			} __except (1) {
				return false;
			}
		}

		std::string Lower(std::string a_text)
		{
			std::ranges::transform(a_text, a_text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return a_text;
		}

		std::string Str(const char* a_text) { return a_text ? std::string(a_text) : std::string(); }

		std::uint64_t RawDesc(const RE::BSGraphics::VertexDesc& a_desc)
		{
			std::uint64_t raw = 0;
			std::memcpy(&raw, &a_desc, sizeof(raw));
			return raw;
		}

		Overlap::Xf ToXf(const RE::NiTransform& a_transform)
		{
			Overlap::Xf out;
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					out.r[r][c] = a_transform.rotate.entry[r][c];
				}
			}
			out.t = { a_transform.translate.x, a_transform.translate.y, a_transform.translate.z };
			out.s = a_transform.scale;
			return out;
		}

		RE::NiNode* Skeleton(RE::Actor* a_actor)
		{
			auto* root = a_actor ? a_actor->Get3D(false) : nullptr;
			return root ? root->AsNode() : nullptr;
		}

		bool IsSkin(RE::BSGeometry* a_geometry)
		{
			auto* effect   = Compat::EffectProperty(a_geometry);
			auto* lighting = effect ? netimmerse_cast<RE::BSLightingShaderProperty*>(effect) : nullptr;
			if (!lighting || !lighting->material) {
				return false;
			}
			const auto feature = lighting->material->GetFeature();
			return feature == Feature::kFaceGen || feature == Feature::kFaceGenRGBTint;
		}

		// not drawn: the shape or a node above it (up to a_root) is culled
		bool Hidden(RE::NiAVObject* a_object, RE::NiAVObject* a_root)
		{
			for (auto* at = a_object; at; at = at->parent) {
				if (at->GetAppCulled()) {
					return true;
				}
				if (at == a_root) {
					break;
				}
			}
			return false;
		}

		// what is worn (third person): changes when anything is equipped or unequipped, or the 3D is rebuilt
		std::uint64_t Equipment(RE::Actor* a_actor)
		{
			std::uint64_t hash  = 0xCBF29CE484222325ull;
			const auto&   biped = a_actor->GetBiped(false);
			if (!biped) {
				return hash;
			}
			for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal && slot < 32; ++slot) {
				const auto&          object   = biped->objects[slot];
				const std::uintptr_t entry[2] = { reinterpret_cast<std::uintptr_t>(object.partClone.get()),
					object.item ? static_cast<std::uintptr_t>(object.item->GetFormID()) : 0 };
				hash = ProbeFormat::Fnv1a(entry, sizeof(entry), hash);
			}
			return hash;
		}

		// ── when an underlayer is worn ("when", "conditions") ───────────────────────────────────────────────────
		// "when": "armour". An armour piece is drawn on the body, arms or legs: a worn armour (not the race skin) that
		// takes one of those slots and has at least one shape of its own that is not culled. So it is false with nothing
		// on, and also once OMR (or anything else) has hidden every shape of what is worn. Headgear, jewellery, shields
		// and tails do not count. Slots: 32 body, 33 hands, 34 forearms, 37 feet, 38 calves, and the slots mods use for
		// extra pieces, 44-49 and 52-60.
		constexpr std::uint32_t kBodySlots = (1u << 2) | (1u << 3) | (1u << 4) | (1u << 7) | (1u << 8) | (0x3Fu << 14) | (0x1FFu << 22);

		bool ArmourDrawn(RE::Actor* a_actor)
		{
			const auto& biped = a_actor->GetBiped(false);
			if (!biped) {
				return false;
			}
			auto*       skin  = a_actor->GetSkin();
			const auto* race  = a_actor->GetRace();
			auto*       rskin = race ? race->skin : nullptr;
			std::vector<RE::NiAVObject*> looked;
			for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal && slot < 32; ++slot) {
				const auto& object = biped->objects[slot];
				auto*       piece  = object.partClone.get();
				auto*       armor  = object.item ? object.item->As<RE::TESObjectARMO>() : nullptr;
				if (!piece || !armor || armor == skin || armor == rskin || !(Compat::SlotMask(armor) & kBodySlots) ||
					std::ranges::find(looked, piece) != looked.end()) {
					continue;
				}
				looked.push_back(piece);
				bool drawn = false;
				RE::BSVisit::TraverseScenegraphGeometries(piece, [&](RE::BSGeometry* a_geometry) {
					if (!Hidden(a_geometry, piece) && !IsSkin(a_geometry)) {
						drawn = true;
						return RE::BSVisit::BSVisitControl::kStop;
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
				if (drawn) {
					return true;
				}
			}
			return false;
		}

		// For the menu's one-click conditions ("while I wear ...", "while I am in ..."): what is worn and where the player is.
		nlohmann::json FormEntry(const RE::TESForm* a_form)
		{
			const auto* file = a_form->GetFile(0);
			const char* name = a_form->GetName();
			if (!file || !name || !*name) {
				return nullptr;
			}
			return { { "name", name }, { "plugin", std::string(file->fileName) }, { "formID", std::format("{:X}", a_form->GetLocalFormID()) } };
		}

		void MenuLists(RE::PlayerCharacter* a_player)
		{
			s_menuWorn = nlohmann::json::array();
			s_menuHere = nlohmann::json::array();
			if (const auto& biped = a_player->GetBiped(false); biped) {
				auto*                           skin  = a_player->GetSkin();
				const auto*                     race  = a_player->GetRace();
				auto*                           rskin = race ? race->skin : nullptr;
				std::vector<RE::TESObjectARMO*> seen;
				for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal && slot < 32; ++slot) {
					auto* armor = biped->objects[slot].item ? biped->objects[slot].item->As<RE::TESObjectARMO>() : nullptr;
					if (!armor || armor == skin || armor == rskin || std::ranges::find(seen, armor) != seen.end()) {
						continue;
					}
					seen.push_back(armor);
					if (auto entry = FormEntry(armor); !entry.is_null()) {
						s_menuWorn.push_back(std::move(entry));
					}
				}
			}
			int depth = 0;
			for (auto* location = a_player->GetCurrentLocation(); location && depth < 8; location = location->parentLoc, ++depth) {
				if (auto entry = FormEntry(location); !entry.is_null()) {
					s_menuHere.push_back(std::move(entry));
				}
			}
		}

		// 0.4.5: an armour definition's own underlayer on this actor: the definition acts on the actor, and an armour of it
		// (its "layer", when the entry names one) is drawn on the actor now. a_why: why not.
		bool Bound(const Config& a_config, RE::Actor* a_actor, std::string& a_why)
		{
			const Definitions::Definition* definition = nullptr;
			const auto                     wanted     = Lower(a_config.definition);
			for (const auto& candidate : Definitions::All()) {
				if (Lower(candidate.file) == wanted) {
					definition = &candidate;
					break;
				}
			}
			if (!definition) {
				a_why = "its armour definition is not loaded";
				return false;
			}
			if (!definition->managed) {
				a_why = "its armour definition is switched off";
				return false;
			}
			const bool applies = a_actor->IsPlayerRef() ? definition->appliesTo != Definitions::AppliesTo::kNpcs :
			                                              Actors::Enabled() && definition->appliesTo != Definitions::AppliesTo::kPlayer &&
			                                                  (!definition->actors.set || Actors::Matches(definition->actors, a_actor));
			if (!applies) {
				a_why = "its armour definition is not for this actor (\"appliesTo\", \"actors\")";
				return false;
			}
			if (!ArmorFade::LayerShown(a_actor, a_config.definition, a_config.layer)) {
				a_why = a_config.layer.empty() ? std::string("no armour of its definition is drawn") : "layer '" + a_config.layer + "' of its armour is not drawn";
				return false;
			}
			return true;
		}

		// the item's 3D is on the actor
		bool ItemThere(RE::Actor* a_actor, RE::FormID a_item)
		{
			const auto& biped = a_actor->GetBiped(false);
			for (std::uint32_t slot = 0; biped && slot < RE::BIPED_OBJECTS::kTotal && slot < 32; ++slot) {
				const auto& object = biped->objects[slot];
				if (object.partClone && object.item && object.item->GetFormID() == a_item) {
					return true;
				}
			}
			return false;
		}

		// Which underlayers the actor at work (S) wears now. Main thread; the menu reads the player's result.
		void Decide(RE::Actor* a_actor)
		{
			S->decisions.resize(s_configs.size());
			const bool player = a_actor->IsPlayerRef();
			int        armour = -1;  // looked at once, and only when an entry asks
			const bool menu   = player && Menu::IsOpen();
			if (menu) {
				MenuLists(static_cast<RE::PlayerCharacter*>(a_actor));
			}
			const auto armourDrawn = [&] {
				if (armour < 0) {
					armour = ArmourDrawn(a_actor) ? 1 : 0;
				}
				return armour == 1;
			};
			for (std::size_t i = 0; i < s_configs.size(); ++i) {
				const auto& config = s_configs[i];
				auto&       out    = S->decisions[i];
				out.truth          = config.conditions && config.conditions->valid && menu ? config.conditions->Truth(a_actor) : nlohmann::json();
				out.wanted         = false;
				if (config.keptItem) {  // 0.5.5: while its item is off
					out.wanted = config.keptBy == a_actor->GetFormID() && std::ranges::any_of(S->kept, [&](const Real::KeptItem& a_kept) { return a_kept.item == config.keptItem; }) &&
					             !ItemThere(a_actor, config.keptItem);
					out.why = out.wanted ? "" : "its item is worn";
				} else if (!config.enabled) {
					out.why = "switched off";
				} else if (config.definition.empty() && !player) {
					out.why = "an underlayer of Underlayers/*.json is the player's alone";
				} else if (!config.definition.empty() && !Bound(config, a_actor, out.why)) {
					// (Bound said why)
				} else if (config.underArmour && !armourDrawn()) {
					out.why = "no armour piece is drawn on the body, arms or legs";
				} else if (config.conditions && !config.conditions->valid) {
					out.why = "one of its conditions could not be read (see OpenMeshReplacer.log)";
				} else if (config.conditions && !config.conditions->Evaluate(a_actor)) {
					out.why = "its conditions are not true now";
				} else {
					out.wanted = true;
					out.why.clear();
				}
			}
			// Not twice: an underlayer of the player's own that an armour worn now carries itself (the same mesh file and
			// one of the same shapes, as when the Workbench copied it into the definition) rests while that armour does.
			for (std::size_t i = 0; player && i < s_configs.size(); ++i) {
				if (!S->decisions[i].wanted || !s_configs[i].definition.empty() || s_configs[i].keptItem) {
					continue;
				}
				for (std::size_t j = 0; j < s_configs.size(); ++j) {
					const auto& other = s_configs[j];
					if (other.definition.empty() || !S->decisions[j].wanted || Lower(other.nif) != Lower(s_configs[i].nif)) {
						continue;
					}
					if (std::ranges::any_of(s_configs[i].shapes, [&](const std::string& a_shape) { return std::ranges::find(other.shapes, a_shape) != other.shapes.end(); })) {
						S->decisions[i].wanted = false;
						S->decisions[i].why    = "the armour you wear carries it itself (" + other.file + ")";
						break;
					}
				}
			}
		}

		// ── the player's JSON ───────────────────────────────────────────────────────────────────────────────────
		std::uint64_t FolderStamp()
		{
			std::uint64_t   hash = 0xCBF29CE484222325ull;
			std::error_code ec;
			if (!std::filesystem::is_directory(kFolder, ec)) {
				return hash;
			}
			for (const auto& entry : std::filesystem::directory_iterator(kFolder, ec)) {
				std::error_code ignore;
				if (!entry.is_regular_file(ignore) || Lower(entry.path().extension().string()) != ".json") {
					continue;
				}
				const auto          name  = entry.path().filename().generic_u8string();
				const std::uint64_t facts[2] = { static_cast<std::uint64_t>(entry.last_write_time(ignore).time_since_epoch().count()),
					static_cast<std::uint64_t>(entry.file_size(ignore)) };
				hash ^= ProbeFormat::Fnv1a(name.data(), name.size(), ProbeFormat::Fnv1a(facts, sizeof(facts)));  // order of the files does not matter
			}
			return hash;
		}

		void LoadConfigs()
		{
			s_configs.clear();
			for (auto& [id, state] : s_states) {
				state.decisions.clear();
				state.kept.clear();  // (their entries are in the list that is made anew: SyncKept puts them back)
			}
			s_configProblems.clear();
			s_models.clear();
			s_anyBound = false;
			s_boundFiles.clear();
			s_stamp    = FolderStamp();
			std::error_code ec;
			std::vector<std::filesystem::path> files;
			if (!std::filesystem::is_directory(kFolder, ec)) {
				logger::info("[Underlayer] no folder '{}': no underlayers of the player's own.", kFolder);
			} else {
				for (const auto& entry : std::filesystem::directory_iterator(kFolder, ec)) {
					std::error_code ignore;
					if (entry.is_regular_file(ignore) && Lower(entry.path().extension().string()) == ".json") {
						files.push_back(entry.path());
					}
				}
			}
			std::sort(files.begin(), files.end());
			const auto problem = [](std::string a_text) {
				logger::warn("[Underlayer] {}", a_text);
				s_configProblems.push_back(std::move(a_text));
			};
			// What is read: every file of the folder (the player's own underlayers), then every armour definition's own
			// "underlayers" list (0.4.5; the same entries, worn by everyone who wears that armour).
			struct Document
			{
				std::string    file;
				nlohmann::json root;
				std::string    definition;
			};
			std::vector<Document> documents;
			for (const auto& path : files) {
				const auto name = path.filename().string();
				try {
					std::ifstream in(path);
					documents.push_back({ name, nlohmann::json::parse(in, nullptr, true, true), std::string() });  // comments allowed
				} catch (const std::exception& e) {
					problem(std::format("{}: {}", name, e.what()));
				}
			}
			for (const auto& definition : Definitions::All()) {
				if (definition.underlayers.is_array() && !definition.underlayers.empty()) {
					documents.push_back({ definition.file, nlohmann::json{ { "underlayers", definition.underlayers }, { "sources", definition.underlayerSources } }, definition.file });
				}
			}
			std::size_t bound = 0;
			for (const auto& document : documents) {
				const std::string& file = document.file;
				try {
					const auto& root = document.root;
					if (!root.is_object()) {
						problem(file + ": not a JSON object");
						continue;
					}
					std::map<std::string, std::string> sources;
					if (const auto it = root.find("sources"); it != root.end() && it->is_array()) {
						for (const auto& source : *it) {
							if (source.is_object() && source.contains("id") && source["id"].is_string() && source.contains("nif") && source["nif"].is_string()) {
								sources[source["id"].get<std::string>()] = source["nif"].get<std::string>();
							} else {
								problem(file + ": a \"sources\" entry needs \"id\" and \"nif\" (both text)");
							}
						}
					}
					const auto list = root.find("underlayers");
					if (list == root.end() || !list->is_array()) {
						problem(file + ": no \"underlayers\" array");
						continue;
					}
					std::size_t number = 0;
					for (const auto& entry : *list) {
						++number;
						const auto where = std::format("{}: underlayer {}", file, number);
						if (!entry.is_object()) {
							problem(where + " is not an object");
							continue;
						}
						Config config;
						config.file     = file;
						config.menuMade = root.contains("editor");
						if (!document.definition.empty()) {  // of an armour definition: tied to that armour (and to a layer of it, if it says so)
							config.definition = document.definition;
							s_boundFiles.insert(Lower(document.definition));
							if (const auto layer = entry.find("layer"); layer != entry.end() && layer->is_string()) {
								config.layer = layer->get<std::string>();
							}
							++bound;
						}
						if (const auto on = entry.find("enabled"); on != entry.end() && on->is_boolean() && !on->get<bool>()) {
							config.enabled = false;
						}
						if (const auto nif = entry.find("nif"); nif != entry.end() && nif->is_string()) {
							config.nif = nif->get<std::string>();
							config.id  = std::filesystem::path(config.nif).stem().string();
						} else if (const auto source = entry.find("source"); source != entry.end() && source->is_string()) {
							config.id = source->get<std::string>();
							if (const auto found = sources.find(config.id); found != sources.end()) {
								config.nif = found->second;
							} else {
								problem(std::format("{}: \"source\" '{}' is not in \"sources\"", where, config.id));
								continue;
							}
						} else {
							problem(where + " needs \"source\" (an id from \"sources\") or \"nif\"");
							continue;
						}
						if (const auto id = entry.find("id"); id != entry.end() && id->is_string()) {
							config.id = id->get<std::string>();
						}
						std::ranges::replace(config.nif, '/', '\\');
						if (const auto shapes = entry.find("shapes"); shapes != entry.end() && shapes->is_array()) {
							for (const auto& shape : *shapes) {
								if (shape.is_string()) {
									config.shapes.push_back(shape.get<std::string>());
								}
							}
						}
						if (config.shapes.empty()) {
							problem(where + " needs \"shapes\": the names of the shapes in the NIF to show");
							continue;
						}
						if (const auto weights = entry.find("weights"); weights != entry.end() && weights->is_string()) {
							const auto value = Lower(weights->get<std::string>());
							if (value == "authored" || value == "body") {
								config.bodyWeights = value == "body";
							} else {
								problem(std::format("{}: \"weights\" is \"body\" (default) or \"authored\", not \"{}\"", where, value));
							}
						}
						if (const auto when = entry.find("when"); when != entry.end() && when->is_string()) {
							const auto value = Lower(when->get<std::string>());
							if (value == "armour" || value == "armor" || value == "always") {
								config.underArmour = value != "always";
							} else {
								problem(std::format("{}: \"when\" is \"always\" (default) or \"armour\", not \"{}\"", where, value));
							}
						}
						if (const auto conds = entry.find("conditions"); conds != entry.end()) {
							if (conds->is_array()) {
								config.conditionsJson = *conds;
								if (!conds->empty()) {
									auto parsed = std::make_shared<Conditions::ConditionList>(Conditions::Parse(*conds, where));
									if (!parsed->valid) {
										problem(where + ": one of its \"conditions\" could not be read (the reason is in OpenMeshReplacer.log): it is not worn until that is fixed");
									}
									config.conditions = std::move(parsed);
								}
							} else {
								problem(where + ": \"conditions\" is a list of conditions, as in an armour definition's rules");
							}
						}
						for (const char* later : { "fit", "onTop" }) {
							if (entry.contains(later)) {
								logger::info("[Underlayer] {}: \"{}\" is not used by this build (positions are not fitted yet).", where, later);
							}
						}
						if (!config.definition.empty()) {
							config.underArmour = false;  // ("when" has no meaning here: it is worn with its armour)
						}
						logger::info("[Underlayer] {}: '{}' = '{}', {} shape(s), weights: {}, worn: {}{}{}.", where, config.id, config.nif, config.shapes.size(),
							config.bodyWeights ? "the body's" : "authored",
							!config.definition.empty() ? (config.layer.empty() ? std::string("by everyone who wears an armour of this definition") : "by everyone who wears an armour of this definition, while its layer '" + config.layer + "' is drawn") :
							config.underArmour ? std::string("only under armour") : std::string("always"),
							config.conditions ? std::format(" while its {} condition(s) hold", config.conditions->items.size()) : std::string(),
							config.enabled ? "" : ", switched off (\"enabled\": false)");
						s_configs.push_back(std::move(config));
					}
				} catch (const std::exception& e) {
					problem(std::format("{}: {}", file, e.what()));
				}
			}
			s_anyBound = bound > 0;
			logger::info("[Underlayer] {} underlayer(s): {} from {} file(s) in '{}' (the player's own), {} from armour definitions (everyone who wears the armour).", s_configs.size(),
				s_configs.size() - bound, files.size(), kFolder, bound);
		}

		// ── attaching ───────────────────────────────────────────────────────────────────────────────────────────
		RE::NiPointer<RE::NiNode> LoadModel(const std::string& a_path)
		{
			if (const auto it = s_models.find(a_path); it != s_models.end()) {
				return it->second;
			}
			RE::BSModelDB::DBTraits::ArgsType args;
			RE::NiPointer<RE::NiNode>         model;
			for (const std::string path : { a_path, "meshes\\" + a_path }) {
				if (RE::BSModelDB::Demand(path.c_str(), model, args) == RE::BSResource::ErrorCode::kNone && model) {
					break;
				}
				model.reset();
			}
			s_models.emplace(a_path, model);  // a failed path is remembered too: no retry every frame
			return model;
		}

		void TakeOut(Attached& a_attached)
		{
			if (a_attached.clone && a_attached.parent && a_attached.clone->parent == a_attached.parent.get()) {
				a_attached.parent->DetachChild2(a_attached.clone.get());
			}
			for (auto& bone : a_attached.carried) {  // after the clone: nothing drawn points at them any more
				if (bone && bone->parent) {
					bone->parent->DetachChild2(bone.get());
				}
			}
		}

		void DetachAll(const char* a_reason)
		{
			if (S->attached.empty()) {
				return;
			}
			for (auto& attached : S->attached) {
				TakeOut(attached);
			}
			logger::info("[Underlayer] {}{} underlayer(s) taken off: {}.", S->who, S->attached.size(), a_reason);
			for (auto& attached : S->attached) {  // freed a moment later: a frame being drawn may still read the buffers
				s_retired.push_back(Retired{ std::move(attached), kRetireFrames });
			}
			S->attached.clear();
			S->attachDue = true;
		}

		// every actor's; leaves the player's state selected
		void DetachEveryone(const char* a_reason)
		{
			for (auto& [id, state] : s_states) {
				S = &state;
				DetachAll(a_reason);
				state.attachDue = true;
			}
			S = &PlayerState();
		}

		// ── the body's weights on a private copy (omr/Reskin.h makes the plan, this puts it into the engine) ───────────────
		template <class T>
		T* Alloc(std::size_t a_count)
		{
			const std::size_t bytes = a_count * sizeof(T);
			auto*             block = bytes ? static_cast<T*>(RE::malloc(bytes)) : nullptr;
			if (block) {
				std::memset(static_cast<void*>(block), 0, bytes);
			}
			return block;
		}

		void Release(void* a_block)
		{
			if (a_block) {
				RE::free(a_block);
			}
		}

		std::uint32_t& RefCount(std::uint8_t* a_object) { return *reinterpret_cast<std::uint32_t*>(a_object + 0x08); }  // NiRefObject::_refCount

		template <class T>
		REX::W32::ID3D11Buffer* Buffer(T* a_buffer) { return reinterpret_cast<REX::W32::ID3D11Buffer*>(a_buffer); }

		RE::NiTransform ToTransform(const Overlap::Xf& a_xf)
		{
			RE::NiTransform out;
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					out.rotate.entry[r][c] = a_xf.r[r][c];
				}
			}
			out.translate.x = a_xf.t.x;
			out.translate.y = a_xf.t.y;
			out.translate.z = a_xf.t.z;
			out.scale       = a_xf.s;
			return out;
		}

		void FreeSkin(PrivateSkin& a_skin)
		{
			// a block something else still points at is leaked, never freed under it
			bool held = (a_skin.partition && RefCount(a_skin.partition) != 1) || (a_skin.data && RefCount(a_skin.data) != 1);
			for (auto* tri : a_skin.triShapes) {
				held = held || (tri && tri->refCount != 1);
			}
			if (held) {
				logger::error("[Underlayer] '{}': a private block is still referenced by something else; it is left allocated (a leak, not a crash).", a_skin.name);
				a_skin = PrivateSkin{};
				return;
			}
			for (auto* buffer : a_skin.vertexBuffers) {
				if (buffer) {
					buffer->Release();
				}
			}
			for (auto* buffer : a_skin.indexBuffers) {
				if (buffer) {
					buffer->Release();
				}
			}
			for (auto* block : a_skin.blocks) {
				Release(block);
			}
			for (auto* tri : a_skin.triShapes) {
				Release(tri);
			}
			for (auto* palette : a_skin.palettes) {
				Release(palette);
			}
			Release(a_skin.table);
			Release(a_skin.partition);
			Release(a_skin.boneData);
			Release(a_skin.data);
			Release(static_cast<void*>(a_skin.bones));
			Release(static_cast<void*>(a_skin.world));
			a_skin = PrivateSkin{};
		}

		// Builds every private block for one shape from a plan. Nothing of the clone is changed here; on failure the
		// caller frees what was built.
		bool BuildSkin(PrivateSkin& a_out, RE::BSGeometry* a_geometry, const Reskin::Plan& a_plan, const NodeMap& a_nodes, std::string& a_error)
		{
			static_assert(sizeof(RE::NiSkinPartition) == 0x28 && sizeof(RE::NiSkinPartition::Partition) == 0x50 && sizeof(RE::NiSkinData) == 0x60 &&
						  sizeof(RE::NiSkinData::BoneData) == 0x58 && sizeof(RE::BSGraphics::TriShape) == 0x30);
			auto* skin                = a_geometry->GetGeometryRuntimeData().skinInstance.get();
			a_out.name                = Str(a_geometry->name.c_str());
			a_out.skin                = skin;
			a_out.originalPartition   = skin->skinPartition;
			a_out.originalData        = skin->skinData;
			a_out.originalBones       = skin->bones;
			a_out.originalWorld       = skin->boneWorldTransforms;
			a_out.originalNumMatrices = skin->numMatrices;
			a_out.originalBoneCount   = skin->skinData->bones;
			a_out.boneCount           = static_cast<std::uint32_t>(a_plan.bones.size());

			const auto*         original = a_out.originalPartition.get();
			const std::uint32_t count    = original->numPartitions;
			const auto*         source   = original->partitions.data();
			const std::size_t   bytes    = a_plan.block.size();

			// the partition, its table, and for each partition a palette, a vertex block and a vertex buffer
			a_out.partition = Alloc<std::uint8_t>(sizeof(RE::NiSkinPartition));
			a_out.table     = Alloc<std::uint8_t>(sizeof(std::size_t) + count * sizeof(RE::NiSkinPartition::Partition));
			if (!a_out.partition || !a_out.table) {
				a_error = "out of memory (partition)";
				return false;
			}
			std::memcpy(a_out.partition, static_cast<const void*>(original), sizeof(RE::NiSkinPartition));
			RefCount(a_out.partition) = 1;  // ours; the skin adds its own
			*reinterpret_cast<std::size_t*>(a_out.table) = count;
			auto* parts = reinterpret_cast<RE::NiSkinPartition::Partition*>(a_out.table + sizeof(std::size_t));
			std::memcpy(static_cast<void*>(parts), static_cast<const void*>(source), count * sizeof(RE::NiSkinPartition::Partition));
			std::memcpy(a_out.partition + 0x18, &parts, sizeof(parts));  // NiSkinPartition::partitions

			for (std::uint32_t i = 0; i < count; ++i) {
				const auto* from = source[i].buffData;
				if (!from || !from->vertexBuffer || !from->indexBuffer) {
					a_error = std::format("partition {} has no buffers", i);
					return false;
				}
				REX::W32::D3D11_BUFFER_DESC desc{};
				Buffer(from->vertexBuffer)->GetDesc(&desc);
				if (desc.byteWidth != bytes) {
					a_error = std::format("the vertex buffer of partition {} holds {} bytes, the shape's vertices are {}", i, desc.byteWidth, bytes);
					return false;
				}
				// every bone, in order: an index byte is an index into the shape's bone list whatever the palette says
				auto* palette = Alloc<std::uint16_t>(a_out.boneCount);
				a_out.palettes.push_back(palette);
				auto* raw = Alloc<std::uint8_t>(bytes);
				a_out.blocks.push_back(raw);
				auto* tri = Alloc<RE::BSGraphics::TriShape>(1);
				a_out.triShapes.push_back(tri);
				if (!palette || !raw || !tri) {
					a_error = "out of memory (buffers)";
					return false;
				}
				tri->refCount = 1;  // ours, from the start: FreeSkin only frees a block nobody else holds
				for (std::uint32_t b = 0; b < a_out.boneCount; ++b) {
					palette[b] = static_cast<std::uint16_t>(b);
				}
				std::memcpy(raw, a_plan.block.data(), bytes);

				// a buffer like the shape's own, on the device that one was made on (asked of the buffer itself)
				REX::W32::ID3D11Device* device = nullptr;
				Buffer(from->vertexBuffer)->GetDevice(&device);
				if (!device) {
					a_error = "no D3D11 device";
					return false;
				}
				REX::W32::D3D11_SUBRESOURCE_DATA init{};
				init.sysMem                    = raw;
				init.sysMemPitch               = static_cast<std::uint32_t>(bytes);
				REX::W32::ID3D11Buffer* buffer = nullptr;
				const auto              result = device->CreateBuffer(&desc, &init, &buffer);
				device->Release();
				if (result < 0 || !buffer) {
					a_error = std::format("the GPU vertex buffer could not be created (HRESULT {:08X})", static_cast<std::uint32_t>(result));
					return false;
				}
				a_out.vertexBuffers.push_back(buffer);
				Buffer(from->indexBuffer)->AddRef();
				a_out.indexBuffers.push_back(Buffer(from->indexBuffer));

				tri->vertexBuffer  = reinterpret_cast<decltype(tri->vertexBuffer)>(buffer);
				tri->indexBuffer   = from->indexBuffer;
				tri->vertexDesc    = from->vertexDesc;
				tri->rawVertexData = raw;
				tri->rawIndexData  = from->rawIndexData;

				parts[i].bones    = palette;
				parts[i].numBones = static_cast<std::uint16_t>(a_out.boneCount);
				parts[i].buffData = tri;
			}

			// the skin data with the new bone list, and the two arrays the skin instance keeps per bone
			const auto* data = a_out.originalData.get();
			a_out.data       = Alloc<std::uint8_t>(sizeof(RE::NiSkinData));
			a_out.boneData   = Alloc<std::uint8_t>(a_out.boneCount * sizeof(RE::NiSkinData::BoneData));
			a_out.bones      = Alloc<RE::NiAVObject*>(a_out.boneCount);
			a_out.world      = Alloc<const RE::NiTransform*>(a_out.boneCount);
			if (!a_out.data || !a_out.boneData || !a_out.bones || !a_out.world) {
				a_error = "out of memory (bones)";
				return false;
			}
			std::memcpy(a_out.data, static_cast<const void*>(data), sizeof(RE::NiSkinData));
			RefCount(a_out.data) = 1;
			auto* entries = reinterpret_cast<RE::NiSkinData::BoneData*>(a_out.boneData);
			for (std::uint32_t i = 0; i < a_out.boneCount; ++i) {
				const auto& bone = a_plan.bones[i];
				if (bone.own >= 0 && static_cast<std::uint32_t>(bone.own) < a_out.originalBoneCount) {
					a_out.bones[i] = a_out.originalBones[bone.own];
					a_out.world[i] = a_out.originalWorld[bone.own];
				} else if (const auto node = a_nodes.find(bone.name); node != a_nodes.end() && node->second) {
					a_out.bones[i] = node->second;
					a_out.world[i] = &node->second->world;
				}
				if (!a_out.bones[i] || !a_out.world[i]) {
					a_error = "the bone '" + bone.name + "' has no node";
					return false;
				}
				entries[i].skinToBone     = ToTransform(bone.skinToBone);
				entries[i].bound.center.x = bone.boundCenter.x;
				entries[i].bound.center.y = bone.boundCenter.y;
				entries[i].bound.center.z = bone.boundCenter.z;
				entries[i].bound.radius   = bone.boundRadius;
				entries[i].boneVertData   = nullptr;
				entries[i].verts          = 0;
			}
			auto* own     = reinterpret_cast<RE::NiSkinData*>(a_out.data);
			own->boneData = entries;
			own->bones    = a_out.boneCount;
			// the copied field is a counted pointer to the shared partition; ours takes its place, not counted, never released
			const void* mine = a_out.partition;
			std::memcpy(a_out.data + 0x10, &mine, sizeof(mine));  // NiSkinData::skinPartition
			return true;
		}

		void InstallSkin(PrivateSkin& a_skin)
		{
			auto* skin                = a_skin.skin;
			skin->skinPartition       = RE::NiPointer<RE::NiSkinPartition>(reinterpret_cast<RE::NiSkinPartition*>(a_skin.partition));
			skin->skinData            = RE::NiPointer<RE::NiSkinData>(reinterpret_cast<RE::NiSkinData*>(a_skin.data));
			skin->bones               = a_skin.bones;
			skin->boneWorldTransforms = a_skin.world;
			if (skin->numMatrices == a_skin.originalBoneCount) {
				skin->numMatrices = a_skin.boneCount;
			}
			a_skin.installed = true;
		}

		// Gives the clone's skin its engine-made pointers back, so the engine destroys only what the engine made.
		void UnwindSkin(PrivateSkin& a_skin)
		{
			if (!a_skin.installed) {
				return;
			}
			auto* skin                = a_skin.skin;
			skin->skinPartition       = a_skin.originalPartition;
			skin->skinData            = a_skin.originalData;
			skin->bones               = a_skin.originalBones;
			skin->boneWorldTransforms = a_skin.originalWorld;
			skin->numMatrices         = a_skin.originalNumMatrices;
			a_skin.installed          = false;
		}

		// the end of a taken-off underlayer: the clone first, with engine data only, then OMR's own blocks
		void Destroy(Attached& a_attached)
		{
			for (auto& skin : a_attached.skins) {
				UnwindSkin(skin);
				skin.originalPartition.reset();
				skin.originalData.reset();
				skin.skin = nullptr;
			}
			a_attached.shapes.clear();
			a_attached.clone.reset();
			for (auto& skin : a_attached.skins) {
				FreeSkin(skin);
			}
			a_attached.skins.clear();
		}

		void CopyShape(RE::BSGeometry* a_geometry, const std::set<std::string>* a_loose, Overlap::RawShape& a_out, NodeMap* a_nodes = nullptr);

		// every skin shape that is drawn on the actor now: the race skin, an armour's own body, the race skin OMR attached
		template <class F>
		void EachBody(RE::Actor* a_actor, RE::NiNode* a_skeleton, F&& a_each)
		{
			std::vector<RE::NiAVObject*> roots;
			if (const auto& biped = a_actor->GetBiped(false); biped) {
				for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal && slot < 32; ++slot) {
					auto* piece = biped->objects[slot].partClone.get();
					if (piece && std::ranges::find(roots, piece) == roots.end()) {
						roots.push_back(piece);
					}
				}
			}
			const std::size_t worn = roots.size();
			for (auto& child : a_skeleton->GetChildren()) {
				if (child && Str(child->name.c_str()) == kSkinName && !child->GetAppCulled()) {
					roots.push_back(child.get());
				}
			}
			for (std::size_t i = 0; i < roots.size(); ++i) {
				auto* root = roots[i];
				RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geometry) {
					if (!Hidden(a_geometry, root) && (i >= worn || IsSkin(a_geometry))) {
						a_each(a_geometry);
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
		}

		// changes when another body is drawn: an armour with its own body put on or hidden, the race skin under it shown
		std::uint64_t BodySignature(RE::Actor* a_actor, RE::NiNode* a_skeleton)
		{
			std::uint64_t hash = 0xCBF29CE484222325ull;
			EachBody(a_actor, a_skeleton, [&](RE::BSGeometry* a_geometry) {
				auto*                skin  = a_geometry->GetGeometryRuntimeData().skinInstance.get();
				const std::uintptr_t entry = reinterpret_cast<std::uintptr_t>(skin ? skin->skinData.get() : nullptr);
				hash                       = ProbeFormat::Fnv1a(&entry, sizeof(entry), hash);
			});
			return hash;
		}

		// Gives a listed shape of a fresh clone (not attached yet, never drawn) the body's weights. Returns what to say.
		std::string GiveBodyWeights(Attached& a_attached, RE::BSGeometry* a_geometry, const std::vector<Overlap::RawShape>& a_bodies, const NodeMap& a_nodes)
		{
			const auto name = Str(a_geometry->name.c_str());
			auto*      skin = a_geometry->GetGeometryRuntimeData().skinInstance.get();
			if (!skin || !skin->skinData || !skin->skinPartition) {
				return "'" + name + "' keeps its authored weights: it has no skin";
			}
			Overlap::RawShape raw;
			raw.name = name;
			CopyShape(a_geometry, nullptr, raw);
			std::vector<const Overlap::RawShape*> bodies;
			for (const auto& body : a_bodies) {
				bodies.push_back(&body);
			}
			// the bone list may grow only while the engine has not sized this skin's matrix buffer for the old one
			const bool     sized = skin->boneMatrices != nullptr || skin->allocatedSize != 0;
			Reskin::Params params;
			params.maxBones  = sized ? (std::min)(skin->skinData->bones, kMaxBones) : kMaxBones;
			const auto plan  = Reskin::Make(raw, bodies, params);
			for (const auto& note : plan.notes) {
				logger::info("[Underlayer] '{}': {}", name, note);
			}
			if (!plan.ok) {
				return "'" + name + "' keeps its authored weights: " + plan.why;
			}
			PrivateSkin built;
			std::string error;
			if (!BuildSkin(built, a_geometry, plan, a_nodes, error)) {
				built.originalPartition.reset();
				built.originalData.reset();
				FreeSkin(built);
				return "'" + name + "' keeps its authored weights: " + error;
			}
			InstallSkin(built);
			std::set<RE::NiAVObject*> seen;
			for (std::uint32_t i = 0; i < built.boneCount; ++i) {
				if (seen.insert(built.bones[i]).second) {
					a_attached.held.emplace_back(built.bones[i]);
				}
			}
			a_attached.skins.push_back(std::move(built));
			auto text = std::format("'{}' {} of {} vertices on the body's weights, bones {} -> {} ({} from the body, {} of its own unused)", name, plan.fromBody, plan.vertices,
				plan.bonesBefore, plan.bones.size(), plan.bonesAdded, plan.bonesUnused);
			if (plan.bonesCut) {
				text += std::format("; {} bone(s) carrying {:.1f} % of the weight left out: the engine had sized this skin for {} bones before it could be changed", plan.bonesCut,
					plan.weightCut * 100.0f, params.maxBones);
			}
			if (sized) {
				text += std::format(" [matrix buffer already there on the fresh copy: {} bytes]", skin->allocatedSize);
			}
			return text;
		}

		// A clone of the model bound to the skeleton by bone name (as SkinRestore binds the race skin), the listed shapes
		// shown and every other shape of the NIF culled.
		//
		// Bones the skeleton does not have (an armour's own bones, e.g. "Blackthorn Chest" under "NPC Spine2 [Spn2]"): the
		// engine would leave such a skin on the clone's own node, which hangs at the actor's root and never moves with the
		// animation (seen in game: the lace chest stayed in the air while the body moved). Each one is hung,
		// with its place from the NIF, on the skeleton bone named like its parent in the NIF, so it follows that bone.
		// Nothing drives it beyond that: no physics runs on an underlayer. A bone without a named parent in the NIF stays
		// where it is and is reported.
		void Attach(const Config& a_config, std::size_t a_index, RE::NiNode* a_skeleton, const std::vector<Overlap::RawShape>& a_bodies, const NodeMap& a_nodes)
		{
			Attached attached;
			attached.config = a_config;
			attached.index  = a_index;
			const auto fail = [&](std::string a_why) {
				attached.state = "NOT attached: " + a_why;
				logger::warn("[Underlayer] '{}' ({}): {}", a_config.id, a_config.nif, attached.state);
				S->attached.push_back(std::move(attached));
			};
			const auto model = LoadModel(a_config.nif);
			if (!model) {
				fail("the NIF could not be loaded (the path is relative to Data\\meshes)");
				return;
			}
			RE::NiPointer<RE::NiAVObject> clone{ static_cast<RE::NiAVObject*>(model->Clone()) };  // as SkinRestore clones the race skin
			if (!clone) {
				fail("the model could not be cloned");
				return;
			}
			std::string                   present;
			std::uint32_t                 unskinned = 0;
			std::vector<RE::NiAVObject*>  nifOnly;  // bones of the listed shapes the skeleton does not have (the clone's own nodes)
			std::set<RE::NiAVObject*>     seen;
			RE::BSVisit::TraverseScenegraphGeometries(clone.get(), [&](RE::BSGeometry* a_geometry) {
				const std::string name   = Str(a_geometry->name.c_str());
				const bool        listed = std::ranges::find(a_config.shapes, name) != a_config.shapes.end();
				if (present.size() < 600) {
					present += (present.empty() ? "'" : ", '") + name + "'";
				}
				auto* skin = a_geometry->GetGeometryRuntimeData().skinInstance.get();
				if (skin && skin->skinData && skin->bones && skin->boneWorldTransforms) {
					for (std::uint32_t i = 0; i < skin->skinData->bones; ++i) {
						auto* bone = skin->bones[i];
						if (!bone) {
							continue;
						}
						auto* target = a_skeleton->GetObjectByName(bone->name);
						if (!target) {
							skin->boneWorldTransforms[i] = &bone->world;  // the clone's own node (hung into the skeleton below)
							if (listed && std::ranges::find(nifOnly, bone) == nifOnly.end()) {
								nifOnly.push_back(bone);
							}
							continue;
						}
						skin->bones[i]               = target;
						skin->boneWorldTransforms[i] = &target->world;
						if (seen.insert(target).second) {
							attached.held.emplace_back(target);  // another mod may take a bone it added out of the skeleton again
						}
					}
					skin->rootParent = a_skeleton;
				} else if (listed) {
					++unskinned;
				}
				if (listed) {
					attached.shapes.push_back(a_geometry);
				} else {
					a_geometry->SetAppCulled(true);
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			if (attached.shapes.empty()) {
				fail(std::format("none of the listed shapes is in the NIF. Its shapes: {}", present));
				return;
			}
			std::string missing;
			for (const auto& wanted : a_config.shapes) {
				if (std::ranges::none_of(attached.shapes, [&](RE::BSGeometry* a_geometry) { return Str(a_geometry->name.c_str()) == wanted; })) {
					missing += (missing.empty() ? "'" : ", '") + wanted + "'";
				}
			}
			// the NIF's own bones: onto the skeleton bone their NIF parent is named after
			std::string hung;
			for (auto* bone : nifOnly) {
				RE::NiAVObject* top = bone;  // the top of a chain of NIF-only nodes moves as one
				while (top->parent && top->parent != clone.get() && !a_skeleton->GetObjectByName(top->parent->name)) {
					top = top->parent;
				}
				const std::string name = Str(bone->name.c_str());
				if (name.starts_with(kCarried)) {
					continue;  // moved with an earlier bone of the same chain
				}
				auto* nifParent = top->parent;
				auto* found     = nifParent && nifParent != clone.get() ? a_skeleton->GetObjectByName(nifParent->name) : nullptr;
				auto* target    = found ? found->AsNode() : nullptr;
				if (!target) {
					attached.loose.insert(name);
					continue;
				}
				if (!Str(top->name.c_str()).starts_with(kCarried)) {
					RE::NiPointer<RE::NiAVObject> keep(top);
					nifParent->DetachChild2(top);
					target->AttachChild(top, true);
					attached.carried.push_back(keep);
					if (top != bone) {
						top->name = (std::string(kCarried) + Str(top->name.c_str())).c_str();
					}
				}
				// another name than the NIF's: a worn armour of the same mod brings its own bone of that name (with physics)
				bone->name = (std::string(kCarried) + name).c_str();
				hung += (hung.empty() ? "" : ", ") + name + " on " + Str(target->name.c_str());
			}
			// the body's weights, while the copy is still OMR's alone: nothing has drawn it yet
			std::string weights;
			if (a_config.bodyWeights) {
				if (a_bodies.empty()) {
					weights = "authored weights for now: no body shape is drawn yet";
				} else {
					for (auto* geometry : attached.shapes) {
						weights += (weights.empty() ? "" : "; ") + GiveBodyWeights(attached, geometry, a_bodies, a_nodes);
					}
				}
			}
			clone->name = kCloneName;
			a_skeleton->AttachChild(clone.get(), true);
			RE::NiUpdateData data{};
			clone->Update(data);
			for (auto& bone : attached.carried) {
				RE::NiUpdateData update{};
				bone->Update(update);
			}
			attached.clone  = clone;
			attached.parent = RE::NiPointer<RE::NiNode>(a_skeleton);
			attached.state  = std::format("attached, {} of {} shape(s)", attached.shapes.size(), a_config.shapes.size());
			if (!missing.empty()) {
				attached.state += "; not in the NIF: " + missing;
			}
			if (unskinned) {
				attached.state += std::format("; {} shape(s) without a skin", unskinned);
			}
			attached.state += a_config.bodyWeights ? "; " + weights : std::string("; authored weights (\"weights\": \"authored\")");
			if (!hung.empty()) {
				attached.state += "; bones of the NIF hung on the skeleton (they follow that bone, without physics): " + hung;
			}
			if (!attached.loose.empty()) {
				std::string names;
				for (const auto& name : attached.loose) {
					names += (names.empty() ? "" : ", ") + name;
				}
				attached.state += std::format("; {} bone(s) the skeleton does not have and the NIF gives no parent for (they stay at the actor's root and do not move with the body): {}",
					attached.loose.size(), names);
			}
			logger::info("[Underlayer] '{}' ({}): {}", a_config.id, a_config.nif, attached.state);
			S->attached.push_back(std::move(attached));
		}

		// ── copying one shape out of the engine ─────────────────────────────────────────────────────────────────
		// Fills a_out with copies; on a shape that cannot be read, a_out.unread says why and it is listed only.
		void CopyShape(RE::BSGeometry* a_geometry, const std::set<std::string>* a_loose, Overlap::RawShape& a_out, NodeMap* a_nodes)
		{
			if (a_geometry->AsDynamicTriShape()) {
				a_out.unread = "a dynamic shape (face geometry): not read by this build";
				return;
			}
			auto* skin = a_geometry->GetGeometryRuntimeData().skinInstance.get();
			if (!skin) {
				a_out.unread = "no skin (a rigid shape): not read by this build";
				return;
			}
			auto* data = skin->skinData.get();
			auto* part = skin->skinPartition.get();
			if (!data || !part || !skin->bones || !data->boneData) {
				a_out.unread = "the skin has no data, no partition or no bones";
				return;
			}
			const auto* parts = part->partitions.data();
			if (!parts || part->numPartitions == 0 || part->numPartitions > 256) {
				a_out.unread = std::format("partition table missing or out of range ({} partitions)", part->numPartitions);
				return;
			}
			if (data->bones == 0 || data->bones > 1024) {
				a_out.unread = std::format("bone count out of range ({})", data->bones);
				return;
			}
			if (part->vertexCount == 0 || part->vertexCount > 65536) {
				a_out.unread = std::format("vertex count out of range ({})", part->vertexCount);
				return;
			}
			a_out.vertexCount              = part->vertexCount;
			a_out.boundCenter              = { a_geometry->worldBound.center.x, a_geometry->worldBound.center.y, a_geometry->worldBound.center.z };
			a_out.boundRadius              = a_geometry->worldBound.radius;
			a_out.rootParentToSkinIdentity = Overlap::IsIdentity(ToXf(data->rootParentToSkin));
			if (!a_out.rootParentToSkinIdentity) {
				a_out.notes.push_back("the skin data's root-parent-to-skin transform is not the identity (it is not part of the skinning product used here)");
			}

			// bones
			std::uint32_t notOwn = 0;
			a_out.bones.resize(data->bones);
			for (std::uint32_t i = 0; i < data->bones; ++i) {
				auto*                  node  = skin->bones[i];
				const RE::NiTransform* world = skin->boneWorldTransforms ? skin->boneWorldTransforms[i] : nullptr;
				if (!world && node) {
					world = &node->world;
				}
				std::array<float, 13> raw{};  // NiTransform: 9 rotation, 3 translation, 1 scale
				static_assert(sizeof(RE::NiTransform) == sizeof(float) * 13);
				if (!world || !SafeCopy(raw.data(), world, sizeof(float) * 13)) {
					a_out.unread = std::format("bone {} has no readable world transform", i);
					return;
				}
				auto& bone = a_out.bones[i];
				bone.name  = node ? Str(node->name.c_str()) : std::format("(bone {})", i);
				if (bone.name.starts_with(kCarried)) {
					bone.name.erase(0, kCarried.size());
					bone.carried = true;
				}
				for (int r = 0; r < 3; ++r) {
					for (int c = 0; c < 3; ++c) {
						bone.world.r[r][c] = raw[static_cast<std::size_t>(r * 3 + c)];
					}
				}
				bone.world.t     = { raw[9], raw[10], raw[11] };
				bone.world.s     = raw[12];
				bone.skinToBone  = ToXf(data->boneData[i].skinToBone);
				bone.boundCenter = { data->boneData[i].bound.center.x, data->boneData[i].bound.center.y, data->boneData[i].bound.center.z };
				bone.boundRadius = data->boneData[i].bound.radius;
				bone.loose       = a_loose && a_loose->contains(bone.name);
				if (a_nodes && node) {
					a_nodes->emplace(bone.name, node);
				}
				notOwn += node && world != &node->world ? 1u : 0u;
			}
			if (notOwn) {
				a_out.notes.push_back(std::format("{} bone transform(s) the renderer reads are not the bone nodes' own world transforms (the renderer's are used)", notOwn));
			}

			// vertices: partition 0's block
			const auto&         first = parts[0];
			const std::uint64_t desc  = RawDesc(first.vertexDesc);
			const auto          layout = Overlap::ReadLayout(desc);
			a_out.partitions.resize(part->numPartitions);
			a_out.partitions[0].vertexDesc = desc;
			a_out.partitions[0].sameBlock  = 1;
			std::size_t bytes = 0;
			if (layout.ok) {  // when not: Overlap::Decode says why and leaves the shape out
				bytes = static_cast<std::size_t>(part->vertexCount) * layout.size;
				if (!first.buffData || !first.buffData->rawVertexData) {
					a_out.unread = "the engine holds no CPU copy of the vertices (partition 0)";
					return;
				}
				if (bytes > kMaxBlock) {
					a_out.unread = "vertex block size out of range";
					return;
				}
				a_out.block.resize(bytes);
				if (!SafeCopy(a_out.block.data(), first.buffData->rawVertexData, bytes)) {
					a_out.block.clear();
					a_out.unread = "the CPU copy of the vertices could not be read";
					return;
				}
				if (RawDesc(first.buffData->vertexDesc) != desc) {
					a_out.notes.push_back("the buffer's vertex layout differs from the partition's (the partition's is used)");
				}
			}

			// triangles and palettes, per partition
			std::vector<std::uint8_t>  scratch;
			std::vector<std::uint16_t> other;
			for (std::uint32_t i = 0; i < part->numPartitions; ++i) {
				const auto& p   = parts[i];
				auto&       out = a_out.partitions[i];
				out.vertexDesc  = RawDesc(p.vertexDesc);
				if (p.strips != 0) {
					a_out.unread = std::format("partition {} is made of strips: not read by this build", i);
					return;
				}
				const std::size_t    indices = static_cast<std::size_t>(p.triangles) * 3;
				const std::uint16_t* copy    = p.buffData ? p.buffData->rawIndexData : nullptr;
				const std::uint16_t* list    = p.triList ? p.triList : copy;
				if (indices) {
					if (!list) {
						a_out.unread = std::format("partition {} has {} triangles and no triangle list", i, p.triangles);
						return;
					}
					out.triList.resize(indices);
					if (!SafeCopy(out.triList.data(), list, indices * sizeof(std::uint16_t))) {
						a_out.unread = std::format("the triangle list of partition {} could not be read", i);
						return;
					}
					if (!p.triList) {
						a_out.notes.push_back(std::format("partition {}: no triangle list, the buffer's CPU index copy is used", i));
					} else if (copy == p.triList) {
						out.sameIndex = 1;
					} else if (copy) {
						other.resize(indices);
						out.sameIndex = SafeCopy(other.data(), copy, indices * sizeof(std::uint16_t)) && other == out.triList ? 1 : 0;
					}
				}
				if (p.bones && p.numBones) {
					out.palette.resize(p.numBones);
					if (!SafeCopy(out.palette.data(), p.bones, static_cast<std::size_t>(p.numBones) * sizeof(std::uint16_t))) {
						out.palette.clear();
						a_out.notes.push_back(std::format("partition {}: the bone palette could not be read", i));
					}
				}
				if (i > 0 && layout.ok) {
					const auto* block = p.buffData ? p.buffData->rawVertexData : nullptr;
					if (!block) {
						out.sameBlock = 0;
					} else if (block == first.buffData->rawVertexData) {
						out.sameBlock = 1;
					} else {
						scratch.resize(bytes);
						out.sameBlock = SafeCopy(scratch.data(), block, bytes) && scratch == a_out.block ? 1 : 0;
					}
				}
			}
		}

		// ── the report ──────────────────────────────────────────────────────────────────────────────────────────
		std::filesystem::path LogPath()
		{
			const auto directory = SKSE::log::log_directory();
			return directory ? *directory / kLogName : std::filesystem::path(kLogName);
		}

		std::string Now()
		{
			const std::time_t now = std::time(nullptr);
			std::tm           local{};
			localtime_s(&local, &now);
			char text[32] = {};
			std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &local);
			return text;
		}

		void Report(RE::PlayerCharacter* a_player, RE::NiNode* a_skeleton, const char* a_trigger)
		{
			const auto start = Clock::now();
			++s_reports;
			Overlap::Header                header;
			std::vector<Overlap::RawShape> shapes;
			header.title = std::format("OMR overlap report #{}   {}   trigger: {}", s_reports, Now(), a_trigger);

			// the actor
			auto*      base   = a_player->GetActorBase();
			auto*      camera = RE::PlayerCamera::GetSingleton();
			const auto root   = ToXf(a_skeleton->world);
			header.lines.push_back(std::format("Actor {:08X}  {}  weight {:.0f}  root at ({:.1f}, {:.1f}, {:.1f}) scale {:.3f}  camera: {}  game {}", a_player->GetFormID(),
				base && base->GetSex() == RE::SEX::kFemale ? "female" : "male", base ? base->weight : 0.0f, root.t.x, root.t.y, root.t.z, root.s,
				camera && camera->IsInFirstPerson() ? "first person (the third-person body is what is measured)" : "third person",
				REL::Module::get().version().string(".")));
			for (const auto& text : s_configProblems) {
				header.problems.push_back("configuration: " + text);
			}

			// worn pieces (third person): every biped object once, by its 3D
			std::map<std::string, std::string> pieces;
			std::vector<RE::NiAVObject*>       roots;
			auto*                              skin  = a_player->GetSkin();
			const auto*                        race  = a_player->GetRace();
			auto*                              rskin = race ? race->skin : nullptr;
			const auto                         gather = [&](RE::NiAVObject* a_root, const std::string& a_owner, bool a_allSkin) {
				std::string   hidden;
				std::uint32_t read = 0;
				RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* a_geometry) {
					const std::string name = Str(a_geometry->name.c_str());
					if (Hidden(a_geometry, a_root)) {
						hidden += (hidden.empty() ? "'" : ", '") + name + "'";
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					auto& shape = shapes.emplace_back();
					shape.name  = name;
					shape.owner = a_owner;
					shape.kind  = a_allSkin || IsSkin(a_geometry) ? Overlap::Kind::kBody : Overlap::Kind::kArmour;
					CopyShape(a_geometry, nullptr, shape);
					++read;
					return RE::BSVisit::BSVisitControl::kContinue;
				});
				if (!hidden.empty()) {
					header.lines.push_back(std::format("  hidden (culled), not measured, in {}: {}", a_owner, hidden));
				}
				return read;
			};
			header.lines.push_back("Worn (third person):");
			if (const auto& biped = a_player->GetBiped(false); biped) {
				for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal && slot < 32; ++slot) {
					const auto& object = biped->objects[slot];
					auto*       piece  = object.partClone.get();
					if (!piece || std::ranges::find(roots, piece) != roots.end()) {
						continue;
					}
					roots.push_back(piece);
					std::string slots;
					for (std::uint32_t other = slot; other < RE::BIPED_OBJECTS::kTotal && other < 32; ++other) {
						if (biped->objects[other].partClone.get() == piece) {
							slots += (slots.empty() ? "" : "+") + std::to_string(other + 30);
						}
					}
					auto*      armor  = object.item ? object.item->As<RE::TESObjectARMO>() : nullptr;
					const bool isSkin = armor && (armor == skin || armor == rskin);
					const auto formID = object.item ? object.item->GetFormID() : 0;
					const auto owner  = std::format("{} [{:08X}] slot {}{}", object.item ? Str(object.item->GetName()) : "?", formID, slots, isSkin ? " (race skin)" : "");
					const bool physics = [&] {
						auto* extra = piece->GetExtraData<RE::NiStringExtraData>(kPhysicsData);
						return extra && extra->value;
					}();
					const auto read = gather(piece, owner, false);
					header.lines.push_back(std::format("  {}: {} shape(s) read{}", owner, read, physics ? "; it has an SMP physics file (its bones are where physics put them this frame)" : ""));
					pieces[std::format("{:08X}@{:X}", formID, reinterpret_cast<std::uintptr_t>(piece))] = owner;
				}
			}
			for (auto& child : a_skeleton->GetChildren()) {  // race skin parts OMR itself attached (SkinRestore)
				if (child && Str(child->name.c_str()) == kSkinName && !child->GetAppCulled()) {
					(void)gather(child.get(), "race skin attached by OMR", true);
				}
			}
			std::string changes;
			for (const auto& [key, label] : pieces) {
				if (!s_lastPieces.contains(key)) {
					changes += "  + " + label;
				}
			}
			for (const auto& [key, label] : s_lastPieces) {
				if (!pieces.contains(key)) {
					changes += "  - " + label;
				}
			}
			header.lines.push_back(s_reports == 1 ? "Since the last report: (this is the first)" : "Since the last report:" + (changes.empty() ? std::string("  the same pieces, the same 3D") : changes));
			s_lastPieces = std::move(pieces);

			// the underlayers
			header.lines.push_back("Underlayers:");
			if (S->attached.empty()) {
				header.lines.push_back(s_configs.empty() ? std::format("  none (no usable entry in {}\\*.json)", kFolder) : std::string("  none attached"));
			}
			for (std::size_t i = 0; i < s_configs.size() && i < S->decisions.size(); ++i) {
				if (!S->decisions[i].wanted && std::ranges::none_of(S->attached, [&](const Attached& a_attached) { return a_attached.index == i; })) {
					header.lines.push_back(std::format("  '{}' from {}: not worn now: {}", s_configs[i].id, s_configs[i].file, S->decisions[i].why));
				}
			}
			for (const auto& attached : S->attached) {
				const auto owner = std::format("underlayer '{}' ({})", attached.config.id, attached.config.nif);
				header.lines.push_back(std::format("  '{}' from {}, {}: {}", attached.config.id, attached.config.file, attached.config.nif, attached.state));
				if (!attached.clone) {
					header.problems.push_back(std::format("underlayer '{}': {}", attached.config.id, attached.state));
					continue;
				}
				if (!attached.shown) {
					header.lines.push_back(std::format("    not worn now, not measured: {}", attached.index < S->decisions.size() ? S->decisions[attached.index].why : std::string("hidden")));
					continue;
				}
				for (auto* geometry : attached.shapes) {
					auto& shape = shapes.emplace_back();
					shape.name  = Str(geometry->name.c_str());
					shape.owner = owner;
					shape.kind  = Overlap::Kind::kUnderlayer;
					CopyShape(geometry, &attached.loose, shape);
				}
			}
			const auto copied = Clock::now();

			// read, skin, measure
			const auto                 toActor = Overlap::Inverse(Overlap::ToD(root));
			std::vector<Overlap::Mesh> meshes(shapes.size());
			for (std::size_t i = 0; i < shapes.size(); ++i) {
				Overlap::Decode(shapes[i], toActor, meshes[i]);
			}
			shapes.clear();
			Overlap::Totals totals;
			const auto      text = Overlap::Analyse(meshes, header, Overlap::Params{}, totals);
			const auto      done = Clock::now();
			const auto      ms   = [](Clock::time_point a_from, Clock::time_point a_to) { return std::chrono::duration_cast<std::chrono::milliseconds>(a_to - a_from).count(); };

			const auto    path = LogPath();
			std::ofstream out(path, s_reports == 1 ? std::ios::trunc : std::ios::app);
			if (!out) {
				logger::error("[Underlayer] overlap report #{}: could not write '{}'.", s_reports, s_logPath);
				s_lastReport = std::format("#{}: the log could not be written", s_reports);
				RE::DebugNotification("OMR: the overlap log could not be written");
				return;
			}
			if (s_reports == 1) {
				out << "Open Mesh Replacer - underlayer overlap log (docs/underlayers.md explains the report)\n";
			}
			out << text << std::format("copied in {} ms, measured in {} ms\n\n", ms(start, copied), ms(copied, done));
			out.close();
			logger::info("[Underlayer] overlap report #{} ({}): {} shape(s), {} not read; underlayer {} vertices: through {}, enclosed {}, tight {}, crossing triangles {}. "
						 "{} + {} ms. -> {}",
				s_reports, a_trigger, meshes.size(), totals.unusable, totals.vertices, totals.through, totals.enclosed, totals.tight, totals.crossing, ms(start, copied),
				ms(copied, done), s_logPath);
			s_lastReport = std::format("#{} at {} ({}): {} underlayer vertices; through {}, enclosed {}, tight {}, crossing triangles {}{}", s_reports, Now().substr(11),
				a_trigger, totals.vertices, totals.through, totals.enclosed, totals.tight, totals.crossing,
				totals.unusable ? std::format("; {} shape(s) NOT read, see the log", totals.unusable) : std::string());
			RE::DebugNotification(std::format("OMR: overlap report #{} written (through {}, crossing {})", s_reports, totals.through, totals.crossing).c_str());
		}
	}

	namespace
	{
		// ── 0.5.5: pieces of really unequipped items ────────────────────────────────────────────────────────────
		// The entries for these components of an item, one for each NIF of it that has shapes of them. Empty: a_why.
		std::vector<Config> KeptConfigs(RE::Actor* a_actor, RE::TESObjectARMO* a_armor, const std::vector<std::string>& a_ids, std::string& a_why)
		{
			std::vector<Config> out;
			const auto*         definition = a_armor ? Definitions::For(a_armor) : nullptr;
			auto*               race       = a_actor->GetRace();
			auto*               npc        = a_actor->GetActorBase();
			if (!definition || !race || !npc) {
				a_why = "it has no definition";
				return out;
			}
			const auto sex   = npc->GetSex() == RE::SEX::kFemale ? RE::SEXES::kFemale : RE::SEXES::kMale;
			const auto other = sex == RE::SEXES::kFemale ? RE::SEXES::kMale : RE::SEXES::kFemale;
			for (auto* addon : a_armor->armorAddons) {
				if (!addon || !addon->IsValidRace(race)) {
					continue;
				}
				auto path = Str(addon->bipedModels[sex].GetModel());
				path      = path.empty() ? Str(addon->bipedModels[other].GetModel()) : path;
				if (path.empty()) {
					continue;
				}
				// the engine blends <name>_0.nif and <name>_1.nif by the wearer's weight; this takes the nearer one
				RE::NiPointer<RE::NiNode> model;
				if (const auto low = Lower(path); npc->weight < 50.0f && low.ends_with("_1.nif")) {
					const auto thin = path.substr(0, path.size() - 5) + "0.nif";
					model           = LoadModel(thin);
					path            = model ? thin : path;
				}
				model = model ? model : LoadModel(path);
				if (!model) {
					a_why = "its mesh '" + path + "' could not be loaded";
					continue;
				}
				Config config;
				RE::BSVisit::TraverseScenegraphGeometries(model.get(), [&](RE::BSGeometry* a_geometry) {
					const auto name  = Str(a_geometry->name.c_str());
					const int  index = IsSkin(a_geometry) ? -1 : definition->ComponentFor(name, false, addon);
					if (index >= 0 && std::ranges::find(a_ids, definition->components[static_cast<std::size_t>(index)].id) != a_ids.end()) {
						config.shapes.push_back(name);
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
				if (!config.shapes.empty()) {
					config.id       = "kept: " + Str(a_armor->GetName());
					config.file     = definition->file;
					config.nif      = path;
					config.keptBy   = a_actor->GetFormID();
					config.keptItem = a_armor->GetFormID();
					out.push_back(std::move(config));
				}
			}
			if (out.empty() && a_why.empty()) {
				a_why = "the pieces that stay on are not in its mesh";
			}
			return out;
		}

		// Follows omr/Real: an entry in s_configs for each kept piece of the actor at work. An entry that is no longer needed
		// is left (the others are known by their place in the list) and used again once nothing is attached for it.
		void SyncKept(RE::Actor* a_actor)
		{
			const auto actor = a_actor->GetFormID();
			auto       now   = Real::Kept(actor);
			if (now.empty() && S->kept.empty()) {
				return;
			}
			for (const auto& old : S->kept) {
				if (std::ranges::any_of(now, [&](const Real::KeptItem& a_kept) { return a_kept.item == old.item; })) {
					S->keptGrace.erase(old.item);
				} else if (!ItemThere(a_actor, old.item) && ++S->keptGrace[old.item] <= kKeptGrace) {
					now.push_back(old);  // equipped again, but its 3D is not there yet: no moment without
				} else {
					S->keptGrace.erase(old.item);
				}
			}
			const auto sorted = [](std::vector<Real::KeptItem> a_list) {
				std::ranges::sort(a_list, {}, &Real::KeptItem::item);
				return a_list;
			};
			now = sorted(std::move(now));
			if (now == S->kept) {
				return;
			}
			const auto gone = [&](const Config& a_config) {
				return a_config.keptItem && a_config.keptBy == actor && std::ranges::find(now, a_config.keptItem, &Real::KeptItem::item) == now.end();
			};
			for (auto it = S->attached.begin(); it != S->attached.end();) {
				if (!gone(it->config)) {
					++it;
					continue;
				}
				TakeOut(*it);
				logger::info("[Underlayer] {}'{}' taken off: its item is worn again, or gone.", S->who, it->config.id);
				s_retired.push_back(Retired{ std::move(*it), kRetireFrames });
				it = S->attached.erase(it);
			}
			for (const auto& item : now) {
				if (std::ranges::find(S->kept, item) != S->kept.end()) {
					continue;
				}
				std::string why;
				auto        made = KeptConfigs(a_actor, RE::TESForm::LookupByID<RE::TESObjectARMO>(item.item), item.ids, why);
				if (made.empty()) {
					logger::warn("[Underlayer] {}the pieces of {:08X} that should stay on cannot be shown: {}.", S->who, item.item, why);
				}
				// Entries this actor left behind for the item (its state was dropped: a load, or it was away) must not count
				// again beside the new ones: nobody's now, free to be used.
				for (auto& config : s_configs) {
					if (config.keptItem == item.item && config.keptBy == actor) {
						config.keptBy = 0;
					}
				}
				for (auto& config : made) {
					const auto free = std::ranges::find_if(s_configs, [&](const Config& a_config) {
						if (!a_config.keptItem) {
							return false;
						}
						const auto index = static_cast<std::size_t>(&a_config - s_configs.data());
						const auto state = s_states.find(a_config.keptBy);
						const bool used  = state != s_states.end() && std::ranges::find(state->second.kept, a_config.keptItem, &Real::KeptItem::item) != state->second.kept.end();
						const bool still = a_config.keptBy == actor && std::ranges::find(now, a_config.keptItem, &Real::KeptItem::item) != now.end();
						return !used && !still && std::ranges::none_of(s_states, [&](const auto& a_state) {
							return std::ranges::any_of(a_state.second.attached, [&](const Attached& a_attached) { return a_attached.index == index; });
						});
					});
					if (free != s_configs.end()) {
						*free = std::move(config);
					} else {
						s_configs.push_back(std::move(config));
					}
				}
			}
			S->kept = std::move(now);
			S->decisions.clear();
			S->decideWait = kDecideFrames;  // decided in this frame
		}

		// The underlayers of the actor at work (S) for this frame: which are worn, culled, made, made again for another
		// body. a_settled: what it wears has just stayed the same for a moment (the automatic report asks).
		void Wear(RE::Actor* a_actor, RE::NiNode* a_skeleton, bool& a_settled)
		{
			// the clones hang on the skeleton they were attached to; a rebuilt 3D (load, race menu) is another one
			for (const auto& attached : S->attached) {
				if (attached.clone && (attached.parent.get() != a_skeleton || attached.clone->parent != a_skeleton)) {
					DetachAll("its 3D was rebuilt");
					break;
				}
			}
			// What is worn and which body is drawn. Once it has stayed the same for a moment: shown underlayers that carry
			// the body's weights are made again for the body that is there now (an armour brings its own body, with its own
			// weights; hidden, the race skin shows instead), and the automatic report is written. Ones that are not shown
			// (their "when" / "conditions") are made again when they are wanted next.
			SyncKept(a_actor);
			bool decide = S->attachDue;
			if (++S->bodyWait >= kBodyCheck) {
				S->bodyWait = 0;
				S->body     = BodySignature(a_actor, a_skeleton);
			}
			if (++S->decideWait >= kDecideFrames) {
				S->decideWait = 0;
				decide       = true;
			}
			const auto stale = [](const Attached& a_attached) { return a_attached.clone && a_attached.config.bodyWeights && a_attached.builtFor != S->equipment; };
			// the body and the worn set as they are at this moment; another value than the tracked one is a change like any other
			const auto lookNow = [&] {
				S->body     = BodySignature(a_actor, a_skeleton);
				S->bodyWait = 0;
				if (const auto fresh = Equipment(a_actor) ^ (S->body * 0x9E3779B97F4A7C15ull); fresh != S->equipment) {
					S->equipment = fresh;
					S->settle    = kSettleFrames;
				}
			};
			if (const auto worn = Equipment(a_actor) ^ (S->body * 0x9E3779B97F4A7C15ull); worn != S->equipment) {
				S->equipment = worn;
				S->settle    = kSettleFrames;
				decide       = decide || !S->kept.empty();  // 0.5.5: the item went, or is there again: its kept pieces in the same frame
			} else if (S->settle > 0 && --S->settle == 0) {
				a_settled = true;
				if (std::ranges::any_of(S->attached, [&](const Attached& a_attached) { return a_attached.shown && stale(a_attached); })) {
					DetachAll("the body under them changed");
					decide = true;
				}
			}

			// Which underlayers are worn now ("when", "conditions"), every few frames. One that is no longer wanted is culled
			// and stays attached: showing it again costs nothing. One that is wanted is put on at once, without waiting for
			// what is worn to settle (seen in game: the wait made it come three quarters of a second after the
			// armour): attached when it is not there, made again when it was made for another body. If the body still
			// changes after that, the settled check above makes it once more.
			if (decide) {
				Decide(a_actor);
				if (std::ranges::any_of(S->attached, [](const Attached& a_attached) {
						return a_attached.clone && !a_attached.shown && a_attached.index < S->decisions.size() && S->decisions[a_attached.index].wanted;
					})) {
					lookNow();  // before one is shown again: is it still for the body that is drawn (the body is looked at only now and then)
				}
				bool remake = false;
				for (auto& attached : S->attached) {
					const bool want = attached.index < S->decisions.size() && S->decisions[attached.index].wanted;
					if (!attached.clone || want == attached.shown) {
						continue;
					}
					if (want && stale(attached)) {
						remake = true;  // made for another body: made again instead of shown
						continue;
					}
					attached.clone->SetAppCulled(!want);
					attached.shown = want;
					logger::info("[Underlayer] {}'{}' {}{}.", S->who, attached.config.id, want ? "worn again" : "not worn now: ", want ? std::string() : S->decisions[attached.index].why);
				}
				if (remake) {
					DetachAll("the body under them changed");  // (asks for the attach below)
				} else if (!S->attachDue) {
					for (std::size_t i = 0; i < S->decisions.size(); ++i) {
						if (S->decisions[i].wanted && std::ranges::none_of(S->attached, [&](const Attached& a_attached) { return a_attached.index == i; })) {
							S->attachDue = true;
							break;
						}
					}
				}
			}
			if (S->attachDue) {
				const bool other = !a_actor->IsPlayerRef();
				if (other && s_othersAttached) {
					return;  // one other actor a frame: making an underlayer for a body takes long (the body's weights); still due
				}
				S->attachDue = false;
				if (S->decisions.size() != s_configs.size()) {
					Decide(a_actor);  // not expected: every path that asks for an attach has decided above in this tick
				}
				std::vector<std::size_t> due;
				for (std::size_t i = 0; i < s_configs.size(); ++i) {
					if (S->decisions[i].wanted && std::ranges::none_of(S->attached, [&](const Attached& a_attached) { return a_attached.index == i; })) {
						due.push_back(i);
					}
				}
				std::vector<Overlap::RawShape> bodies;
				NodeMap                        nodes;
				const auto                     start = Clock::now();
				if (std::ranges::any_of(due, [](std::size_t a_index) { return s_configs[a_index].bodyWeights; })) {
					EachBody(a_actor, a_skeleton, [&](RE::BSGeometry* a_geometry) {
						auto& shape = bodies.emplace_back();
						shape.name  = Str(a_geometry->name.c_str());
						shape.kind  = Overlap::Kind::kBody;
						CopyShape(a_geometry, nullptr, shape, &nodes);
					});
				}
				for (const auto index : due) {
					Attach(s_configs[index], index, a_skeleton, bodies, nodes);
				}
				if (!due.empty()) {
					lookNow();  // what they were made for is what is there at this moment
					for (auto& attached : S->attached) {
						if (std::ranges::find(due, attached.index) != due.end()) {
							attached.builtFor = S->equipment;
						}
					}
					s_othersAttached = s_othersAttached || other;
					logger::info("[Underlayer] {}{} underlayer(s) attached against {} body shape(s) in {} ms.", S->who, due.size(), bodies.size(),
						std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
				}
			}
		}
	}

	void Tick(RE::PlayerCharacter* a_player)
	{
		if (!s_enabled || !a_player) {
			return;
		}
		// underlayers taken off a moment ago: nothing draws them any more, their data goes now
		for (auto it = s_retired.begin(); it != s_retired.end();) {
			if (--it->frames <= 0) {
				Destroy(it->attached);
				it = s_retired.erase(it);
			} else {
				++it;
			}
		}
		s_othersAttached = false;
		Select(a_player);
		auto* skeleton = a_player->Is3DLoaded() ? Skeleton(a_player) : nullptr;
		if (!skeleton) {
			DetachAll("the player has no 3D");
			s_request.store(0);
			return;
		}
		const int  wanted = s_request.exchange(0);
		auto*      ui     = RE::UI::GetSingleton();
		const bool report = wanted != 0 && !(ui && ui->IsMenuOpen(RE::Console::MENU_NAME));
		// the menu wrote a file, or the JSON was edited by hand (looked at when a report is asked for): read it again
		if (std::exchange(s_reloadDue, false) || (report && FolderStamp() != s_stamp)) {
			DetachEveryone("the underlayer JSON or an armour definition changed");
			LoadConfigs();
		}

		Select(a_player);
		bool settled = false;
		Wear(a_player, skeleton, settled);
		if (settled && Settings::Get().overlapReportOnChange && !S->attached.empty()) {
			Report(a_player, skeleton, "worn equipment changed");
		}
		if (report) {
			Report(a_player, skeleton, wanted == 2 ? "menu" : "key");
		}
	}

	namespace
	{
		// it wears an armour whose definition has underlayers of its own
		bool WearsBound(RE::Actor* a_actor)
		{
			const auto& biped = a_actor->GetBiped(false);
			if (!biped || s_boundFiles.empty()) {
				return false;
			}
			for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal && slot < 32; ++slot) {
				const auto* armor      = biped->objects[slot].item ? biped->objects[slot].item->As<RE::TESObjectARMO>() : nullptr;
				const auto* definition = armor && biped->objects[slot].partClone ? Definitions::For(armor) : nullptr;
				if (definition && s_boundFiles.contains(Lower(definition->file))) {
					return true;
				}
			}
			return false;
		}
	}

	// 0.4.5: another actor's turn (omr/Actors, every frame for everyone it manages, after it has applied what is
	// hidden). Only an armour definition's own underlayers are for other actors: an actor that wears no such armour and
	// has nothing on costs one look at what it wears.
	void TickActor(RE::Actor* a_actor)
	{
		if (!s_enabled || !a_actor || a_actor->IsPlayerRef()) {
			return;
		}
		const auto known = s_states.find(a_actor->GetFormID());
		if (!WearsBound(a_actor) && (known == s_states.end() || (known->second.attached.empty() && known->second.kept.empty())) && Real::Kept(a_actor->GetFormID()).empty()) {
			if (known != s_states.end()) {
				s_states.erase(known);
				S = &PlayerState();
			}
			return;
		}
		Select(a_actor);
		auto* skeleton = a_actor->Is3DLoaded() ? Skeleton(a_actor) : nullptr;
		if (!skeleton) {
			DetachAll("its 3D is gone");
		} else {
			bool settled = false;
			Wear(a_actor, skeleton, settled);
		}
		S = &PlayerState();
	}

	void Forget(RE::FormID a_actor)
	{
		if (a_actor == kPlayerId) {
			return;
		}
		if (const auto it = s_states.find(a_actor); it != s_states.end()) {
			S = &it->second;
			DetachAll("OMR no longer manages the actor");
			s_states.erase(it);
		}
		S = &PlayerState();
	}

	void ForgetOthers(const char* a_reason)
	{
		for (auto it = s_states.begin(); it != s_states.end();) {
			if (it->first == kPlayerId) {
				++it;
				continue;
			}
			S = &it->second;
			DetachAll(a_reason);
			it = s_states.erase(it);
		}
		S = &PlayerState();
	}

	bool CanKeep(RE::Actor* a_actor, RE::TESObjectARMO* a_armor, const std::vector<std::string>& a_components, std::string& a_why)
	{
		if (!s_enabled) {
			a_why = "underlayers are off (bUnderlayers = 0)";
			return false;
		}
		return a_actor && !KeptConfigs(a_actor, a_armor, a_components, a_why).empty();
	}

	void ReadShape(RE::BSGeometry* a_geometry, Overlap::RawShape& a_out)
	{
		CopyShape(a_geometry, nullptr, a_out);
	}

	void DrawnSkin(RE::Actor* a_actor, std::vector<RE::BSGeometry*>& a_out)
	{
		if (auto* skeleton = a_actor && a_actor->Is3DLoaded() ? Skeleton(a_actor) : nullptr) {
			EachBody(a_actor, skeleton, [&](RE::BSGeometry* a_geometry) { a_out.push_back(a_geometry); });
		}
	}

	void DefinitionsChanged()
	{
		// only when a definition has, or had, underlayers of its own: reading again takes every underlayer off and makes
		// it anew, which is felt
		bool any = s_anyBound;
		for (const auto& definition : Definitions::All()) {
			any = any || (definition.underlayers.is_array() && !definition.underlayers.empty());
		}
		s_reloadDue = s_reloadDue || any;
	}

	// ── the menu (main thread, as Tick) ─────────────────────────────────────────────────────────────────────────────
	nlohmann::json MenuState()
	{
		auto out        = nlohmann::json::object();
		out["on"]       = s_enabled;
		out["folder"]   = kFolder;
		out["log"]      = s_logPath;
		out["report"]   = s_lastReport;
		out["problems"] = s_configProblems;
		S               = &PlayerState();  // the page shows what the player wears
		auto& list      = out["list"] = nlohmann::json::array();
		for (const auto& config : s_configs) {
			if (config.keptItem) {
				continue;  // 0.5.5: a piece of an unequipped item, not an underlayer of anybody's file
			}
			auto j        = nlohmann::json::object();
			j["id"]       = config.id;
			j["file"]     = config.file;
			j["nif"]      = config.nif;
			j["shapes"]   = config.shapes;
			j["enabled"]  = config.enabled;
			j["menuMade"] = config.menuMade;
			j["weights"]  = config.bodyWeights ? "body" : "authored";
			j["when"]     = config.underArmour ? "armour" : "always";
			j["conditions"] = config.conditionsJson;
			j["definition"] = config.definition;  // 0.4.5: not empty = of that armour definition (everyone who wears the armour)
			j["layer"]      = config.layer;
			const std::size_t index   = static_cast<std::size_t>(&config - s_configs.data());
			const Decision*   decided = index < S->decisions.size() ? &S->decisions[index] : nullptr;
			if (decided && !decided->truth.is_null()) {
				j["truth"] = decided->truth;
			}
			std::string text = config.enabled ? "waiting: it is attached once the player's 3D is there and what is worn has settled" : "switched off";
			bool        worn = false;
			for (const auto& attached : S->attached) {
				if (attached.index == index) {
					text = attached.state;
					worn = attached.clone != nullptr && attached.shown;
				}
			}
			// not worn because of "when" / "conditions": said first, it is not a fault
			const bool resting = config.enabled && decided && !decided->wanted;
			if (resting) {
				text = "not worn now: " + decided->why;
			}
			j["state"]    = text;
			j["attached"] = worn;
			j["resting"]  = resting;
			list.push_back(std::move(j));
		}
		out["worn"] = s_menuWorn;  // for the page's one-click conditions (filled by Tick while the menu is open)
		out["here"] = s_menuHere;
		return out;
	}

	bool MenuCommand(const nlohmann::json& a_command, nlohmann::json& a_replies)
	{
		const auto cmd = a_command.value("cmd", std::string());
		if (!cmd.starts_with("under")) {
			return false;
		}
		auto reply = nlohmann::json::object();
		// only files in the folder, and only those the menu wrote, are changed from the menu
		const auto ownFile = [&](std::filesystem::path& a_path, nlohmann::json& a_doc, std::string& a_error) {
			const auto file = a_command.value("file", std::string());
			if (file.empty() || file.find_first_of("/\\:") != std::string::npos) {
				a_error = "not a file of the Underlayers folder";
				return false;
			}
			a_path = std::filesystem::path(kFolder) / file;
			std::ifstream in(a_path);
			a_doc = in ? nlohmann::json::parse(in, nullptr, false, true) : nlohmann::json();
			if (!a_doc.is_object() || !a_doc.contains("editor")) {
				a_error = file + " was not written by the menu: edit or delete the file itself";
				return false;
			}
			return true;
		};
		const auto write = [](const std::filesystem::path& a_path, const nlohmann::json& a_doc) {
			std::ofstream out(a_path, std::ios::trunc);
			if (out) {
				out << a_doc.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << "\n";
			}
			return static_cast<bool>(out);
		};

		if (cmd == "underPlugins") {  // every plugin with at least one named armour
			std::map<std::string, std::uint32_t> count;
			if (auto* data = RE::TESDataHandler::GetSingleton()) {
				for (auto* armor : data->GetFormArray<RE::TESObjectARMO>()) {
					const auto* file = armor ? armor->GetFile(0) : nullptr;
					const char* name = armor ? armor->GetName() : nullptr;
					if (file && name && *name) {
						++count[std::string(file->fileName)];
					}
				}
			}
			reply["type"]  = "underPlugins";
			auto& plugins = reply["plugins"] = nlohmann::json::array();
			for (const auto& [name, armors] : count) {
				plugins.push_back({ { "name", name }, { "armors", armors } });
			}
		} else if (cmd == "underModel") {  // the shapes in an armour's NIF(s), for the player's race and sex
			const auto plugin = a_command.value("plugin", std::string());
			const auto formID = a_command.value("formID", std::string());
			reply["type"]     = "underModel";
			reply["plugin"]   = plugin;
			reply["formID"]   = formID;
			auto& models      = reply["models"] = nlohmann::json::array();
			RE::FormID id     = 0;
			try {
				id = static_cast<RE::FormID>(std::stoul(formID, nullptr, 16));
			} catch (...) {
			}
			auto* data   = RE::TESDataHandler::GetSingleton();
			auto* form   = data ? data->LookupForm(id & 0x00FFFFFF, plugin) : nullptr;
			auto* armor  = form ? form->As<RE::TESObjectARMO>() : nullptr;
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* base   = player ? player->GetActorBase() : nullptr;
			auto* race   = player ? player->GetRace() : nullptr;
			if (!armor || !base || !race) {
				reply["error"] = "the armour was not found";
			} else {
				const auto               sex = base->GetSex() == RE::SEX::kFemale ? RE::SEXES::kFemale : RE::SEXES::kMale;
				std::vector<std::string> paths;
				for (const bool forRace : { true, false }) {  // the addons for the player's race; without any, every addon
					for (auto* addon : armor->armorAddons) {
						if (!addon || (forRace && !addon->IsValidRace(race))) {
							continue;
						}
						const auto path = Str(addon->bipedModels[sex].GetModel());
						if (!path.empty() && std::ranges::find(paths, path) == paths.end() && paths.size() < 6) {
							paths.push_back(path);
						}
					}
					if (!paths.empty()) {
						break;
					}
				}
				for (const auto& path : paths) {
					auto j      = nlohmann::json::object();
					j["nif"]    = path;
					auto& shapes = j["shapes"] = nlohmann::json::array();
					if (const auto model = LoadModel(path)) {
						RE::BSVisit::TraverseScenegraphGeometries(model.get(), [&](RE::BSGeometry* a_geometry) {
							auto* skin = a_geometry->GetGeometryRuntimeData().skinInstance.get();
							auto* part = skin ? skin->skinPartition.get() : nullptr;
							shapes.push_back({ { "name", Str(a_geometry->name.c_str()) }, { "skinned", skin != nullptr }, { "body", IsSkin(a_geometry) },
								{ "vertices", part ? part->vertexCount : 0u } });
							return RE::BSVisit::BSVisitControl::kContinue;
						});
					} else {
						j["error"] = "the NIF could not be loaded";
					}
					models.push_back(std::move(j));
				}
				if (paths.empty()) {
					reply["error"] = "this armour has no model for your character";
				}
			}
		} else if (cmd == "underAdd") {  // writes Underlayers/<name>.json
			std::string name;
			for (const char c : a_command.value("name", std::string())) {
				if (std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '_' || c == '-') {
					name += c;
				}
			}
			while (!name.empty() && name.back() == ' ') {
				name.pop_back();
			}
			name = name.substr(0, 60);
			if (name.empty()) {
				name = "underlayer";
			}
			const auto nif    = a_command.value("nif", std::string());
			auto       shapes = nlohmann::json::array();
			if (const auto it = a_command.find("shapes"); it != a_command.end() && it->is_array()) {
				for (const auto& shape : *it) {
					if (shape.is_string()) {
						shapes.push_back(shape);
					}
				}
			}
			reply["type"] = "underSaved";
			reply["ok"]   = false;
			std::error_code ec;
			std::filesystem::create_directories(kFolder, ec);
			if (nif.empty() || shapes.empty()) {
				reply["error"] = "pick at least one shape";
			} else {
				// a free name, or a file the menu wrote before under this name (replaced)
				std::filesystem::path path;
				std::string           file;
				for (int n = 1; n < 100; ++n) {
					file = name + (n == 1 ? "" : std::format("-{}", n)) + ".json";
					path = std::filesystem::path(kFolder) / file;
					std::ifstream in(path);
					if (!in) {
						break;
					}
					const auto old = nlohmann::json::parse(in, nullptr, false, true);
					if (old.is_object() && old.contains("editor")) {
						break;
					}
				}
				const auto     id  = std::filesystem::path(file).stem().string();
				nlohmann::json doc = nlohmann::json::object();
				doc["editor"]      = "Written by the OMR menu (Underlayers). You may edit it; the menu can switch off or remove the files it wrote.";
				doc["sources"]     = nlohmann::json::array({ { { "id", id }, { "nif", nif } } });
				doc["underlayers"] = nlohmann::json::array({ { { "id", id }, { "source", id }, { "shapes", shapes }, { "weights", "body" }, { "enabled", true } } });
				if (write(path, doc)) {
					reply["ok"]   = true;
					reply["file"] = file;
					s_reloadDue   = true;
				} else {
					reply["error"] = std::format("{}/{} could not be written", kFolder, file);
				}
			}
			logger::info("[Underlayer] menu: add '{}' from '{}', {} shape(s) -> {}", name, nif, shapes.size(),
				reply["ok"].get<bool>() ? reply["file"].get<std::string>() : reply["error"].get<std::string>());
		} else if (cmd == "underEnable" || cmd == "underRemove" || cmd == "underWeights" || cmd == "underWhen" || cmd == "underConditions") {
			std::filesystem::path path;
			nlohmann::json        doc;
			std::string           error;
			bool                  ok = ownFile(path, doc, error);
			// conditions are read before anything is written: a list OMR cannot read would take the underlayer off
			auto conditions = nlohmann::json::array();
			if (ok && cmd == "underConditions") {
				if (const auto it = a_command.find("conditions"); it != a_command.end() && it->is_array()) {
					conditions = *it;
				}
				bool readable = false;
				try {
					readable = Conditions::Parse(conditions, a_command.value("file", std::string()) + " (menu)").valid;
				} catch (const std::exception&) {  // a field of the wrong kind (text where a number belongs)
				}
				if (!readable) {
					ok    = false;
					error = "a condition is incomplete or unknown (the reason is in OpenMeshReplacer.log); nothing was written";
				}
			}
			const bool armour = Lower(a_command.value("when", std::string("always"))) != "always";
			if (ok && cmd == "underRemove") {
				std::error_code ec;
				ok = std::filesystem::remove(path, ec);
				error = ok ? "" : "the file could not be removed";
			} else if (ok) {
				if (const auto it = doc.find("underlayers"); it != doc.end() && it->is_array()) {
					for (auto& entry : *it) {
						if (!entry.is_object()) {
							continue;
						}
						if (cmd == "underWeights") {
							entry["weights"] = a_command.value("body", true) ? "body" : "authored";
						} else if (cmd == "underWhen") {
							entry["when"] = armour ? "armour" : "always";
						} else if (cmd == "underConditions") {
							if (conditions.empty()) {
								entry.erase("conditions");
							} else {
								entry["conditions"] = conditions;
							}
						} else {
							entry["enabled"] = a_command.value("on", true);
						}
					}
				}
				ok    = write(path, doc);
				error = ok ? "" : "the file could not be written";
			}
			s_reloadDue    = s_reloadDue || ok;
			reply["type"]  = "underChanged";
			reply["ok"]    = ok;
			reply["error"] = error;
			reply["file"]  = a_command.value("file", std::string());
			std::string what = a_command.value("on", true) ? "switched on" : "switched off";
			if (cmd == "underRemove") {
				what = "removed";
			} else if (cmd == "underWeights") {
				what = a_command.value("body", true) ? "now on the body's weights" : "now on its authored weights";
			} else if (cmd == "underWhen") {
				what = armour ? "worn only while an armour piece is drawn" : "worn always";
			} else if (cmd == "underConditions") {
				what = std::format("{} condition(s) saved", conditions.size());
			}
			reply["what"]  = what;
			reply["cmd"]   = cmd;
			logger::info("[Underlayer] menu: {} {} -> {}", cmd, reply["file"].get<std::string>(), ok ? "done" : error);
		} else if (cmd == "underReport") {
			s_request.store(2);
			return true;  // the report itself is the answer (state "report")
		} else {
			return true;  // an "under..." command this build does not know
		}
		a_replies.push_back(std::move(reply));
		return true;
	}

	void Install()
	{
		const auto& settings = Settings::Get();
		if (!settings.underlayers) {
			logger::info("[Underlayer] off (bUnderlayers = 0).");
			return;
		}
		try {
			s_logPath = LogPath().string();
		} catch (...) {  // a user folder name this code page cannot spell
			s_logPath = kLogName;
		}
		LoadConfigs();
		s_enabled = true;
		if (settings.overlapReportKey) {
			Hotkeys::Bind(settings.overlapReportKey, []() {
				if (!Menu::TextFocused()) {
					s_request.store(1);
				}
			});
		}
		logger::info("[Underlayer] on: attach and inspect (no fitting in this build). Overlap report key 0x{:X}{}; report after equipment changes: {}. Log: {}",
			settings.overlapReportKey, settings.overlapReportKey ? "" : " (none)", settings.overlapReportOnChange ? "on" : "off", s_logPath);
	}
}
