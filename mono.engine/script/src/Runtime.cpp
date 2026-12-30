#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/gui/Video.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/ToolActivation.hpp>
#include <engine/scene/streaming/ShardBirths.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/script/AffordanceService.hpp>
#include <engine/script/CharacterController.hpp>
#include <engine/script/ComputeBridge.hpp>
#include <engine/script/ContactSignals.hpp>
#include <engine/script/DataScriptExecutor.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/ProceduralService.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/vegetation/Streaming.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <limits>
#include <utility>

#ifdef _MSC_VER
#include <windows.h>
#endif

namespace engine::script {
	namespace {
		std::atomic<uint64_t> NextRuntimeIdentity{1};

		uint64_t AllocateRuntimeIdentity() {
			uint64_t identity = NextRuntimeIdentity.load(std::memory_order_relaxed);
			for (;;) {
				if (identity == 0) std::abort();
				const uint64_t next = identity == std::numeric_limits<uint64_t>::max() ? 0 : identity + 1;
				if (NextRuntimeIdentity.compare_exchange_weak(
						identity, next, std::memory_order_relaxed, std::memory_order_relaxed
					))
					return identity;
			}
		}
	}

	Runtime::Runtime(ecs::Store &store, const RuntimeLimits &limits)
		: IdentityValue(AllocateRuntimeIdentity()), Store(store), HostRoleValue(limits.Role),
		  ScriptOriginValue(limits.Origin), ScriptCapabilitiesValue(limits.EffectiveCapabilities()),
		  DataCapture(limits.DataCapture), DataLifecycle(limits.DataLifecycle),
		  Compute(limits.Compute ? limits.Compute(IdentityValue, store.Identity()) : nullptr),
		  PackageOnly(limits.PackageOnly), TeleportNoticeCursor(NextTeleportNotice(store)),
		  AffordanceInteractionCursor(FirstAffordanceInteraction(store)),
		  VegetationEventCursor(vegetation::NextVegetationEvent(store)),
		  TextChatCursor(FirstTextChatRecord(store)), ToolActivationCursor(scene::FirstToolActivation(store)),
		  ContactReportCursor(NextContactReport(store)), InputCursor(FirstInputActionNews(store)),
		  CharacterCursor(scene::CharacterChangeCursor(store)), VideoEventCursor(gui::FirstVideoEvent(store)),
		  SoundEventCursor(scene::FirstSoundEvent(store)),
		  TerrainRegionCursor(scene::NextTerrainRegionChange(store)),
		  TagChangeCursor(scene::FirstTagChange(store)), MaskChangeCursor(scene::FirstMaskChange(store)) {
		ScriptProfile.SetEnabled(limits.ProfileSources);
	}

	Debugger Runtime::TakeDebugger() {
		return std::exchange(Breakpoints, Debugger{});
	}

	Runtime::~Runtime() {
		if (Compute) Compute->Detach();
		if (Procedural) Procedural->Detach();
	}

	CharacterControllerBinding &Runtime::CharacterController() {
		if (ControllerBinding == nullptr)
			ControllerBinding = std::make_unique<CharacterControllerBinding>(*this);
		return *ControllerBinding;
	}

	void Runtime::BindProceduralEndpoint() {
		if (Procedural || PackageOnly || !Can(ScriptCapabilities::World) || Store.AdoptOnly()) return;
		RegisterScriptComponents();

		procedural::Diagnostic diagnostic;
		Procedural = OpenProceduralEndpoint(
			Store, IdentityValue, ProceduralWorldMode::AuthoritativeSerial, diagnostic
		);
	}

	DataScriptPackageRunResult
	Runtime::RunDataScriptPackage(const DataScriptPackageContext &, std::string_view, std::string_view) {
		return {
			.Terminal = DataScriptPackageRunResult::State::Failed, .Error = "runtime has no package executor"
		};
	}

