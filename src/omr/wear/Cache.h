#pragma once

#include "omr/wear/Open.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <system_error>
#include <vector>

// 0.5.7: what is worth keeping between games, in Data/SKSE/Plugins/OpenMeshReplacer/Cache/Wear: the compiled filter, and where the tears of an outfit may be
// openings. No textures: those take a third of a millisecond each. Everything here may be deleted at any time; it is worked out again. No game types.
namespace OMR::Wear::Cache
{
	inline constexpr std::uint32_t kVersion = 1;   // of what Open.h answers: raise it when that changes
	inline constexpr std::size_t   kMost    = 32;  // files of one kind; the oldest go first

	inline std::uint64_t Fnv(const void* a_data, std::size_t a_size, std::uint64_t a_hash = 0xCBF29CE484222325ull)
	{
		const auto* bytes = static_cast<const std::uint8_t*>(a_data);
		std::size_t i     = 0;
		for (; i + 8 <= a_size; i += 8) {  // eight at a time: an outfit is some ten megabytes
			std::uint64_t eight;
			std::memcpy(&eight, bytes + i, 8);
			a_hash = (a_hash ^ eight) * 0x100000001B3ull;
			a_hash ^= a_hash >> 32;
		}
		for (; i < a_size; ++i) {
			a_hash = (a_hash ^ bytes[i]) * 0x100000001B3ull;
		}
		return a_hash;
	}
	template <class T>
	std::uint64_t Mix(std::uint64_t a_hash, const T& a_value) { return Fnv(&a_value, sizeof(T), a_hash); }

	// One shape as it was copied, without its pose. Another body, another BodySlide build: another number.
	inline std::uint64_t KeyOf(const Overlap::RawShape& a_raw, bool a_skin, bool a_thin, int a_group, std::uint64_t a_hash)
	{
		a_hash = Mix(Mix(Mix(Mix(a_hash, a_group), std::uint32_t{ a_skin }), std::uint32_t{ a_thin }), a_raw.vertexCount);
		a_hash = Fnv(a_raw.name.data(), a_raw.name.size(), Fnv(a_raw.block.data(), a_raw.block.size(), a_hash));
		for (const auto& part : a_raw.partitions) {
			a_hash = Fnv(part.palette.data(), part.palette.size() * 2, Fnv(part.triList.data(), part.triList.size() * 2, Mix(a_hash, part.vertexDesc)));
		}
		for (const auto& bone : a_raw.bones) {
			a_hash = Mix(Fnv(bone.name.data(), bone.name.size(), a_hash), bone.skinToBone);
		}
		return a_hash;
	}

	// ── bytes ──
	class Writer
	{
	public:
		std::vector<std::uint8_t> out;
		template <class T>
		void Put(const T& a_value)
		{
			const auto* bytes = reinterpret_cast<const std::uint8_t*>(&a_value);
			out.insert(out.end(), bytes, bytes + sizeof(T));
		}
		void Bytes(std::span<const std::uint8_t> a_bytes)  // runs: the maps are mostly all or nothing
		{
			Put(static_cast<std::uint32_t>(a_bytes.size()));
			for (std::size_t i = 0; i < a_bytes.size();) {
				std::size_t n = 1;
				while (i + n < a_bytes.size() && a_bytes[i + n] == a_bytes[i] && n < 0xFFFF) {
					++n;
				}
				Put(static_cast<std::uint16_t>(n)), out.push_back(a_bytes[i]);
				i += n;
			}
		}
	};
	class Reader
	{
	public:
		explicit Reader(std::span<const std::uint8_t> a_in) : _in(a_in) {}
		bool ok = true;
		template <class T>
		T Get()
		{
			T value{};
			if (!ok || _in.size() - _at < sizeof(T)) {
				ok = false;
				return value;
			}
			std::memcpy(&value, _in.data() + _at, sizeof(T));
			_at += sizeof(T);
			return value;
		}
		std::uint32_t Count(std::uint32_t a_most)
		{
			const auto count = Get<std::uint32_t>();
			ok               = ok && count <= a_most;
			return ok ? count : 0;
		}
		std::vector<std::uint8_t> Bytes(std::uint32_t a_most)
		{
			const std::size_t         size = Count(a_most);
			std::vector<std::uint8_t> bytes;
			bytes.reserve(size);
			while (ok && bytes.size() < size) {
				const auto n = Get<std::uint16_t>();
				const auto b = Get<std::uint8_t>();
				ok           = ok && n > 0 && bytes.size() + n <= size;
				if (ok) {
					bytes.insert(bytes.end(), n, b);
				}
			}
			return bytes;
		}
		[[nodiscard]] bool Done() const { return ok && _at == _in.size(); }

	private:
		std::span<const std::uint8_t> _in;
		std::size_t                   _at = 0;
	};

