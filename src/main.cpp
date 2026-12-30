// Shouts Wake Sleepers: a shout wakes the people sleeping within earshot. More words carry further.
// They get out of bed through the game's own "get up" package and walk over to see what it was. People asleep in
// the houses whose front door is within earshot come out too. Then their normal AI takes over and sends them home.

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include <spdlog/sinks/basic_file_sink.h>

#include <algorithm>
#include <functional>
#include <array>
#include <atomic>
#include <chrono>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <Windows.h>

SKSEPluginInfo(
	.Version = REL::Version{ 1, 0, 2, 0 },
	.Name = "ShoutsWakeSleepers",
	.Author = "A.V.G.V.S",
	.RuntimeCompatibility = SKSE::VersionIndependence::AddressLibrary);

namespace
{
	// ---------- Settings: Data\SKSE\Plugins\ShoutsWakeSleepers.ini ----------
	struct Settings
	{
		std::array<float, 3> radius{};  // by number of words
		bool                 npcShouts = true;
		bool                 investigate = true;
		bool                 comeOutside = true;
		bool                 inCombat = false;
		int                  maxInvestigators = 6;
		std::string          quietShouts;
	} settings;

	void LoadSettings()
	{
		constexpr auto path = "Data\\SKSE\\Plugins\\ShoutsWakeSleepers.ini";
		const auto     radius = [&](const char* a_key, int a_default) {
			return static_cast<float>((std::max)(0, static_cast<int>(GetPrivateProfileIntA("General", a_key, a_default, path))));
		};
		settings.radius = { radius("iRadiusOneWord", 1000), radius("iRadiusTwoWords", 2000), radius("iRadiusThreeWords", 4000) };
		settings.npcShouts = GetPrivateProfileIntA("General", "bNPCShouts", 1, path) != 0;
		settings.investigate = GetPrivateProfileIntA("Investigate", "bInvestigate", 1, path) != 0;
		settings.comeOutside = GetPrivateProfileIntA("Investigate", "bComeOutside", 1, path) != 0;
		settings.inCombat = GetPrivateProfileIntA("Investigate", "bInCombat", 0, path) != 0;
		settings.maxInvestigators = std::clamp(static_cast<int>(GetPrivateProfileIntA("Investigate", "iMaxPeople", 6, path)), 0, 30);
		char buffer[2048]{};
		GetPrivateProfileStringA("General", "sQuietShouts",
			"Skyrim.esm|0E40CB,Skyrim.esm|0E40D1", buffer, sizeof(buffer), path);
		settings.quietShouts = buffer;
		SKSE::log::info("Settings: radius {} / {} / {}, NPC shouts {}, investigate {}, come outside {}, in combat {}, at most {}",
			settings.radius[0], settings.radius[1], settings.radius[2], settings.npcShouts,
			settings.investigate, settings.comeOutside, settings.inCombat, settings.maxInvestigators);
	}

	void SetUpLog()
	{
		auto dir = SKSE::log::log_directory();
		if (!dir) {
			return;
		}
		auto file = *dir / "ShoutsWakeSleepers.log";
		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(file.string(), true);
		auto log = std::make_shared<spdlog::logger>("log", std::move(sink));
		log->set_level(spdlog::level::info);
		log->flush_on(spdlog::level::info);
		spdlog::set_default_logger(std::move(log));
		spdlog::set_pattern("[%H:%M:%S] %v");
	}

	// ---------- Which spells are the words of a shout ----------
	std::unordered_map<RE::FormID, std::size_t> wordIndex;  // spell -> 0, 1, 2. Filled once, before any save loads.

	std::unordered_set<RE::FormID> ParseQuietShouts(RE::TESDataHandler* a_data)
	{
		std::unordered_set<RE::FormID> result;
		std::size_t                    start = 0;
		while (start < settings.quietShouts.size()) {
			const auto end = (std::min)(settings.quietShouts.find(',', start), settings.quietShouts.size());
			auto       entry = settings.quietShouts.substr(start, end - start);
			start = end + 1;
			entry.erase(0, entry.find_first_not_of(" \t"));
			const auto bar = entry.find('|');
			if (bar == std::string::npos) {
				continue;
			}
			const auto local = static_cast<RE::FormID>(std::strtoul(entry.c_str() + bar + 1, nullptr, 16));
			if (const auto shout = a_data->LookupForm<RE::TESShout>(local, entry.substr(0, bar))) {
				result.insert(shout->GetFormID());
			} else {
				SKSE::log::warn("Quiet shout not found: {}", entry);
			}
		}
		return result;
	}