	namespace {
		// Windows faults raised by a VM extension are structured exceptions, not
		// C++ exceptions. Keep the SEH block in this destructor-free helper so
		// MSVC can unwind the caller normally when an ordinary C++ exception
		// crosses the same boundary.
		bool RunInstanceIsolated(Runtime &runtime, const ecs::Entity instance, unsigned long &fault) {
#ifdef _MSC_VER
			__try {
				return runtime.RunInstance(instance);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				fault = static_cast<unsigned long>(GetExceptionCode());
				return false;
			}
#else
			(void)fault;
			return runtime.RunInstance(instance);
#endif
		}
	}

	void ScriptProfiler::SetEnabled(bool enabled) {
		Collecting = enabled;
		if (!Collecting) {
			Active.clear();
			Running.clear();
		}
	}

	ScriptProfiler::ActiveExecution *ScriptProfiler::FindActive(const void *thread) {
		const auto found =
			std::find_if(Active.begin(), Active.end(), [thread](const ActiveExecution &execution) {
				return execution.Thread == thread;
			});
		return found == Active.end() ? nullptr : &*found;
	}

	void ScriptProfiler::Begin(const void *thread, uint64_t nanoseconds, const void *parentThread) {
		if (!Collecting || thread == nullptr) {
			return;
		}

		if (ActiveExecution *existing = FindActive(thread); existing != nullptr) {
			existing->Leaf = UINT32_MAX;
			existing->LastNanoseconds = nanoseconds;
			std::erase(Running, thread);
			Running.push_back(thread);
			return;
		}
		uint32_t parent = UINT32_MAX;
		if (const ActiveExecution *caller = FindActive(parentThread); caller != nullptr) {
			parent = caller->Leaf;
		}
		Active.push_back(ActiveExecution{thread, parent, UINT32_MAX, nanoseconds});
		Running.push_back(thread);
	}

	uint32_t
	ScriptProfiler::FindOrAdd(uint32_t parent, std::string_view source, std::string_view function, int line) {
		const std::string_view namedSource = source.empty() ? "(native)" : source;
		const std::string_view namedFunction = function.empty() ? "(anonymous)" : function;
		uint32_t &first = parent == UINT32_MAX ? FirstRoot : Chains[parent].FirstChild;
		for (uint32_t index = first; index != UINT32_MAX; index = Chains[index].NextSibling) {
			const ScriptProfileNode &node = Tree[index];
			if (node.Line == line && node.Function == namedFunction && node.Source == namedSource) {
				return index;
			}
		}

		if (Tree.size() >= MAXIMUM_NODES) {
			Dropped++;
			return UINT32_MAX;
		}

		Tree.push_back(
			ScriptProfileNode{
				.Parent = parent,
				.Source = std::string(namedSource),
				.Function = std::string(namedFunction),
				.Line = line,
				.Bindings = {},
			}
		);
		const uint32_t added = static_cast<uint32_t>(Tree.size() - 1);
		const uint32_t sibling = std::exchange(first, added);
		// Last, because growing the chains moves what `first` refers to.
		Chains.push_back(Links{UINT32_MAX, sibling});
		return added;
	}

	uint32_t ScriptProfiler::FindLeaf(uint32_t parent, std::span<const ScriptProfileFrame> stack) {
		for (size_t index = 0; index < stack.size(); index++) {
			const ScriptProfileFrame &frame = stack[index];
			const int line = index + 1 == stack.size() ? frame.Line : 0;
			parent = FindOrAdd(parent, frame.Source, frame.Function, line);
			if (parent == UINT32_MAX) {
				return UINT32_MAX;
			}
		}
		return parent;
	}

	void ScriptProfiler::Charge(ActiveExecution &execution, uint64_t nanoseconds) {
		if (execution.Leaf != UINT32_MAX && execution.Leaf < Tree.size() &&
			nanoseconds > execution.LastNanoseconds) {
			Tree[execution.Leaf].SelfNanoseconds += nanoseconds - execution.LastNanoseconds;
		}
		execution.LastNanoseconds = nanoseconds;
	}