	inline std::vector<std::uint8_t> Pack(const Openings& a_openings)
	{
		Writer w;
		w.Put(static_cast<std::uint32_t>(a_openings.opens.size()));
		for (std::size_t i = 0; i < a_openings.opens.size(); ++i) {
			w.Put(static_cast<std::uint8_t>(a_openings.opens[i] != 0));
			w.Put(static_cast<std::uint32_t>(a_openings.relies[i].size()));
			for (const int other : a_openings.relies[i]) {
				w.Put(static_cast<std::int32_t>(other));
			}
		}
		w.Put(static_cast<std::uint32_t>(a_openings.maps.size()));
		for (const auto& [group, map] : a_openings.maps) {
			w.Put(static_cast<std::int32_t>(group)), w.Put(static_cast<std::uint8_t>(map.any)), w.Bytes(map.may);
		}
		w.Put(static_cast<std::uint32_t>(a_openings.spots.size()));
		for (const auto& [part, spots] : a_openings.spots) {
			w.Put(static_cast<std::int32_t>(part)), w.Put(static_cast<std::uint32_t>(spots.size()));
			for (const auto& list : spots) {
				w.Put(static_cast<std::uint32_t>(list.size()));
				for (const auto& spot : list) {  // a hundredth of a unit is enough for the place, and only for those that may go
					const auto free = static_cast<std::uint8_t>(std::clamp(spot.free, 0.0f, 1.0f) * 255.0f + 0.5f);
					w.Put(free);
					for (const float value : { spot.at.x, spot.at.y, spot.at.z }) {
						if (free) {
							w.Put(static_cast<std::int16_t>(std::clamp(value * 100.0f, -32767.0f, 32767.0f)));
						}
					}
				}
			}
		}
		return std::move(w.out);
	}
	// a_shapes: how many there must be. False: not usable, a_out is not to be looked at.
	inline bool Unpack(std::span<const std::uint8_t> a_bytes, std::size_t a_shapes, Openings& a_out)
	{
		Reader     r(a_bytes);
		const auto count = r.Count(4096);
		if (!r.ok || count != a_shapes) {
			return false;
		}
		a_out = {};
		a_out.opens.resize(count), a_out.relies.resize(count);
		const auto part = [&] {
			const auto index = r.Get<std::int32_t>();
			r.ok             = r.ok && index >= 0 && static_cast<std::size_t>(index) < a_shapes;
			return index;
		};
		for (std::uint32_t i = 0; r.ok && i < count; ++i) {
			a_out.opens[i] = static_cast<char>(r.Get<std::uint8_t>());
			for (auto n = r.Count(count); r.ok && n > 0; --n) {
				a_out.relies[i].insert(part());
			}
		}
		for (auto n = r.Count(4096); r.ok && n > 0; --n) {
			const auto group = part();
			auto&      map   = a_out.maps[group];
			map.any          = r.Get<std::uint8_t>() != 0;
			map.may          = r.Bytes(static_cast<std::uint32_t>(kMap * kMap));
			r.ok             = r.ok && map.may.size() == std::size_t{ kMap } * kMap;
		}
		for (auto n = r.Count(4096); r.ok && n > 0; --n) {
			auto& spots = a_out.spots[part()];
			spots.resize(r.Count(4096));
			for (auto& list : spots) {
				list.resize(r.Count(65536));
				for (auto& spot : list) {
					spot.free = static_cast<float>(r.Get<std::uint8_t>()) / 255.0f;
					if (spot.free > 0.0f) {
						spot.at.x = r.Get<std::int16_t>() / 100.0f, spot.at.y = r.Get<std::int16_t>() / 100.0f, spot.at.z = r.Get<std::int16_t>() / 100.0f;
					}
					if (!r.ok) {
						return false;
					}
				}
			}
		}
		return r.Done();
	}

	// ── files: a mark, the key, a checksum, the bytes ──
	struct Head
	{
		char          mark[4]{ 'O', 'M', 'R', 'C' };
		std::uint32_t version = kVersion;
		std::uint64_t key = 0, sum = 0, size = 0;
	};
	inline bool Read(const std::filesystem::path& a_file, std::uint64_t a_key, std::vector<std::uint8_t>& a_out)
	{
		std::ifstream in(a_file, std::ios::binary);
		Head          head, right;
		if (!in || !in.read(reinterpret_cast<char*>(&head), sizeof(head)) || std::memcmp(head.mark, right.mark, 4) != 0 || head.version != right.version || head.key != a_key || head.size > (64u << 20)) {
			return false;
		}
		a_out.resize(static_cast<std::size_t>(head.size));
		return in.read(reinterpret_cast<char*>(a_out.data()), static_cast<std::streamsize>(a_out.size())) && Fnv(a_out.data(), a_out.size()) == head.sum;
	}
	inline bool Write(const std::filesystem::path& a_file, std::uint64_t a_key, std::span<const std::uint8_t> a_bytes)
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		fs::create_directories(a_file.parent_path(), ec);
		auto aside = a_file;
		aside += ".new";  // a game that ends here leaves no half file under the right name
		{
			std::ofstream out(aside, std::ios::binary | std::ios::trunc);
			Head          head;
			head.key = a_key, head.sum = Fnv(a_bytes.data(), a_bytes.size()), head.size = a_bytes.size();
			if (!out || !out.write(reinterpret_cast<const char*>(&head), sizeof(head)) || !out.write(reinterpret_cast<const char*>(a_bytes.data()), static_cast<std::streamsize>(a_bytes.size()))) {
				return false;
			}
		}
		fs::rename(aside, a_file, ec);
		if (ec) {
			fs::remove(aside, ec);
			return false;
		}
		std::vector<std::pair<fs::file_time_type, fs::path>> files;
		for (const auto& entry : fs::directory_iterator(a_file.parent_path(), ec)) {
			if (entry.path().extension() == a_file.extension()) {
				files.emplace_back(entry.last_write_time(ec), entry.path());
			}
		}
		if (files.size() > kMost) {
			std::ranges::sort(files);
			for (std::size_t i = 0; i + kMost < files.size(); ++i) {
				fs::remove(files[i].second, ec);
			}
		}
		return true;
	}
	inline std::string Name(std::uint64_t a_key)
	{
		std::string out(16, '0');
		for (int i = 15; i >= 0; --i, a_key >>= 4) {
			out[static_cast<std::size_t>(i)] = "0123456789abcdef"[a_key & 15];
		}
		return out;
	}
}