	// Every magic effect says how loud it is to cast. Quiet = all of the spell's effects are: Unrelenting Force
	// has a silent one next to its very loud one.
	bool IsQuiet(const RE::SpellItem* a_spell)
	{
		bool any = false;
		for (const auto effect : a_spell->effects) {
			if (!effect || !effect->baseEffect) {
				continue;
			}
			const auto level = effect->baseEffect->data.castingSoundLevel;
			if (level != RE::SOUND_LEVEL::kSilent && level != RE::SOUND_LEVEL::kQuiet) {
				return false;
			}
			any = true;
		}
		return any;
	}

	void IndexShouts()
	{
		const auto data = RE::TESDataHandler::GetSingleton();
		if (!data) {
			return;
		}
		const auto quiet = ParseQuietShouts(data);
		for (const auto shout : data->GetFormArray<RE::TESShout>()) {
			if (!shout || quiet.contains(shout->GetFormID())) {
				continue;
			}
			for (std::size_t i = 0; i < 3; ++i) {
				if (const auto spell = shout->variations[i].spell) {
					if (IsQuiet(spell)) {
						SKSE::log::info("Quiet by itself: {} [{:08X}], word {}", shout->GetName(), shout->GetFormID(), i + 1);
						continue;
					}
					auto& index = wordIndex[spell->GetFormID()];
					index = (std::max)(index, i);
				}
			}
		}
		SKSE::log::info("{} shout spells indexed, {} quiet shouts from the INI", wordIndex.size(), quiet.size());
	}

	// ---------- Waking ----------
	bool CanBeWoken(RE::Actor* a_actor)
	{
		if (!a_actor || a_actor->IsPlayerRef() || !a_actor->Is3DLoaded() || a_actor->IsDead()) {
			return false;
		}
		const auto state = a_actor->AsActorState();
		return state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kIsSleeping &&
		       state->GetLifeState() == RE::ACTOR_LIFE_STATE::kAlive &&
		       a_actor->HasKeywordString("ActorTypeNPC") &&  // not draugr waiting in their coffins
		       !a_actor->GetCurrentScene();                   // not in the middle of a quest scene
	}

	// ---------- Investigating. Everything here runs on the main thread ----------
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	enum class Phase
	{
		kIndoors,  // asleep behind a front door, about to come out
		kRising,   // getting out of bed, or appearing at the door
		kWalking,  // on the way to where the shout came from
		kLooking   // there, looking around
	};

	struct Investigator
	{
		RE::ActorHandle     actor;
		RE::ObjectRefHandle marker;  // what they walk to, one each
		RE::NiPoint3        spot;    // where the shout came from
		RE::ObjectRefHandle door;    // the outer side of their front door, if they were indoors
		Phase               phase;
		Clock::time_point   until;      // when the phase is over, or given up
		Clock::time_point   nextCheck;  // walking: when to check for progress
		float               lastDistance = 0.0f;
		float               stopDistance = 250.0f;
	};

	std::vector<Investigator>  investigators;
	std::atomic<std::uint32_t> session{ 0 };  // goes up when a save loads, so nothing pending outlives it

	bool FitToInvestigate(RE::Actor* a_actor)
	{
		return a_actor && !a_actor->IsDead() && !a_actor->IsDisabled() && !a_actor->IsChild() &&
		       !a_actor->IsPlayerTeammate() && !a_actor->IsInCombat() && !a_actor->GetCurrentScene();
	}

	// Papyrus Actor.PathToReference: the game has no plain function for it.
	bool WalkTo(RE::Actor* a_actor, RE::TESObjectREFR* a_target)
	{
		const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
		const auto binder = vm ? vm->GetObjectBindPolicy() : nullptr;
		if (!policy || !binder) {
			return false;
		}
		const auto handle = policy->GetHandleForObject(a_actor->GetFormType(), a_actor);
		if (handle == policy->EmptyHandle()) {
			return false;
		}
		RE::BSTSmartPointer<RE::BSScript::Object> object;
		if (!vm->FindBoundObject(handle, "Actor", object)) {
			if (!vm->CreateObject("Actor", object) || !object) {
				return false;
			}
			binder->BindObject(object, handle);
		}
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
		const auto args = RE::MakeFunctionArguments(static_cast<RE::TESObjectREFR*>(a_target), 0.6f);
		return vm->DispatchMethodCall(object, "PathToReference", args, callback);
	}

