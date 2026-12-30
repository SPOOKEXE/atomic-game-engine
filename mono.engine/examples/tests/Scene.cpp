// The example scenes, loaded.
//
// **A scene that fails to load is one nobody notices is broken** until they run
// the client and see a black screen. Neither the shadow pass nor the surface
// pass can be asserted against without a GPU - `AGENTS.md` names that exception
// and refuses a mock renderer to close it on paper - so what this suite asserts
// is what can be: that each scene builds the *inputs* those passes need, in the
// world, through the same bindings a game would use.

#include <engine/core/Flags.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/DemosLoader.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/NodeCanvas.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/script/DataCaptureBridge.hpp>
#include <engine/script/DataCaptureDriver.hpp>
#include <engine/script/EventNarratives.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <numbers>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.examples.scene")
TEST_DEPENDS("engine.scripthost.scripting")

using Catch::Approx;
using engine::core::HeapProfile;
using engine::core::HeapSample;
using engine::core::Name;
using engine::core::Vector2;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::Scheduler;
using engine::ecs::Store;
using engine::examples::ExamplePath;
using engine::examples::LoadScene;
using engine::scene::ActiveCamera;
using engine::scene::SurfaceCamera;
using engine::scene::Visual;
using engine::scene::WorldBounds;

namespace {
	bool LoadSceneForViewer(Store &store, Scheduler &systems, const std::string &path, std::string &error) {
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfBoth();
		return LoadScene(store, systems, path, error, nullptr, &limits);
	}

	class DemoCaptureBridge final : public engine::script::DataCaptureBridge {
	  public:
		enum class ReadBehavior : uint8_t { Exact, Empty, Overlong };

		explicit DemoCaptureBridge(ReadBehavior behavior = ReadBehavior::Exact) : Behavior(behavior) {}

		engine::script::DataCaptureBridgeCapabilities Capabilities() const override {
			return {
				.Available = true,
				.Channels = {"rgb_linear_hdr"},
				.StorageProfiles = {"lossless"},
				.TrainingCompactLimitations = {},
				.NoiseLimitations = {},
				.HookRecords = {},
				.MaximumHooks = 0,
				.MaximumConnections = 0,
				.MaximumBatches = 0,
				.MaximumCaptureTickets = 0,
				.MaximumReadbackNodes = 0,
				.MaximumRetainedBytes = 0,
				.MaximumPendingPumps = 0,
				.NamedCameraSelection = false,
				.MaximumCameraIdBytes = 0,
				.Detail = "fixture",
			};
		}
		bool Queue(
			std::string_view owner,
			const engine::script::DataCaptureBridgeRequest &request,
			uint64_t &ticket,
			std::string &
		) override {
			Owner = std::string(owner);
			if (request.InstanceId != owner) return false;
			ticket = 77;
			return true;
		}
		bool Poll(
			std::string_view owner,
			uint64_t ticket,
			engine::script::DataCaptureBridgePoll &poll,
			std::string &
		) override {
			if (owner != Owner || ticket != 77) return false;
			poll.Status = "ready";
			poll.SnapshotId = "snapshot-test";
			engine::script::DataCaptureBridgePlane plane;
			plane.Channel = "rgb_linear_hdr";
			plane.Status = "ready";
			plane.Resource = "capture/77/rgb_linear_hdr";
			plane.ByteSize = PayloadBytes;
			poll.Planes.push_back(std::move(plane));
			return true;
		}
		bool ReadPlane(
			std::string_view owner,
			uint64_t ticket,
			std::string_view resource,
			size_t offset,
			size_t maximum,
			std::vector<std::byte> &bytes,
			std::string &
		) override {
			if (owner != Owner || ticket != 77 || resource != "capture/77/rgb_linear_hdr" ||
				offset != ExpectedOffset || maximum == 0 || offset >= PayloadBytes)
				return false;
			size_t copied = std::min(maximum, PayloadBytes - offset);
			if (Behavior == ReadBehavior::Empty) copied = 0;
			if (Behavior == ReadBehavior::Overlong) copied++;
			bytes.assign(copied, std::byte{1});
			ExpectedOffset += copied;
			ReadCount++;
			Read = true;
			return true;
		}
		bool Release(std::string_view owner, uint64_t ticket, std::string &) override {
			Released = owner == Owner && ticket == 77 && Read && ExpectedOffset == PayloadBytes;
			return Released;
		}
		void Cancel(std::string_view, uint64_t) override {}
		bool Read = false;
		bool Released = false;
		size_t ReadCount = 0;

	  private:
		std::string Owner;
		static constexpr size_t PayloadBytes = 65537;
		ReadBehavior Behavior;
		size_t ExpectedOffset = 0;
	};

	// Where a script's content lives now.
	//
	// **`part.Parent = workspace` used to make a root and now makes a child of
	// the `Workspace` service**, so a lookup by root finds nothing. See
	// `script/LuauBindings.hpp`'s `OpenWorkspace` for why the two notions of "the
	// workspace" were collapsed, and `scene/Visibility.hpp` for what the tree
	// now decides.
	//
	// Falls back to a root, because some of these scripts deliberately leave an
	// instance unparented - an orphan is still reachable from C++ through
	// `EachRoot`, and only a *script* is unable to list one. A test about
	// signals or tasks should not have to care which of the two its fixture is.
	Entity InScene(Store &store, std::string_view name) {
		const Entity workspace = engine::scene::WorkspaceOf(store);
		if (workspace != engine::ecs::NULL_ENTITY) {
			if (const Entity child = store.FindFirstChild(workspace, name);
				child != engine::ecs::NULL_ENTITY) {
				return child;
			}
		}
		// A scene's own script runs from `ServerScriptService`, and the meshes and
		// pictures it makes for the players are in `ReplicatedStorage`.
		for (const std::string_view service : {"ServerScriptService", "ReplicatedStorage"}) {
			const Entity holder = store.FindFirstRoot(service);
			if (holder == engine::ecs::NULL_ENTITY) continue;
			if (const Entity child = store.FindFirstChild(holder, name); child != engine::ecs::NULL_ENTITY)
				return child;
		}
		return store.FindFirstRoot(name);
	}
	// The staged assets root, not the test binary's own directory.
	//
	// `Paths::Assets` defaults to where the running executable sits, and a test
	// binary sits in `tests/` while the examples stage into `assets/`. A client
	// finds them because a client stages beside them; this has to be told.
	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	// How many live instances carry a class, by the class's registered name.
	//
	// **By class and not by component**, unlike `CountNamed` below: an emitter,
	// a beam and a trail have no component in common with a part and none with
	// each other, so the only thing that names all of them is what they *are*.
	// `EachEntity` rather than a query for the same reason.
	size_t CountOfClass(Store &store, const char *klass) {
		const engine::ecs::ClassId wanted = engine::ecs::Classes::Find(Name(klass));
		if (!wanted.IsValid()) {
			return 0;
		}

		size_t found = 0;
		store.EachEntity([&](Entity entity) {
			if (store.ClassOf(entity) == wanted) {
				found++;
			}
		});
		return found;
	}

	size_t CountNamed(Store &store, const char *name) {
		size_t found = 0;
		store.Each<const Visual>([&](Entity entity, const Visual &) {
			if (store.InstanceNameOf(entity) == Name(name)) {
				found++;
			}
		});
		return found;
	}

	// The same count over the 2D tree.
	//
	// **A separate helper rather than a wider query, because the two trees have
	// no component in common and that is the design.** A `Part` is named by its
	// `scene::Visual` and a `TextButton` by its `gui::Element`; a counter that
	// took both would have to name a class rather than a component, which is
	// the coupling `gui/AGENTS.md` spends a section refusing.
	size_t CountElements(Store &store, const std::string &name) {
		size_t found = 0;
		store.Each<const engine::gui::Element>([&](Entity entity, const engine::gui::Element &) {
			if (store.InstanceNameOf(entity) == Name(name)) {
				found++;
			}
		});
		return found;
	}

	// The first element of a given name, or null.
	Entity FirstElement(Store &store, const char *name) {
		Entity found = engine::ecs::NULL_ENTITY;
		store.Each<const engine::gui::Element>([&](Entity entity, const engine::gui::Element &) {
			if (found == engine::ecs::NULL_ENTITY && store.InstanceNameOf(entity) == Name(name)) {
				found = entity;
			}
		});
		return found;
	}

	struct HeapDemo {
		const char *Scene;
		const char *Tag;
	};

	bool RunHeapDemo(const HeapDemo &demo) {
		ENGINE_HEAP_SCOPE(demo.Tag);

		Store store("examples.heap.demo");
		Scheduler systems;
		std::string error;
		if (!LoadScene(store, systems, ExamplePath(demo.Scene), error)) {
			return false;
		}

		// Loading is only half a demo lifecycle. A few deterministic ticks let
		// scripts create their first scheduled work and exercise the same cleanup
		// path that a scene ending after a short run uses.
		for (int tick = 0; tick < 8; tick++) {
			systems.Tick(store, 1.0f / 60.0f);
		}
		return true;
	}
}

TEST_CASE("demo scene heaps settle after repeated lifecycles", "[examples][scene][heap]") {
	if (!HeapProfile::IsCompiledIn()) {
		SUCCEED("allocator hooks are not compiled in");
		return;
	}

	const StagedAssets assets;
	const std::array<HeapDemo, 3> demos = {{
		{"Rings.luau", "examples.heap.rings"},
		{"Interface.luau", "examples.heap.interface"},
		{"Magic.luau", "examples.heap.magic"},
	}};

	// The first load pays for process-wide script and class caches. Warm each
	// demo before sampling so those one-time costs cannot look like a leak.
	for (const HeapDemo &demo : demos) {
		CHECK(RunHeapDemo(demo));
	}

	for (const HeapDemo &demo : demos) {
		HeapProfile::SetSamplingEnabled(true);
		bool loaded = true;
		std::vector<HeapSample> samples;
		samples.reserve(5);
		for (int round = 0; round < 3; round++) {
			loaded = RunHeapDemo(demo) && loaded;
			HeapProfile::Sample();
			const std::vector<HeapSample> history = HeapProfile::History();
			if (history.empty()) {
				loaded = false;
			} else {
				samples.push_back(history.back());
			}
		}
		HeapProfile::SetSamplingEnabled(false);

		INFO(demo.Scene);
		REQUIRE(loaded);
		REQUIRE(samples.size() == 3);
		const auto [lowest, highest] = std::minmax_element(
			samples.begin(), samples.end(), [](const HeapSample &left, const HeapSample &right) {
				return left.LiveBytes < right.LiveBytes;
			}
		);
		INFO("first live bytes: " << samples.front().LiveBytes);
		INFO("last live bytes: " << samples.back().LiveBytes);
		INFO("lowest live bytes: " << lowest->LiveBytes);
		INFO("highest live bytes: " << highest->LiveBytes);
		const double seconds = samples.back().Seconds - samples.front().Seconds;
		REQUIRE(seconds > 0.0);

		// A scene may retain a small allocator cache, but a steadily growing
		// live set is a leak. Keep the allowance below the runaway threshold and
		// require the sampled endpoint and total window to remain bounded.
		CHECK(samples.back().LiveBytes <= samples.front().LiveBytes + 256 * 1024);
		CHECK(highest->LiveBytes - lowest->LiveBytes <= 512 * 1024);
		CHECK(
			static_cast<double>(samples.back().LiveBytes - samples.front().LiveBytes) / seconds <=
			256 * 1024.0
		);
	}
}

