#pragma once

#include "omr/Overlap.h"
#include "omr/wear/Open.h"

#include <memory>
#include <string>

// 0.5.7: tears in the mesh, for worn shapes whose texture lies on them more than once (lace, stockings), where a hole in the texture would be everywhere.
//
// The shape gets a private skin partition: the same vertices, bones and weights, its own index buffer in which the triangles that are gone have no area. Only the
// pointer in the wearer's own skin instance changes; the partition every copy of the model shares is never written to, and is put back when the armour is
// mended. When another mod has given the shape a partition of its own meanwhile (body morphs), that one is torn from then on, or left alone when mended.
namespace OMR::WearMesh
{
	class Mesh;
	struct Free { void operator()(Mesh* a_mesh) const; };  // not at once: some ticks later, when nobody holds it any more
	using Ptr = std::unique_ptr<Mesh, Free>;

	// Main thread. Triangles whose place in a_order is above a_above go. False: a_why; the shape is as it was.
	bool Tear(Ptr& a_mesh, RE::BSGeometry* a_geometry, const Wear::Order& a_order, int a_above, std::string& a_why);
	// Is what Tear made still what the shape is drawn with?
	[[nodiscard]] bool Holds(const Ptr& a_mesh, RE::BSGeometry* a_geometry);
	// Whole again, and a_mesh let go of.
	void Mend(Ptr& a_mesh, RE::BSGeometry* a_geometry);
	// a_raw was copied from the torn shape: its triangles as they are when whole.
	void Whole(const Ptr& a_mesh, RE::BSGeometry* a_geometry, Overlap::RawShape& a_raw);
	// Each tick. True: something is still waiting to be freed.
	bool Tidy();
}