	void RemoveMarker(Investigator& a_who)
	{
		if (const auto marker = a_who.marker.get()) {
			marker->Disable();
			marker->SetDelete(true);
		}
		a_who.marker = {};
	}

	// Someone already up because of an earlier shout goes to the new one.
	void Redirect(Investigator& a_who, const RE::NiPoint3& a_spot)
	{
		a_who.spot = a_spot;
		if (a_who.phase == Phase::kWalking || a_who.phase == Phase::kLooking) {
			RemoveMarker(a_who);
			a_who.phase = Phase::kRising;
			a_who.until = Clock::now() + 15s;
		}
	}

	void AddInvestigator(Investigator a_who)
	{
		static int count = 0;
		a_who.stopDistance = 220.0f + 50.0f * static_cast<float>(count++ % 5);  // not all on the same spot
		const auto known = std::ranges::find(investigators, a_who.actor, &Investigator::actor);
		if (known == investigators.end()) {
			investigators.push_back(std::move(a_who));
			return;
		}
		Redirect(*known, a_who.spot);
	}

	void PlayDoorSound(RE::TESObjectREFR* a_door)
	{
		const auto base = a_door->GetBaseObject();
		const auto door = base ? base->As<RE::TESObjectDOOR>() : nullptr;
		const auto audio = RE::BSAudioManager::GetSingleton();
		if (!door || !door->openSound || !audio) {
			return;
		}
		RE::BSSoundHandle sound;
		if (audio->BuildSoundDataFromDescriptor(sound, door->openSound)) {
			sound.SetPosition(a_door->GetPosition());
			sound.Play();
		}
	}

	// Moves someone from inside their home to just outside the front door. False = no longer makes sense.
	bool ComeOutside(RE::Actor* a_actor, RE::TESObjectREFR* a_door)
	{
		if (!a_door || !a_door->Is3DLoaded() || a_actor->Is3DLoaded()) {
			return false;  // the player left, or went into the house
		}
		const auto outer = a_door->extraList.GetByType<RE::ExtraTeleport>();
		const auto inner = outer && outer->teleportData ? outer->teleportData->linkedDoor.get() : nullptr;
		const auto exit = inner ? inner->extraList.GetByType<RE::ExtraTeleport>() : nullptr;
		if (!exit || !exit->teleportData) {
			return false;
		}
		PlayDoorSound(a_door);
		// The function behind TESObjectREFR::MoveTo, which takes no position of its own.
		using MoveTo_t = void(RE::TESObjectREFR*, const RE::ObjectRefHandle&, RE::TESObjectCELL*, RE::TESWorldSpace*, const RE::NiPoint3&, const RE::NiPoint3&);
		static REL::Relocation<MoveTo_t> moveTo{ RE::Offset::TESObjectREFR::MoveTo };
		moveTo(a_actor, a_door->GetHandle(), a_door->GetParentCell(), a_door->GetWorldspace(),
			exit->teleportData->position, exit->teleportData->rotation);
		return true;
	}