TEST_CASE("the rings scene builds and moves itself", "[examples][scene]") {
	const StagedAssets assets;

	Store store("rings");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadScene(store, systems, ExamplePath("Rings.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	CHECK(CountNamed(store, "Orbiter") == 512);

	// The bounds are measured from what the script built rather than declared
	// by it, so a scene that produced nothing would frame a world one unit
	// across - which is exactly the bug the settle beat in `LoadScene` exists
	// for.
	REQUIRE(store.Resource<WorldBounds>() != nullptr);
	CHECK(store.Resource<WorldBounds>()->HalfExtent > 5.0f);
}

TEST_CASE("the arena client preview keeps its targets and host guidance", "[examples][scene][arena]") {
	const StagedAssets assets;
	Store store("arena.client.preview");
	Scheduler systems;
	engine::script::RuntimeLimits limits;
	// The standalone client builds its world with both host roles.
	limits.Role = engine::script::HostRole::OfBoth();
	std::string error;
	const bool loaded = LoadScene(store, systems, ExamplePath("Arena.luau"), error, nullptr, &limits);
	INFO(error);
	REQUIRE(loaded);

	const Entity workspace = store.FindFirstRoot("Workspace");
	REQUIRE(workspace != engine::ecs::NULL_ENTITY);
	for (const char *name : {"TargetCenter", "TargetLeft", "TargetRight"}) {
		const Entity target = store.FindFirstChild(workspace, name);
		REQUIRE(target != engine::ecs::NULL_ENTITY);
		CHECK(store.FindFirstChild(target, "Core") != engine::ecs::NULL_ENTITY);
		const Entity humanoid = store.FindFirstChild(target, "Humanoid");
		REQUIRE(humanoid != engine::ecs::NULL_ENTITY);
		REQUIRE(store.Get<engine::scene::Humanoid>(humanoid) != nullptr);
		CHECK(store.Get<engine::scene::Humanoid>(humanoid)->Health == 100.0f);
	}

	const Entity starterGui = store.FindFirstRoot("StarterGui");
	REQUIRE(starterGui != engine::ecs::NULL_ENTITY);
	const Entity hud = store.FindFirstChild(starterGui, "ArenaHud");
	REQUIRE(hud != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(hud, "Crosshair") != engine::ecs::NULL_ENTITY);
	const Entity hint = store.FindFirstChild(hud, "Hint");
	REQUIRE(hint != engine::ecs::NULL_ENTITY);
	const auto *label = store.Get<engine::gui::Label>(hint);
	REQUIRE(label != nullptr);
	INFO("arena hint: " << label->Text);
	CHECK(label->Text.find("REQUIRES ARENA SERVER") != std::string::npos);

	const Entity storage = store.FindFirstRoot("ReplicatedStorage");
	REQUIRE(storage != engine::ecs::NULL_ENTITY);
	const Entity fire = store.FindFirstChild(storage, "ArenaFire");
	REQUIRE(fire != engine::ecs::NULL_ENTITY);

	// Dusk: a sunset sky through dusty Mars air, the first stars, and a lit
	// torch on every wall top.
	const engine::scene::WorldLighting lighting = engine::scene::LightingOf(store);
	CHECK(lighting.EnvironmentState.Skybox == engine::scene::SkyboxSource::Compute);
	CHECK(lighting.EnvironmentState.SkyCompute.Shader == engine::scene::SkyboxComputeShader::Sunset);
	CHECK(lighting.EnvironmentState.HasAtmosphereCompute);
	CHECK(lighting.EnvironmentState.AirCompute.Shader == engine::scene::AtmosphereProceduralShader::Mars);
	CHECK(lighting.Stars.Enabled);
	CHECK(CountOfClass(store, "PointLight") == 16);

	// The preview camera looks down the arena at the three targets.
	const auto *view = store.Resource<ActiveCamera>();
	REQUIRE(view != nullptr);
	CHECK(store.InstanceNameOf(view->Entity) == Name("ArenaPreviewCamera"));
	const auto *viewAt = store.Get<engine::scene::Transform>(view->Entity);
	REQUIRE(viewAt != nullptr);
	for (const char *name : {"TargetCenter", "TargetLeft", "TargetRight"}) {
		INFO(name);
		const auto *core = store.Get<engine::scene::Transform>(
			store.FindFirstChild(store.FindFirstChild(workspace, name), "Core")
		);
		REQUIRE(core != nullptr);
		const engine::core::Vector3 toward = (core->Frame.Position - viewAt->Frame.Position).Unit();
		CHECK(toward.Dot(viewAt->Frame.LookVector()) > 0.9f);
	}

	// Re-run the mounted companion as a receiving client without its remote.
	// Its bounded wait must finish without disabling the script.
	const auto *local = store.Resource<engine::scene::LocalPlayer>();
	REQUIRE(local != nullptr);
	const Entity scripts = store.FindFirstChild(local->Instance, "PlayerScripts");
	REQUIRE(scripts != engine::ecs::NULL_ENTITY);
	const Entity companion = store.FindFirstChild(scripts, "DemoCamera");
	REQUIRE(companion != engine::ecs::NULL_ENTITY);
	store.DestroyInstance(fire);
	store.SetAdoptOnly(true);
	engine::script::RuntimeLimits clientLimits;
	clientLimits.Role = engine::script::HostRole::OfClient();
	auto clientRuntime = engine::script::MakeRuntime(store, engine::script::Language::Luau, clientLimits);
	REQUIRE(clientRuntime != nullptr);
	INFO(clientRuntime->LastError());
	REQUIRE(clientRuntime->RunNewScripts(std::array{companion}) == 1);
	for (int tick = 0; tick < 601; tick++) {
		store.AdvanceTick(1.0f / 60.0f);
		INFO(clientRuntime->LastError());
		REQUIRE(clientRuntime->Heartbeat(1.0f / 60.0f));
		store.FlushSignals();
	}
}

TEST_CASE("the data factory capture request runs without a heartbeat", "[examples][scene][data]") {
	const StagedAssets assets;

	Store store("data-factory");
	Scheduler systems;
	auto bridge = std::make_shared<DemoCaptureBridge>();
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfBoth();
	limits.DataCapture = bridge;
	std::shared_ptr<engine::script::Runtime> runtime;
	std::string error;
	REQUIRE(LoadScene(store, systems, ExamplePath("DataFactoryAdvancedDemo.luau"), error, &runtime, &limits));
	REQUIRE(runtime != nullptr);
	const auto *narratives = store.Resource<engine::script::EventNarratives>();
	REQUIRE(narratives != nullptr);
	REQUIRE(narratives->Bundle.Tag == engine::script::ValueTag::Map);
	const auto records = std::find_if(
		narratives->Bundle.Entries.begin(), narratives->Bundle.Entries.end(), [](const auto &entry) {
			return entry.first == "records";
		}
	);
	REQUIRE(records != narratives->Bundle.Entries.end());
	REQUIRE(records->second.Tag == engine::script::ValueTag::Array);
	CHECK(records->second.Items.size() == 3);
	const auto field = [](const engine::script::ScriptValue &value,
						  std::string_view name) -> const engine::script::ScriptValue * {
		for (const auto &[key, item] : value.Entries)
			if (key == name) return &item;
		return nullptr;
	};
	const auto *observation = field(records->second.Items[0], "temporal_reference");
	const auto *hidden = field(records->second.Items[1], "knowledge_state");
	const auto *prediction = field(records->second.Items[2], "temporal_reference");
	const auto *hiddenEvidence = field(records->second.Items[1], "evidence_ids");
	REQUIRE(observation != nullptr);
	REQUIRE(hidden != nullptr);
	REQUIRE(prediction != nullptr);
	REQUIRE(hiddenEvidence != nullptr);
	CHECK(observation->Text == "observation");
	CHECK(hidden->Text == "simulator_hidden");
	CHECK(hiddenEvidence->Tag == engine::script::ValueTag::Array);
	CHECK(hiddenEvidence->Items.empty());
	CHECK(prediction->Text == "prediction");
	const auto *driver = store.Resource<engine::script::DataCaptureDriver>();
	REQUIRE(driver != nullptr);
	engine::script::HostValue snapshot(engine::script::HostTag::String);
	snapshot.Text = "snapshot-test";
	engine::script::HostValue none(engine::script::HostTag::Nil);
	engine::script::HostValue queued;
	REQUIRE(runtime->Invoke(driver->Callback, std::array{snapshot, none}, queued));
	engine::script::HostValue ticket(engine::script::HostTag::String);
	ticket.Text = "77";
	engine::script::HostValue ready;
	REQUIRE(runtime->Invoke(driver->Callback, std::array{snapshot, ticket}, ready));
	bool copied = false;
	for (const auto &[name, value] : ready.Entries)
		if (name == "copied_payload_bytes" && value.Tag == engine::script::HostTag::Number &&
			value.Number == 65537)
			copied = true;
	CHECK(copied);
	CHECK(bridge->Read);
	CHECK(bridge->ReadCount == 2);
	std::string detail;
	CHECK(bridge->Release("data-factory", 77, detail));
	CHECK(bridge->Released);
}

TEST_CASE("the data factory demo rejects invalid capture chunks", "[examples][scene][data]") {
	const StagedAssets assets;

	for (const auto behavior :
		 {DemoCaptureBridge::ReadBehavior::Empty, DemoCaptureBridge::ReadBehavior::Overlong}) {
		Store store("data-factory-invalid-chunk");
		Scheduler systems;
		auto bridge = std::make_shared<DemoCaptureBridge>(behavior);
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfBoth();
		limits.DataCapture = bridge;
		std::shared_ptr<engine::script::Runtime> runtime;
		std::string error;
		REQUIRE(
			LoadScene(store, systems, ExamplePath("DataFactoryAdvancedDemo.luau"), error, &runtime, &limits)
		);
		REQUIRE(runtime != nullptr);
		const auto *driver = store.Resource<engine::script::DataCaptureDriver>();
		REQUIRE(driver != nullptr);
		engine::script::HostValue snapshot(engine::script::HostTag::String);
		snapshot.Text = "snapshot-test";
		engine::script::HostValue none(engine::script::HostTag::Nil);
		engine::script::HostValue queued;
		REQUIRE(runtime->Invoke(driver->Callback, std::array{snapshot, none}, queued));
		engine::script::HostValue ticket(engine::script::HostTag::String);
		ticket.Text = "77";
		engine::script::HostValue result;
		CHECK_FALSE(runtime->Invoke(driver->Callback, std::array{snapshot, ticket}, result));
	}
}

TEST_CASE("tunnel drifters stay local while switching doorway legs", "[examples][scene]") {
	const StagedAssets assets;
	Store store("tunnels.drifters");
	Scheduler systems;
	std::string error;
	REQUIRE(LoadScene(store, systems, ExamplePath("Tunnels.luau"), error));
	INFO(error);

	const std::array<std::array<std::string_view, 3>, 4> routes{{
		{"LongDrifter", "LongDrifterLeg2", {}},
		{"ShortDrifter", "ShortDrifterLeg2", "ShortDrifterLeg3"},
		{"LongLantern", "LongLanternLeg2", {}},
		{"ShortLantern", "ShortLanternLeg2", "ShortLanternLeg3"},
	}};
	std::array<std::array<Entity, 3>, 4> bodies{}, bulbs{};
	for (size_t route = 0; route < routes.size(); ++route) {
		for (size_t leg = 0; leg < routes[route].size(); ++leg) {
			if (routes[route][leg].empty()) continue;
			bodies[route][leg] = InScene(store, routes[route][leg]);
			REQUIRE(bodies[route][leg] != engine::ecs::NULL_ENTITY);
			REQUIRE(store.Get<engine::scene::Visual>(bodies[route][leg]) != nullptr);
			REQUIRE(store.Get<engine::scene::Transform>(bodies[route][leg]) != nullptr);
			REQUIRE(store.Get<engine::scene::PreviousTransform>(bodies[route][leg]) != nullptr);
			if (route >= 2) {
				bulbs[route][leg] = store.FindFirstChild(bodies[route][leg], "Bulb");
				REQUIRE(bulbs[route][leg] != engine::ecs::NULL_ENTITY);
				REQUIRE(store.Get<engine::scene::Light>(bulbs[route][leg]) != nullptr);
			}
		}
	}
	bool longCrossed = false, longReturned = false, shortCrossed = false, shortThirdLeg = false;
	bool oneVisiblePerRoute = true, lampsMatchBodies = true, faceHandoffs = true;
	float largestStep = 0.0f;
	// These are the positions either side of each doorway where a route
	// switches part: PANE_FACE short of the mouth, so no part's centre enters
	// a throat.
	struct Handoff {
		float From;
		float To;
	};
	const std::array<std::array<Handoff, 2>, 4> handoffs{
		std::array<Handoff, 2>{Handoff{14.125f, -14.125f}, Handoff{}},
		std::array<Handoff, 2>{Handoff{1.125f, 12.875f}, Handoff{-12.875f, -1.125f}},
		std::array<Handoff, 2>{Handoff{-14.125f, 14.125f}, Handoff{}},
		std::array<Handoff, 2>{Handoff{-1.125f, -12.875f}, Handoff{12.875f, 1.125f}},
	};
	std::array<size_t, 4> activeLeg{};
	constexpr float MAX_HANDOFF_DISTANCE = 6.0f / 60.0f + 1.0e-3f;
	for (size_t tick = 0; tick < 430; ++tick) {
		systems.Tick(store, 1.0f / 60.0f);
		for (size_t route = 0; route < routes.size(); ++route) {
			size_t visible = 0;
			size_t visibleLeg = 0;
			for (size_t leg = 0; leg < routes[route].size(); ++leg) {
				const Entity body = bodies[route][leg];
				if (body == engine::ecs::NULL_ENTITY) continue;
				const auto *visual = store.Get<engine::scene::Visual>(body);
				if (route >= 2) {
					lampsMatchBodies &=
						store.Get<engine::scene::Light>(bulbs[route][leg])->Enabled == visual->Visible;
				}
				if (!visual->Visible) continue;
				++visible;
				visibleLeg = leg;
				if (route == 0 && leg == 1) longCrossed = true;
				if (route == 0 && leg == 0 && longCrossed) longReturned = true;
				if (route == 1 && leg == 1) shortCrossed = true;
				if (route == 1 && leg == 2) shortThirdLeg = true;
				const auto *current = store.Get<engine::scene::Transform>(body);
				const auto *previous = store.Get<engine::scene::PreviousTransform>(body);
				largestStep =
					std::max(largestStep, (current->Frame.Position - previous->Frame.Position).Magnitude());
			}
			oneVisiblePerRoute &= visible == 1;
			if (visible == 1 && visibleLeg != activeLeg[route]) {
				const size_t seam = std::min(visibleLeg, activeLeg[route]);
				const Handoff &handoff = handoffs[route][seam];
				const bool forward = visibleLeg > activeLeg[route];
				const auto *from = store.Get<engine::scene::Transform>(bodies[route][activeLeg[route]]);
				const auto *to = store.Get<engine::scene::Transform>(bodies[route][visibleLeg]);
				const float expectedFrom = forward ? handoff.From : handoff.To;
				const float expectedTo = forward ? handoff.To : handoff.From;
				faceHandoffs &= std::abs(from->Frame.Position.Z - expectedFrom) <= MAX_HANDOFF_DISTANCE;
				faceHandoffs &= std::abs(to->Frame.Position.Z - expectedTo) <= MAX_HANDOFF_DISTANCE;
				activeLeg[route] = visibleLeg;
			}
		}
	}
	CHECK(oneVisiblePerRoute);
	CHECK(lampsMatchBodies);
	CHECK(faceHandoffs);
	CHECK(largestStep < 0.2f);
	CHECK(longCrossed);
	CHECK(longReturned);
	CHECK(shortCrossed);
	CHECK(shortThirdLeg);
}

TEST_CASE("the tunnels scene leaves its walk paths clear", "[examples][scene]") {
	// **A demonstration you cannot walk down demonstrates nothing**, and this
	// one was blocked by its own props: the two drifting blocks travelled each
	// tunnel's centre line at eye height, so a block stood in the mouth on the
	// approach and was the first thing in the picture when a doorway was looked
	// through. The isolated corridor - the one space in the scene that only
	// exists on the far side of a hole - had one running its whole length.
	//
	// So the claim is a *volume*: down the middle of every walked space, from
	// above the floor markings to over a character's head, nothing stands.
	// `DRIFT_SIDE` is what the scene answers with, and this is what stops the
	// answer being quietly reverted.
	// The doorways are wormholes, not parts, so nothing authored stands in
	// them. Anything in the channel is furniture in a doorway.
	//
	// What a headless run cannot decide is what the tunnel *looks* like, and
	// `scripts/demos/capture-tunnels.sh` is the half that can: it photographs
	// the three authored viewpoints and counts the blocking pixels.
	const StagedAssets assets;

	Store store("tunnels.walk");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadScene(store, systems, ExamplePath("Tunnels.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	// One tick, so the drifters have been placed by their own `Heartbeat` rather
	// than left at the birthplace `block` gave them. A route's first leg starts
	// out on the plain, so an unticked scene would be measured before the props
	// had moved at all.
	systems.Tick(store, 1.0f / 60.0f);

	// The walked channel, in metres. Two studs across is a body's width with
	// room either side; the floor stops at 0.5 so the painted stripes - which
	// are 0.35 tall and are the floor - are not read as obstacles; the ceiling
	// stops at `CHARACTER_HEIGHT` so the lamps hanging at 7.3 are not either.
	constexpr float CHANNEL_HALF_WIDTH = 1.0f;
	constexpr float CHANNEL_FLOOR = 0.5f;
	constexpr float CHANNEL_CEILING = 5.0f;

	struct Corridor {
		const char *What;
		float X;
		// Ground level of the space; the channel's floor and ceiling sit above it.
		float Y;
		float FromZ;
		float ToZ;
	};

	// Every space in this scene a body is meant to walk, including the six studs
	// of plain either side of each mouth - a prop parked outside a doorway
	// blocks the approach as surely as one inside it.
	const std::array<Corridor, 3> corridors{
		Corridor{"the west tunnel", -20.0f, 0.0f, -22.0f, 22.0f},
		Corridor{"the east tunnel", 20.0f, 0.0f, -8.0f, 8.0f},
		Corridor{"the isolated interior", 0.0f, -40.0f, -13.0f, 13.0f},
	};

	size_t measured = 0;
	store.Each<const engine::scene::Transform, const engine::scene::Bounds>(
		[&](Entity part, const engine::scene::Transform &placement, const engine::scene::Bounds &bounds) {
			// The demo character is the thing the channel exists to carry, not
			// authored scenery blocking it. Every rendered body row carries its rig
			// identity, including the root that starts on the approach.
			const Entity parent = store.ParentOf(part);
			const bool characterBody = store.Get<engine::scene::CharacterLimb>(part) != nullptr ||
									   store.Get<engine::scene::Character>(parent) != nullptr;
			if (characterBody) {
				return;
			}

			// A conservative world box: the rotated half-extent along each
			// world axis. Every part in this scene is either unrotated or
			// turned half a lap about Y, so this is exact for all of them - and
			// it stays honest if one is ever tilted.
			const engine::core::Vector3 right = placement.Frame.RightVector() * bounds.HalfExtent.X;
			const engine::core::Vector3 up = placement.Frame.UpVector() * bounds.HalfExtent.Y;
			const engine::core::Vector3 ahead = placement.Frame.LookVector() * bounds.HalfExtent.Z;
			const engine::core::Vector3 reach{
				std::abs(right.X) + std::abs(up.X) + std::abs(ahead.X),
				std::abs(right.Y) + std::abs(up.Y) + std::abs(ahead.Y),
				std::abs(right.Z) + std::abs(up.Z) + std::abs(ahead.Z),
			};
			const engine::core::Vector3 at = placement.Frame.Position;

			for (const Corridor &corridor : corridors) {
				const bool acrossX = std::abs(at.X - corridor.X) < CHANNEL_HALF_WIDTH + reach.X;
				const bool throughY = at.Y + reach.Y > corridor.Y + CHANNEL_FLOOR &&
									  at.Y - reach.Y < corridor.Y + CHANNEL_CEILING;
				const bool alongZ = at.Z + reach.Z > corridor.FromZ && at.Z - reach.Z < corridor.ToZ;

				if (acrossX && throughY && alongZ) {
					INFO(
						"'" << store.InstanceNameOf(part).Text() << "' stands in " << corridor.What << " at ("
							<< at.X << ", " << at.Y << ", " << at.Z << ")"
					);
					CHECK(false);
				}
			}
			measured++;
		}
	);

	// A scene that loaded nothing would pass every line above. The floors,
	// ceilings, walls, stripes, lamps, posts and drifters are forty-odd parts;
	// this only has to be more than none.
	CHECK(measured > 20);

	// The isolated interior is seen only through its doorways: every part of it
	// lies under the ground slab (top face y = 0.01, 90 studs square), so no view
	// from the plain shows the room itself.
	size_t buried = 0;
	store.Each<const engine::scene::Transform, const engine::scene::Bounds>(
		[&](Entity part, const engine::scene::Transform &placement, const engine::scene::Bounds &bounds) {
			if (!store.InstanceNameOf(part).Text().starts_with("ShortInterior")) return;
			const engine::core::Vector3 at = placement.Frame.Position;
			const engine::core::Vector3 half = bounds.HalfExtent;
			INFO(
				"'" << store.InstanceNameOf(part).Text() << "' at (" << at.X << ", " << at.Y << ", " << at.Z
					<< ")"
			);
			CHECK(at.Y + half.Y < -1.0f);
			CHECK(std::abs(at.X) + half.X < 45.0f);
			CHECK(std::abs(at.Z) + half.Z < 45.0f);
			buried++;
		}
	);
	CHECK(buried > 4);

	// And the props are still there rather than deleted, which is the other way
	// to make the channels clear and is not the fix.
	CHECK(CountNamed(store, "LongDrifter") == 1);
	CHECK(CountNamed(store, "ShortDrifter") == 1);
}

TEST_CASE("the node graph scene drags nodes, pans and pulls wires", "[examples][scene][gui][nodecanvas]") {
	Store store("node_canvas_gestures");
	Scheduler systems;
	std::string error;
	REQUIRE(LoadScene(store, systems, ExamplePath("NodeGraph.luau"), error));
	const Entity canvas = FirstElement(store, "ScriptGraph");
	const Entity add = store.FindFirstChild(canvas, "add");
	const Entity scale = store.FindFirstChild(canvas, "scale");
	REQUIRE(add != engine::ecs::NULL_ENTITY);
	REQUIRE(scale != engine::ecs::NULL_ENTITY);

	engine::gui::CompileRequest request;
	request.Display.Width = 1280.0f;
	request.Display.Height = 720.0f;
	engine::gui::Compiled list;
	engine::gui::Router router;
	const auto send = [&](Vector2 at, bool down) {
		request.Hovered = router.Hovered();
		request.Pressed = router.Pressed();
		request.Wire = router.NodeWire();
		request.Drag = router.NodeDrag();
		list.Rebuild(store, request);
		engine::gui::Pointer pointer;
		pointer.Position = at;
		pointer.Down = down;
		router.Update(store, list.Commands(), pointer);
	};
	const auto drag = [&](Vector2 from, Vector2 to) {
		send(from, false);
		send(from, true);
		send({(from.X + to.X) * 0.5f, (from.Y + to.Y) * 0.5f}, true);
		send(to, true);
		send(to, false);
	};
	// Where a canvas child's layout point shows on screen after pan and zoom.
	const auto onScreen = [&](Vector2 layout) {
		const auto *frame = store.Get<engine::gui::Resolved>(canvas);
		const auto *view = store.Get<engine::gui::NodeCanvas>(canvas);
		const Vector2 origin = frame->AbsolutePosition;
		return Vector2{
			origin.X + (layout.X - origin.X - view->Pan.X) * view->Zoom,
			origin.Y + (layout.Y - origin.Y - view->Pan.Y) * view->Zoom,
		};
	};
	const auto centre = [&](Entity entity) {
		const auto *resolved = store.Get<engine::gui::Resolved>(entity);
		return onScreen(resolved->AbsolutePosition + resolved->AbsoluteSize * 0.5f);
	};
	send({0.0f, 0.0f}, false);

	// A click on a node selects it.
	send(centre(add), false);
	send(centre(add), true);
	send(centre(add), false);
	REQUIRE(router.NodeSelection().size() == 1);
	CHECK(router.NodeSelection().front() == add);

	const float before = store.Get<engine::gui::Element>(add)->Position.X.Offset;
	const Vector2 grab = centre(add) + Vector2{0.0f, 30.0f};
	// The scene's canvas is zoomed, so screen travel is divided by its zoom.
	const float zoom = store.Get<engine::gui::NodeCanvas>(canvas)->Zoom;
	drag(grab, grab + Vector2{60.0f, 0.0f});
	CHECK(store.Get<engine::gui::Element>(add)->Position.X.Offset == Approx(before + 60.0f / zoom));

	const auto *frame = store.Get<engine::gui::Resolved>(canvas);
	const Vector2 empty = frame->AbsolutePosition + frame->AbsoluteSize - Vector2{20.0f, 20.0f};
	const Vector2 panned = store.Get<engine::gui::NodeCanvas>(canvas)->Pan;
	drag(empty, empty - Vector2{50.0f, 30.0f});
	CHECK(store.Get<engine::gui::NodeCanvas>(canvas)->Pan.X == Approx(panned.X + 50.0f / zoom));
	CHECK(store.Get<engine::gui::NodeCanvas>(canvas)->Pan.Y == Approx(panned.Y + 30.0f / zoom));

	// Cut the wire from Add to Scale, then pull it again from port to port.
	std::vector<Entity> links;
	REQUIRE(engine::gui::NodeCanvasLinks(store, canvas, links) == 6);
	for (const Entity link : links) {
		const auto *wire = store.Get<engine::gui::NodeCanvasLink>(link);
		if (wire->FromNode == engine::core::Name("add") && wire->ToNode == engine::core::Name("scale")) {
			store.DestroyInstance(link);
		}
	}
	REQUIRE(engine::gui::NodeCanvasLinks(store, canvas, links) == 5);
	send({0.0f, 0.0f}, false);
	Entity output = engine::ecs::NULL_ENTITY;
	Entity input = engine::ecs::NULL_ENTITY;
	store.EachChild(add, [&](Entity child) {
		const auto *port = store.Get<engine::gui::NodeCanvasPort>(child);
		if (port != nullptr && port->Direction == engine::gui::NodePortDirection::Output) output = child;
	});
	store.EachChild(scale, [&](Entity child) {
		const auto *port = store.Get<engine::gui::NodeCanvasPort>(child);
		if (port != nullptr && port->Direction == engine::gui::NodePortDirection::Input &&
			input == engine::ecs::NULL_ENTITY)
			input = child;
	});
	REQUIRE(output != engine::ecs::NULL_ENTITY);
	REQUIRE(input != engine::ecs::NULL_ENTITY);
	drag(centre(output), centre(input));
	REQUIRE(engine::gui::NodeCanvasLinks(store, canvas, links) == 6);
}

TEST_CASE(
	"the node graph scene draws a script graph with the built-in look", "[examples][scene][gui][nodecanvas]"
) {
	Store store("node_graph_scene");
	Scheduler systems;
	std::string error;
	REQUIRE(LoadScene(store, systems, ExamplePath("NodeGraph.luau"), error));
	INFO(error);
	const Entity canvas = FirstElement(store, "ScriptGraph");
	REQUIRE(canvas != engine::ecs::NULL_ENTITY);
	size_t nodes = 0;
	size_t links = 0;
	store.EachChild(canvas, [&](Entity child) {
		nodes += store.Get<engine::gui::NodeCanvasNode>(child) != nullptr ? 1 : 0;
		links += store.Get<engine::gui::NodeCanvasLink>(child) != nullptr ? 1 : 0;
	});
	CHECK(nodes == 7);
	CHECK(links == 6);
	// The Dark theme paints the canvas true black. The view names each node's
	// def, lays it out in rows with its type's icon, labels each port, and
	// gives each param a widget.
	const auto *background = store.Get<engine::gui::Background>(canvas);
	REQUIRE(background != nullptr);
	CHECK(background->Color == engine::core::Color3{0.0f, 0.0f, 0.0f});
	const Entity add = store.FindFirstChild(canvas, "add");
	REQUIRE(add != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<engine::gui::NodeCanvasNode>(add)->Type == engine::core::Name("math.add"));
	CHECK(store.Get<engine::gui::NodeCanvasNode>(add)->InputLayout == engine::gui::InputPortLayout::Rows);
	CHECK(store.Get<engine::gui::NodeCanvasNodeStyle>(add)->Icon == "math");
	const Entity portA = store.FindFirstChild(add, "in:a");
	REQUIRE(portA != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<engine::gui::NodeCanvasPortStyle>(portA)->Label == "a");
	const Entity format = store.FindFirstChild(canvas, "format");
	REQUIRE(format != engine::ecs::NULL_ENTITY);
	const Entity style = store.FindFirstChild(format, "param:style");
	REQUIRE(style != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<engine::gui::NodeCanvasWidget>(style)->Kind == engine::gui::NodeWidgetKind::Dropdown);
	// The Divide node divides by zero, so its run failed and says why.
	const Entity divide = store.FindFirstChild(canvas, "divide");
	REQUIRE(divide != engine::ecs::NULL_ENTITY);
	const auto *status = store.Get<engine::gui::NodeCanvasNodeStatus>(divide);
	REQUIRE(status != nullptr);
	CHECK(status->State == engine::gui::NodeState::Failed);
	CHECK(status->Text.find("divide by zero") != std::string::npos);
	// The canvas the client half builds its agent pipeline on.
	CHECK(FirstElement(store, "AgentGraph") != engine::ecs::NULL_ENTITY);
}

TEST_CASE("the gui containment names match the services scene installs", "[examples][scene][gui]") {
	Store store("examples_test.gui_names");
	engine::scene::InstallServices(store);

	CHECK(store.FindFirstRoot(engine::gui::WORKSPACE) != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstRoot(engine::gui::STARTER_GUI) != engine::ecs::NULL_ENTITY);

	CHECK(engine::gui::PLAYER_GUI == engine::scene::PLAYER_GUI_NAME);

	const Entity player = engine::scene::AddPlayer(store, "Someone", true);
	REQUIRE(player != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(player, engine::gui::PLAYER_GUI) != engine::ecs::NULL_ENTITY);
}

TEST_CASE("the studio's TypeScript property grid builds its tree", "[examples][scene][gui][panel]") {
	// **The point of the whole 2D branch, and deliberately the last step.**
	// `mono.studio` keeps Dear ImGui until the engine's own tree can draw a
	// property grid - because an editor half on each is two widget sets - so
	// this is not a replacement for the imgui panels. It is the proof that the
	// tree can carry one, which is what has to be true before any of them move.
	//
	// **Loaded as `.js`, because that is what the toolchain produced.**
	// `mono.studio/panels/*.ts` is transpiled at staging, the same way the
	// examples are and for the reason `Runtime.hpp` has always given: the engine
	// loads what a toolchain emitted and compiles no TypeScript itself.
	//
	// What it exercises, and none of it had a caller before this version:
	// `UIListLayout` stacking rows, `UIPadding` insetting them, a
	// `ScrollingFrame` whose canvas is longer than its panel, `.Activated` on a
	// generated row - the `gui`-to-`script` join - and `StarterGui` containment,
	// without which the whole thing draws nothing.
	const StagedAssets assets;

	const std::filesystem::path panel = engine::core::Paths::Assets() / "panels" / "Properties.js";
	if (!std::filesystem::exists(panel)) {
		SUCCEED("no transpiled panel; tsc was not available at configure time");
		return;
	}

	Store store("studio.panel");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadScene(store, systems, panel.string(), error);
	INFO(error);
	REQUIRE(loaded);

	// Ten rows, each a `TextButton` with a key and a value label under it. The
	// count is asserted so that a panel which silently built nothing - the
	// failure a containment or layout regression produces - cannot pass.
	CHECK(CountElements(store, "Position") == 1);
	CHECK(CountElements(store, "Transparency") == 1);
	CHECK(CountElements(store, "Key") == 10);
	CHECK(CountElements(store, "Value") == 10);

	// **And it lays out**, which is the claim the tree existing does not make.
	engine::gui::Screen display;
	display.Width = 1920.0f;
	display.Height = 1080.0f;
	CHECK(engine::gui::Layout(store, display) > 0);

	const Entity rows = FirstElement(store, "Rows");
	REQUIRE(rows != engine::ecs::NULL_ENTITY);

	const engine::gui::Resolved *placed = store.Get<engine::gui::Resolved>(rows);
	REQUIRE(placed != nullptr);
	CHECK(placed->Rendered);

	// The panel is anchored to the right edge, so its rows sit in the right half
	// of a 1920-wide screen. A layout that ignored `AnchorPoint` would put them
	// at the far right *edge* rather than inset from it, and one that ignored
	// `Position` would put them at zero - this separates all three.
	CHECK(placed->AbsolutePosition.X > 960.0f);
	CHECK(placed->AbsolutePosition.X < 1920.0f - 300.0f);
}

namespace {
	constexpr std::string_view PLANET_CHUNK_PREFIX = "PlanetChunk_Haven_";
	constexpr std::string_view PLANET_MESH_PREFIX = "PlanetMesh_Haven_";
	constexpr size_t PLANET_PATCH_RESOLUTION = 17;
	constexpr size_t PLANET_PATCH_VERTICES = PLANET_PATCH_RESOLUTION * PLANET_PATCH_RESOLUTION;
	constexpr size_t PLANET_PATCH_INDICES = (PLANET_PATCH_RESOLUTION - 1) * (PLANET_PATCH_RESOLUTION - 1) * 6;

	size_t PlanetChunks(Store &store) {
		size_t chunks = 0;
		store.Each<const Visual>([&](Entity entity, const Visual &) {
			if (store.InstanceNameOf(entity).Text().starts_with(PLANET_CHUNK_PREFIX)) {
				chunks++;
			}
		});
		return chunks;
	}

	size_t PlanetChunksAtDepth(Store &store, size_t depth) {
		const std::string marker = "_D" + std::to_string(depth) + "_";
		size_t chunks = 0;
		store.Each<const Visual>([&](Entity entity, const Visual &) {
			const std::string_view name = store.InstanceNameOf(entity).Text();
			if (name.starts_with(PLANET_CHUNK_PREFIX) && name.find(marker) != std::string_view::npos) {
				chunks++;
			}
		});
		return chunks;
	}

	std::vector<std::array<float, 3>> PlanetVertices(Store &store) {
		std::vector<std::array<float, 3>> points;
		store.Each<const engine::scene::EditableMesh>([&](Entity entity,
														  const engine::scene::EditableMesh &mesh) {
			if (!store.InstanceNameOf(entity).Text().starts_with(PLANET_MESH_PREFIX)) {
				return;
			}
			for (const engine::core::Vector3 &at : mesh.Positions) {
				points.push_back({at.X, at.Y, at.Z});
			}
		});
		std::sort(points.begin(), points.end());
		return points;
	}

	// Every terrain chunk the scene built, as a canonical sorted list of
	// vertex positions.
	//
	// Sorted rather than taken in iteration order, because two worlds built the
	// same way are only guaranteed to hold the same *set* of rows - an archetype
	// walk is free to visit them in a different sequence, and a determinism
	// check that compared sequences would fail for a reason that has nothing to
	// do with the generator.
	std::vector<std::array<float, 3>> TerrainVertices(Store &store) {
		std::vector<std::array<float, 3>> points;

		store.Each<const engine::scene::EditableMesh>([&](Entity, const engine::scene::EditableMesh &mesh) {
			for (const engine::core::Vector3 &at : mesh.Positions) {
				points.push_back({at.X, at.Y, at.Z});
			}
		});

		std::sort(points.begin(), points.end());
		return points;
	}

	// How many chunk parts the scene has put in the world so far.
	size_t TerrainChunks(Store &store) {
		size_t chunks = 0;
		store.Each<const engine::scene::Transform, const Visual>(
			[&](Entity entity, const engine::scene::Transform &, const Visual &) {
				if (store.InstanceNameOf(entity).Text().rfind("Terrain_", 0) == 0) {
					chunks++;
				}
			}
		);
		return chunks;
	}

	// One built terrain chunk: its part's centre, its mesh and its texture.
	struct TerrainChunk {
		engine::core::Vector3 Centre;
		const engine::scene::EditableMesh *Mesh = nullptr;
		const engine::scene::EditableImage *Image = nullptr;
	};

	// The chunk at chunk coordinate `(cx, cz)`, found through its part's mesh
	// name and its texture's instance name. Any missing piece leaves a null.
	TerrainChunk FindTerrainChunk(Store &store, int cx, int cz) {
		TerrainChunk chunk;
		const std::string suffix = std::to_string(cx) + "_" + std::to_string(cz);
		const Entity part = InScene(store, "Terrain_" + suffix);
		const Entity image = InScene(store, "TerrainTexture_" + suffix);
		if (part == engine::ecs::NULL_ENTITY || image == engine::ecs::NULL_ENTITY) {
			return chunk;
		}
		const auto *visual = store.Get<Visual>(part);
		const auto *transform = store.Get<engine::scene::Transform>(part);
		if (visual == nullptr || transform == nullptr) {
			return chunk;
		}
		chunk.Centre = transform->Frame.Position;
		chunk.Image = store.Get<engine::scene::EditableImage>(image);
		store.Each<const engine::scene::EditableMesh>([&](Entity entity,
														  const engine::scene::EditableMesh &mesh) {
			if (engine::scene::EditableMeshContentName(store, entity) == visual->Mesh) {
				chunk.Mesh = &mesh;
			}
		});
		return chunk;
	}

	// The textures repainted at four texels a stud, by chunk coordinate.
	std::map<std::pair<int, int>, const engine::scene::EditableImage *> DetailedTerrainImages(Store &store) {
		std::map<std::pair<int, int>, const engine::scene::EditableImage *> found;
		store.Each<const engine::scene::EditableImage>([&](Entity entity,
														   const engine::scene::EditableImage &image) {
			int cx = 0;
			int cz = 0;
			if (image.Width != 260) return;
			const std::string name(store.InstanceNameOf(entity).Text());
			if (std::sscanf(name.c_str(), "TerrainTexture_%d_%d", &cx, &cz) == 2) found[{cx, cz}] = &image;
		});
		return found;
	}

	// Ticks until the scene has finished building, or gives up.
	//
	// **The scene builds a chunk a frame rather than all of them before the
	// first present**, so a test that only loaded it would find an empty world -
	// which is the scene working as its header describes rather than a failure.
	// The bound is generous and the loop stops as soon as the count settles.
	void BuildTerrain(Store &store, Scheduler &systems, size_t expected) {
		for (int tick = 0; tick < 400 && TerrainChunks(store) < expected; tick++) {
			systems.Tick(store, 1.0f / 60.0f);
		}
	}
}

TEST_CASE("the planet scene builds a shaded quadsphere out of quadtree leaves", "[examples][scene][planet]") {
	const StagedAssets assets;

	Store store("planet");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadScene(store, systems, ExamplePath("Planet.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	// The coarse six-face globe exists before the first tick. Refinement is one
	// transactional patch per barrier, so this bound lets the first camera
	// selection finish without making completion depend on worker speed.
	for (size_t tick = 0; tick < 220; tick++) {
		systems.Tick(store, 1.0f / 60.0f);
	}

	const size_t chunks = PlanetChunks(store);
	CHECK(chunks > 6);
	CHECK(chunks <= 6 * 64);
	CHECK(PlanetChunksAtDepth(store, 3) > 0);

	const Entity lutEntity = InScene(store, "PlanetColourLUT_Haven");
	REQUIRE(lutEntity != engine::ecs::NULL_ENTITY);
	const auto *lut = store.Get<engine::scene::EditableImage>(lutEntity);
	REQUIRE(lut != nullptr);
	CHECK(lut->Width == 128);
	CHECK(lut->Height == 4);

	const engine::scene::ShaderText shader = engine::scene::ShaderTextOf(store, Name("PlanetSurface"));
	REQUIRE(shader.Found);
	CHECK(shader.Code.find("colourMap") != std::string::npos);
	CHECK(shader.Code.find("oceanGlint") != std::string::npos);

	engine::scene::ResolveMaterials(store);
	size_t meshes = 0;
	bool foundOcean = false;
	bool foundLand = false;
	store.Each<const engine::scene::EditableMesh>([&](Entity entity,
													  const engine::scene::EditableMesh &mesh) {
		const std::string_view meshName = store.InstanceNameOf(entity).Text();
		if (!meshName.starts_with(PLANET_MESH_PREFIX)) {
			return;
		}
		// The selector may retire a queued leaf after its mesh row was created.
		// Only a completed mesh belongs to a current visible chunk.
		if (mesh.Positions.empty()) {
			return;
		}

		meshes++;
		REQUIRE(mesh.Positions.size() == PLANET_PATCH_VERTICES);
		REQUIRE(mesh.Normals.size() == PLANET_PATCH_VERTICES);
		REQUIRE(mesh.UVs.size() == PLANET_PATCH_VERTICES);
		REQUIRE(mesh.Indices.size() == PLANET_PATCH_INDICES);
		for (size_t vertex = 0; vertex < PLANET_PATCH_RESOLUTION * PLANET_PATCH_RESOLUTION; vertex++) {
			foundOcean |= mesh.UVs[vertex].Y < 0.5f;
			foundLand |= mesh.UVs[vertex].Y > 0.5f;
		}

		const std::string partName =
			std::string(PLANET_CHUNK_PREFIX) + std::string(meshName.substr(PLANET_MESH_PREFIX.size()));
		const Entity part = InScene(store, partName);
		REQUIRE(part != engine::ecs::NULL_ENTITY);
		const auto *visual = store.Get<Visual>(part);
		const auto *appearance = store.Get<engine::scene::SurfaceAppearance>(part);
		const auto *transform = store.Get<engine::scene::Transform>(part);
		REQUIRE(visual != nullptr);
		REQUIRE(appearance != nullptr);
		REQUIRE(transform != nullptr);
		CHECK(visual->Mesh == engine::scene::EditableMeshContentName(store, entity));
		CHECK(appearance->ColourMap == engine::scene::EditableImageContentName(store, lutEntity));

		const Entity material = engine::scene::MaterialOf(store, part);
		REQUIRE(material != engine::ecs::NULL_ENTITY);
		const auto *selection = store.Get<engine::scene::MaterialRef>(material);
		REQUIRE(selection != nullptr);
		CHECK(selection->Shader == Name("PlanetSurface"));

		// The stitched surface stays outside the base radius and each cell
		// faces away from the origin.
		const engine::core::Vector3 centre = transform->Frame.Position;
		for (size_t vertex = 0; vertex < PLANET_PATCH_RESOLUTION * PLANET_PATCH_RESOLUTION; vertex++) {
			const float radius = (mesh.Positions[vertex] + centre).Magnitude();
			CHECK(radius >= 69.99f);
			CHECK(radius < 110.0f);
		}

		const size_t surfaceIndices = (PLANET_PATCH_RESOLUTION - 1) * (PLANET_PATCH_RESOLUTION - 1) * 6;
		for (size_t index = 0; index < surfaceIndices; index += 3) {
			const engine::core::Vector3 a = mesh.Positions[mesh.Indices[index]] + centre;
			const engine::core::Vector3 b = mesh.Positions[mesh.Indices[index + 1]] + centre;
			const engine::core::Vector3 c = mesh.Positions[mesh.Indices[index + 2]] + centre;
			CHECK((b - a).Cross(c - a).Dot(a) > 0.0f);
		}
	});
	CHECK(meshes == chunks);
	CHECK(foundOcean);
	CHECK(foundLand);
}

TEST_CASE("the planet quadtree follows the active camera", "[examples][scene][planet]") {
	const StagedAssets assets;

	Store store("planet.active_camera");
	Scheduler systems;

	std::string error;
	REQUIRE(LoadSceneForViewer(store, systems, ExamplePath("Planet.luau"), error));

	const Entity camera = store.CreateInstance(engine::scene::CameraClass(), "PlanetTestCamera");
	REQUIRE(camera != engine::ecs::NULL_ENTITY);
	store.Set<engine::scene::Transform>(
		camera, engine::scene::Transform{engine::core::CFrame(engine::core::Vector3{0.0f, 20.0f, -150.0f})}
	);
	REQUIRE(store.SetParent(camera, engine::scene::WorkspaceOf(store)));
	store.SetResource(ActiveCamera{camera});
	REQUIRE(store.Resource<ActiveCamera>() != nullptr);
	CHECK(store.Resource<ActiveCamera>()->Entity == camera);

	for (size_t tick = 0; tick < 260; tick++) {
		systems.Tick(store, 1.0f / 60.0f);
	}
	CHECK(store.Resource<ActiveCamera>()->Entity == camera);

	size_t nearNegativeZ = 0;
	size_t farPositiveZ = 0;
	store.Each<const Visual>([&](Entity entity, const Visual &) {
		const std::string_view name = store.InstanceNameOf(entity).Text();
		if (name.starts_with(std::string(PLANET_CHUNK_PREFIX) + "NZ_D3_")) {
			nearNegativeZ++;
		}
		if (name.starts_with(std::string(PLANET_CHUNK_PREFIX) + "PZ_D3_")) {
			farPositiveZ++;
		}
	});

	CHECK(nearNegativeZ > 0);
	CHECK(farPositiveZ == 0);
}

TEST_CASE("the planet is a pure function of its seed and tick", "[examples][scene][planet]") {
	const StagedAssets assets;
	std::vector<std::array<float, 3>> first;
	std::vector<std::array<float, 3>> second;

	for (std::vector<std::array<float, 3>> *vertices : {&first, &second}) {
		Store store("planet.determinism");
		Scheduler systems;
		std::string error;
		REQUIRE(LoadScene(store, systems, ExamplePath("Planet.luau"), error));

		for (size_t tick = 0; tick < 24; tick++) {
			systems.Tick(store, 1.0f / 60.0f);
		}
		*vertices = PlanetVertices(store);
	}

	REQUIRE(!first.empty());
	REQUIRE(first.size() == second.size());
	CHECK(first == second);
}

TEST_CASE(
	"the terrain scene builds a coloured heightfield whose chunks agree along their seams",
	"[examples][scene]"
) {
	const StagedAssets assets;

	Store store("terrain");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadSceneForViewer(store, systems, ExamplePath("Terrain.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	// **The scene is endless, so this is the ring it holds rather than the map
	// it has.** `VIEW` is three chunks each way from whoever is walking, which
	// is a seven-by-seven block; the chunk under the spawn is built first and the
	// rest arrive through the sliced streaming producer.
	constexpr size_t CHUNKS = 49;
	BuildTerrain(store, systems, CHUNKS);
	CHECK(TerrainChunks(store) >= CHUNKS);

	// Two neighbours compute their shared column from the same pure function,
	// so its world height and its texel must match exactly on both sides. A
	// crack or a colour step at a chunk edge fails here. Detail is painted only
	// once the ring is built, so every texture here is still a base texture.
	const TerrainChunk origin = FindTerrainChunk(store, 0, 0);
	const TerrainChunk east = FindTerrainChunk(store, 1, 0);
	const TerrainChunk south = FindTerrainChunk(store, 0, 1);
	for (const TerrainChunk *chunk : {&origin, &east, &south}) {
		REQUIRE(chunk->Mesh != nullptr);
		REQUIRE(chunk->Image != nullptr);
		REQUIRE(chunk->Mesh->Positions.size() == 65 * 65);
		REQUIRE(chunk->Image->Width == 65);
	}

	const auto worldY = [](const TerrainChunk &chunk, size_t vertex) {
		return chunk.Centre.Y + chunk.Mesh->Positions[vertex].Y;
	};
	const auto texel = [](const engine::scene::EditableImage &image, size_t column, size_t row) {
		const size_t at = (row * image.Width + column) * 4;
		return std::array<uint8_t, 4>{
			image.Pixels[at], image.Pixels[at + 1], image.Pixels[at + 2], image.Pixels[at + 3]
		};
	};

	for (size_t along = 0; along <= 64; along++) {
		// The east edge of the origin is the west edge of its neighbour.
		CHECK(worldY(origin, along * 65 + 64) == Approx(worldY(east, along * 65)).margin(1e-3));
		CHECK(texel(*origin.Image, 64, along) == texel(*east.Image, 0, along));

		// The south edge of the origin is the north edge of its neighbour.
		CHECK(worldY(origin, 64 * 65 + along) == Approx(worldY(south, along)).margin(1e-3));
		CHECK(texel(*origin.Image, along, 64) == texel(*south.Image, along, 0));
	}
	const std::vector<uint8_t> originBase = origin.Image->Pixels;

	// **One `EditableMesh` per chunk and not one shared between them**, which is
	// what makes each a `MeshPart` the frustum can reject on its own. A scene
	// that built one enormous mesh would pass a part count and fail here.
	size_t meshes = 0;
	size_t vertices = 0;
	size_t indices = 0;
	store.Each<const engine::scene::EditableMesh>([&](Entity, const engine::scene::EditableMesh &mesh) {
		meshes++;
		vertices += mesh.Positions.size();
		indices += mesh.Indices.size();
	});

	// **One `EditableMesh` per chunk part and not one shared between them**,
	// which is what makes each a `MeshPart` the frustum can reject on its own. A
	// scene that built one enormous mesh would pass a part count and fail here.
	//
	// Equal to the part count rather than to `CHUNKS`, and that equality is the
	// leak check: a chunk that fell out of the keep radius destroys its part,
	// and an `EditableMesh` has no parent to be destroyed with it - so a scene
	// that forgot the mesh would hold one per chunk ever built, and this number
	// would climb away from the parts as the camera flew.
	const size_t parts = TerrainChunks(store);
	CHECK(meshes == parts);

	// A chunk is 65 by 65 samples - the extra column and row are the ones it
	// shares with its neighbours, which is what makes the surface continuous -
	// and 64 by 64 cells of two triangles each.
	CHECK(vertices == parts * 65 * 65);
	CHECK(indices == parts * 64 * 64 * 2 * 3);

	// Every vertex carries a UV into its chunk's texture.
	store.Each<const engine::scene::EditableMesh>([&](Entity, const engine::scene::EditableMesh &mesh) {
		CHECK(mesh.UVs.size() == mesh.Positions.size());
	});

	// Each chunk is painted into its own sRGB texture, named by its
	// Material's `ColorMap`: 65 by 65 (one texel per vertex), or 260 by 260 once the
	// chunk is near enough for detail. The image count equals the part count
	// for the same leak reason as the meshes. The materials are blended from
	// height, slope and moisture, so a ring of chunks holds many colours.
	size_t images = 0;
	std::vector<uint32_t> colours;
	store.Each<const engine::scene::EditableImage>([&](Entity, const engine::scene::EditableImage &image) {
		images++;
		CHECK((image.Width == 65 || image.Width == 260));
		CHECK(image.Height == image.Width);
		CHECK(image.Space == engine::scene::EditableImageSpace::SRGB);
		for (size_t texel = 0; texel + 3 < image.Pixels.size(); texel += 4) {
			colours.push_back(
				(uint32_t(image.Pixels[texel]) << 16) | (uint32_t(image.Pixels[texel + 1]) << 8) |
				image.Pixels[texel + 2]
			);
		}
	});
	CHECK(images == parts);
	std::sort(colours.begin(), colours.end());
	colours.erase(std::unique(colours.begin(), colours.end()), colours.end());
	CHECK(colours.size() > 1000);

	const Entity originPart = InScene(store, "Terrain_0_0");
	REQUIRE(originPart != engine::ecs::NULL_ENTITY);
	engine::scene::ResolveMaterials(store);
	const auto *appearance = store.Get<engine::scene::SurfaceAppearance>(originPart);
	REQUIRE(appearance != nullptr);
	const Entity originImage = InScene(store, "TerrainTexture_0_0");
	REQUIRE(originImage != engine::ecs::NULL_ENTITY);
	CHECK(appearance->ColourMap == engine::scene::EditableImageContentName(store, originImage));

	// The camera the scene placed, flying over the field rather than orbiting
	// an island - there is no island to orbit any more.
	REQUIRE(store.Resource<ActiveCamera>() != nullptr);

	const Entity eye = InScene(store, "Flyer");
	REQUIRE(eye != engine::ecs::NULL_ENTITY);

	// It has travelled, which is the whole of "endless": the flight is driven
	// by a tick counter, so a camera still at the origin is a scene that built
	// its ring and stopped.
	CHECK(store.Get<engine::scene::Transform>(eye)->Frame.Position.X > 1.0f);

	// **And somebody is standing on it.** The character spawns on a pad at the
	// field's own height at the origin, which is what makes this a place rather
	// than a picture.
	CHECK(InScene(store, "SpawnLocation") != engine::ecs::NULL_ENTITY);

	// Measured bounds, not declared: seven chunks of 64 studs each way, plus
	// whatever the relief adds.
	REQUIRE(store.Resource<WorldBounds>() != nullptr);
	CHECK(store.Resource<WorldBounds>()->HalfExtent > 200.0f);

	// The chunks near the subject are repainted at four texels a stud. Their
	// texels sit on one world lattice of quarter studs, so a detailed chunk's
	// last four columns are the same world points as its detailed neighbour's
	// first four, and must hold the same colours.
	bool eastPair = false;
	bool southPair = false;
	for (int tick = 0; tick < 600 && !(eastPair && southPair); tick++) {
		systems.Tick(store, 1.0f / 60.0f);
		const auto detailed = DetailedTerrainImages(store);
		for (const auto &[at, here] : detailed) {
			const auto [cx, cz] = at;
			if (const auto right = detailed.find({cx + 1, cz}); right != detailed.end() && !eastPair) {
				eastPair = true;
				for (size_t row = 0; row < 260; row++)
					for (size_t k = 0; k < 4; k++)
						CHECK(texel(*here, 256 + k, row) == texel(*right->second, k, row));
			}
			if (const auto below = detailed.find({cx, cz + 1}); below != detailed.end() && !southPair) {
				southPair = true;
				for (size_t column = 0; column < 260; column++)
					for (size_t k = 0; k < 4; k++)
						CHECK(texel(*here, column, 256 + k) == texel(*below->second, column, k));
			}
		}
	}
	CHECK(eastPair);
	CHECK(southPair);

	// Once the subject has flown on, a chunk's detail is dropped and it shows
	// its base texture again, unchanged.
	bool restored = false;
	bool wasDetailed = false;
	for (int tick = 0; tick < 1500 && !restored; tick++) {
		systems.Tick(store, 1.0f / 60.0f);
		const TerrainChunk now = FindTerrainChunk(store, 0, 0);
		if (now.Image == nullptr) break;
		wasDetailed = wasDetailed || now.Image->Width == 260;
		restored = wasDetailed && now.Image->Width == 65;
		if (restored) CHECK(now.Image->Pixels == originBase);
	}
	CHECK(restored);
}

TEST_CASE("the terrain stream follows the camera that is actually active", "[examples][scene]") {
	const StagedAssets assets;
	Store store("terrain.active_camera");
	Scheduler systems;

	std::string error;
	REQUIRE(LoadSceneForViewer(store, systems, ExamplePath("Terrain.luau"), error));

	const Entity camera = store.CreateInstance(engine::scene::CameraClass(), "ViewportCamera");
	REQUIRE(camera != engine::ecs::NULL_ENTITY);
	store.Set<engine::scene::Transform>(
		camera, engine::scene::Transform{engine::core::CFrame(engine::core::Vector3{672.0f, 80.0f, -608.0f})}
	);
	store.SetResource(ActiveCamera{camera});

	// Five sliced sampling ticks plus the yielding geometry commit. The old demo
	// kept building around its private Flyer here, which is invisible once Studio
	// replaces CurrentCamera with a viewport camera.
	for (int tick = 0; tick < 20; tick++) {
		systems.Tick(store, 1.0f / 60.0f);
	}

	CHECK(InScene(store, "Terrain_10_-10") != engine::ecs::NULL_ENTITY);
	// The one origin tile supports the spawn before streaming starts. Its old
	// surrounding ring must not continue after Studio replaces CurrentCamera,
	// otherwise the world visibly builds far away and then deletes that work.
	CHECK(InScene(store, "Terrain_1_0") == engine::ecs::NULL_ENTITY);
	CHECK(InScene(store, "Terrain_0_1") == engine::ecs::NULL_ENTITY);
}

TEST_CASE("terrain places existing and arriving characters on its spawn", "[examples][scene]") {
	const StagedAssets assets;
	Store store("terrain.players");
	Scheduler systems;
	engine::scene::RegisterSceneClasses();
	engine::scene::InstallServices(store);

	const Entity existing = engine::scene::AddPlayer(store, "Existing");
	REQUIRE(existing != engine::ecs::NULL_ENTITY);
	const Entity existingCharacter = engine::scene::LoadCharacter(
		store, existing, engine::core::CFrame(engine::core::Vector3{480.0f, 120.0f, -320.0f})
	);
	REQUIRE(existingCharacter != engine::ecs::NULL_ENTITY);

	std::string error;
	REQUIRE(LoadScene(store, systems, ExamplePath("Terrain.luau"), error));
	const Entity pad = InScene(store, "SpawnLocation");
	REQUIRE(pad != engine::ecs::NULL_ENTITY);

	const auto checkPlacement = [&](Entity character) {
		const Entity root = store.FindFirstChild(character, "HumanoidRootPart");
		REQUIRE(root != engine::ecs::NULL_ENTITY);
		const auto *rootFrame = store.Get<engine::scene::Transform>(root);
		const auto *rootBounds = store.Get<engine::scene::Bounds>(root);
		const auto *padFrame = store.Get<engine::scene::Transform>(pad);
		const auto *padBounds = store.Get<engine::scene::Bounds>(pad);
		REQUIRE(rootFrame != nullptr);
		REQUIRE(rootBounds != nullptr);
		REQUIRE(padFrame != nullptr);
		REQUIRE(padBounds != nullptr);
		CHECK(rootFrame->Frame.Position.X == Approx(padFrame->Frame.Position.X));
		CHECK(rootFrame->Frame.Position.Z == Approx(padFrame->Frame.Position.Z));
		CHECK(
			rootFrame->Frame.Position.Y ==
			Approx(padFrame->Frame.Position.Y + padBounds->HalfExtent.Y + rootBounds->HalfExtent.Y)
		);
	};

	// The scene visits the player that existed before its script began.
	checkPlacement(existingCharacter);

	const Entity arriving = engine::scene::AddPlayer(store, "Arriving");
	REQUIRE(arriving != engine::ecs::NULL_ENTITY);
	const Entity arrivingCharacter = engine::scene::LoadCharacter(
		store, arriving, engine::core::CFrame(engine::core::Vector3{-400.0f, 90.0f, 280.0f})
	);
	REQUIRE(arrivingCharacter != engine::ecs::NULL_ENTITY);

	// `PlayerAdded` attaches `CharacterAdded`, then observes the character that
	// admission already created in the same tick.
	systems.Tick(store, 1.0f / 60.0f);
	checkPlacement(arrivingCharacter);

	size_t characters = 0;
	store.Each<const engine::scene::Character>([&](Entity, const engine::scene::Character &) {
		characters++;
	});
	CHECK(characters == 2);
}

TEST_CASE("the terrain generator is a pure function of its seed", "[examples][scene]") {
	const StagedAssets assets;

	// **Rule 5, asserted rather than asserted-in-a-comment.** Every vertex and
	// texel on screen comes out of `Sample`, which means a recording replays if
	// and only if two runs of that function agree. The seeded noise exists for
	// this, and a change that reached for `math.random` or wall time would pass
	// every other check in this file.
	std::vector<std::array<float, 3>> first;
	std::vector<std::array<float, 3>> second;
	std::vector<std::vector<uint8_t>> firstTextures;
	std::vector<std::vector<uint8_t>> secondTextures;

	for (auto [into, textures] : {std::pair{&first, &firstTextures}, std::pair{&second, &secondTextures}}) {
		Store store("terrain.determinism");
		Scheduler systems;

		std::string error;
		const bool loaded = LoadScene(store, systems, ExamplePath("Terrain.luau"), error);
		INFO(error);
		REQUIRE(loaded);

		// Four ticks each rather than the whole ring: the generator is the
		// thing under test and a quarter of a million vertices proves it as
		// well as a million do, at a quarter of the cost.
		//
		// **The flight is counted in ticks and not read off a clock**, which is
		// what lets this compare two runs at all: the camera decides which
		// chunks exist, so a flight driven by wall time would build a different
		// set each run and this would fail for a reason that has nothing to do
		// with the noise.
		for (int tick = 0; tick < 4; tick++) {
			systems.Tick(store, 1.0f / 60.0f);
		}

		*into = TerrainVertices(store);
		store.Each<const engine::scene::EditableImage>(
			[&](Entity, const engine::scene::EditableImage &image) { textures->push_back(image.Pixels); }
		);
		std::sort(textures->begin(), textures->end());
	}

	REQUIRE(!first.empty());
	REQUIRE(first.size() == second.size());
	CHECK(first == second);
	REQUIRE(!firstTextures.empty());
	CHECK(firstTextures == secondTextures);
}

// **A world nobody loaded a scene into, which is the editor's shape.**
// `LoadScene` mounts a scene's modules on the way past, so every test below
// proves the mount only for programs that go through it - and `studio::Editor`
// does not: it installs an example as a `Script` instance in a world it built
// itself. A scene whose first line is `require(script.MagicCore)` therefore
// worked under `client --script` and failed in the one program it is authored
// in. This pins the door the editor calls.
TEST_CASE("a scene's modules mount under a script nothing loaded", "[examples][scene]") {
	const StagedAssets assets;

	Store store("libraries.bare");

	engine::scene::RegisterSceneClasses();
	engine::scene::InstallServices(store);

	const Entity holder = store.CreateInstance(engine::script::ScriptClass(), std::string("MagicTestsScene"));
	REQUIRE(holder != engine::ecs::NULL_ENTITY);
	REQUIRE(store.FindFirstChild(holder, "MagicCore") == engine::ecs::NULL_ENTITY);

	CHECK(engine::examples::MountSceneLibraries(store, holder, "MagicTests.luau") == 4);

	const Entity magic = store.FindFirstChild(holder, "MagicCore");
	REQUIRE(magic != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(magic, "Compiler") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(holder, "TerrainCore") != engine::ecs::NULL_ENTITY);

	// **Nothing in `ReplicatedStorage`, which is the point of the move.** These
	// used to be mirrored there for every world in the program, so a brand-new
	// empty game carried a demo's modules and a scene had no way to say it
	// wanted them.
	const Entity replicated = store.FindFirstRoot("ReplicatedStorage");
	REQUIRE(replicated != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(replicated, "MagicCore") == engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(replicated, "TerrainCore") == engine::ecs::NULL_ENTITY);

	// **Twice is once**, which is what lets a host call it whatever the script's
	// age: a module is cached per instance, so two trees under one script would
	// give `require` two copies that share no state.
	CHECK(engine::examples::MountSceneLibraries(store, holder, "MagicTests.luau") == 0);

	size_t named = 0;
	store.EachChild(holder, [&](Entity child) {
		named += store.InstanceNameOf(child) == Name("MagicCore") ? 1 : 0;
	});
	CHECK(named == 1);
}

// A scene with no modules of its own gets none.
TEST_CASE("a scene with no modules mounts nothing", "[examples][scene]") {
	const StagedAssets assets;

	Store store("libraries.none");
	engine::scene::RegisterSceneClasses();

	const Entity holder = store.CreateInstance(engine::script::ScriptClass(), std::string("CubeScene"));
	REQUIRE(holder != engine::ecs::NULL_ENTITY);

	CHECK(engine::examples::MountSceneLibraries(store, holder, "Cube.luau") == 0);
}

TEST_CASE("a run gives the demo it starts attributes of its own", "[examples][scene]") {
	using engine::core::Flags;
	using engine::ecs::PropertyType;
	const StagedAssets assets;
	struct Clean {
		~Clean() {
			Flags::Reset();
		}
	} clean;
	const auto mount = [](Store &store) {
		std::string error;
		REQUIRE(engine::examples::MountScene(store, ExamplePath("Rings.luau"), error));
		const Entity program = store.FindFirstChild(store.FindFirstRoot("ServerScriptService"), "Rings");
		REQUIRE(program != engine::ecs::NULL_ENTITY);
		return program;
	};
	engine::ecs::AttributeValue held;
	{
		Store plain("attributes.none");
		CHECK_FALSE(engine::ecs::GetAttribute(plain, mount(plain), Name("Scene"), held));
	}

	Flags::Reset();
	REQUIRE(engine::examples::DeclareFlags());
	REQUIRE(
		Flags::Set(
			"demo.attributes",
			"Scene=Courtyard,Panel=false,Lamps=12.5,nonsense,=3,Empty=",
			engine::core::FlagSource::CommandLine
		) == engine::core::FlagStatus::Applied
	);
	Store store("attributes.some");
	const Entity program = mount(store);
	REQUIRE(engine::ecs::GetAttribute(store, program, Name("Scene"), held));
	CHECK(held.Type == PropertyType::String);
	CHECK(held.String == "Courtyard");
	REQUIRE(engine::ecs::GetAttribute(store, program, Name("Panel"), held));
	CHECK(held.Type == PropertyType::Bool);
	CHECK_FALSE(held.Bool);
	REQUIRE(engine::ecs::GetAttribute(store, program, Name("Lamps"), held));
	CHECK(held.Type == PropertyType::Double);
	CHECK(held.Double == 12.5);
	REQUIRE(engine::ecs::GetAttribute(store, program, Name("Empty"), held));
	CHECK(held.String.empty());
	CHECK_FALSE(engine::ecs::GetAttribute(store, program, Name("nonsense"), held));
}

TEST_CASE("the ported libraries pass their own test suite", "[examples][scene]") {
	// The ported libraries run their data tests in this engine's Luau runtime.
	const StagedAssets assets;

	Store store("magic.tests");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadScene(store, systems, ExamplePath("MagicTests.luau"), error);

	// The script reports the first failure in its error message.
	INFO(error);
	REQUIRE(loaded);

	CHECK(CountNamed(store, "MagicTestsPassed") == 1);
	CHECK(CountNamed(store, "MagicTestsFailed") == 0);

	// **Mounted under the script that requires them**, which is Rojo's own
	// arrangement and the contract every `require(script.Parent.X)` inside the
	// ported libraries was written against.
	const Entity holder = InScene(store, "MagicTests");
	REQUIRE(holder != engine::ecs::NULL_ENTITY);

	const Entity magic = store.FindFirstChild(holder, "MagicCore");
	REQUIRE(magic != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(magic, "Compiler") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(magic, "SpellSolver") != engine::ecs::NULL_ENTITY);

	// `Presets/init.luau` collapsed, so the presets are children of the module
	// rather than of a folder beside it. Every preset reaches its library
	// through `script.Parent.Parent`, which only resolves if this is right.
	const Entity presets = store.FindFirstChild(magic, "Presets");
	REQUIRE(presets != engine::ecs::NULL_ENTITY);
	CHECK(store.ClassOf(presets) == engine::script::ModuleScriptClass());
	CHECK(store.FindFirstChild(presets, "ChainLightning") != engine::ecs::NULL_ENTITY);

	const Entity terrain = store.FindFirstChild(holder, "TerrainCore");
	REQUIRE(terrain != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(terrain, "Noise") != engine::ecs::NULL_ENTITY);
}

TEST_CASE("the wild sounds are chosen by the place", "[examples][scene]") {
	const StagedAssets assets;
	Store store("wildsound.tests");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadScene(store, systems, ExamplePath("WildSoundTests.luau"), error);
	INFO(error);
	REQUIRE(loaded);
	CHECK(CountNamed(store, "WildSoundTestsPassed") == 1);
}

TEST_CASE("the isle houses keep to their seed, their lot and their scale", "[examples][scene]") {
	const StagedAssets assets;
	Store store("islekit.tests");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadScene(store, systems, ExamplePath("IsleKitTests.luau"), error);
	INFO(error);
	REQUIRE(loaded);
	CHECK(CountNamed(store, "IsleKitTestsPassed") == 1);
}

TEST_CASE("the magic scene draws its authored effects and craters the terrain", "[examples][scene]") {
	const StagedAssets assets;

	// The bare arena: the stage round it has a sky, stones and emitters of its own.
	using engine::core::Flags;
	struct Clean {
		~Clean() {
			Flags::Reset();
		}
	} clean;
	Flags::Reset();
	REQUIRE(engine::examples::DeclareFlags());
	REQUIRE(
		Flags::Set("demo.attributes", "Stage=false", engine::core::FlagSource::CommandLine) ==
		engine::core::FlagStatus::Applied
	);

	Store store("magic");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadScene(store, systems, ExamplePath("Magic.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	// The highland's sky, air, haze and the bloom the spell glow needs.
	const engine::scene::WorldLighting lighting = engine::scene::LightingOf(store);
	CHECK(lighting.EnvironmentState.Skybox == engine::scene::SkyboxSource::Compute);
	CHECK(lighting.EnvironmentState.SkyCompute.Shader == engine::scene::SkyboxComputeShader::Sunset);
	CHECK(lighting.EnvironmentState.HasAtmosphereCompute);
	CHECK(lighting.EnvironmentState.HasClouds);
	CHECK(lighting.FogStart == Approx(120.0f));
	CHECK(lighting.FogEnd == Approx(400.0f));
	CHECK(lighting.BloomIntensity > 0.0f);

	// The orbit frames the lanes: it circles the arena's centre further out
	// than every casting post, so all five stay in shot as it turns.
	const Entity starter = store.FindFirstChild(store.FindFirstRoot("StarterPlayer"), "StarterPlayerScripts");
	const Entity eye = store.FindFirstChild(starter, "DemoCamera");
	REQUIRE(eye != engine::ecs::NULL_ENTITY);
	engine::ecs::AttributeValue centre;
	engine::ecs::AttributeValue radius;
	REQUIRE(engine::ecs::GetAttribute(store, eye, Name("OrbitCentre"), centre));
	REQUIRE(engine::ecs::GetAttribute(store, eye, Name("OrbitRadius"), radius));
	REQUIRE(radius.Type == engine::ecs::PropertyType::Double);
	size_t posts = 0;
	store.Each<const engine::scene::Transform>([&](Entity entity, const engine::scene::Transform &at) {
		if (store.InstanceNameOf(entity) != Name("Muzzle")) return;
		posts++;
		const engine::core::Vector3 offset = at.Frame.Position - centre.Vector3;
		const float across = std::sqrt(offset.X * offset.X + offset.Z * offset.Z);
		CHECK(across > 20.0f);
		CHECK(across < radius.Double * 0.75);
	});
	CHECK(posts == 5);

	// The arena exists before the first beat.
	const size_t terrainBefore = CountNamed(store, "Voxels");
	CHECK(terrainBefore > 500);

	// **The drawn effects, before the first crater.** A spell can solve correctly
	// and crater the terrain while it draws only a coloured cube, so the effects
	// are asserted on their own. They are counted by class, because whether a
	// particle is painted needs a GPU.
	//
	// Nothing is in the air at load: the first cast is deliberately delayed so
	// the arena is standing before anything crosses it.
	CHECK(CountOfClass(store, "ParticleEmitter") == 0);

	// Long enough for the first lane to fire and its projectile to exist. The
	// loop stops at the first frame that has emitters rather than running on,
	// so a scene that got faster does not start failing.
	size_t emitters = 0;
	int tick = 0;
	for (; tick < 60 * 8 && emitters == 0; tick++) {
		systems.Tick(store, 1.0f / 60.0f);
		emitters = CountOfClass(store, "ParticleEmitter");
	}

	// **Every one of these is a class `MagicRuntime` used to skip.** An authored
	// emitter per `Presentation.Particle`, the muzzle tether, the ribbon behind
	// the body and the blast light.
	CHECK(emitters > 0);
	CHECK(CountOfClass(store, "Beam") > 0);
	CHECK(CountOfClass(store, "Trail") > 0);
	CHECK(CountOfClass(store, "PointLight") > 0);

	// The hang points the three above resolve through - one at the body's
	// centre for the emitters and the beam, two a body apart for the trail,
	// plus one per lane on the muzzle post.
	CHECK(CountOfClass(store, "Attachment") > 5);

	// A changed voxel mesh proves the spell reached the world.
	size_t sampled = terrainBefore;
	bool changed = false;
	for (; tick < 60 * 8 && !changed; tick++) {
		systems.Tick(store, 1.0f / 60.0f);
		const size_t now = CountNamed(store, "Voxels");
		if (now != sampled) {
			changed = true;
		}
		sampled = now;
	}
	CHECK(changed);

	// Every lane compiled; skipped lanes would leave an empty arena.
	CHECK(CountNamed(store, "Muzzle") == 5);

	// --- the terrain cache ---------------------------------------------------
	//
	// **`TerrainRuntime` folds each new crater into its cached column depths
	// rather than recomputing them**, which is what keeps a chunk rebuild cheap
	// however long an arena has been shot at - measured over 1800 ticks, it took
	// the ticks over a 60 Hz budget from 112 to one. It is also the only cache in
	// that file that can go stale: the others wrap pure functions of position and
	// this one is invalidated by hand.
	//
	// The scene audits itself once, after enough craters to have overlapped, and
	// leaves a part named for the outcome. Run on far enough for that to have
	// happened - the loop above stops at the first changed voxel, which is one
	// crater.
	for (int later = 0; later < 60 * 25; later++) {
		systems.Tick(store, 1.0f / 60.0f);
	}

	CHECK(CountNamed(store, "TerrainCacheFresh") == 1);
	CHECK(CountNamed(store, "TerrainCacheStale") == 0);
}

// What the studio's `World -> New Scene from Example` menu is built from.
//
// **The menu walks the staged directory rather than naming scenes**, so the
// thing that can break is the walk: a listing that comes back empty is a menu
// that says "no staged examples" in a build that staged forty of them, and
// nothing else in the editor would notice. Checked against scenes this suite
// already loads by name, so the two cannot disagree about what is shipped.
TEST_CASE("every staged scene is offered by name, sorted", "[examples][scene]") {
	const StagedAssets assets;

	std::vector<std::string> scenes;
	for (const engine::examples::DemoEntry &entry :
		 engine::examples::DemosLoader().List(engine::examples::DemoKind::Script))
		scenes.push_back(entry.Name);
	REQUIRE(!scenes.empty());

	CHECK(std::is_sorted(scenes.begin(), scenes.end()));

	for (const char *shipped :
		 {"Rings.luau", "StressMirrors.luau", "StressParticles.luau", "StressPhysics.luau"}) {
		INFO(shipped);
		CHECK(std::find(scenes.begin(), scenes.end(), shipped) != scenes.end());
	}

	// Only the three explicitly paired JavaScript builders are supported.
	for (const std::string &scene : scenes) {
		INFO(scene);
		if (scene == "BufferCompute.js" || scene == "TownCadence.js" || scene == "ForestVillage.js") {
			continue;
		}
		CHECK(scene.size() > 5);
		CHECK(scene.compare(scene.size() - 5, 5, ".luau") == 0);
	}
}

TEST_CASE(
	"demo camera templates configure one private client camera after the builder", "[examples][scene][camera]"
) {
	const StagedAssets assets;
	struct Files {
		std::filesystem::path Root = engine::core::Paths::Base() / "demo-camera-fixture";
		Files() {
			std::filesystem::create_directories(Root);
		}
		~Files() {
			std::filesystem::remove_all(Root);
		}
	} files;
	for (const bool javascript : {false, true}) {
		const auto builder = files.Root / (javascript ? "Fixture.js" : "Fixture.luau");
		const auto companion = files.Root / (javascript ? "Fixture.client.js" : "Fixture.client.luau");
		const auto stagedBuilder =
			std::filesystem::path(ExamplePath(javascript ? "ForestVillage.js" : "ForestVillage.luau"));
		const auto stagedCompanion = stagedBuilder.parent_path() /
									 (javascript ? "ForestVillage.client.js" : "ForestVillage.client.luau");
		{
			std::ofstream source(builder);
			REQUIRE(source);
			source
				<< (javascript ? R"(
const config = game.GetService('StarterPlayer').FindFirstChild('StarterPlayerScripts').FindFirstChild('DemoCamera');
config.SetAttribute('Name', 'FixtureCamera');
config.SetAttribute('CFrame', CFrame.lookAt(Vector3.new(10, 14, 22), Vector3.new(10, 0, 8)));
config.SetAttribute('FieldOfView', 58);
if (!workspace.FindFirstChild('Authored')) {
 const part = Instance.new('Part', workspace);
 part.Name = 'Authored';
}
)"
							   : R"(
local config = game:GetService('StarterPlayer'):FindFirstChild('StarterPlayerScripts'):FindFirstChild('DemoCamera')
config:SetAttribute('Name', 'FixtureCamera')
config:SetAttribute('CFrame', CFrame.lookAt(Vector3.new(10, 14, 22), Vector3.new(10, 0, 8)))
config:SetAttribute('FieldOfView', 58)
if workspace:FindFirstChild('Authored') == nil then
 local part = Instance.new('Part', workspace)
 part.Name = 'Authored'
end
)");
		}
		std::error_code copyError;
		REQUIRE(
			std::filesystem::copy_file(
				stagedCompanion, companion, std::filesystem::copy_options::overwrite_existing, copyError
			)
		);
		REQUIRE_FALSE(copyError);
		for (const bool client : {false, true}) {
			Store store("demo-camera-fixture");
			Scheduler systems;
			engine::script::RuntimeLimits limits;
			limits.Role = client ? engine::script::HostRole::OfBoth() : engine::script::HostRole::OfServer();
			std::shared_ptr<engine::script::Runtime> runtime;
			std::string error;
			INFO("language=" << (javascript ? "JavaScript" : "Luau") << " client=" << client);
			const bool loaded = LoadScene(store, systems, builder.string(), error, &runtime, &limits);
			INFO(error);
			REQUIRE(loaded);
			const auto authored = InScene(store, "Authored");
			REQUIRE(authored != engine::ecs::NULL_ENTITY);
			CHECK_FALSE(Store::IsPredicted(authored));
			const auto starter = store.FindFirstRoot("StarterPlayer");
			const auto templates = store.FindFirstChild(starter, "StarterPlayerScripts");
			const auto source = store.FindFirstChild(templates, "DemoCamera");
			REQUIRE(source != engine::ecs::NULL_ENTITY);
			CHECK_FALSE(Store::IsPredicted(source));
			CHECK(
				engine::script::ActiveSourceOf(store, source) ==
				Name(std::filesystem::absolute(companion).string())
			);
			const auto expected = engine::core::CFrame::LookAt(
				engine::core::Vector3{10, 14, 22}, engine::core::Vector3{10, 0, 8}
			);
			const auto checkFrame = [&](std::string_view stage, const engine::core::CFrame &frame) {
				const auto &position = frame.Position;
				const auto right = frame.RightVector();
				const auto up = frame.UpVector();
				const auto look = frame.LookVector();
				INFO(
					stage << " position=(" << position.X << ',' << position.Y << ',' << position.Z
						  << ") quaternion=(" << frame.QuaternionX << ',' << frame.QuaternionY << ','
						  << frame.QuaternionZ << ',' << frame.QuaternionW << ") right=(" << right.X << ','
						  << right.Y << ',' << right.Z << ") up=(" << up.X << ',' << up.Y << ',' << up.Z
						  << ") look=(" << look.X << ',' << look.Y << ',' << look.Z << ')'
				);
				for (float value :
					 {position.X,
					  position.Y,
					  position.Z,
					  frame.QuaternionX,
					  frame.QuaternionY,
					  frame.QuaternionZ,
					  frame.QuaternionW})
					CHECK(std::isfinite(value));
				const auto checkVector = [](const engine::core::Vector3 &actual,
											const engine::core::Vector3 &wanted) {
					CHECK(actual.X == Approx(wanted.X).margin(1e-5));
					CHECK(actual.Y == Approx(wanted.Y).margin(1e-5));
					CHECK(actual.Z == Approx(wanted.Z).margin(1e-5));
				};
				checkVector(position, expected.Position);
				checkVector(right, expected.RightVector());
				checkVector(up, expected.UpVector());
				checkVector(look, expected.LookVector());
			};
			engine::ecs::AttributeValue sourceFrame;
			REQUIRE(engine::ecs::GetAttribute(store, source, Name("CFrame"), sourceFrame));
			CHECK(sourceFrame.Type == engine::ecs::PropertyType::CFrame);
			checkFrame("template CFrame", sourceFrame.CFrame);
			engine::ecs::AttributeValue sourceName;
			REQUIRE(engine::ecs::GetAttribute(store, source, Name("Name"), sourceName));
			CHECK(sourceName.Type == engine::ecs::PropertyType::String);
			CHECK(sourceName.String == "FixtureCamera");
			engine::ecs::AttributeValue sourceFieldOfView;
			REQUIRE(engine::ecs::GetAttribute(store, source, Name("FieldOfView"), sourceFieldOfView));
			CHECK(sourceFieldOfView.Type == engine::ecs::PropertyType::Double);
			CHECK(sourceFieldOfView.Double == Approx(58.0));
			const auto *active = store.Resource<ActiveCamera>();
			if (!client) {
				REQUIRE(active != nullptr);
				CHECK(active->Entity == engine::scene::WorldCameraOf(store));
				CHECK(InScene(store, "FixtureCamera") == engine::ecs::NULL_ENTITY);
				continue;
			}
			REQUIRE(active != nullptr);
			const auto camera = active->Entity;
			CHECK(Store::IsPredicted(camera));
			CHECK(engine::ecs::IsClientLocalInstance(store, camera));
			CHECK(engine::scene::CameraSubjectRoot(store, camera) == engine::ecs::NULL_ENTITY);
			const auto player = store.Resource<engine::scene::LocalPlayer>()->Instance;
			const auto copy =
				store.FindFirstChild(store.FindFirstChild(player, "PlayerScripts"), "DemoCamera");
			CHECK(copy != source);
			CHECK(Store::IsPredicted(copy));
			engine::ecs::AttributeValue copiedFrame;
			REQUIRE(engine::ecs::GetAttribute(store, copy, Name("CFrame"), copiedFrame));
			CHECK(copiedFrame.Type == engine::ecs::PropertyType::CFrame);
			checkFrame("PlayerScripts CFrame", copiedFrame.CFrame);
			const auto marker = store.FindFirstChild(copy, "PublishedCamera");
			REQUIRE(store.Get<engine::scene::ObjectValue>(marker) != nullptr);
			CHECK(store.Get<engine::scene::ObjectValue>(marker)->Value == camera);
			const auto checkActiveCamera = [&](std::string_view stage) {
				const auto *current = store.Resource<ActiveCamera>();
				REQUIRE(current != nullptr);
				CHECK(current->Entity == camera);
				const auto *transform = store.Get<engine::scene::Transform>(camera);
				REQUIRE(transform != nullptr);
				checkFrame(stage, transform->Frame);
				const auto *lens = store.Get<engine::scene::Camera>(camera);
				REQUIRE(lens != nullptr);
				CHECK(
					lens->FieldOfViewRadians ==
					Approx(58.0f * std::numbers::pi_v<float> / 180.0f).margin(1e-5)
				);
			};
			checkActiveCamera("active camera after companion");
			const auto cameraCount = [&] {
				size_t count = 0;
				store.Each<const engine::scene::Camera>([&](Entity entity, const engine::scene::Camera &) {
					if (store.InstanceNameOf(entity) == Name("FixtureCamera")) ++count;
				});
				return count;
			};
			for (int tick = 0; tick < 3; ++tick)
				systems.Tick(store, 1.0f / 60);
			CHECK(cameraCount() == 1);
			checkActiveCamera("active camera after scheduler ticks");
			REQUIRE(LoadScene(store, systems, builder.string(), error, &runtime, &limits));
			CHECK_FALSE(store.Alive(camera));
			CHECK_FALSE(store.Alive(copy));
			CHECK(store.Resource<ActiveCamera>()->Entity != camera);
			CHECK(cameraCount() == 1);
			CHECK(store.Alive(authored));
		}
	}
}
