#pragma once

#include "omr/Conditions.h"
#include "omr/Target.h"

#include <array>
#include <map>
#include <set>
#include <string>
#include <vector>

// Armor definitions: Data/SKSE/Plugins/OpenMeshReplacer/*.json (see docs/examples). Loaded once at kDataLoaded.
namespace OMR::Definitions
{
	struct Rule
	{
		std::string               id;               // "<owner>#<n>", stable across loads (owner = component id or "layer:<id>")
		std::string               comment;
		bool                      hide     = true;  // "effect": "hidden" (default) or "visible"
		bool                      enabled  = true;  // false: switched off by the user file / menu
		int                       priority = 0;
		std::size_t               order    = 0;     // position in the file: ties keep file order
		Conditions::ConditionList conditions;
		nlohmann::json            source;           // the rule's "conditions" as written (shown by the menu)
	};

	// A conjuration-style transition (no effect shader: the armor keeps its own look). An art object (a portal / burst,
	// e.g. Skyrim.esm 3F811 SummonTargetFX) plays around the actor, and the armor's own material fades or dissolves in or
	// out inside it. "transitions": { "onShow", "onHide", "onEquip", "onUnequip" } on the definition, a layer or a
	// component; a component uses its own, else its layer's, else the definition's. onEquip / onUnequip: definition only.
	struct Transition
	{
		bool              set         = false;    // written here (stops the lookup; "false" = written as none)
		bool              none        = false;    // "onShow": false - no transition, also none inherited
		RE::BGSArtObject* art         = nullptr;  // "art": form reference (pluginName + formID, or an editor ID)
		float             artDuration = 3.5f;     // "duration": seconds the art object lives (SummonTargetFX: 3.5)
		float             artScale    = 1.0f;     // 0.5.0 "scale": size of the art, times fEffectScale (omr/Effects.h)
		std::string       attachNode;             // "attachNode": node of the actor's 3D to attach to; empty = the actor
		std::string       animEvent;              // "event": animation graph event sent to the actor (optional gesture)
		float             delay       = -1.0f;    // "revealAt" (show) / "hideAt" (hide): seconds before the fade starts;
		                                          // -1 = 0.333 for a show with art (vanilla PlaceActor), else 0
		float             fadeSeconds = -1.0f;    // "dissolve": { "duration" }: -1 = INI fFadeInSeconds / fFadeOutSeconds
		bool              dissolve    = false;    // "dissolve": { "mode": "dissolve" } alpha-test dissolve, else "fade"

		[[nodiscard]] float Delay(bool a_show) const { return delay >= 0.0f ? delay : (a_show && art ? 0.333f : 0.0f); }
	};

	struct Transitions
	{
		Transition onShow;     // a component / layer turns visible (aliases: onLayerOn)
		Transition onHide;     // turns hidden (aliases: onLayerOff)
		Transition onEquip;    // an armor of the definition is equipped (definition only)
		Transition onUnequip;  // ... unequipped: the art plays, the engine removes the armor at once (definition only)
	};

	// A texture set for a component (0.3.3): either a TXST form, or texture paths per slot (only the slots given change;
	// the rest keep the shape's own textures). Slots are the NIF's BSShaderTextureSet order (NifSkope): 0 diffuse,
	// 1 normal, 2 glow / subsurface, 3 height / parallax, 4 environment (cube map), 5 environment mask, 6 multilayer /
	// inner, 7 backlight / specular.
	struct TextureSet
	{
		std::string                id;
		std::string                name;
		RE::BGSTextureSet*         txst = nullptr;      // "txst": form reference
		std::array<std::string, 8> paths;               // "textures": { "diffuse": "...", ... } (normalised, "textures\...")
		std::array<bool, 8>        has{};               // which slots "textures" sets
		std::string                variant;             // "variant": "black" - per shape, by file name: each shape's own
		                                                // <name>[_d].dds -> <name>_black[_d].dds (same for _n, _m, ...);
		                                                // a shape with no such diffuse keeps its textures
		std::vector<std::string>   shapes;              // "shapes": only these shapes of the component (empty = all)
		bool                       automatic = false;   // has "conditions": used while they are true
		bool                       isDefault = false;   // "default": used when no automatic set matches (instead of the NIF's)
		int                        priority  = 0;
		std::size_t                order     = 0;
		Conditions::ConditionList  conditions;
		nlohmann::json             conditionsSource;
		nlohmann::json             source;              // the entry as written (the menu saves picked candidates with it)
		bool                       user = false;        // from the user file (a detected candidate picked in the menu)