	// One step for one person. False = finished with them.
	bool Step(Investigator& a_who)
	{
		const auto actor = a_who.actor.get();
		if (!FitToInvestigate(actor.get())) {
			return false;
		}
		const auto now = Clock::now();

		switch (a_who.phase) {
		case Phase::kIndoors:
			if (now < a_who.until) {
				return true;
			}
			if (!ComeOutside(actor.get(), a_who.door.get().get())) {
				return false;
			}
			SKSE::log::info("  {} comes outside", actor->GetName());
			a_who.phase = Phase::kRising;
			a_who.until = now + 15s;
			return true;

		case Phase::kRising:
			if (now >= a_who.until) {
				SKSE::log::info("  {} never got up", actor->GetName());
				return false;
			}
			if (!actor->Is3DLoaded() || actor->AsActorState()->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal) {
				return true;
			}
			{
				const auto base = RE::TESForm::LookupByID<RE::TESBoundObject>(0x3B);  // XMarker
				const auto marker = base ? actor->PlaceObjectAtMe(base, false) : nullptr;
				if (!marker) {
					return false;
				}
				marker->SetPosition(a_who.spot);
				a_who.marker = marker->GetHandle();
				if (!WalkTo(actor.get(), marker.get())) {
					SKSE::log::warn("  {}: could not start walking", actor->GetName());
					return false;
				}
			}
			SKSE::log::info("  {} goes to look", actor->GetName());
			a_who.phase = Phase::kWalking;
			a_who.until = now + 45s;
			a_who.nextCheck = now + 5s;
			a_who.lastDistance = actor->GetPosition().GetDistance(a_who.spot);
			return true;

		case Phase::kWalking:
			{
				const auto marker = a_who.marker.get();
				if (!marker || !actor->Is3DLoaded()) {
					return false;
				}
				const auto distance = actor->GetPosition().GetDistance(a_who.spot);
				if (distance <= a_who.stopDistance || now >= a_who.until) {
					SKSE::log::info("  {} {}", actor->GetName(), distance <= a_who.stopDistance ? "arrived" : "gave up on the way");
					marker->SetPosition(actor->GetPosition());  // stop here
					a_who.phase = Phase::kLooking;
					a_who.until = now + 8s;
					return true;
				}
				if (now >= a_who.nextCheck) {
					if (a_who.lastDistance - distance < 50.0f) {
						WalkTo(actor.get(), marker.get());  // interrupted: set off again
					}
					a_who.lastDistance = distance;
					a_who.nextCheck = now + 5s;
				}
				return true;
			}

		case Phase::kLooking:
			if (now >= a_who.until || !actor->Is3DLoaded()) {
				return false;
			}
			if (const auto process = actor->GetActorRuntimeData().currentProcess) {
				auto point = a_who.spot;
				point.z += 110.0f;  // head height
				process->SetHeadtrackTarget(actor.get(), point);
			}
			return true;
		}
		return false;
	}

	void StepAll()
	{
		std::erase_if(investigators, [](Investigator& a_who) {
			if (Step(a_who)) {
				return false;
			}
			RemoveMarker(a_who);
			// Back to their own business. Those who never left the house have nothing to go back from.
			if (const auto actor = a_who.actor.get(); actor && a_who.phase != Phase::kIndoors && !actor->IsDead()) {
				actor->EvaluatePackage();
			}
			return true;
		});
	}

	// Steps everyone twice a second. Starts with the first shout that needs it.
	void StartTicking()
	{
		static bool started = false;
		if (started) {
			return;
		}
		started = true;
		std::thread([] {
			static std::atomic_bool pending{ false };  // never queue up steps while the game is busy
			while (true) {
				std::this_thread::sleep_for(500ms);
				if (!pending.exchange(true)) {
					SKSE::GetTaskInterface()->AddTask([] {
						StepAll();
						pending = false;
					});
				}
			}
		}).detach();
	}

	// ---------- People asleep in the houses around ----------
	// Their home isn't loaded while the player is outside, so there is no bed to look at: the AI package tells.
	bool HasSleepPackage(RE::Actor* a_actor)
	{
		auto package = a_actor->GetCurrentPackage();
		for (int depth = 0; package && depth < 4; ++depth) {
			const auto id = package->GetFormID();
			if (id == 0x19717 || id == 0xDD745) {  // the templates Sleep and SleepAndGuard
				return true;
			}
			if (package->packData.packType.get() == RE::PACKAGE_PROCEDURE_TYPE::kSleep) {
				return true;
			}
			const auto custom = skyrim_cast<RE::TESCustomPackageData*>(package->data);
			package = custom ? custom->templateParent : nullptr;
		}
		return false;
	}

	struct Listener
	{
		RE::ActorHandle     actor;
		float               distance;
		RE::ObjectRefHandle door;  // set = asleep behind this door
	};

