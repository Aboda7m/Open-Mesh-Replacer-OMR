#pragma once

// Access that depends on the CommonLibSSE version, in one place.
namespace OMR::Compat
{
	// An armor's / addon's biped slot mask as bits (bit 0 = slot 30).
	template <class T>
	[[nodiscard]] inline std::uint32_t SlotMask(const T* a_form)
	{
		if (!a_form) {
			return 0;
		}
		return static_cast<std::uint32_t>(a_form->GetSlotMask());
	}

	// The shape's shader (effect) property.
	inline RE::NiProperty* EffectProperty(RE::BSGeometry* a_geometry)
	{
		if (!a_geometry) {
			return nullptr;
		}
		return a_geometry->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get();
	}

	// A clone of a scene graph object (NiObject::Clone: objects outside the cloned subtree stay shared, e.g. the bones a
	// skinned shape points at).
	inline RE::NiObject* Clone(RE::NiObject* a_object)
	{
		if (!a_object) {
			return nullptr;
		}
		using func_t = RE::NiObject* (*)(RE::NiObject*);
		static REL::Relocation<func_t> func{ RELOCATION_ID(68835, 70187) };
		return func(a_object);
	}

	// The shape's alpha property (blend / test flags and the alpha-test threshold), or null.
	inline RE::NiAlphaProperty* AlphaProperty(RE::BSGeometry* a_geometry)
	{
		if (!a_geometry) {
			return nullptr;
		}
		auto* property = a_geometry->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kProperty].get();
		return property ? netimmerse_cast<RE::NiAlphaProperty*>(property) : nullptr;
	}
}
