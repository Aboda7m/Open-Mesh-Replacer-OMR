#include "omr/Textures.h"
#include "omr/Compat.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <format>
#include <map>
#include <set>
#include <unordered_map>

namespace OMR::Textures
{
	namespace
	{
		struct Entry
		{
			RE::NiPointer<RE::BSGeometry>   geometry;  // kept alive so the pointer key stays this shape
			RE::NiPointer<RE::BSTextureSet> original;  // its texture set before OMR's first swap
			std::string                     applied;   // key of what OMR applied
		};
		std::unordered_map<RE::BSGeometry*, Entry>                      s_entries;
		std::unordered_map<std::string, RE::NiPointer<RE::BSTextureSet>> s_built;  // partial "textures" sets per original

		RE::BSLightingShaderProperty* Lighting(RE::BSGeometry* a_geometry)
		{
			auto* effect = Compat::EffectProperty(a_geometry);
			return effect ? netimmerse_cast<RE::BSLightingShaderProperty*>(effect) : nullptr;
		}

		RE::BSLightingShaderMaterialBase* MaterialOf(RE::BSLightingShaderProperty* a_property)
		{
			return a_property ? static_cast<RE::BSLightingShaderMaterialBase*>(a_property->material) : nullptr;
		}

		void Read(RE::BSTextureSet* a_set, Paths& a_out)
		{
			for (int i = 0; i < 8; ++i) {
				const char* path = a_set ? a_set->GetTexturePath(static_cast<RE::BSTextureSet::Texture>(i)) : nullptr;
				a_out[i]         = path && *path ? Definitions::NormalizeTexturePath(path) : std::string();
			}
		}

		std::string Folder(const std::string& a_path)
		{
			const auto slash = a_path.find_last_of('\\');
			return slash == std::string::npos ? std::string() : a_path.substr(0, slash);
		}

		// The same steps po3-style CommonLib plugins use to change a shape's textures at runtime.
		bool Swap(RE::BSGeometry* a_geometry, RE::BSLightingShaderProperty* a_property, RE::BSTextureSet* a_set)
		{
			auto* material = MaterialOf(a_property);
			if (!material || !a_set) {
				return false;
			}
			auto* copy = static_cast<RE::BSLightingShaderMaterialBase*>(material->Create());
			if (!copy) {
				return false;
			}
			copy->CopyMembers(material);
			copy->ClearTextures();
			copy->OnLoadTextureSet(0, a_set);
			a_property->SetMaterial(copy, true);  // the property takes its own copy of it
			a_property->SetupGeometry(a_geometry);
			a_property->FinishSetupGeometry(a_geometry);
			copy->~BSLightingShaderMaterialBase();
			RE::free(copy);
			return true;
		}

		RE::BSTextureSet* Build(const std::array<bool, 8>& a_has, const Paths& a_paths, const Paths& a_original,
			const std::string& a_key)
		{
			std::string cacheKey = a_key;
			for (const auto& p : a_original) {
				cacheKey += "|" + p;
			}
			if (const auto it = s_built.find(cacheKey); it != s_built.end()) {
				return it->second.get();
			}
			auto* set = RE::BSShaderTextureSet::Create();
			if (!set) {
				return nullptr;
			}
			for (int i = 0; i < 8; ++i) {
				const auto& path = a_has[i] ? a_paths[i] : a_original[i];
				set->SetTexturePath(static_cast<RE::BSTextureSet::Texture>(i), path.c_str());
			}
			s_built.emplace(cacheKey, RE::NiPointer<RE::BSTextureSet>(set));
			return set;
		}

		// map suffixes, longest first: "<name>_n" -> ("<name>", "_n"); a plain diffuse has ""
		std::string StripSuffix(const std::string& a_stem, std::string& a_suffix)
		{
			static const char* kSuffixes[] = { "_rough", "_mask", "_cube", "_msn", "_sk", "_em", "_bl", "_d", "_n", "_m", "_s",
				"_g", "_e", "_p", "_b", "_h" };
			for (const char* s : kSuffixes) {
				const std::string_view sv(s);
				if (a_stem.size() > sv.size() && a_stem.ends_with(sv)) {
					a_suffix = s;
					return a_stem.substr(0, a_stem.size() - sv.size());
				}
			}
			a_suffix.clear();
			return a_stem;
		}

		// through the game's file system: loose files and BSA archives (cached)
		bool Exists(const std::string& a_path)
		{
			static std::unordered_map<std::string, bool> s_exists;
			if (a_path.empty()) {
				return false;
			}
			if (const auto it = s_exists.find(a_path); it != s_exists.end()) {
				return it->second;
			}
			RE::BSResourceNiBinaryStream stream(a_path);
			const bool found = stream.good();
			s_exists.emplace(a_path, found);
			return found;
		}