	// Not TES::ForEachReferenceInRange: it reads TES::worldSpace where Skyrim 1.5.97 has it. On 1.6 that is 8 bytes further,
	// and what it finds there instead crashes the game. The cells come before that point and are in the same place on both.
	void ForEachOutdoorReferenceInRange(const RE::Actor* a_center, float a_radius, const std::function<void(RE::TESObjectREFR*)>& a_function)
	{
		const auto origin = a_center->GetPosition();
		const auto visit = [&](const RE::TESObjectCELL* a_cell) {
			a_cell->ForEachReferenceInRange(origin, a_radius, [&](RE::TESObjectREFR* a_ref) {
				a_function(a_ref);
				return RE::BSContainer::ForEachResult::kContinue;
			});
		};
		const auto tes = RE::TES::GetSingleton();
		const auto length = tes && tes->gridCells ? tes->gridCells->length : 0;
		for (std::uint32_t x = 0; x < length; ++x) {
			for (std::uint32_t y = 0; y < length; ++y) {
				if (const auto cell = tes->gridCells->GetCell(x, y); cell && cell->IsAttached()) {
					visit(cell);
				}
			}
		}
		// Persistent objects are kept in a cell of the world itself
		const auto world = a_center->GetWorldspace();
		if (const auto cell = world ? world->GetSkyCell() : nullptr) {
			visit(cell);
		}
	}

	void FindSleepersIndoors(RE::Actor* a_shouter, float a_radius, std::vector<Listener>& a_result)
	{
		const auto lists = RE::ProcessLists::GetSingleton();
		const auto here = a_shouter->GetParentCell();
		if (!lists || !here || here->IsInteriorCell()) {
			return;
		}

		std::vector<RE::NiPointer<RE::TESObjectREFR>> doors;
		ForEachOutdoorReferenceInRange(a_shouter, a_radius, [&](RE::TESObjectREFR* a_ref) {
			const auto base = a_ref->GetBaseObject();
			if (base && base->Is(RE::FormType::Door) && !a_ref->IsDisabled() && a_ref->Is3DLoaded()) {
				doors.emplace_back(a_ref);
			}
		});

		const auto                                                     origin = a_shouter->GetPosition();
		std::unordered_map<RE::TESObjectCELL*, RE::TESObjectREFR*> homes;  // interior -> its nearest door
		for (const auto& door : doors) {
			const auto extra = door->extraList.GetByType<RE::ExtraTeleport>();
			const auto inner = extra && extra->teleportData ? extra->teleportData->linkedDoor.get() : nullptr;
			if (!inner) {
				continue;
			}
			const auto cell = inner->GetParentCell() ? inner->GetParentCell() : inner->GetSaveParentCell();
			if (!cell || !cell->IsInteriorCell()) {
				continue;
			}
			// Nobody strolls out of a dungeon or a jail.
			const auto location = cell->GetLocation();
			if (location && (location->HasKeywordString("LocTypeDungeon") || location->HasKeywordString("LocTypeJail"))) {
				continue;
			}
			auto& nearest = homes[cell];
			if (!nearest || origin.GetDistance(door->GetPosition()) < origin.GetDistance(nearest->GetPosition())) {
				nearest = door.get();
			}
		}

		std::size_t found = 0;
		if (!homes.empty()) {
			for (const auto list : { &lists->lowActorHandles, &lists->middleLowActorHandles, &lists->middleHighActorHandles }) {
				for (const auto& handle : *list) {
					const auto actor = handle.get();
					if (!actor || actor->Is3DLoaded()) {
						continue;
					}
					const auto cell = actor->GetParentCell() ? actor->GetParentCell() : actor->GetSaveParentCell();
					const auto home = homes.find(cell);
					if (home == homes.end() || !FitToInvestigate(actor.get()) || !actor->HasKeywordString("ActorTypeNPC") ||
						actor->AsActorState()->GetLifeState() != RE::ACTOR_LIFE_STATE::kAlive ||
						!HasSleepPackage(actor.get()) || actor->IsHostileToActor(a_shouter)) {
						continue;
					}
					a_result.push_back({ handle, origin.GetDistance(home->second->GetPosition()), home->second->GetHandle() });
					++found;
				}
			}
		}
		SKSE::log::info("  {} home(s) within earshot, {} asleep inside", homes.size(), found);
	}

