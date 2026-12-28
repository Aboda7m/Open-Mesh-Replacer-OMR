#include "omr/Physics.h"
#include "omr/Settings.h"

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <filesystem>
#include <format>
#include <mutex>
#include <set>
#include <unordered_map>

namespace OMR::Physics
{
	namespace
	{
		constexpr auto kExtraData = "HDT Skinned Mesh Physics Object";
		constexpr auto kScript    = "DynamicHDT";

		struct Attach
		{
			std::string        original;  // the file this part clone started with: the NIF's own, then Faster HDT-SMP's answer
			std::string        current;   // what we last asked for (starts as the original)
			RE::TESObjectARMA* addon  = nullptr;
			RE::TESObjectARMO* armor  = nullptr;
			std::uint32_t      id     = 0;      // matches Faster HDT-SMP's answer to this record
			bool               asked  = false;  // waiting for that answer
			bool               sure   = false;  // the original is Faster HDT-SMP's own answer ("" then means: no physics)
			int                waited = 0;      // ticks since asked
			bool               warned = false;  // "cannot go back: starting file unknown" was logged
			bool               rebuild = false; // 0.4.2: a rebuild around a new bone pose is due
			bool               flip    = false; // the last rebuild sent the other spelling (Faster HDT-SMP holds that one)
		};
		constexpr int kAnswerTicks = 180;  // about 3 s; after that the mesh's own entry is used

		// DynamicHDT.QueryCurrentPhysicsFile answers on the Papyrus thread
		struct Answered
		{
			std::uint32_t id    = 0;
			bool          valid = false;  // a string came back (false: the function does not exist)
			std::string   file;
		};
		std::mutex            s_answerLock;
		std::vector<Answered> s_answers;
		std::uint32_t         s_serial = 0;

		std::unordered_map<RE::NiAVObject*, Attach> s_attaches;
		int                                         s_available = -1;  // -1 unknown, 0 no, 1 yes
		bool                                        s_failLogged = false;
		std::set<std::string>                       s_missingLogged;

		// "SKSE/Plugins/x.xml" and "skse\plugins\X.XML" are the same file
		std::string Normal(std::string a_path)
		{
			std::ranges::replace(a_path, '/', '\\');
			std::ranges::transform(a_path, a_path.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			while (a_path.starts_with("data\\")) {
				a_path.erase(0, 5);
			}
			return a_path;
		}

		// the same file for Windows and the archives, another string for Faster HDT-SMP: the first letter's case switched
		std::string OtherSpelling(std::string a_path)
		{
			for (auto& c : a_path) {
				if (c >= 'a' && c <= 'z') {
					c = static_cast<char>(c - 'a' + 'A');
					break;
				}
				if (c >= 'A' && c <= 'Z') {
					c = static_cast<char>(c - 'A' + 'a');
					break;
				}
			}
			return a_path;
		}

		std::string GamePath(std::string a_path)  // as written inside a NIF: backslashes, relative to Data
		{
			std::ranges::replace(a_path, '/', '\\');
			if (a_path.size() >= 5 && _strnicmp(a_path.c_str(), "data\\", 5) == 0) {
				a_path.erase(0, 5);
			}
			return a_path;
		}

		bool Available()
		{
			if (s_available >= 0) {
				return s_available == 1;
			}
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!GetModuleHandleW(L"hdtSMP64.dll")) {
				logger::info("[Physics] Faster HDT-SMP (hdtSMP64.dll) is not loaded: \"physics\" keys are ignored.");
				s_available = 0;
			} else if (!vm || !vm->TypeIsValid(kScript)) {
				logger::info("[Physics] the Papyrus script {} (Scripts/DynamicHDT.pex from Faster HDT-SMP) is missing: "
							 "\"physics\" keys are ignored.", kScript);
				s_available = 0;
			} else {
				logger::info("[Physics] Faster HDT-SMP and {} found: per-component physics files enabled.", kScript);
				s_available = 1;
			}
			return s_available == 1;
		}

		class Result final : public RE::BSScript::IStackCallbackFunctor
		{
		public:
			explicit Result(std::string a_what) : _what(std::move(a_what)) {}

			void operator()(RE::BSScript::Variable a_result) override
			{
				if (a_result.IsBool() && a_result.GetBool()) {
					return;
				}
				if (!s_failLogged) {
					s_failLogged = true;
					logger::warn("[Physics] DynamicHDT.ReloadPhysicsFile returned false for {} (logged once per session; "
								 "Faster HDT-SMP version without this function, or the addon was not found).", _what);
				}
			}

			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