		// 0.3.9: every TXST record's texture paths, by folder, read in ONE pass the first time any folder is asked for
		// (until 0.3.8 every folder walked all TXST records again). Main thread only, like the rest of this file: the
		// form array is game data with no thread-safety promise, so this is never done on another thread.
		const std::vector<std::string>& TxstPaths(const std::string& a_folder)
		{
			static std::unordered_map<std::string, std::vector<std::string>> s_byFolder;
			static bool                                                       s_indexed = false;
			static const std::vector<std::string>                             s_none;
			if (!s_indexed) {
				s_indexed        = true;
				const auto start = std::chrono::steady_clock::now();
				std::size_t count = 0;
				if (auto* data = RE::TESDataHandler::GetSingleton()) {
					for (auto* txst : data->GetFormArray<RE::BGSTextureSet>()) {
						for (int i = 0; txst && i < 8; ++i) {
							if (const char* p = txst->textures[i].textureName.c_str(); p && *p) {
								auto path = Definitions::NormalizeTexturePath(p);
								s_byFolder[Folder(path)].push_back(std::move(path));  // same order as the old per-folder walk
								++count;
							}
						}
					}
				}
				logger::info("[Textures] texture set records indexed: {} paths in {} folders, {} ms", count, s_byFolder.size(),
					std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
			}
			const auto it = s_byFolder.find(a_folder);
			return it != s_byFolder.end() ? it->second : s_none;
		}

		// lower-case .dds file names (without folder) in a folder: loose files and TXST records' paths (cached)
		const std::vector<std::string>& FolderFiles(const std::string& a_folder)
		{
			static std::map<std::string, std::vector<std::string>> s_files;
			if (const auto it = s_files.find(a_folder); it != s_files.end()) {
				return it->second;
			}
			std::vector<std::string> files;
			const auto add = [&](const std::string& a_path) {
				if (Folder(a_path) != a_folder) {
					return;
				}
				auto name = a_path.substr(a_folder.size() + 1);
				if (name.ends_with(".dds") && std::ranges::find(files, name) == files.end()) {
					files.push_back(std::move(name));
				}
			};
			std::error_code ec;
			const auto      dir = std::filesystem::path("Data") / a_folder;
			if (std::filesystem::is_directory(dir, ec)) {
				for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
					if (e.is_regular_file(ec)) {
						add(Definitions::NormalizeTexturePath(a_folder + "\\" + e.path().filename().string()));
					}
				}
			}
			for (const auto& path : TxstPaths(a_folder)) {
				add(path);
			}
			return s_files.emplace(a_folder, std::move(files)).first->second;
		}

		// per shape: the variant's paths ("" = keep), or false when the shape has no variant diffuse
		bool ResolveVariant(const std::string& a_variant, const Paths& a_original, std::array<bool, 8>& a_has, Paths& a_paths)
		{
			a_has = {};
			const auto diffuse = VariantPath(a_original[0], a_variant);
			if (!Exists(diffuse)) {
				return false;
			}
			for (int i = 0; i < 8; ++i) {
				const auto path = VariantPath(a_original[i], a_variant);
				if (!path.empty() && (i == 0 || Exists(path))) {
					a_has[i]   = true;
					a_paths[i] = path;
				}
			}
			return true;
		}
	}

	bool Current(RE::BSGeometry* a_geometry, Paths& a_out)
	{
		auto* material = MaterialOf(Lighting(a_geometry));
		if (!material || !material->textureSet) {
			return false;
		}
		Read(material->textureSet.get(), a_out);
		return true;
	}

	bool Original(RE::BSGeometry* a_geometry, Paths& a_out)
	{
		if (const auto it = s_entries.find(a_geometry); it != s_entries.end() && it->second.original) {
			Read(it->second.original.get(), a_out);
			return true;
		}
		return Current(a_geometry, a_out);
	}

