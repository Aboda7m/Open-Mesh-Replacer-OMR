// Open Mesh Replacer
// JSON-configured layers / components on the player's worn armor (see omr/ArmorFade.h, docs/examples).
// The armor stays equipped; only its shapes are shown or hidden.
#include "omr/Actors.h"
#include "omr/ArmorFade.h"
#include "omr/BasketSpike.h"
#include "omr/Carry.h"
#include "omr/Settings.h"
#include "omr/Underlayer.h"
#include "omr/WearDrive.h"

namespace
{
	void OnSKSEMessage(SKSE::MessagingInterface::Message* a_message)
	{
		switch (a_message->type) {
		case SKSE::MessagingInterface::kDataLoaded:
			OMR::ArmorFade::Install();
			OMR::BasketSpike::Install();  // after ArmorFade: chains its PlayerCharacter::Update hook; nothing with bBasketSpike = 0
			OMR::Underlayer::Install();   // after ArmorFade (its key handler): Underlayers/*.json, the overlap report key
			OMR::Carry::Install();        // 0.5.6: the pose hook, only with baskets and bBasketCarry = 1
			OMR::Actors::Install();       // 0.4.5, after the definitions are loaded: Actors/*.json, Baskets/*.json; nothing with bActors = 0
			OMR::WearDrive::Install();    // 0.5.7: who says how worn the armour is
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
			OMR::WearDrive::Forget();  // before other mods hear of the loaded game and send their values again
			break;
		case SKSE::MessagingInterface::kNewGame:
			OMR::WearDrive::Forget();
			[[fallthrough]];
		case SKSE::MessagingInterface::kPostLoadGame:
			OMR::WearDrive::Loaded();
			OMR::ArmorFade::OnGameLoaded();
			OMR::Actors::OnGameLoaded();  // after ArmorFade's (SkinRestore is reset there, for every actor)
			break;
		default:
			break;
		}
	}
}

extern "C" DLLEXPORT bool SKSEAPI SKSEPlugin_Load(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);  // log: Documents/My Games/Skyrim Special Edition/SKSE/OpenMeshReplacer.log
	SKSE::AllocTrampoline(1 << 7);  // omr/PoseHook: five calls, 14 bytes each

	logger::info("{} v{}", Plugin::NAME, Plugin::VERSION.string());

#if OMR_SKYRIM_17
	// The Skyrim 1.7 DLL on an older game: its library layouts are wrong there. Nothing is installed yet; stop here.
	if (const auto runtime = REL::Module::get().version(); runtime < REL::Version(1, 7, 99, 0)) {
		logger::critical("This is the Skyrim 1.7 build of OpenMeshReplacer, but the game is {}. Reinstall the mod and choose "
						 "the Skyrim 1.5.97 / 1.6 version.",
			runtime.string("."));
		return false;
	}
	logger::info("OpenMeshReplacer for Skyrim 1.7 (not tested by the author; please report problems with this log).");
#endif

	OMR::Settings::Get().Load();
	OMR::BasketSpike::RegisterSerialization();  // co-save callbacks, with bBasketSpike = 1 or bActors = 1
	OMR::Actors::RegisterPapyrus();             // 0.4.5: script OMR's native functions, only with bActors = 1
	OMR::WearDrive::RegisterPapyrus();          // 0.5.7: its wear functions

	auto* messaging = SKSE::GetMessagingInterface();
	if (!messaging || !messaging->RegisterListener(OnSKSEMessage)) {
		logger::critical("Could not register the SKSE message listener.");
		return false;
	}
	return true;
}