	void ScriptProfiler::Sample(
		const void *thread, std::span<const ScriptProfileFrame> stack, uint64_t nanoseconds
	) {
		if (!Collecting || thread == nullptr || stack.empty()) {
			return;
		}

		if (FindActive(thread) == nullptr) {
			Begin(thread, nanoseconds);
		}
		ActiveExecution *execution = FindActive(thread);
		if (execution == nullptr) {
			return;
		}

		Charge(*execution, nanoseconds);
		const uint32_t leaf = FindLeaf(execution->Parent, stack);
		if (leaf == UINT32_MAX) {
			return;
		}
		ScriptProfileNode &node = Tree[leaf];
		if (execution->Leaf != leaf) {
			node.Calls++;
		}
		node.Samples++;
		execution->Leaf = leaf;
	}

	void ScriptProfiler::End(const void *thread, uint64_t nanoseconds, bool yielded) {
		ActiveExecution *execution = FindActive(thread);
		if (execution == nullptr) {
			return;
		}

		Charge(*execution, nanoseconds);
		if (yielded && execution->Leaf != UINT32_MAX && execution->Leaf < Tree.size()) {
			Tree[execution->Leaf].Yields++;
		}
		std::erase(Running, thread);
		if (yielded) {
			// The next resume belongs beneath the same call tree. Keep the
			// lightweight lineage record, but remove it from the active VM stack.
			return;
		}
		const auto found =
			std::find_if(Active.begin(), Active.end(), [thread](const ActiveExecution &active) {
				return active.Thread == thread;
			});
		if (found != Active.end()) {
			Active.erase(found);
		}
	}

	void ScriptProfiler::RecordAllocation(size_t bytes) {
		if (!Collecting || Running.empty()) {
			return;
		}
		if (const ActiveExecution *execution = FindActive(Running.back());
			execution != nullptr && execution->Leaf != UINT32_MAX && execution->Leaf < Tree.size()) {
			Tree[execution->Leaf].AllocatedBytes += bytes;
		}
	}

	void ScriptProfiler::RecordBinding(
		const void *thread, std::string_view name, uint64_t nanoseconds, bool yielded
	) {
		if (!Collecting || name.empty()) {
			return;
		}
		const ActiveExecution *execution = FindActive(thread);
		if (execution == nullptr || execution->Leaf == UINT32_MAX || execution->Leaf >= Tree.size()) {
			return;
		}

		std::vector<ScriptProfileNode::Binding> &bindings = Tree[execution->Leaf].Bindings;
		auto found =
			std::find_if(bindings.begin(), bindings.end(), [name](const ScriptProfileNode::Binding &binding) {
				return binding.Name == name;
			});
		if (found == bindings.end()) {
			bindings.push_back(
				ScriptProfileNode::Binding{std::string(name), 1, nanoseconds, yielded ? 1u : 0u}
			);
			return;
		}
		found->Calls++;
		found->Nanoseconds += nanoseconds;
		if (yielded) {
			found->Yields++;
		}
	}

	void ScriptProfiler::Clear() {
		Tree.clear();
		Chains.clear();
		FirstRoot = UINT32_MAX;
		Dropped = 0;
		for (ActiveExecution &execution : Active) {
			execution.Leaf = UINT32_MAX;
		}
	}

	Language LanguageOf(std::string_view path) {
		const std::filesystem::path file(path);
		const std::string extension = file.extension().string();

		if (extension == ".js" || extension == ".mjs" || extension == ".ts") {
			return Language::JavaScript;
		}

		// Luau by default rather than by extension match, so a file with no
		// suffix runs somewhere rather than being refused for a reason that has
		// nothing to do with what is in it.
		return Language::Luau;
	}