		[[nodiscard]] std::string Key() const;           // what it applies, as text (same textures = same key)
	};

	// A wait before a component switches (0.3.5): while its conditions are true, a new state must hold this long before
	// the component fades / transitions (e.g. 5 s after entering your own house). Written as top-level "delays", or as
	// "delay" on a layer or component (those are checked first). The first matching entry wins; none: INI fSwitchDelay.
	struct Delay
	{
		float                     seconds = 0.0f;
		int                       when    = 2;      // "when": 0 "show", 1 "hide", 2 "both" (default)
		std::vector<std::string>  layers;           // "layers": only components of these layers (empty = any)
		std::vector<std::string>  components;       // "components": only these components (empty = any)
		Conditions::ConditionList conditions;       // "conditions": empty = always
		std::string               comment;
		bool                      undressOnly = false;  // 0.4.1 "onlyWhenUndressing": only while the automatic undress runs
	};

	// Undress sequence (0.3.6): while "undress" conditions are true (e.g. at home), components that turn hidden come off
	// one part after another instead of all fading at once: head, hands, feet, top, bottom (only the parts that have
	// something turning hidden; a hidden head has no step). Each step sends its animation event to the actor (the
	// optional OMR animations, registered by Pandora) and fades its components at "take". When the event is not in the
	// behavior (animations not installed, Pandora not run, or the actor can't play it now) the step is fade only.
	struct UndressStep
	{
		std::string event;              // animation event, e.g. "OMR_UndressTop"; "" = fade only
		float       take     = 1.0f;    // seconds into the step when its components fade (the hands take the piece)
		float       duration = 2.0f;    // seconds until the next step starts
		float       fade     = 0.25f;   // fade time of its components
		float       drop     = -1.0f;   // seconds into the step when the hands let go (0.3.7 drops); -1 = take + 0.45
	};

	// The default step of a body part (the OMR animations' timing; a custom part: no event, default timing). Used for the
	// parts of an "undress" block and, 0.4.1, for the basket's undressing of a definition without one.
	[[nodiscard]] UndressStep DefaultUndressStep(const std::string& a_part);

	struct Undress
	{
		bool                               set = false;  // the definition has an "undress" block
		bool                               enabled     = true;  // 0.4.1 "enabled": false = the author ships it off
		int                                userEnabled = -1;    // 0.4.1 user file "autoUndress": -1 author, 0 off, 1 on
		[[nodiscard]] bool                 On() const { return userEnabled >= 0 ? userEnabled == 1 : enabled; }
		Conditions::ConditionList          conditions;   // empty = always (while the block exists)
		std::vector<std::string>           order;        // part order ("head", "hands", "feet", "top", "bottom", custom)
		std::map<std::string, UndressStep> steps;        // per part
	};

	// 0.4.1 "basket": what undressing into the anchored basket takes off, by place. The first profile whose conditions are
	// true (no conditions: always) decides; none (or no "basket" key): everything that can come off.
	struct BasketPick
	{
		bool                     set = false;  // the object was written
		std::vector<std::string> layers, components, parts;  // a component matches by its layer, its id, or its undress part
	};
	struct BasketProfile
	{
		std::string               id;
		std::string               name;
		Conditions::ConditionList conditions;
		BasketPick                take;  // not written: everything; written: only what it names
		BasketPick                keep;  // what stays on even when "take" names it
		bool                      real = false;      // 0.5.3 "undressMode": the player's items are also unequipped (omr/Real.h)
		bool                      realNpcs = false;  // 0.5.4 ... and those of an NPC that wears this armour
	};

