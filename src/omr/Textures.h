#pragma once

#include "omr/Definitions.h"

#include <array>
#include <string>
#include <vector>

// Runtime texture set swaps on the player's armor shapes (0.3.3), and texture set detection for the menu.
//
// A swap gives the shape's lighting shader property a new material: a copy of its own (Create + CopyMembers), with the
// new texture set loaded into it (OnLoadTextureSet), set as the property's material, then Setup/FinishSetupGeometry.
// Only that one shape changes: other actors / shapes keep their own material. The shape's texture set from before OMR's
// first swap is kept and put back the same way when the component goes back to its own textures.
namespace OMR::Textures
{
	using Paths = std::array<std::string, 8>;  // normalised paths per slot (Definitions::TextureSet order), "" = empty

	// The shape's texture paths now / before OMR changed them. False: not a lighting-shader shape with a texture set.
	bool Current(RE::BSGeometry* a_geometry, Paths& a_out);
	bool Original(RE::BSGeometry* a_geometry, Paths& a_out);

	// Makes the shape use a_set (null: its own textures again). Cheap when it already does. The caller never calls this
	// on body skin shapes, and never while the shape's material alpha is mid-fade.
	void Apply(RE::BSGeometry* a_geometry, const Definitions::TextureSet* a_set);

	// The shape uses a texture set of OMR's now (Apply(shape, null) would change something).
	[[nodiscard]] bool Held(RE::BSGeometry* a_geometry);

	// Every tick: forget shapes whose 3D is gone (OMR holds the only reference).
	void Prune();
	// Game loaded / definitions reloaded: forget everything (new 3D starts with the NIF's textures).
	void Reset();

	// Name variants (strict, per shape): a shape whose diffuse is <folder>\<name>[_d].dds has the variant "black" when
	// <folder>\<name>_black[_d].dds exists; its other maps follow the same rule (<name>_n -> <name>_black_n, ...) and
	// keep their own file when the variant has none. Existence is checked through the game's file system (loose files
	// and BSA archives).
	// Path of a_path's variant (no existence check), or "" when a_path is empty.
	std::string VariantPath(const std::string& a_path, const std::string& a_variant);

	// The variants found for a component's shapes (a_originals: each worn shape's own textures), for the menu. Found in
	// the shapes' folders: loose .dds files (Data/textures, MO2 included) and TXST records' diffuse paths (which also
	// covers files inside BSAs). Each entry: { "kind": "variant", "name", "variant", "shapes": matched, "total" }.
	nlohmann::json Variants(const std::vector<Paths>& a_originals);
	void           ClearCandidateCache();
}