	void Runtime::DeliverGuiEvents(std::span<const gui::GuiEvent> events) {
		if (!events.empty()) MarkWorldSwapUsed();
		// **Appended rather than assigned**, because a host may poll more than
		// one canvas between beats. The studio compiles and routes one
		// `gui::Router` per viewport panel - a panel *is* a canvas - so two
		// panels open is two calls here before a single heartbeat, and an
		// assignment would deliver whichever ran last and silently drop the
		// other.
		PendingGuiEvents.insert(PendingGuiEvents.end(), events.begin(), events.end());
	}

	void Runtime::DeliverSettingsMenuAction(core::Name action) {
		if (action.IsValid()) {
			MarkWorldSwapUsed();
			PendingSettingsMenuActions.push_back(action);
		}
	}

	bool Runtime::PrepareSettingsMenuActions(std::span<const core::Name> actions) {
		if (std::any_of(actions.begin(), actions.end(), [](const core::Name action) {
				return !action.IsValid();
			})) {
			return false;
		}
		if (actions.empty()) return true;
		if (actions.size() > PendingSettingsMenuActions.max_size() - PendingSettingsMenuActions.size())
			return false;
		try {
			PendingSettingsMenuActions.reserve(PendingSettingsMenuActions.size() + actions.size());
			return true;
		} catch (...) {
			return false;
		}
	}

	void Runtime::CommitSettingsMenuActions(std::span<const core::Name> actions) noexcept {
		if (actions.empty()) return;
		MarkWorldSwapUsed();
		PendingSettingsMenuActions.insert(PendingSettingsMenuActions.end(), actions.begin(), actions.end());
	}

	void Runtime::DeliverTeleportResult(TeleportResult result) {
		if (result.Id != 0) {
			MarkWorldSwapUsed();
			PendingTeleportResults.push_back(std::move(result));
		}
	}

	std::vector<TeleportNotice> Runtime::TakeTeleportSteps(bool connected) {
		if (HostRoleValue.Client && !TeleportNoticesHeard && !connected) return {};
		std::vector<TeleportNotice> steps = TakeTeleportNotices(Store, TeleportNoticeCursor);
		TeleportNoticesHeard = TeleportNoticesHeard || !steps.empty();
		return steps;
	}

	std::optional<TeleportJoin> Runtime::TakeTeleportArrival(bool connected) {
		if (TeleportArrivalTaken || !connected) return std::nullopt;
		const auto *local = Store.Resource<scene::LocalPlayer>();
		if (local == nullptr || !Store.Alive(local->Instance)) return std::nullopt;
		std::optional<TeleportJoin> join = ReadTeleportJoin(Store, local->Instance);
		TeleportArrivalTaken = join.has_value();
		return join;
	}

	void Runtime::CompileHeldPrograms() {
		if (std::exchange(HeldProgramsCompiled, true)) return;
		// Past this the byte code of the first would be dropped for the last.
		constexpr size_t MAXIMUM_BYTES = 16u * 1024u * 1024u;
		std::vector<std::string_view> programs;
		size_t bytes = 0;
		const auto add = [&](core::Name path, const std::string &text) {
			if (text.empty() || LanguageOf(path.Text()) != Which() || bytes + text.size() > MAXIMUM_BYTES)
				return;
			bytes += text.size();
			programs.push_back(text);
		};
		if (const auto *cache = Store.Resource<SourceCache>(); cache != nullptr) {
			for (const SourceRow &row : cache->Entries())
				add(row.Path, row.Text);
		}
		// What the authority sent, or `MirrorSourcePrograms` read from disk.
		Store.Each<const Program>([&](ecs::Entity, const Program &program) {
			add(program.Path, program.Text);
		});
		// A mirrored program is in the cache as well.
		std::ranges::sort(programs);
		programs.erase(std::ranges::unique(programs).begin(), programs.end());
		CompileAhead(programs);
	}