	// ---------- A shout. Main thread ----------
	// Wakes each sleeper after a short delay: nearest first, never all in step.
	void Shouted(RE::ActorHandle a_shouter, std::size_t a_word)
	{
		const auto shouter = a_shouter.get();
		const auto lists = RE::ProcessLists::GetSingleton();
		const auto radius = settings.radius[a_word];
		if (!shouter || !lists || radius <= 0.0f) {
			return;
		}

		static std::mt19937                rng{ std::random_device{}() };
		std::uniform_int_distribution<int> jitter(200, 900);
		std::uniform_int_distribution<int> dressing(4000, 9000);
		std::vector<Listener>              listeners;
		const auto                         origin = shouter->GetPosition();
		for (const auto& handle : lists->highActorHandles) {
			const auto actor = handle.get();
			if (!actor || actor == shouter || !CanBeWoken(actor.get())) {
				continue;
			}
			if (const auto distance = origin.GetDistance(actor->GetPosition()); distance <= radius) {
				listeners.push_back({ handle, distance, {} });
			}
		}
		SKSE::log::info("{} shouted ({} word(s)): {} sleeper(s) within {}", shouter->GetName(), a_word + 1, listeners.size(), radius);

		// People go and look only when it's the player shouting, and not into a fight.
		const bool investigate = settings.investigate && shouter->IsPlayerRef() && (settings.inCombat || !shouter->IsInCombat());
		if (investigate) {
			for (auto& who : investigators) {
				const auto actor = who.actor.get();
				if (who.phase == Phase::kIndoors || (actor && origin.GetDistance(actor->GetPosition()) <= radius)) {
					Redirect(who, origin);
				}
			}
		}
		if (investigate && settings.comeOutside) {
			FindSleepersIndoors(shouter.get(), radius, listeners);
		}
		if (listeners.empty()) {
			return;
		}
		std::ranges::sort(listeners, {}, &Listener::distance);

		int places = investigate ? settings.maxInvestigators : 0;
		for (const auto& listener : listeners) {
			const auto actor = listener.actor.get();
			const bool goes = places > 0 && FitToInvestigate(actor.get());
			const auto now = Clock::now();
			if (goes) {
				--places;
				StartTicking();
			}
			if (listener.door) {
				if (goes) {
					AddInvestigator({ .actor = listener.actor, .spot = origin, .door = listener.door,
						.phase = Phase::kIndoors, .until = now + std::chrono::milliseconds(dressing(rng)) });
				}
				continue;
			}
			const auto delay = std::chrono::milliseconds(jitter(rng) + static_cast<int>(800.0f * listener.distance / radius));
			std::thread([handle = listener.actor, delay, goes, origin, mySession = session.load()] {
				std::this_thread::sleep_for(delay);
				SKSE::GetTaskInterface()->AddTask([=] {
					const auto sleeper = handle.get();
					if (mySession != session || !CanBeWoken(sleeper.get())) {
						return;
					}
					SKSE::log::info("  waking {}", sleeper->GetName());
					sleeper->InitiateGetUpPackage();
					if (goes) {
						AddInvestigator({ .actor = handle, .spot = origin, .phase = Phase::kRising, .until = Clock::now() + 15s });
					}
				});
			}).detach();
		}
	}

	class SpellCastSink : public RE::BSTEventSink<RE::TESSpellCastEvent>
	{
	public:
		static SpellCastSink* GetSingleton()
		{
			static SpellCastSink singleton;
			return &singleton;
		}

		RE::BSEventNotifyControl ProcessEvent(const RE::TESSpellCastEvent* a_event, RE::BSTEventSource<RE::TESSpellCastEvent>*) override
		{
			if (a_event && a_event->object) {
				const auto it = wordIndex.find(a_event->spell);
				const auto actor = it != wordIndex.end() ? a_event->object->As<RE::Actor>() : nullptr;
				if (actor && (settings.npcShouts || actor->IsPlayerRef())) {
					SKSE::GetTaskInterface()->AddTask([handle = actor->GetHandle(), word = it->second] { Shouted(handle, word); });
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	void OnMessage(SKSE::MessagingInterface::Message* a_message)
	{
		if (a_message->type == SKSE::MessagingInterface::kPreLoadGame || a_message->type == SKSE::MessagingInterface::kNewGame) {
			++session;
			investigators.clear();
		} else if (a_message->type == SKSE::MessagingInterface::kDataLoaded) {
			IndexShouts();
			RE::ScriptEventSourceHolder::GetSingleton()->AddEventSink<RE::TESSpellCastEvent>(SpellCastSink::GetSingleton());
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	SetUpLog();
	SKSE::log::info("Shouts Wake Sleepers 1.0.2, game {}", a_skse->RuntimeVersion().string());
	LoadSettings();
	return SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
}