	// 0.4.2 "bonePose": turns bone chains of the worn piece, e.g. SMP tail bones, while the component is shown.
	// Angles in degrees in the frame of the node the chains hang on (+side = the character's right, +up = up). The physics
	// is rebuilt around the new pose (Physics::Update a_rebuild). No NIF, physics file or BodySlide file is changed.
	struct BoneAngle
	{
		float side = 0.0f;
		float up   = 0.0f;
		bool  operator==(const BoneAngle&) const = default;
	};
	struct BonePose
	{
		bool                             set   = false;
		std::string                      chain = "HDT TailBone";  // bones whose name contains this, found through the skin
		float                            side  = 0.0f;            // whole chain: spread over the first "bones" bones
		float                            up    = 0.0f;
		int                              bones = 4;               // 1..32
		std::vector<std::string>         only;                    // chain roots to bend (bone names); empty: every chain
		// bone name -> its own angles, added to the above. A vector, not std::map: MSVC's map move is not noexcept,
		// which would make std::vector<Component> copy on growth (Component cannot be copied: TextureSet).
		std::vector<std::pair<std::string, BoneAngle>> perBone;
		std::array<float, 3>             sideAxis{ 0.0f, 0.894427f, 0.447214f };  // GR Inari, from its NIFs
		std::array<float, 3>             upAxis{ -1.0f, 0.0f, 0.0f };
		int                              priority = 0;            // highest shown per addon wins (ties: first in the file)
		bool operator==(const BonePose&) const = default;
	};

	struct Layer
	{
		std::string       id;
		std::string       name;
		int               order   = 0;     // also the hotkey number (iLayerKey<order>)
		bool              visible = true;  // default when no rule matches
		std::vector<Rule> rules;           // sorted: highest priority first
		int               forced  = -1;    // user file / menu: -1 = rules decide, 0 = always off, 1 = always on
		Transitions       transitions;
	};

	struct Component
	{
		std::string              id;
		std::string              layer;               // layer id; empty = no layer
		bool                     followLayer = true;  // visible iff the layer is (when no own rule matches)
		bool                     visible     = true;  // default when not following a layer
		std::vector<std::string> shapes;              // lower-case patterns, '*' and '?' wildcards
		std::vector<Rule>        rules;               // sorted: highest priority first
		int                      forced      = -1;    // user file / menu: -1 = rules decide, 0 = always off, 1 = always on
		bool                     manageSkin  = false; // may take body-skin shapes (normally left to SkinRestore)
		std::string              physicsFile;         // "physics": { "file" }: SMP file while this component is shown
		int                      physicsPriority = 0; // "physics": { "priority" }: highest shown wins per addon
		BonePose                 bonePose;            // 0.4.2 "bonePose"
		int                      coversBody  = -1;    // 0.4.1 "coversBody": -1 auto (false for lace / sheer names), 0 sheer, 1 covers
		int                      coversHair  = -1;    // "coversHair": -1 auto (its shapes sit on the hair partitions
		                                              // 31 / 41, i.e. 131 / 141), 1 = covers hair, 0 = never (open diadem)
		Transitions              transitions;
		std::vector<TextureSet>  textureSets;         // "textureSets": automatic sets sorted highest priority first
		std::string              textureForced;       // user file / menu: "" = automatic, "original", or a set id
		std::vector<const RE::TESObjectARMA*> addons;  // "fromArmor" / "addons": every shape of these armor addons
		                                               // (no shape names needed; bundles, 0.3.4)
		std::string              groundModel;         // "groundModel": NIF shown in the hand / on the floor when it comes off
		std::string              undressPart;         // "undress": "head" / "hands" / "feet" / "top" / "bottom" / custom;
		                                              // "" = guessed from names and slots, "none" = never in a sequence
		bool                     detectTextures = true;  // the menu offers detected variants ("detectTextures"; off by
		                                                 // default when the author wrote "textureSets" for it)

		// The texture set the component uses now (null = the NIF's own textures).
		[[nodiscard]] const TextureSet* TextureSetFor(RE::Actor* a_actor) const;
		// The entry of a_chosen's id for one shape: entries sharing an id act as one set, each for its "shapes".
		// Null: none of them covers the shape (it keeps its own textures).
		[[nodiscard]] const TextureSet* ForShape(const TextureSet* a_chosen, std::string_view a_shapeName) const;
	};

	enum class AppliesTo
	{
		kAll,
		kPlayer,
		kNpcs
	};