	size_t Runtime::RunWorldScripts() {
		Error.clear();
		if (HostRoleValue.Client) {
			const auto *local = Store.Resource<scene::LocalPlayer>();
			if (local != nullptr)
				(void)gui::RefreshPlayerGuiProjection(
					Store, local->Instance, scene::CharacterOf(Store, local->Instance)
				);
		}

		const std::vector<ecs::Entity> scripts = WantedScripts();
		if (!scripts.empty()) {
			// Before the first `require`, so each module is read from disk once
			// and here, rather than once by the script that needs it and again
			// by the mirror below.
			{
				ENGINE_PROFILE_CAT("read script sources", core::ProfileCategory::Script);
				ENGINE_DELTA("script.sources.read");
				MirrorSourcePrograms(Store, Mirrored);
			}
			CompileHeldPrograms();
		}

		size_t ran = 0;
		std::string firstError;

		// **Rebuilt rather than accumulated.** This is what the scripts cost on
		// *this* run; adding to a previous run's figures would make the panel
		// report a total nobody asked about and hide a script that got slower.
		ScriptCosts.clear();
		ScriptCosts.reserve(scripts.size());

		for (const ecs::Entity instance : scripts) {
			MarkWorldSwapUsed();
			// Recorded whether or not it is new: this call starts everything it
			// finds, and what the record is for is stopping `RunNewScripts` from
			// starting the same instance a second time.
			(void)RememberStarted(instance);

			const uint64_t before = StepsTaken();
			bool ok = false;
			unsigned long fault = 0;
			try {
				if (ActiveSourceOf(Store, instance).IsValid() &&
					ActiveLanguageOf(Store, instance) != Which()) {
					Error = "script '" + Store.GetFullName(instance) +
							"' has a different language from this world's runtime";
				} else {
					ENGINE_PROFILE_DYNAMIC(
						"run script",
						std::string_view(ActiveSourceOf(Store, instance).Text()),
						core::ProfileCategory::Script
					);
					ok = RunInstanceIsolated(*this, instance, fault);
				}
			} catch (const std::exception &failure) {
				Error = failure.what();
			} catch (...) {
				Error = "script raised an unknown host exception";
			}
			if (fault != 0) {
				Error = "script caused Windows exception " + std::to_string(fault);
			}
			const uint64_t after = StepsTaken();

			// Saturating, because the counter resets when a script blows its
			// budget - and a reset read as a delta would be an enormous figure
			// attributed to whichever script ran next.
			ScriptCosts.push_back(ScriptCost{instance, after >= before ? after - before : 0, ok});

			if (ok) {
				ran++;
				continue;
			}

			// A failed top-level script must not be considered again by a later
			// discovery pass. More importantly, keeping the failure on this row
			// isolates it from the rest of the world's scripts.
			Store.Set(instance, Disabled{});

			// **Every script runs even when one fails**, for the reason every
			// heartbeat connection does: a game where half the scripts silently
			// did not start is a bug report with nothing in it. Logged per
			// failure and reported once.
			ENGINE_ERROR("script '{}': {}", Store.InstanceNameOf(instance).Text(), Error);
			if (firstError.empty()) {
				firstError = Error;
			}
		}

		// A host may publish this world before its first beat, as Studio's Play
		// does, and a module sent without its source cannot be required.
		// Only what the scripts above made or changed is left to do.
		MirrorSourcePrograms(Store, Mirrored);

		Error = firstError;
		return ran;
	}

	void Runtime::RecordCost(const ScriptCost &cost) {
		const auto known = std::ranges::find(ScriptCosts, cost.Instance, &ScriptCost::Instance);
		if (known != ScriptCosts.end()) {
			*known = cost;
			return;
		}
		if (ScriptCosts.size() >= MAXIMUM_COSTS) {
			std::erase_if(ScriptCosts, [this](const ScriptCost &old) { return !Store.Alive(old.Instance); });
			if (ScriptCosts.size() >= MAXIMUM_COSTS) return;
		}
		ScriptCosts.push_back(cost);
	}

	bool Runtime::RememberStarted(ecs::Entity instance) {
		const auto at = std::lower_bound(
			StartedScripts.begin(), StartedScripts.end(), instance, [](ecs::Entity left, ecs::Entity right) {
				return left.Id < right.Id;
			}
		);

		if (at != StartedScripts.end() && at->Id == instance.Id) {
			return false;
		}

		StartedScripts.insert(at, instance);
		return true;
	}