		private:
			std::string _what;
		};

		std::string ExtraFile(const RE::NiAVObject* a_object)
		{
			auto* extra = a_object ? a_object->GetExtraData<RE::NiStringExtraData>(kExtraData) : nullptr;
			return (extra && extra->value) ? std::string(extra->value) : std::string();
		}

		// Faster HDT-SMP reads the file name from the loaded model's root before the armor is attached
		// (ActorManager::Skeleton::addArmor -> DefaultBBP::scanBBP); the attached part clone no longer has it. So read it
		// the same way: from the addon's model file for the actor's sex.
		std::string ModelFile(RE::Actor* a_actor, RE::TESObjectARMA* a_addon, std::string& a_path)
		{
			auto*      npc = a_actor ? a_actor->GetActorBase() : nullptr;
			const auto sex = (npc && npc->GetSex() == RE::SEX::kFemale) ? RE::SEXES::kFemale : RE::SEXES::kMale;
			const char* model = a_addon->bipedModels[sex].GetModel();
			if (!model || !*model) {
				model = a_addon->bipedModels[sex == RE::SEXES::kFemale ? RE::SEXES::kMale : RE::SEXES::kFemale].GetModel();
			}
			if (!model || !*model) {
				return {};
			}
			a_path = model;
			RE::BSModelDB::DBTraits::ArgsType args;
			for (const std::string path : { std::string(model), "meshes\\" + std::string(model) }) {
				RE::NiPointer<RE::NiNode> root;
				if (RE::BSModelDB::Demand(path.c_str(), root, args) == RE::BSResource::ErrorCode::kNone && root) {
					return ExtraFile(root.get());
				}
			}
			return {};
		}

		class Ignored final : public RE::BSScript::IStackCallbackFunctor
		{
		public:
			void operator()(RE::BSScript::Variable) override {}
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}
		};

		class Answer final : public RE::BSScript::IStackCallbackFunctor
		{
		public:
			explicit Answer(std::uint32_t a_id) : _id(a_id) {}

			void operator()(RE::BSScript::Variable a_result) override
			{
				Answered answer{ _id, a_result.IsString(), {} };
				if (answer.valid) {
					const std::string_view file = a_result.GetString();
					answer.file                 = std::string(file);
				}
				std::scoped_lock lock(s_answerLock);
				s_answers.push_back(std::move(answer));
			}

			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

		private:
			std::uint32_t _id;
		};