	struct Definition
	{
		std::string                     file;
		std::string                     name;
		int                             priority = 0;
		std::vector<RE::TESObjectARMO*> armors;
		std::vector<Layer>              layers;
		std::vector<Component>          components;
		bool                            replaceArmorSkin = true;   // "replaceArmorSkin": false keeps the armor's own body
		bool                            managesSkin      = false;  // some component has "manageSkin" (implies no replace)
		Transitions                     transitions;
		bool                            detectTextures   = true;   // "detectTextures": default for its components
		std::vector<Delay>              delays;                    // component "delay"s, layer "delay"s, then "delays"
		Undress                         undress;                   // "undress" (0.3.6)
		std::vector<BasketProfile>      basket;                    // "basket" (0.4.1)
		// 0.4.5 "appliesTo": who the definition acts on. "all" (also when not written): the player and every other
		// actor that wears the armour (omr/Actors), each by its own state: the rules are evaluated on that actor. The
		// choices in the user file (a layer or component forced on or off, a rule switched off) are the definition's
		// and hold for everyone. "player": as before 0.4.5. "npcs": everyone but the player (for the player the armour
		// is then left alone, as with management switched off).
		AppliesTo                       appliesTo        = AppliesTo::kAll;
		// "actors": { target }: narrows which other actors it acts on (not written: all of them). Not about the player.
		Actors::Target                  actors;
		// 0.4.5 "underlayers": meshes from other NIFs that belong to this armour, as written (omr/Underlayer reads the
		// entries: the same as in Underlayers/*.json, plus "layer"). Worn by everyone the definition acts on.
		nlohmann::json                  underlayers      = nlohmann::json::array();
		nlohmann::json                  underlayerSources = nlohmann::json::array();  // "sources", as in Underlayers/*.json (a block pasted from there works)
		bool                            editorMade       = false;  // has "editor": written by the menu's editor (0.3.8)
		// 0.3.9: false = the player switched OMR's management of this armor off (user file "managed": false). For() does
		// not return the definition then: its armor is treated like any armor without one.
		bool                            managed          = true;
		// 0.5.0 "manageHeadgear": false = its helmets, hoods and circlets are left to other mods (omr/Headgear.h); the rest of
		// it is managed as ever. headgearUser: the player's choice from the user file (-1 none, 0 off, 1 on).
		bool                            headgear         = true;
		int                             headgearUser     = -1;
		// 0.5.1 "basketSize": how big its pieces lie in a basket, times what fits (omr/BasketFit.h); 0 = not written.
		// basketSizeUser: the player's choice from the user file. Over the "size" of the basket's own file.
		float                           basketSize       = 0.0f;
		float                           basketSizeUser   = 0.0f;
		// "bundle" as read (null carrier: none, or bBundles = 0). Not merged while management is off at game start.
		RE::TESObjectARMO*              bundleCarrier    = nullptr;
		std::vector<RE::TESObjectARMO*> bundleMembers;
		nlohmann::json                  bundleStats;

		// The transition a component uses when it turns visible (a_show) or hidden: its own, else its layer's, else the
		// definition's. Null: none.
		[[nodiscard]] const Transition* TransitionFor(const Component& a_component, bool a_show) const;

		// The wait before a_component turns visible (a_show) or hidden now, or null (no entry matches).
		[[nodiscard]] const Delay* DelayFor(const Component& a_component, bool a_show, RE::Actor* a_actor) const;

		[[nodiscard]] const Layer* FindLayer(const std::string& a_id) const;
		// 0.4.1: the "basket" profile that applies now (null: none; everything comes off)
		[[nodiscard]] const BasketProfile* BasketProfileFor(RE::Actor* a_actor) const;
		// first component whose pattern matches the shape name (case-insensitive); -1 = not managed
		// a_skin: the shape is body skin; only "manageSkin" components match it
		// a_addon: the armor addon the shape's 3D came from (matches "fromArmor" / "addons" components)
		[[nodiscard]] int          ComponentFor(std::string_view a_shapeName, bool a_skin = false,
			const RE::TESObjectARMA* a_addon = nullptr) const;
	};

	// Loads every definition, then each one's user file Data/SKSE/Plugins/OpenMeshReplacer/User/<file> on top of it
	// (forced layers / components, rules switched off). Author files are never written.
	void Load();

	// The menu's editor (0.3.8). ReadRaw: a definition file as written (comments dropped). SaveAuthored: writes a_doc as
	// Data/SKSE/Plugins/OpenMeshReplacer/<a_file> (a_file is cleaned to a plain "<name>.json" and returned); an existing
	// file is only replaced when the editor made it (it has an "editor" key). Neither reloads the definitions.
	[[nodiscard]] bool ReadRaw(const std::string& a_file, nlohmann::json& a_out, std::string& a_error);
	[[nodiscard]] bool SaveAuthored(std::string& a_file, const nlohmann::json& a_doc, std::string& a_error);
	// Ids of the rules of a loaded definition whose conditions could not be read ("layer:<id>#<n>", "<component>#<n>")
	[[nodiscard]] std::vector<std::string> InvalidRules(const std::string& a_file);