	std::vector<ecs::Entity> Runtime::WantedScripts() {
		std::vector<ecs::Entity> wanted = Store.AdoptOnly()
											  ? ClientScriptsIn(Store)
											  : ScriptsIn(Store, HostRoleValue.Server, HostRoleValue.Client);
		std::erase_if(wanted, [&](ecs::Entity instance) {
			const bool engineDefault = IsEngineDefaultScript(Store, instance);
			const bool ownLanguage = ActiveLanguageOf(Store, instance) == Which();
			return EngineDefaultsOnly ? !engineDefault || !ownLanguage : engineDefault && !ownLanguage;
		});
		return wanted;
	}

	void Runtime::DeliverOriginMove() {
		if (const auto shift = world::OriginMoveSince(Store, HeardOrigin)) FireOriginMoved(*shift);
	}

	size_t Runtime::UpdateScripts() {
		DeliverOriginMove();
		// Everything the selection reads. A mutation version moves with a value and
		// with the rows that carry the component. Not the layout: a body that wakes
		// moves that, and the walk climbs from every script there is. An escaped
		// pointer to a parent, class, name or projection could write without a
		// version, so the walk then runs every time.
		const ecs::ComponentId watched[] = {
			ecs::Components::Of<ecs::InstanceClass>(),
			ecs::Components::Of<ecs::Hierarchy>(),
			ecs::Components::Of<ecs::InstanceName>(),
			ecs::Components::Of<ecs::InstanceProjection>(),
		};
		bool escaped = false;
		for (const ecs::ComponentId id : watched)
			escaped = escaped || Store.ComponentMutationEscaped(id);
		uint64_t scripts = 0;
		for (const ecs::ComponentId id :
			 {ecs::Components::Of<LuaSourceContainer>(),
			  ecs::Components::Of<JavaScriptSourceContainer>(),
			  ecs::Components::Of<CodeSourceContainerSelector>(),
			  ecs::Components::Of<Disabled>(),
			  // A replica tries a script again whose text came after it.
			  ecs::Components::Of<Program>(),
			  ecs::Components::Of<ecs::ClientLocal>(),
			  ecs::Components::Of<gui::PlayerGuiSource>(),
			  ecs::Components::Of<gui::PlayerGuiCopy>(),
			  ecs::Components::Of<scene::PlayerCharacters>(),
			  ecs::Components::Of<scene::ShardBirth>()})
			scripts += Store.ComponentMutationVersion(id);
		const auto *local = Store.Resource<scene::LocalPlayer>();
		const auto *replica = Store.Resource<world::Replica>();
		const DiscoveryKey key{
			.Identity = Store.Identity(),
			.Scripts = scripts,
			.Classes = Store.ComponentMutationVersion(watched[0]),
			.Parents = Store.ComponentMutationVersion(watched[1]),
			.Names = Store.ComponentMutationVersion(watched[2]),
			.Projections = Store.ComponentMutationVersion(watched[3]),
			.ClassRevision = ecs::Classes::Revision(),
			.LocalPlayer = local != nullptr ? local->Instance : ecs::NULL_ENTITY,
			.Joining = replica != nullptr && replica->Active && !replica->Joined,
			.Sharded = Store.HasResource<scene::WorldShard>(),
		};
		if (!escaped && LastDiscovery == key) {
			Error.clear();
			return 0;
		}
		LastDiscovery = key;

		ENGINE_DELTA("script.discovery.walk");
		std::vector<ecs::Entity> wanted = WantedScripts();

		// Both lists are sorted by id, so one merge finds every started script
		// that is no longer wanted. A destroyed one is only forgotten: the VM
		// already releases what a dead instance owned on its next entry.
		std::vector<ecs::Entity> stopping;
		std::vector<ecs::Entity> kept;
		kept.reserve(StartedScripts.size());
		auto next = wanted.begin();
		for (const ecs::Entity started : StartedScripts) {
			while (next != wanted.end() && next->Id < started.Id)
				++next;
			if (next != wanted.end() && *next == started) {
				kept.push_back(started);
				continue;
			}
			if (Store.Alive(started)) stopping.push_back(started);
		}
		StartedScripts = std::move(kept);
		for (const ecs::Entity instance : stopping) {
			MarkWorldSwapUsed();
			StopScript(instance);
		}

		// One that is still arriving would read its own `script.Parent` as nil.
		// Nothing the key compares moves when it is there, so look again.
		if (std::erase_if(wanted, [this](ecs::Entity each) { return world::IsArriving(Store, each); }) > 0)
			LastDiscovery.reset();
		return RunNewScripts(wanted);
	}

