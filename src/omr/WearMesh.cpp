#include "omr/WearMesh.h"

#include <REX/W32/D3D11.h>

#include <cstring>
#include <format>
#include <vector>

namespace OMR::WearMesh
{
	namespace
	{
		namespace W32 = REX::W32;
		constexpr int kRest = 30;  // ticks, for frames still on their way

		using Lists = std::vector<std::vector<std::uint16_t>>;  // corners, by partition

		std::uint32_t& RefCount(std::uint8_t* a_object) { return *reinterpret_cast<std::uint32_t*>(a_object + 0x08); }  // NiRefObject::_refCount
		template <class T>
		W32::ID3D11Buffer* Buffer(T* a_buffer) { return reinterpret_cast<W32::ID3D11Buffer*>(a_buffer); }

		RE::NiSkinInstance* SkinOf(RE::BSGeometry* a_geometry) { return a_geometry ? a_geometry->GetGeometryRuntimeData().skinInstance.get() : nullptr; }
	}

	class Mesh
	{
	public:
		RE::NiPointer<RE::NiSkinPartition>      base;           // what it was made from; everything but the triangles is still that one's
		std::shared_ptr<const Lists>            whole;          // the triangles before any was taken
		Lists                                   torn;           // what is drawn: the partition and the shape blocks point in here
		std::uint8_t*                           mine = nullptr; // a NiSkinPartition: one reference is ours, the skin instance adds its own
		std::vector<std::uint64_t>              table;          // the count, then the partitions
		std::vector<RE::BSGraphics::TriShape>   shapes;
		std::vector<W32::ID3D11Buffer*>         buffers;
		int                                     rest = 0;

		Mesh() = default;
		Mesh(const Mesh&) = delete;
		Mesh& operator=(const Mesh&) = delete;
		~Mesh()
		{
			for (auto* buffer : buffers) {
				buffer->Release();
			}
			if (mine) {
				RE::free(mine);
			}
		}
		[[nodiscard]] RE::NiSkinPartition* Partition() const { return reinterpret_cast<RE::NiSkinPartition*>(mine); }
		[[nodiscard]] bool                 In(const RE::NiSkinInstance* a_skin) const { return a_skin && mine && a_skin->skinPartition.get() == Partition(); }
	};

	namespace
	{
		auto& s_old = *new std::vector<std::unique_ptr<Mesh>>;  // (never destroyed when the game ends: the graphics card may be gone by then)

		bool SameTriangles(const RE::NiSkinPartition* a_partition, const Lists& a_lists)
		{
			if (!a_partition || a_partition->numPartitions != a_lists.size()) {
				return false;
			}
			for (std::uint32_t i = 0; i < a_partition->numPartitions; ++i) {
				const auto& part = a_partition->partitions[i];
				if (!part.triList || part.triangles * std::size_t{ 3 } != a_lists[i].size() || std::memcmp(part.triList, a_lists[i].data(), a_lists[i].size() * 2) != 0) {
					return false;
				}
			}
			return true;
		}

		std::shared_ptr<const Lists> Read(const RE::NiSkinPartition* a_partition, std::string& a_why)
		{
			auto lists = std::make_shared<Lists>();
			for (std::uint32_t i = 0; i < a_partition->numPartitions; ++i) {
				const auto&       part  = a_partition->partitions[i];
				const std::size_t count = part.triangles * std::size_t{ 3 };
				if (!part.triList || !count || !part.buffData || !part.buffData->indexBuffer || !part.buffData->vertexBuffer) {
					a_why = std::format("partition {} has no triangles to read", i);
					return nullptr;
				}
				if (part.buffData->rawIndexData && part.buffData->rawIndexData != part.triList && std::memcmp(part.buffData->rawIndexData, part.triList, count * 2) != 0) {
					a_why = std::format("partition {} is drawn with other triangles than it lists", i);
					return nullptr;
				}
				lists->emplace_back(part.triList, part.triList + count);
			}
			return lists;
		}