		// Asks Faster HDT-SMP which physics file it uses for the addon now. False: the call could not be started.
		bool Ask(RE::Actor* a_actor, RE::TESObjectARMA* a_addon, std::uint32_t a_id)
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm) {
				return false;
			}
			auto* args = RE::MakeFunctionArguments(std::move(a_actor), std::move(a_addon), false);  // verbose_log = false
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback{ new Answer(a_id) };
			return vm->DispatchStaticCall(kScript, "QueryCurrentPhysicsFile", args, callback);
		}

		bool Reload(RE::Actor* a_actor, RE::TESObjectARMA* a_addon, const std::string& a_file, const std::string& a_what)
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm) {
				return false;
			}
			auto*                                             args = RE::MakeFunctionArguments(std::move(a_actor), std::move(a_addon),
				RE::BSFixedString(a_file), false, false);  // persist = false: OMR owns the state; verbose_log = false
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback{ new Result(a_what) };
			return vm->DispatchStaticCall(kScript, "ReloadPhysicsFile", args, callback);
		}
	}

	void Update(RE::Actor* a_actor, const std::vector<Want>& a_wants, const std::vector<RE::NiAVObject*>& a_worn,
		const std::vector<Rebuild>& a_rebuild)
	{
		// answers of Faster HDT-SMP to "which file do you use for this addon": that is the file to go back to
		{
			std::vector<Answered> answers;
			{
				std::scoped_lock lock(s_answerLock);
				answers.swap(s_answers);
			}
			for (const auto& answer : answers) {
				for (auto& [root, attach] : s_attaches) {
					if (attach.id != answer.id || !attach.asked || attach.sure) {
						continue;
					}
					const auto what = std::format("{} / {:08X}", attach.armor ? attach.armor->GetName() : "?",
						attach.addon ? attach.addon->GetFormID() : 0u);
					if (!answer.valid) {
						attach.asked = false;
						logger::info("[Physics] {}: this Faster HDT-SMP has no DynamicHDT.QueryCurrentPhysicsFile; the mesh's "
									 "own entry is used as its starting file.", what);
						continue;
					}
					if (Normal(answer.file) != Normal(attach.original)) {
						logger::info("[Physics] {}: Faster HDT-SMP uses {} (the mesh itself names {}); that is its starting "
									 "file.", what, answer.file.empty() ? "no physics file" : answer.file.c_str(),
							attach.original.empty() ? "none" : attach.original.c_str());
					}
					attach.original = answer.file;
					attach.current  = answer.file;  // nothing was changed while waiting
					attach.sure     = true;
				}
			}
		}

		int  usable   = -1;  // asked only when needed: Available() logs once when Faster HDT-SMP is missing
		auto canReload = [&]() {
			if (usable < 0) {
				usable = (a_actor && Settings::Get().physics && Available()) ? 1 : 0;
			}
			return usable == 1;
		};

		// Part clones that are gone are forgotten (unequipped / re-attached: a new clone starts from the NIF's file again).
		// A clone that is still worn but not listed anymore (management switched off, its definition or "physics" keys gone
		// after a reload) gets the file it started with; its record stays, so switching back on knows that file.
		for (auto it = s_attaches.begin(); it != s_attaches.end();) {
			if (std::ranges::any_of(a_wants, [&](const Want& w) { return w.root == it->first; }) ||
				std::ranges::any_of(a_rebuild, [&](const Rebuild& r) { return r.root == it->first; })) {
				++it;
				continue;
			}
			if (std::ranges::find(a_worn, it->first) == a_worn.end()) {
				it = s_attaches.erase(it);
				continue;
			}
			auto& attach = it->second;
			if (attach.addon && Normal(attach.current) != Normal(attach.original) && canReload()) {
				const auto what = std::format("{} / {:08X}", attach.armor ? attach.armor->GetName() : "?", attach.addon->GetFormID());
				const auto old  = attach.current;
				if (attach.original.empty() && !attach.sure) {
					if (!attach.warned) {
						attach.warned = true;
						logger::warn("[Physics] {}: no longer managed by OMR, but the file it started with is not known: {} "
									 "stays until the armor is equipped again.", what, old);
					}
					++it;
					continue;
				}
				attach.current = attach.original;  // asked once
				if (Reload(a_actor, attach.addon, attach.original, what)) {
					logger::info("[Physics] {}: {} -> {} (no longer managed by OMR: the file it started with)", what, old,
						attach.original.empty() ? "no physics file" : attach.original.c_str());
				} else {
					logger::warn("[Physics] {}: the Papyrus call to {}.ReloadPhysicsFile could not be started; {} stays.", what,
						kScript, old);
				}
			}
			++it;
		}
		const bool pending = std::ranges::any_of(s_attaches, [](const auto& a_kv) { return a_kv.second.rebuild; });
		if ((a_wants.empty() && a_rebuild.empty() && !pending) || !canReload()) {
			return;
		}
		for (const auto& want : a_wants) {
			if (!want.root || !want.addon) {
				continue;
			}
			auto [it, inserted] = s_attaches.try_emplace(want.root);
			auto& attach        = it->second;
			const auto what     = std::format("{} / {:08X}", want.armor ? want.armor->GetName() : "?", want.addon->GetFormID());
			if (inserted) {
				// the starting file is not a precondition: unknown, the "physics" keys still apply
				std::string model;
				attach.addon    = want.addon;
				attach.armor    = want.armor;
				attach.id       = ++s_serial;
				attach.original = ExtraFile(want.root);
				if (attach.original.empty()) {
					attach.original = ModelFile(a_actor, want.addon, model);
				}
				attach.current = attach.original;
				// Faster HDT-SMP knows better than the mesh (default physics by shape name, another mod's change): it is
				// asked once, and nothing is changed before it answers
				attach.asked = Ask(a_actor, want.addon, attach.id);
				if (!attach.original.empty()) {
					logger::info("[Physics] {}: starting file {} (from the mesh{})", what, attach.original,
						attach.asked ? "; Faster HDT-SMP is asked for the one it uses" : "");
				} else {
					logger::info("[Physics] {}: no {} on the attached node or in '{}'{}", what, kExtraData, model,
						attach.asked ? "; Faster HDT-SMP is asked for the file it uses" :
						               "; the \"physics\" keys still apply, and with none shown the current file stays.");
				}
			}
			if (attach.asked && !attach.sure) {
				if (++attach.waited <= kAnswerTicks) {
					continue;
				}
				attach.asked = false;
				logger::info("[Physics] {}: Faster HDT-SMP did not answer in time; the mesh's own entry is used as its "
							 "starting file{}.", what, attach.original.empty() ? " (unknown: with no physics component shown the "
							 "current file stays)" : "");
			}
			if (!want.any && attach.original.empty() && !attach.sure) {
				continue;  // nothing known to go back to: leave the current file
			}
			std::string target = want.any ? GamePath(want.file) : attach.original;
			if (Normal(target) == Normal(attach.current)) {
				continue;
			}
			if (want.any) {
				std::error_code ec;
				if (!std::filesystem::exists(std::filesystem::path("Data") / target, ec)) {
					if (s_missingLogged.insert(Normal(target)).second) {
						logger::warn("[Physics] {}: {} does not exist (component {}); the current file stays.", what, target,
							want.component);
					}
					continue;
				}
			}
			const auto old = attach.current;
			attach.current = target;  // asked once per change, whatever the answer
			attach.rebuild = false;   // 0.4.2: a new file is built around the bones' current pose too
			attach.flip    = false;   // Faster HDT-SMP holds this spelling now
			if (Reload(a_actor, want.addon, target, what)) {
				logger::info("[Physics] {}: {} -> {} ({})", what, old.empty() ? "no physics file" : old.c_str(),
					target.empty() ? "no physics file" : target.c_str(),
					want.any ? std::format("component {}, priority {}", want.component, want.priority) :
					           std::string("no physics component shown: the file it started with"));
			} else if (!s_failLogged) {
				s_failLogged = true;
				logger::warn("[Physics] {}: the Papyrus call to {}.ReloadPhysicsFile could not be started.", what, kScript);
			}
		}

		// 0.4.2 bone poses: rebuild with the file in use, once Faster HDT-SMP has said which one that is
		for (const auto& r : a_rebuild) {
			if (!r.root || !r.addon) {
				continue;
			}
			auto [it, inserted] = s_attaches.try_emplace(r.root);
			auto& attach        = it->second;
			if (inserted) {
				std::string model;
				attach.addon    = r.addon;
				attach.armor    = r.armor;
				attach.id       = ++s_serial;
				attach.original = ExtraFile(r.root);
				if (attach.original.empty()) {
					attach.original = ModelFile(a_actor, r.addon, model);
				}
				attach.current = attach.original;
				attach.asked   = Ask(a_actor, r.addon, attach.id);
			}
			attach.rebuild = true;
		}
		for (auto& [root, attach] : s_attaches) {
			if (!attach.rebuild || !attach.addon) {
				continue;
			}
			if (attach.asked && !attach.sure) {
				if (++attach.waited <= kAnswerTicks) {
					continue;  // the file in use is not known yet
				}
				attach.asked = false;  // no answer: the mesh's own entry
			}
			attach.rebuild  = false;
			const auto what = std::format("{} / {:08X}", attach.armor ? attach.armor->GetName() : "?", attach.addon->GetFormID());
			if (attach.current.empty()) {
				logger::info("[Physics] {}: no physics file on this addon; the bone pose is shown without a rebuild.", what);
				continue;
			}
			attach.flip     = !attach.flip;
			const auto file = attach.flip ? OtherSpelling(attach.current) : attach.current;
			if (Reload(a_actor, attach.addon, file, what)) {
				logger::info("[Physics] {}: rebuilt around the new bone pose ({})", what, file);
			} else {
				attach.flip = !attach.flip;
				logger::warn("[Physics] {}: the Papyrus call to {}.ReloadPhysicsFile could not be started; the bone pose is "
							 "shown, the physics keeps its old rest pose.", what, kScript);
			}
		}
	}

	void Report(RE::Actor* a_actor, RE::TESObjectARMA* a_addon, RE::TESObjectARMO* a_armor)
	{
		class Reported final : public RE::BSScript::IStackCallbackFunctor
		{
		public:
			explicit Reported(std::string a_what) : _what(std::move(a_what)) {}

			void operator()(RE::BSScript::Variable a_result) override
			{
				if (!a_result.IsString()) {
					logger::info("[Physics] {}: Faster HDT-SMP gave no answer about its current file.", _what);
					return;
				}
				const std::string_view file = a_result.GetString();
				logger::info("[Physics] {}: Faster HDT-SMP reports {}.", _what,
					file.empty() ? std::string("no physics file (none on this addon, or the addon is not known to it)") :
					               std::string(file));
			}

			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

		private:
			std::string _what;
		};
		auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		if (!vm || !a_actor || !a_addon || !Settings::Get().physics || !Available()) {
			return;
		}
		const auto what = std::format("{} / {:08X}", a_armor ? a_armor->GetName() : "?", a_addon->GetFormID());
		auto*      args = RE::MakeFunctionArguments(std::move(a_actor), std::move(a_addon), false);
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback{ new Reported(what) };
		(void)vm->DispatchStaticCall(kScript, "QueryCurrentPhysicsFile", args, callback);
	}

	namespace
	{
		// DynamicHDT has this global function (Faster HDT-SMP 4.1: TogglePhysics and ResetPhysics). a_state: -1 not asked.
		bool HasFunction(const char* a_name, int& a_state, const char* a_found, const char* a_missing)
		{
			if (a_state >= 0) {
				return a_state == 1;
			}
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm || !Available()) {
				return false;  // asked again later (the VM may not be up yet)
			}
			a_state = 0;
			RE::BSTSmartPointer<RE::BSScript::ObjectTypeInfo> info;
			if (vm->GetScriptObjectType(kScript, info) && info) {
				auto* funcs = info->GetGlobalFuncIter();
				for (std::uint32_t i = 0; funcs && i < info->GetNumGlobalFuncs(); ++i) {
					if (funcs[i].func && _stricmp(funcs[i].func->GetName().c_str(), a_name) == 0) {
						a_state = 1;
					}
				}
			}
			logger::info("[Physics] {}.{} {}", kScript, a_name, a_state == 1 ? a_found : a_missing);
			return a_state == 1;
		}
	}

	bool Pending(RE::NiAVObject* a_root)
	{
		const auto it = s_attaches.find(a_root);
		return it != s_attaches.end() && it->second.rebuild;
	}

	bool CanToggle()
	{
		static int s_toggle = -1;
		return HasFunction("TogglePhysics", s_toggle, "found: tail bones can be held in a pose",
			"not found (Faster HDT-SMP older than 4.1, or an old DynamicHDT.pex): a bent tail turns at the node it hangs on");
	}

	bool CanReset()
	{
		static int s_reset = -1;
		return HasFunction("ResetPhysics", s_reset, "found: RaceMenu tails can be rebuilt around a new rest shape",
			"not found (Faster HDT-SMP older than 4.1, or an old DynamicHDT.pex): RaceMenu tails keep their own rest shape");
	}

	bool ResetSoft(RE::Actor* a_actor)
	{
		if (!a_actor || !CanReset()) {
			return false;
		}
		auto* vm   = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		bool  full = false;  // soft: every system of the actor is built again, poses and speeds are kept
		auto* args = RE::MakeFunctionArguments(std::move(a_actor), std::move(full));
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback{ new Ignored() };
		return vm->DispatchStaticCall(kScript, "ResetPhysics", args, callback);
	}

	bool Toggle(RE::Actor* a_actor, const std::vector<std::string>& a_bones, bool a_on)
	{
		if (!a_actor || a_bones.empty() || !CanToggle()) {
			return false;
		}
		auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		std::vector<RE::BSFixedString> names;
		names.reserve(a_bones.size());
		for (const auto& bone : a_bones) {
			names.emplace_back(bone.c_str());
		}
		bool  on   = a_on;
		auto* args = RE::MakeFunctionArguments(std::move(a_actor), std::move(names), std::move(on));
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback{ new Ignored() };
		return vm->DispatchStaticCall(kScript, "TogglePhysics", args, callback);
	}

	std::string Current(RE::NiAVObject* a_root)
	{
		const auto it = s_attaches.find(a_root);
		if (it == s_attaches.end()) {
			return "not changed by OMR";
		}
		const auto& attach = it->second;
		return std::format("{}{}", attach.current.empty() ? "no physics file" : attach.current.c_str(),
			Normal(attach.current) == Normal(attach.original) ? " (the file it started with)" : " (set by OMR)");
	}

	void Reset()
	{
		s_attaches.clear();
		std::scoped_lock lock(s_answerLock);
		s_answers.clear();
	}
}
