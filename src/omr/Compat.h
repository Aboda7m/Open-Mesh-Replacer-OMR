#pragma once

// Library differences between the 1.6 build (lib/commonlibsse-ng) and the 1.7 build (CommonLibSSE-GG) that are not a
// plain rename (those are in compat/Skyrim17.h).
namespace OMR::Compat
{
	// An armor's / addon's biped slot mask as bits (bit 0 = slot 30). CommonLibSSE-GG returns an EnumSet, NG the enum.
	template <class T>
	[[nodiscard]] inline std::uint32_t SlotMask(const T* a_form)
	{
		if (!a_form) {
			return 0;
		}
#if OMR_SKYRIM_17
		return a_form->GetSlotMask().underlying();
#else
		return static_cast<std::uint32_t>(a_form->GetSlotMask());
#endif
	}

	// The shape's shader (effect) property.
	inline RE::NiProperty* EffectProperty(RE::BSGeometry* a_geometry)
	{
		if (!a_geometry) {
			return nullptr;
		}
#if OMR_SKYRIM_17
		return a_geometry->GetGeometryRuntimeData().shaderProperty.get();
#else
		return a_geometry->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get();
#endif
	}

	// A clone of a scene graph object (NiObject::Clone: objects outside the cloned subtree stay shared, e.g. the bones a
	// skinned shape points at). Same engine function on both versions.
	inline RE::NiObject* Clone(RE::NiObject* a_object)
	{
		if (!a_object) {
			return nullptr;
		}
#if OMR_SKYRIM_17
		return a_object->Clone();
#else
		using func_t = RE::NiObject* (*)(RE::NiObject*);
		static REL::Relocation<func_t> func{ RELOCATION_ID(68835, 70187) };
		return func(a_object);
#endif
	}

	// The shape's alpha property (blend / test flags and the alpha-test threshold), or null.
	inline RE::NiAlphaProperty* AlphaProperty(RE::BSGeometry* a_geometry)
	{
		if (!a_geometry) {
			return nullptr;
		}
#if OMR_SKYRIM_17
		return a_geometry->GetGeometryRuntimeData().alphaProperty.get();
#else
		auto* property = a_geometry->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kProperty].get();
		return property ? netimmerse_cast<RE::NiAlphaProperty*>(property) : nullptr;
#endif
	}
}