	size_t Runtime::RunNewScripts(std::span<const ecs::Entity> wanted) {
		Error.clear();

		size_t started = 0;
		std::string firstError;

		for (const ecs::Entity instance : wanted) {
			MarkWorldSwapUsed();
			// A host-installed client-local script in the other language waits
			// for the runtime of its language rather than failing in this one.
			if (Store.Has<ecs::ClientLocal>(instance) && ActiveSourceOf(Store, instance).IsValid() &&
				ActiveLanguageOf(Store, instance) != Which()) {
				continue;
			}
			if (!RememberStarted(instance)) {
				continue;
			}
			CompileHeldPrograms();

			const uint64_t before = StepsTaken();
			bool ok = false;
			unsigned long fault = 0;
			try {
				if (ActiveSourceOf(Store, instance).IsValid() &&
					ActiveLanguageOf(Store, instance) != Which()) {
					Error = "script '" + Store.GetFullName(instance) +
							"' has a different language from this world's runtime";
				} else {
					ENGINE_PROFILE_DYNAMIC(
						"run script",
						std::string_view(ActiveSourceOf(Store, instance).Text()),
						core::ProfileCategory::Script
					);
					ok = RunInstanceIsolated(*this, instance, fault);
				}
			} catch (const std::exception &failure) {
				Error = failure.what();
			} catch (...) {
				Error = "script raised an unknown host exception";
			}
			if (fault != 0) {
				Error = "script caused Windows exception " + std::to_string(fault);
			}
			// Saturating for the reason `RunWorldScripts` gives.
			const uint64_t after = StepsTaken();
			const ScriptCost cost{instance, after >= before ? after - before : 0, ok};

			if (ok) {
				RecordCost(cost);
				started++;
				continue;
			}

			// A replica can receive the script instance before the observed
			// `Program` row that carries its source. Do not turn that temporary
			// gap into a permanent disabled tag; the next arrival pass must retry
			// the instance once the row is present. A program that could be read
			// and then failed is a real error, reported below.
			core::Name missingPath;
			std::string missingText;
			std::string missingError;
			if (Store.AdoptOnly() && !ReadProgram(Store, instance, missingPath, missingText, missingError)) {
				const auto found = std::find_if(
					StartedScripts.begin(), StartedScripts.end(), [instance](ecs::Entity started) {
						return started.Id == instance.Id;
					}
				);
				if (found != StartedScripts.end()) {
					StartedScripts.erase(found);
				}
				continue;
			}

			RecordCost(cost);
			Store.Set(instance, Disabled{});

			// Logged per failure and reported once, for the reason
			// `RunWorldScripts` gives: a world where half the scripts silently
			// did not start is a bug report with nothing in it.
			ENGINE_ERROR("script '{}': {}", Store.InstanceNameOf(instance).Text(), Error);
			if (firstError.empty()) {
				firstError = Error;
			}
		}

		// What the new scripts made is sent with its source, also on a tick with
		// no beat after this.
		if (started > 0) MirrorSourcePrograms(Store, Mirrored);

		Error = firstError;
		return started;
	}
}