	// Menu edits (main thread only). Each one saves the definition's user file at once.
	void SetLayerForced(const std::string& a_file, const std::string& a_layer, int a_forced);
	void SetComponentForced(const std::string& a_file, const std::string& a_component, int a_forced);
	void SetRuleEnabled(const std::string& a_file, const std::string& a_rule, bool a_enabled);
	// 0.3.9: OMR's management of the definition's armor on / off (saved in the user file as "managed": false; the
	// player's other choices stay in the file). Returns a note for the player ("" = nothing to add): a bundle cannot be
	// taken apart while the game runs.
	std::string SetManaged(const std::string& a_file, bool a_managed);
	// 0.4.1: the player's switch for a definition's automatic undress (-1: the author's "enabled", 0 off, 1 on); user file
	void SetAutoUndress(const std::string& a_file, int a_value);
	// 0.5.0 headgear left to other mods. HeadgearManaged: the INI, the player's and the author's choice together. An armor
	// that is headgear (IsHeadgear) of a definition that leaves it alone is Unmanaged(), like one with management off. A
	// hood inside an outfit is a component: HeadParts gives those of one worn piece (a_isSkin: is the shape body skin).
	[[nodiscard]] bool          HeadgearManaged(const Definition& a_definition);
	[[nodiscard]] bool          IsHeadgear(const RE::TESObjectARMO* a_armor);
	[[nodiscard]] std::set<int> HeadParts(const Definition& a_definition, const std::vector<RE::BSGeometry*>& a_geometries,
		const RE::TESObjectARMA* a_addon, bool (*a_isSkin)(RE::BSGeometry*));
	void                        SetHeadgear(const std::string& a_file, int a_value);  // -1 the author's choice; user file
	void                        HeadgearSettingChanged();                             // bManageHeadgear was changed
	// 0.5.1: the "basketSize" of a definition's file (the player's choice, else the author's), 0 = neither says one.
	[[nodiscard]] float         BasketSize(const std::string& a_file);
	void                        SetBasketSize(const std::string& a_file, float a_value);  // 0 the author's choice; user file
	// 0 no bundle, 1 merged into its carrier (this session), 2 not merged (management was off at game start)
	[[nodiscard]] int BundleState(const Definition& a_definition);
	// a_value: "auto", "original" or a texture set id of the component
	void SetTextureForced(const std::string& a_file, const std::string& a_component, const std::string& a_value);
	// A detected candidate picked in the menu ({ "name", "txst" } or { "name", "textures" }): added to the component as
	// a user texture set and used from now on (saved in the user file).
	void PickTextureCandidate(const std::string& a_file, const std::string& a_component, const nlohmann::json& a_candidate);
	[[nodiscard]] bool ShapeMatches(const std::vector<std::string>& a_patterns, std::string_view a_shapeName);

	// Texture paths as OMR compares and writes them: lower case, backslashes, starting with "textures\". "" stays "".
	[[nodiscard]] std::string NormalizeTexturePath(std::string_view a_path);
	// "diffuse" / "normal" / ... / "0".."7" -> slot, -1 unknown; and back
	[[nodiscard]] int         TextureSlot(std::string_view a_name);
	[[nodiscard]] const char* TextureSlotName(int a_slot);
	// The managed definition of an armor (highest priority of those switched on), or null.
	[[nodiscard]] const Definition*              For(const RE::TESObjectARMO* a_armor);
	// Null while For() has one. Otherwise the definition that would manage the armor if its management was on.
	[[nodiscard]] const Definition*              Unmanaged(const RE::TESObjectARMO* a_armor);
	[[nodiscard]] const Definition*              ByFileName(const std::string& a_file);  // null: not loaded
	[[nodiscard]] const std::vector<Definition>& All();

	// Writes Data/SKSE/Plugins/OpenMeshReplacer/Generated/<plugin>_<id>.json for an armor without a definition (once per
	// armor and session, never over an existing file): every shape listed, as a starting point for an author or an AI.
	struct TemplateShape
	{
		std::string                name;
		bool                       skin = false;
		std::array<std::string, 8> textures;  // the shape's texture paths now (slot order as in TextureSet)
	};
	void WriteTemplate(const RE::TESObjectARMO* a_armor, const std::vector<TemplateShape>& a_shapes);
}