		// a_order null: whole
		std::unique_ptr<Mesh> Make(RE::NiSkinPartition* a_base, const std::shared_ptr<const Lists>& a_whole, const Wear::Order* a_order, int a_above, std::string& a_why)
		{
			static_assert(sizeof(RE::NiSkinPartition) == 0x28 && sizeof(RE::NiSkinPartition::Partition) == 0x50 && sizeof(RE::BSGraphics::TriShape) == 0x30);
			auto              mesh  = std::make_unique<Mesh>();
			const std::size_t count = a_whole->size();
			mesh->base  = RE::NiPointer<RE::NiSkinPartition>(a_base);
			mesh->whole = a_whole;
			mesh->torn  = *a_whole;
			for (std::size_t i = 0; a_order && i < count && i < a_order->size(); ++i) {
				auto& list = mesh->torn[i];
				for (std::size_t t = 0; t < (*a_order)[i].size() && t * 3 + 2 < list.size(); ++t) {
					if ((*a_order)[i][t] > a_above) {
						list[t * 3 + 1] = list[t * 3 + 2] = list[t * 3];  // no area: the graphics card drops it
					}
				}
			}
			mesh->mine = static_cast<std::uint8_t*>(RE::malloc(sizeof(RE::NiSkinPartition)));
			if (!mesh->mine) {
				a_why = "out of memory";
				return nullptr;
			}
			std::memcpy(mesh->mine, static_cast<const void*>(a_base), sizeof(RE::NiSkinPartition));
			RefCount(mesh->mine) = 1;
			mesh->table.resize(1 + count * sizeof(RE::NiSkinPartition::Partition) / 8);
			mesh->table[0] = count;
			auto* parts    = reinterpret_cast<RE::NiSkinPartition::Partition*>(mesh->table.data() + 1);
			std::memcpy(static_cast<void*>(parts), static_cast<const void*>(a_base->partitions.data()), count * sizeof(RE::NiSkinPartition::Partition));
			std::memcpy(mesh->mine + 0x18, &parts, sizeof(parts));  // NiSkinPartition::partitions
			mesh->shapes.resize(count);
			for (std::size_t i = 0; i < count; ++i) {
				const auto*       from  = parts[i].buffData;
				auto&             list  = mesh->torn[i];
				const std::size_t bytes = list.size() * 2;
				W32::D3D11_BUFFER_DESC desc{};
				Buffer(from->indexBuffer)->GetDesc(&desc);
				if (desc.byteWidth < bytes) {
					a_why = std::format("the index buffer of partition {} holds {} bytes, its triangles are {}", i, desc.byteWidth, bytes);
					return nullptr;
				}
				desc.byteWidth      = static_cast<std::uint32_t>(bytes);
				desc.usage          = W32::D3D11_USAGE_DEFAULT;
				desc.cpuAccessFlags = static_cast<decltype(desc.cpuAccessFlags)>(0);
				W32::D3D11_SUBRESOURCE_DATA content{};
				content.sysMem            = list.data();
				W32::ID3D11Device* device = nullptr;
				Buffer(from->indexBuffer)->GetDevice(&device);  // the one the game's own is on
				if (!device) {
					a_why = "no D3D11 device";
					return nullptr;
				}
				W32::ID3D11Buffer* buffer = nullptr;
				const auto         result = device->CreateBuffer(&desc, &content, &buffer);
				device->Release();
				if (result < 0 || !buffer) {
					a_why = std::format("the index buffer could not be created ({:08X})", static_cast<std::uint32_t>(result));
					return nullptr;
				}
				mesh->buffers.push_back(buffer);
				auto& shape = mesh->shapes[i];
				std::memcpy(static_cast<void*>(&shape), static_cast<const void*>(from), sizeof(shape));
				shape.refCount     = 1;
				shape.indexBuffer  = reinterpret_cast<decltype(shape.indexBuffer)>(buffer);
				shape.rawIndexData = list.data();
				parts[i].triList   = list.data();
				parts[i].buffData  = &shape;
			}
			return mesh;
		}

		void Retire(std::unique_ptr<Mesh> a_mesh)
		{
			if (a_mesh) {
				a_mesh->rest = 0;
				s_old.push_back(std::move(a_mesh));
			}
		}
	}

	void Free::operator()(Mesh* a_mesh) const { Retire(std::unique_ptr<Mesh>(a_mesh)); }

	bool Holds(const Ptr& a_mesh, RE::BSGeometry* a_geometry) { return a_mesh && a_mesh->In(SkinOf(a_geometry)); }

	bool Tear(Ptr& a_mesh, RE::BSGeometry* a_geometry, const Wear::Order& a_order, int a_above, std::string& a_why)
	{
		auto* skin = SkinOf(a_geometry);
		if (!skin || !skin->skinPartition || !skin->skinPartition->numPartitions) {
			a_why = "it has no skin partition";
			return false;
		}
		RE::NiPointer<RE::NiSkinPartition> base = skin->skinPartition;
		std::shared_ptr<const Lists>       whole;
		if (a_mesh && a_mesh->In(skin)) {
			base = a_mesh->base, whole = a_mesh->whole;
		} else if (a_mesh && SameTriangles(base.get(), a_mesh->torn)) {
			whole = a_mesh->whole;  // somebody made a copy of the torn one
		} else {
			whole = Read(base.get(), a_why);
		}
		auto mesh = whole ? Make(base.get(), whole, &a_order, a_above, a_why) : nullptr;
		if (!mesh) {
			return false;
		}
		skin->skinPartition = RE::NiPointer<RE::NiSkinPartition>(mesh->Partition());
		a_mesh              = Ptr(mesh.release());  // (what was there is retired)
		return true;
	}

	void Mend(Ptr& a_mesh, RE::BSGeometry* a_geometry)
	{
		auto* skin = SkinOf(a_geometry);
		if (a_mesh && a_mesh->In(skin)) {
			skin->skinPartition = a_mesh->base;
		} else if (a_mesh && skin && SameTriangles(skin->skinPartition.get(), a_mesh->torn)) {  // a copy of the torn one, made by somebody else
			std::string why;
			if (auto mesh = Make(skin->skinPartition.get(), a_mesh->whole, nullptr, 0, why)) {
				skin->skinPartition = RE::NiPointer<RE::NiSkinPartition>(mesh->Partition());
				Retire(std::move(mesh));  // kept for as long as the shape has it
			}
		}
		a_mesh = nullptr;
	}

	void Whole(const Ptr& a_mesh, RE::BSGeometry* a_geometry, Overlap::RawShape& a_raw)
	{
		const auto* skin = SkinOf(a_geometry);
		if (a_mesh && skin && a_raw.partitions.size() == a_mesh->whole->size() && (a_mesh->In(skin) || SameTriangles(skin->skinPartition.get(), a_mesh->torn))) {
			for (std::size_t i = 0; i < a_raw.partitions.size(); ++i) {
				a_raw.partitions[i].triList = (*a_mesh->whole)[i];
			}
		}
	}

	bool Tidy()
	{
		std::erase_if(s_old, [](const std::unique_ptr<Mesh>& a_mesh) {
			a_mesh->rest = RefCount(a_mesh->mine) == 1 ? a_mesh->rest + 1 : 0;
			return a_mesh->rest > kRest;
		});
		return !s_old.empty();
	}
}