	void Apply(RE::BSGeometry* a_geometry, const Definitions::TextureSet* a_set)
	{
		auto* property = Lighting(a_geometry);
		auto* material = MaterialOf(property);
		if (!material || !material->textureSet) {
			return;
		}
		if (a_set) {
			if (const auto e = s_entries.find(a_geometry); e != s_entries.end() && e->second.applied == a_set->Key()) {
				return;  // already applied (also skips the variant file checks)
			}
		}
		// a variant this shape has no file for: the shape keeps its own textures
		Paths originalNow;
		if (const auto e = s_entries.find(a_geometry); e != s_entries.end() && e->second.original) {
			Read(e->second.original.get(), originalNow);
		} else {
			Read(material->textureSet.get(), originalNow);
		}
		std::array<bool, 8> variantHas{};
		Paths               variantPaths;
		if (a_set && !a_set->txst && !a_set->variant.empty() &&
			!ResolveVariant(a_set->variant, originalNow, variantHas, variantPaths)) {
			a_set = nullptr;
		}
		const auto wanted = a_set ? a_set->Key() : std::string();
		auto       it     = s_entries.find(a_geometry);
		if (it == s_entries.end()) {
			if (!a_set) {
				return;  // untouched and wanted as it is
			}
			it = s_entries.emplace(a_geometry, Entry{ RE::NiPointer<RE::BSGeometry>(a_geometry), material->textureSet, {} }).first;
		} else if (it->second.applied == wanted) {
			return;
		}

		auto& entry = it->second;
		Paths original;
		Read(entry.original.get(), original);
		RE::BSTextureSet* target = nullptr;
		if (!a_set) {
			target = entry.original.get();
		} else if (a_set->txst) {
			target = a_set->txst;
		} else if (!a_set->variant.empty()) {
			target = Build(variantHas, variantPaths, original, wanted);
		} else if (std::ranges::any_of(a_set->has, [](bool b) { return b; })) {
			target = Build(a_set->has, a_set->paths, original, wanted);
		}
		if (!target) {
			entry.applied = wanted;  // nothing usable (logged at load): don't retry every frame
			return;
		}
		if (!Swap(a_geometry, property, target)) {
			logger::warn("[Textures] '{}': could not copy its material; texture set not changed.", a_geometry->name.c_str());
			entry.applied = wanted;
			return;
		}
		logger::info("[Textures] '{}' -> {}", a_geometry->name.c_str(), a_set ? std::format("'{}' ({})", a_set->name, wanted) : "its own textures");
		if (!a_set) {
			s_entries.erase(it);
		} else {
			entry.applied = wanted;
		}
	}

	bool Held(RE::BSGeometry* a_geometry)
	{
		const auto it = s_entries.find(a_geometry);
		return it != s_entries.end() && !it->second.applied.empty();
	}

	void Prune()
	{
		for (auto it = s_entries.begin(); it != s_entries.end();) {
			it = it->second.geometry->GetRefCount() <= 1 ? s_entries.erase(it) : std::next(it);
		}
	}

	void Reset()
	{
		s_entries.clear();
		s_built.clear();
	}

	void ClearCandidateCache()
	{
		// nothing cached per definition: folder listings and file checks stay valid until the game restarts
	}

	std::string VariantPath(const std::string& a_path, const std::string& a_variant)
	{
		if (a_path.empty() || a_variant.empty()) {
			return {};
		}
		const auto folder = Folder(a_path);
		auto       name   = a_path.substr(folder.empty() ? 0 : folder.size() + 1);
		if (!name.ends_with(".dds")) {
			return {};
		}
		std::string suffix;
		const auto  base = StripSuffix(name.substr(0, name.size() - 4), suffix);
		return (folder.empty() ? std::string() : folder + "\\") + base + "_" + a_variant + suffix + ".dds";
	}

	nlohmann::json Variants(const std::vector<Paths>& a_originals)
	{
		// variant -> how many of the component's shapes have it
		std::map<std::string, std::size_t> found;
		std::size_t                        total = 0;
		for (const auto& original : a_originals) {
			const auto& diffuse = original[0];
			const auto  folder  = Folder(diffuse);
			if (folder.empty()) {
				continue;
			}
			const auto name = diffuse.substr(folder.size() + 1);
			if (!name.ends_with(".dds")) {
				continue;
			}
			++total;
			std::string suffix;
			const auto  base = StripSuffix(name.substr(0, name.size() - 4), suffix);
			const auto  lead = base + "_";
			std::set<std::string> mine;
			for (const auto& file : FolderFiles(folder)) {
				std::string fileSuffix;
				const auto  stem = StripSuffix(file.substr(0, file.size() - 4), fileSuffix);
				// strict: <name>_<variant> with the same map suffix as the shape's diffuse (_d stays _d, none stays none)
				if (fileSuffix != suffix || stem.size() <= lead.size() || !stem.starts_with(lead)) {
					continue;
				}
				mine.insert(stem.substr(lead.size()));
			}
			for (const auto& v : mine) {
				++found[v];
			}
		}
		std::vector<std::pair<std::string, std::size_t>> sorted(found.begin(), found.end());
		std::ranges::stable_sort(sorted, [](const auto& a, const auto& b) { return a.second > b.second; });
		auto out = nlohmann::json::array();
		for (const auto& [variant, count] : sorted) {
			nlohmann::json c = nlohmann::json::object();
			c["kind"]        = "variant";
			c["name"]        = variant;
			c["variant"]     = variant;
			c["shapes"]      = count;
			c["total"]       = total;
			out.push_back(c);
		}
		return out;
	}
}
