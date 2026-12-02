// The example scenes, loaded.
//
// **A scene that fails to load is one nobody notices is broken** until they run
// the client and see a black screen. Neither the shadow pass nor the surface
// pass can be asserted against without a GPU - `AGENTS.md` names that exception
// and refuses a mock renderer to close it on paper - so what this suite asserts
// is what can be: that each scene builds the *inputs* those passes need, in the
// world, through the same bindings a game would use.

#include <engine/assets/Texture.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/NodeCanvas.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/SurfaceAppearance.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Skinning.hpp>
#include <engine/scene/content/Materials.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/content/TextureCatalogue.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/script/DataCaptureBridge.hpp>
#include <engine/script/DataCaptureDriver.hpp>
#include <engine/script/EventNarratives.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <numbers>
#include <string>
#include <string_view>
#include <thread>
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

	// Loads `scene` as a host that also draws the screen, so the demo's client
	// script runs and owns the handlers on the player's copy of the interface.
	std::shared_ptr<engine::script::Runtime>
	LoadWithClient(Store &store, Scheduler &systems, const char *scene, std::string &error) {
		std::shared_ptr<engine::script::Runtime> runtime;
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfBoth();
		if (!LoadScene(store, systems, ExamplePath(scene), error, &runtime, &limits)) return nullptr;
		return runtime;
	}

	// How many of the local player's viewer-local GUI copies are named `name`.
	size_t CountPlayerGuiElements(Store &store, const std::string &name) {
		size_t found = 0;
		store.Each<const engine::gui::Element>([&](Entity entity, const engine::gui::Element &) {
			if (store.InstanceNameOf(entity) == Name(name) && engine::gui::IsPlayerGuiCopy(store, entity))
				found++;
		});
		return found;
	}

	// The local player's viewer-local copy of the GUI element named `name`,
	// which is what a client script writes and the player's screen draws.
	Entity PlayerGuiElement(Store &store, const char *name) {
		const auto *local = store.Resource<engine::scene::LocalPlayer>();
		if (local == nullptr) return engine::ecs::NULL_ENTITY;
		const Entity playerGui = store.FindFirstChild(local->Instance, "PlayerGui");
		Entity found = engine::ecs::NULL_ENTITY;
		store.EachDescendant(playerGui, [&](Entity entity) {
			if (found == engine::ecs::NULL_ENTITY && store.InstanceNameOf(entity) == Name(name) &&
				engine::gui::IsPlayerGuiCopy(store, entity))
				found = entity;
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

TEST_CASE("the animation scene builds rigs around one procedural buffer", "[examples][scene][animation]") {
	const StagedAssets assets;

	Store store("animation");
	Scheduler systems;
	std::string error;
	REQUIRE(LoadScene(store, systems, ExamplePath("Animation.luau"), error));

	const Entity rig = InScene(store, "AnimatedRig");
	REQUIRE(rig != engine::ecs::NULL_ENTITY);
	const auto *skeleton = store.Get<engine::scene::Skeleton>(rig);
	REQUIRE(skeleton != nullptr);
	CHECK(skeleton->Rig == Name("examples.SwingRig"));
	CHECK(skeleton->JointCount == 1);

	const Entity root = store.FindFirstChild(rig, "Root");
	REQUIRE(root != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<engine::scene::Bone>(root) != nullptr);
	CHECK(store.CountMatching<engine::scene::Animator>() == 3);
	CHECK(store.CountMatching<engine::scene::AnimationTrack>() == 3);
	CHECK(store.CountMatching<engine::scene::AnimationBuffer>() == 1);
	const Entity clipBuffer = InScene(store, "ProceduralSwing");
	const auto *baked = store.Get<engine::scene::AnimationBuffer>(clipBuffer);
	REQUIRE(baked != nullptr);
	CHECK_FALSE(baked->Data.empty());
	store.Each<const engine::scene::AnimationClip>([&](Entity, const engine::scene::AnimationClip &clip) {
		CHECK(clip.Buffer == clipBuffer);
		CHECK_FALSE(clip.Asset.IsValid());
	});
}

TEST_CASE("the shaders scene authors and selects runtime shaders from Luau", "[examples][scene][shaders]") {
	const StagedAssets assets;

	Store store("shaders");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadSceneForViewer(store, systems, ExamplePath("Shaders.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	const engine::scene::ShaderText surface = engine::scene::ShaderTextOf(store, Name("ExampleSurface"));
	const engine::scene::ShaderText post = engine::scene::ShaderTextOf(store, Name("ExamplePost"));
	REQUIRE(surface.Found);
	REQUIRE(post.Found);
	CHECK(surface.Code.find("surfaceMap") != std::string::npos);
	CHECK(post.Code.find("colourImage") != std::string::npos);
	CHECK(surface.Revision > 0);
	CHECK(post.Revision > 0);

	const Entity mesh = InScene(store, "ShaderMesh");
	const Entity meshMaterial = store.FindFirstChild(mesh, "ShaderMaterial");
	REQUIRE(meshMaterial != engine::ecs::NULL_ENTITY);
	const auto *meshSelection = store.Get<engine::scene::MaterialRef>(meshMaterial);
	REQUIRE(meshSelection != nullptr);
	CHECK(meshSelection->Shader == Name("ExampleSurface"));

	const Entity pane = InScene(store, "ShaderSurface");
	const Entity paneMaterial = store.FindFirstChild(pane, "SurfaceMaterial");
	const Entity surfaceCamera = store.FindFirstChild(pane, "ShaderSurfaceCamera");
	REQUIRE(paneMaterial != engine::ecs::NULL_ENTITY);
	REQUIRE(surfaceCamera != engine::ecs::NULL_ENTITY);
	const auto *surfaceSelection = store.Get<engine::scene::MaterialRef>(paneMaterial);
	REQUIRE(surfaceSelection != nullptr);
	CHECK(surfaceSelection->Shader == Name("ExampleSurface"));
	CHECK(store.Get<SurfaceCamera>(surfaceCamera) != nullptr);

	CHECK(engine::scene::PostProcessShaderOf(store) == Name("ExamplePost"));
	const ActiveCamera *active = store.Resource<ActiveCamera>();
	REQUIRE(active != nullptr);
	CHECK(active->Entity == InScene(store, "ShaderCamera"));
	const auto starter = store.FindFirstRoot("StarterPlayer");
	const auto scripts = store.FindFirstChild(starter, "StarterPlayerScripts");
	const auto templateCamera = store.FindFirstChild(scripts, "DemoCamera");
	REQUIRE(templateCamera != engine::ecs::NULL_ENTITY);
	const auto source = engine::script::ActiveSourceOf(store, templateCamera);
	CHECK(source == Name("examples/scripts/client/DemoCameras/Shaders.client.luau"));

	const Entity oldCamera = active->Entity;
	REQUIRE(LoadSceneForViewer(store, systems, ExamplePath("Shaders.luau"), error));
	CHECK_FALSE(store.Alive(oldCamera));
	active = store.Resource<ActiveCamera>();
	REQUIRE(active != nullptr);
	CHECK(store.Alive(active->Entity));
	CHECK(active->Entity != oldCamera);
	size_t viewerCount = 0;
	store.Each<const engine::scene::Camera>([&](Entity entity, const engine::scene::Camera &) {
		if (store.ClassOf(entity) == engine::scene::CameraClass()) ++viewerCount;
	});
	CHECK(viewerCount == 1);
}

TEST_CASE("the mirrors scene builds what the render passes need", "[examples][scene]") {
	const StagedAssets assets;

	Store store("mirrors");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadSceneForViewer(store, systems, ExamplePath("Mirrors-1-world.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	// The four walls, and the face each one points at the origin. **Stated here
	// as a table rather than checked one wall at a time**, because the thing
	// worth pinning is that all six `NormalId` axes resolve the same way: the
	// walls are unrotated, so a face is the inward normal directly, and a
	// regression that swapped `Left` and `Right` would leave a scene that still
	// loads and reflects the outside of the room.
	struct Wall {
		const char *Name;
		engine::scene::NormalId Face;
	};
	const Wall walls[] = {
		{"MirrorNorth", engine::scene::NormalId::Back},
		{"MirrorEast", engine::scene::NormalId::Left},
		{"MirrorWest", engine::scene::NormalId::Right},
		{"MirrorSouth", engine::scene::NormalId::Front},
	};

	Entity north = engine::ecs::NULL_ENTITY;
	Entity lowest = engine::ecs::NULL_ENTITY;

	for (const Wall &wall : walls) {
		INFO(wall.Name);

		const Entity pane = InScene(store, wall.Name);
		REQUIRE(pane != engine::ecs::NULL_ENTITY);

		// The surface camera **parented to the pane** rather than standing
		// beside it in the workspace. That is the arrangement `SurfaceCamera` is
		// for: the camera is placed off a face of its parent, so it is a child
		// of the thing it reflects.
		const Entity reflection = store.FindFirstChild(pane, "Reflection");
		REQUIRE(reflection != engine::ecs::NULL_ENTITY);

		const auto *surface = store.Get<SurfaceCamera>(reflection);
		REQUIRE(surface != nullptr);
		CHECK(surface->Face == wall.Face);

		// **Wide rather than square, and all four the same** - because all four
		// walls are the same shape, not because they share a target. Each index
		// owns its own pair since v0.8.
		CHECK(surface->Width == 2048);
		CHECK(surface->Height == 512);

		// **The pane is told what it shows by the aiming pass, not by the
		// script.** Before it runs there is nothing to sample, which is why this
		// asserts either side of the call rather than only after: a scene that
		// arrived with `Surface` already set would pass the later check while
		// proving nothing about the mechanism.
		CHECK(store.Get<Visual>(pane)->Surface == -1);

		if (lowest == engine::ecs::NULL_ENTITY || reflection.Id < lowest.Id) {
			lowest = reflection;
		}
		if (std::string_view(wall.Name) == "MirrorNorth") {
			north = reflection;
		}
	}

	CHECK(lowest == north);

	REQUIRE(engine::scene::AimSurfaceCameras(store) == 4);

	bool seen[engine::scene::MAX_SURFACES] = {};
	for (const Wall &wall : walls) {
		INFO(wall.Name);

		const Entity pane = InScene(store, wall.Name);
		const Entity reflection = store.FindFirstChild(pane, "Reflection");
		REQUIRE(reflection != engine::ecs::NULL_ENTITY);

		const int16_t index = store.Get<SurfaceCamera>(reflection)->Surface;
		REQUIRE(index >= 0);
		REQUIRE(static_cast<size_t>(index) < engine::scene::MAX_SURFACES);

		CHECK(store.Get<Visual>(pane)->Surface == index);

		CHECK_FALSE(seen[index]);
		seen[index] = true;
	}

	const auto *active = store.Resource<ActiveCamera>();
	REQUIRE(active != nullptr);
	CHECK(active->Entity == InScene(store, "Viewer"));
	CHECK(active->Entity != north);

	CHECK(InScene(store, "Baseplate") != engine::ecs::NULL_ENTITY);
	CHECK(CountNamed(store, "Caster") == 24);

	constexpr float FURTHEST = 13.0f;
	size_t counted = 0;
	store.Each<const engine::scene::Transform, const Visual>(
		[&](Entity entity, const engine::scene::Transform &placement, const Visual &) {
			if (store.InstanceNameOf(entity) != Name("Caster")) {
				return;
			}
			counted++;
			CHECK(std::abs(placement.Frame.Position.X) <= FURTHEST);
			CHECK(std::abs(placement.Frame.Position.Z) <= FURTHEST);
		}
	);
	CHECK(counted == 24);
}

TEST_CASE("the reflected camera is the eye mirrored through the plane", "[examples][scene]") {
	const StagedAssets assets;

	Store store("mirrors");
	Scheduler systems;

	std::string error;
	REQUIRE(LoadSceneForViewer(store, systems, ExamplePath("Mirrors-1-world.luau"), error));

	REQUIRE(engine::scene::AimSurfaceCameras(store) == 4);

	const auto *viewer = store.Get<engine::scene::Transform>(InScene(store, "Viewer"));
	REQUIRE(viewer != nullptr);

	SECTION("the north wall, mirroring Z") {
		const Entity pane_ = InScene(store, "MirrorNorth");
		const auto *pane = store.Get<engine::scene::Transform>(pane_);
		const auto *bounds = store.Get<engine::scene::Bounds>(pane_);
		const auto *reflected =
			store.Get<engine::scene::Transform>(store.FindFirstChild(pane_, "Reflection"));
		REQUIRE(pane != nullptr);
		REQUIRE(bounds != nullptr);
		REQUIRE(reflected != nullptr);

		const float plane = pane->Frame.Position.Z + bounds->HalfExtent.Z;

		CHECK(reflected->Frame.Position.Z == Approx(2.0f * plane - viewer->Frame.Position.Z));

		// And the two axes the plane does not mirror are unchanged.
		CHECK(reflected->Frame.Position.X == Approx(viewer->Frame.Position.X));
		CHECK(reflected->Frame.Position.Y == Approx(viewer->Frame.Position.Y));
	}

	SECTION("the east wall, mirroring X") {
		const Entity pane_ = InScene(store, "MirrorEast");
		const auto *pane = store.Get<engine::scene::Transform>(pane_);
		const auto *bounds = store.Get<engine::scene::Bounds>(pane_);
		const auto *reflected =
			store.Get<engine::scene::Transform>(store.FindFirstChild(pane_, "Reflection"));
		REQUIRE(pane != nullptr);
		REQUIRE(bounds != nullptr);
		REQUIRE(reflected != nullptr);

		const float plane = pane->Frame.Position.X - bounds->HalfExtent.X;

		CHECK(reflected->Frame.Position.X == Approx(2.0f * plane - viewer->Frame.Position.X));
		CHECK(reflected->Frame.Position.Y == Approx(viewer->Frame.Position.Y));
		CHECK(reflected->Frame.Position.Z == Approx(viewer->Frame.Position.Z));
	}
}

TEST_CASE("every portal shows the room it names", "[examples][scene]") {
	// **The one thing about a portal a headless test can decide, and it is the
	// thing that was wrong.** Where the camera stands is `scene`'s to assert and
	// `scene/tests/cameras/SurfaceCameras.cpp` does; what a *scene* gets wrong is which
	// part it points a hole at, and the failure is silent: `Face` is resolved on
	// the destination as well, so naming a wall whose matching face points out of
	// its room places a camera, fits a frustum, renders - and shows the empty
	// space behind that wall. Every assertion this suite had before would have
	// passed on it, and it did.
	//
	// The invariant that catches it needs no arithmetic from the scene: **the
	// half-space the oblique clip keeps has to contain the middle of the room the
	// hole leads to.** A hole aimed outward keeps the half-space on the other
	// side, so the room it names is behind the camera's clip plane and the sign
	// flips.
	//
	// This scene makes that easy to get wrong in a second way, which is why the
	// case ends with a body rather than a camera: its two panes are
	// perpendicular, so the destination carries a quarter turn, and a turn is
	// the one part of a pairing that can be right for the picture and backwards
	// for the walk.
	const StagedAssets assets;

	Store store("portals");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadSceneForViewer(store, systems, ExamplePath("Portals-1-world.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	// The middles of the two rooms the pair joins. The third - the library -
	// has no hole in it, because an ordinary doorway is what the walk uses to
	// get there and that is the contrast the scene is built on.
	const engine::core::Vector3 HALL{-20.0f, 7.5f, -20.0f};
	const engine::core::Vector3 GARDEN{20.0f, 7.5f, 20.0f};

	struct Hole {
		const char *Pane;
		const char *Destination;

		// The middle of the room this hole leads to, and whether the scene's own
		// viewer stands on the side of the pane that shows it.
		//
		// **Only one of a pair can be checked from one eye**, and that is a fact
		// about holes rather than a gap in the test: the two panes are in two
		// rooms, the surface pass places each from whichever side the viewer is
		// on, and a pane seen from behind keeps the other half-space. The scene
		// opens outside the west wall, which is in front of the hall's pane and
		// behind the garden's.
		engine::core::Vector3 Room;
		bool Facing;
	};
	const Hole holes[] = {
		{"HallSouth", "GardenWest", GARDEN, true},
		{"GardenWest", "HallSouth", HALL, false},
	};

	// Found by component rather than by name, so renaming a portal in the scene
	// is not a test failure - what it leads to is.
	const auto portalOn = [&store](Entity pane) {
		Entity found = engine::ecs::NULL_ENTITY;
		store.EachChild(pane, [&](Entity child) {
			if (found == engine::ecs::NULL_ENTITY && store.Get<engine::scene::Portal>(child) != nullptr) {
				found = child;
			}
		});
		return found;
	};

	for (const Hole &hole : holes) {
		INFO(hole.Pane);

		const Entity pane = InScene(store, hole.Pane);
		REQUIRE(pane != engine::ecs::NULL_ENTITY);

		const Entity portal = portalOn(pane);
		REQUIRE(portal != engine::ecs::NULL_ENTITY);

		// **A `Portal` is a `SurfaceCamera`**, which is what makes it cost the
		// mirror's path and nothing more.
		CHECK(store.Get<SurfaceCamera>(portal) != nullptr);
		CHECK(store.Get<engine::scene::Portal>(portal)->Destination == InScene(store, hole.Destination));
	}

	REQUIRE(engine::scene::AimSurfaceCameras(store) == 2);

	const auto *viewer = store.Get<engine::scene::Transform>(InScene(store, "Viewer"));
	REQUIRE(viewer != nullptr);

	bool seen[engine::scene::MAX_SURFACES] = {};

	for (const Hole &hole : holes) {
		INFO(hole.Pane);

		const Entity pane = InScene(store, hole.Pane);
		const Entity portal = portalOn(pane);

		// A target each, as `MAX_SURFACES` allows sixteen of.
		const int16_t index = store.Get<SurfaceCamera>(portal)->Surface;
		REQUIRE(index >= 0);
		REQUIRE(static_cast<size_t>(index) < engine::scene::MAX_SURFACES);
		CHECK(store.Get<Visual>(pane)->Surface == index);
		CHECK_FALSE(seen[index]);
		seen[index] = true;

		const auto *lens = store.Get<engine::scene::SurfaceLens>(portal);
		REQUIRE(lens != nullptr);

		// **The oblique clip is doing work, which a mirror's cannot show.** A
		// portal's destination sits in a wall, so the plane is what stops the far
		// side of that wall drawing over the whole hole.
		REQUIRE(lens->ClipNormal.Magnitude() > 0.5f);

		if (!hole.Facing) {
			// Aimed from an eye behind this pane. Nothing about the half-space it
			// keeps is meaningful, so it is only here to be counted.
			continue;
		}

		// The room the hole leads to is in front of the clip plane.
		const float room = lens->ClipNormal.Dot(hole.Room) - lens->ClipDistance;
		INFO("clip half-space at the far room's middle: " << room);
		CHECK(room > 0.0f);

		const auto &placed = store.Get<engine::scene::Transform>(portal)->Frame;

		// And the camera is outside that room looking into it, rather than
		// standing in it looking out - the other half of the same mistake.
		CHECK(lens->ClipNormal.Dot(placed.Position) - lens->ClipDistance < 0.0f);
		CHECK(placed.LookVector().Dot(lens->ClipNormal) > 0.9f);

		// **Rigid, which is what separates a portal from a badly scaled one.**
		// The map is a rotation and a translation, so the camera stands as far
		// from the destination's face as the eye does from the source's - and
		// that is measured here rather than assumed, because a scale slipped into
		// the matrix would leave every other check in this case passing.
		const auto *source = store.Get<engine::scene::Transform>(pane);
		const auto *bounds = store.Get<engine::scene::Bounds>(pane);
		REQUIRE(source != nullptr);
		REQUIRE(bounds != nullptr);

		// **Rotated into the world, because one pane in this scene is turned.**
		// The hall's south wall carries the quarter turn that makes the corner,
		// so `NormalOf(Face)` is the axis in the *part's* frame and only the
		// reach is measurable there - a test that treated the local normal as the
		// world one would measure the wrong gap on exactly the pane the scene
		// exists to demonstrate.
		const engine::core::Vector3 local = engine::scene::NormalOf(store.Get<SurfaceCamera>(portal)->Face);
		const engine::core::Vector3 normal = source->Frame.VectorToWorldSpace(local).Unit();
		const engine::core::Vector3 reach{
			std::abs(local.X) * bounds->HalfExtent.X,
			std::abs(local.Y) * bounds->HalfExtent.Y,
			std::abs(local.Z) * bounds->HalfExtent.Z,
		};

		const float eyeToFace =
			std::abs((viewer->Frame.Position - source->Frame.Position).Dot(normal)) - reach.Magnitude();
		const float cameraToFarFace = std::abs(lens->ClipNormal.Dot(placed.Position) - lens->ClipDistance);
		CHECK(cameraToFarFace == Approx(eyeToFace).margin(1e-2f));
	}

	// Motion on the far side of every hole, six per room. A still portal is
	// indistinguishable from a painted mural.
	CHECK(CountNamed(store, "Drifter") == 18);

	// The authored camera crosses through the engine too. This used to be a
	// hand-written jump in the scene, which left a broken camera traversal path
	// looking correct. A Camera prototype carries the tick-start frame and a
	// free controller marks it as an independently moving eye.
	const Entity sceneCamera = InScene(store, "Viewer");
	REQUIRE(sceneCamera != engine::ecs::NULL_ENTITY);
	REQUIRE(store.Get<engine::scene::PreviousTransform>(sceneCamera) != nullptr);
	store.SetResource(engine::scene::CameraController{});
	store.Set<engine::scene::PreviousTransform>(
		sceneCamera,
		engine::scene::PreviousTransform{engine::core::CFrame(engine::core::Vector3{3.0f, 6.0f, 20.0f})}
	);
	store.Set<engine::scene::Transform>(
		sceneCamera, engine::scene::Transform{engine::core::CFrame(engine::core::Vector3{0.0f, 6.0f, 20.0f})}
	);
	REQUIRE(engine::scene::CrossPortals(store) >= 1);
	const engine::core::Vector3 cameraLanded =
		store.Get<engine::scene::Transform>(sceneCamera)->Frame.Position;
	CHECK(cameraLanded.X == Approx(-20.0f).margin(1e-3f));
	CHECK(cameraLanded.Y == Approx(6.0f).margin(1e-3f));
	CHECK(cameraLanded.Z == Approx(-0.25f).margin(1e-3f));

	const Entity demoCharacter = InScene(store, "PortalWalker");
	REQUIRE(demoCharacter != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(demoCharacter, "HumanoidRootPart") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(demoCharacter, "Humanoid") != engine::ecs::NULL_ENTITY);

	// **And the walk closes, which is the claim the pictures cannot make.**
	// `scene/tests/cameras/SurfaceCameras.cpp` proves `CrossPortals` maps a body through
	// the same matrix as the camera; what is scene-specific - and what a pair of
	// perpendicular panes can get backwards while every image still looks right
	// - is *which way round* the two ends are glued. Walk west out of the garden
	// and the hall has to arrive ahead of you, not behind or beside you.
	//
	// It also pins the route the camera and demo character now cross through:
	// neither has a hand-written jump that can conceal this arithmetic.
	const Entity walker = store.CreateInstance(engine::ecs::Classes::Find(Name("Part")), "Walker");

	// A camera follows the same body. West starts at a local yaw of a quarter
	// turn; crossing the corner must carry its reference axes north so the next
	// forward input still follows the route.
	engine::scene::CameraController watching;
	store.Set(sceneCamera, engine::scene::CameraSubject{.Target = walker, .Automatic = false});
	watching.Angles = engine::core::Vector2{0.0f, std::numbers::pi_v<float> / 2.0f};
	store.SetResource(watching);
	CHECK_FALSE(engine::scene::FollowPortalTransit(store));

	store.Set<engine::scene::Transform>(
		walker, engine::scene::Transform{engine::core::CFrame(engine::core::Vector3{0.0f, 6.0f, 20.0f})}
	);
	store.Set<engine::scene::PreviousTransform>(
		walker,
		engine::scene::PreviousTransform{engine::core::CFrame(engine::core::Vector3{3.0f, 6.0f, 20.0f})}
	);
	// **Tumbling as well as walking, and about `X` rather than `Y`.** The pair in
	// this building turns a corner, which is a yaw - so a body spinning about the
	// world's up comes out spinning about it whatever the pass does, and the case
	// proves nothing. End over end is the axis the corner actually moves.
	store.Set<engine::scene::Motion>(
		walker,
		engine::scene::Motion{
			engine::core::Vector3{-16.0f, 0.0f, 0.0f}, engine::core::Vector3{3.0f, 0.0f, 0.0f}
		}
	);

	REQUIRE(engine::scene::CrossPortals(store) == 1);

	// **As far past the hall's face as it went past the garden's**, at the
	// height it left at, and at the middle of the wall because that is where it
	// crossed. The panes are a quarter of a metre thick, so a body that stepped
	// to the middle of one steps out an eighth past the other - the thinness is
	// the scene's, and it is what stops "inside the pane" being somewhere a
	// character can stand.
	//
	// **And exactly there, because `scene`'s `LANDING_CLEARANCE` is a floor
	// rather than an offset.** A crosser whose step already ended clear of the
	// plane gets nothing added - adding it unconditionally moved a body a little
	// on every crossing, so walking through a hole and back landed you beside
	// where you started.
	const engine::core::Vector3 landed = store.Get<engine::scene::Transform>(walker)->Frame.Position;
	CHECK(landed.X == Approx(-20.0f).margin(1e-3f));
	CHECK(landed.Y == Approx(6.0f).margin(1e-3f));
	CHECK(landed.Z == Approx(-0.25f).margin(1e-3f));

	// **Turned with it, at the speed it had.** West became north, which is the
	// quarter turn the building is missing. A pair glued the other way round
	// sends this one south, back into the wall it came out of.
	const engine::core::Vector3 speed = store.Get<engine::scene::Motion>(walker)->Linear;
	CHECK(speed.X == Approx(0.0f).margin(1e-3f));
	CHECK(speed.Z == Approx(-16.0f).margin(1e-3f));

	// **And the tumble turned with it too, which went four versions unmapped.**
	// The corner that sends the walk from west to north sends the spin from `X`
	// to `Z`; a pass that maps `Linear` alone leaves this one end over end about
	// an axis the hall has no reason to name, and what that looks like is a
	// thrown crate that starts wobbling the moment it comes out of a doorway.
	// **At the same rate**, because a spin is not a length and this pair is
	// rigid anyway.
	const engine::core::Vector3 spin = store.Get<engine::scene::Motion>(walker)->Angular;
	CHECK(spin.X == Approx(0.0f).margin(1e-3f));
	CHECK(spin.Y == Approx(0.0f).margin(1e-3f));
	CHECK(std::abs(spin.Z) == Approx(3.0f).margin(1e-3f));

	// **And the eye turns with it - on the machine the eye is on.** The
	// crossing writes `scene::PortalTransit` on the body rather than reaching
	// for a camera, because the host that moves a character and the host that
	// draws for its player are two different worlds the moment a server is
	// involved. `FollowPortalTransit` is the other end, and running it here is
	// what a client's camera pass does every frame.
	CHECK(store.Get<engine::scene::PortalTransit>(walker)->Serial == 1u);
	CHECK(engine::scene::FollowPortalTransit(store));

	// The carried basis faces north while retaining the user's local orbit angle.
	CHECK(engine::scene::CameraHeading(*store.Resource<engine::scene::CameraController>()).Z < -0.999f);

	// **Once, however many times it is asked.** A camera that turned again on
	// the next frame would spin a quarter turn per frame for ever.
	CHECK_FALSE(engine::scene::FollowPortalTransit(store));
	CHECK(engine::scene::CameraHeading(*store.Resource<engine::scene::CameraController>()).Z < -0.999f);
}

TEST_CASE("the hallway camera and character enter its long tunnel", "[examples][scene]") {
	const StagedAssets assets;

	Store store("hallway");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadSceneForViewer(store, systems, ExamplePath("Hallway.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	const Entity camera = InScene(store, "Viewer");
	REQUIRE(camera != engine::ecs::NULL_ENTITY);
	REQUIRE(store.Get<engine::scene::PreviousTransform>(camera) != nullptr);
	store.SetResource(engine::scene::CameraController{});

	// Cross the north mouth of the long corridor. The short corridor is at
	// x=20 and only four metres long, so landing inside it distinguishes portal
	// traversal from merely moving through the source pane.
	store.Set<engine::scene::PreviousTransform>(
		camera,
		engine::scene::PreviousTransform{engine::core::CFrame(engine::core::Vector3{-20.0f, 4.0f, 16.5f})}
	);
	store.Set<engine::scene::Transform>(
		camera, engine::scene::Transform{engine::core::CFrame(engine::core::Vector3{-20.0f, 4.0f, 15.5f})}
	);
	REQUIRE(engine::scene::CrossPortals(store) >= 1);

	const engine::core::CFrame &arrived = store.Get<engine::scene::Transform>(camera)->Frame;
	const engine::core::Vector3 landed = arrived.Position;
	CHECK(landed.X == Approx(20.0f).margin(1e-3f));
	CHECK(landed.Y == Approx(4.0f).margin(1e-3f));
	CHECK(landed.Z < 2.0f);
	CHECK(landed.Z > -2.0f);
	CHECK(arrived.LookVector().X == Approx(0.0f).margin(1e-3f));
	CHECK(arrived.LookVector().Z < -0.9f);

	const Entity demoCharacter = InScene(store, "HallwayWalker");
	REQUIRE(demoCharacter != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(demoCharacter, "HumanoidRootPart") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(demoCharacter, "Humanoid") != engine::ecs::NULL_ENTITY);
}

TEST_CASE("the tunnels scene is shorter and longer inside than out", "[examples][scene]") {
	// **The claim this scene makes is a pair of lengths, so the lengths are what
	// is asserted.** Every other portal example can be checked by asking whether
	// a hole renders; this one is only interesting if walking through a
	// thirty-two stud building takes four studs and walking through a four stud
	// one takes twenty-eight. Both are `CrossPortals` arithmetic against panes
	// the script placed, which is exactly what a wrongly aimed pane breaks.
	//
	// It is also the one arrangement the other portal scenes do not have: panes
	// part-way *down* a corridor rather than filling a doorway, two of them back
	// to back a stud apart, and a long interior isolated from both visible
	// shells.
	const StagedAssets assets;

	Store store("tunnels");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadSceneForViewer(store, systems, ExamplePath("Tunnels.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	const auto zOf = [&store](const char *name) {
		const Entity found = InScene(store, name);
		REQUIRE(found != engine::ecs::NULL_ENTITY);
		return store.Get<engine::scene::Transform>(found)->Frame.Position.Z;
	};

	// The two shells, end to end. These are what an eye on the plain measures.
	CHECK(store.Get<engine::scene::Bounds>(InScene(store, "LongFloor"))->HalfExtent.Z == Approx(16.0f));
	CHECK(store.Get<engine::scene::Bounds>(InScene(store, "ShortFloor"))->HalfExtent.Z == Approx(2.0f));

	const auto lampRange = [&store](const char *name) {
		const Entity fitting = InScene(store, name);
		const Entity bulb = store.FindFirstChild(fitting, "Bulb");
		REQUIRE(bulb != engine::ecs::NULL_ENTITY);
		const auto *light = store.Get<engine::scene::Light>(bulb);
		REQUIRE(light != nullptr);
		return light->Range;
	};

	// Each lamp reaches its one-stud stub, while the pair cannot span the solid
	// skip between them.
	const float northRange = lampRange("LongNorthLamp");
	const float southRange = lampRange("LongSouthLamp");
	CHECK(northRange > zOf("LongNorthLamp") - zOf("LongSkipNorth"));
	CHECK(southRange > zOf("LongSkipSouth") - zOf("LongSouthLamp"));
	CHECK(northRange + southRange < zOf("LongNorthLamp") - zOf("LongSouthLamp"));

	// And the panes, which are what a body measures. The west tunnel's walk is
	// its two stubs; the east tunnel's is its two studs plus its isolated
	// interior.
	const float westWalk = (16.0f - zOf("LongSkipNorth")) * 2.0f;
	const float eastWalk = (2.0f - zOf("ShortNorth")) * 2.0f + zOf("ShortInteriorNorth") * 2.0f;

	INFO("west walk " << westWalk << ", east walk " << eastWalk);
	CHECK(westWalk == Approx(4.0f));
	CHECK(eastWalk == Approx(28.0f));

	// Something moving in each, because a still portal is indistinguishable from
	// a painted mural - and because the timing of a crossing is the half of the
	// illusion a screenshot cannot carry.
	CHECK(CountNamed(store, "LongDrifter") == 1);
	CHECK(CountNamed(store, "ShortDrifter") == 1);

	// **Three pairs, six holes, each naming the other back.** A pane whose
	// partner did not name it is a mirror, and a mirror in either of these
	// tunnels is a wall across the walk.
	//
	// Checked by component rather than by aiming, because aiming needs an eye
	// and this scene deliberately has no camera in it.
	const auto portalOn = [&store](const char *name) {
		const Entity pane = InScene(store, name);
		REQUIRE(pane != engine::ecs::NULL_ENTITY);

		Entity found = engine::ecs::NULL_ENTITY;
		store.EachChild(pane, [&](Entity child) {
			if (found == engine::ecs::NULL_ENTITY && store.Get<engine::scene::Portal>(child) != nullptr) {
				found = child;
			}
		});
		REQUIRE(found != engine::ecs::NULL_ENTITY);
		return store.Get<engine::scene::Portal>(found)->Destination;
	};

	const char *const pairs[][2] = {
		{"LongSkipNorth", "LongSkipSouth"},
		{"ShortNorth", "ShortInteriorNorth"},
		{"ShortSouth", "ShortInteriorSouth"},
	};

	for (const auto &pair : pairs) {
		INFO(pair[0] << " <-> " << pair[1]);
		CHECK(portalOn(pair[0]) == InScene(store, pair[1]));
		CHECK(portalOn(pair[1]) == InScene(store, pair[0]));
	}

	// A body walking one step, put down where the step ended.
	//
	// **The seam is the pane's *face*, not its middle** - `GatherSeams` pushes
	// the centre out by the reach along the normal - so a pane a quarter thick
	// standing at `z` has its plane an eighth beyond that. Each step below ends
	// five eighths past its plane and therefore lands five eighths past the far
	// one: `LANDING_CLEARANCE` is a floor rather than an offset, and a step that
	// already cleared it gets nothing added.
	//
	// Every walk is on the tunnel's centre line, so the half-turn in the map has
	// no transverse offset to flip and the landing is a pure translation.
	const Entity walker = store.CreateInstance(engine::ecs::Classes::Find(Name("Part")), "Walker");

	const auto step = [&store, walker](engine::core::Vector3 from, engine::core::Vector3 to) {
		store.Set<engine::scene::PreviousTransform>(
			walker, engine::scene::PreviousTransform{engine::core::CFrame(from)}
		);
		store.Set<engine::scene::Transform>(walker, engine::scene::Transform{engine::core::CFrame(to)});
		store.Set<engine::scene::Motion>(
			walker, engine::scene::Motion{to - from, engine::core::Vector3::Zero}
		);

		REQUIRE(engine::scene::CrossPortals(store) == 1);
		return store.Get<engine::scene::Transform>(walker)->Frame.Position;
	};

	// **Long outside, short inside.** Two studs into a thirty-two stud building
	// and the walk is already at the far end's last two studs.
	const engine::core::Vector3 skipped = step({-20.0f, 4.0f, 14.5f}, {-20.0f, 4.0f, 13.5f});
	CHECK(skipped.X == Approx(-20.0f).margin(1e-3f));
	CHECK(skipped.Y == Approx(4.0f).margin(1e-3f));
	CHECK(skipped.Z == Approx(-14.75f).margin(1e-3f));

	// **Short outside, long inside, and it lands in its own subspace.** One stud
	// into a four stud box arrives in twenty-six studs of isolated corridor.
	const engine::core::Vector3 entered = step({20.0f, 4.0f, 1.5f}, {20.0f, 4.0f, 0.5f});
	CHECK(entered.X == Approx(54.0f).margin(1e-3f));
	CHECK(entered.Y == Approx(4.0f).margin(1e-3f));
	CHECK(entered.Z == Approx(12.25f).margin(1e-3f));

	// And out the far end of the box it never left.
	const engine::core::Vector3 left = step({54.0f, 4.0f, -12.5f}, {54.0f, 4.0f, -13.5f});
	CHECK(left.X == Approx(20.0f).margin(1e-3f));
	CHECK(left.Y == Approx(4.0f).margin(1e-3f));
	CHECK(left.Z == Approx(-1.75f).margin(1e-3f));

	// The long tunnel no longer lends physical space to the short one.
	CHECK(InScene(store, "MiddleNorth") == engine::ecs::NULL_ENTITY);
	CHECK(InScene(store, "MiddleSouth") == engine::ecs::NULL_ENTITY);
	const Entity interiorFloor = InScene(store, "ShortInteriorFloor");
	const Entity interiorCeiling = InScene(store, "ShortInteriorCeiling");
	const Entity interiorPane = InScene(store, "ShortInteriorNorth");
	REQUIRE(interiorFloor != engine::ecs::NULL_ENTITY);
	REQUIRE(interiorCeiling != engine::ecs::NULL_ENTITY);
	REQUIRE(interiorPane != engine::ecs::NULL_ENTITY);
	const auto *floorPlacement = store.Get<engine::scene::Transform>(interiorFloor);
	const auto *floorBounds = store.Get<engine::scene::Bounds>(interiorFloor);
	const auto *ceilingPlacement = store.Get<engine::scene::Transform>(interiorCeiling);
	const auto *ceilingBounds = store.Get<engine::scene::Bounds>(interiorCeiling);
	const auto *panePlacement = store.Get<engine::scene::Transform>(interiorPane);
	const auto *paneBounds = store.Get<engine::scene::Bounds>(interiorPane);
	REQUIRE(floorPlacement != nullptr);
	REQUIRE(floorBounds != nullptr);
	REQUIRE(ceilingPlacement != nullptr);
	REQUIRE(ceilingBounds != nullptr);
	REQUIRE(panePlacement != nullptr);
	REQUIRE(paneBounds != nullptr);
	// **The pane fills the cross-section exactly**, which is the whole reason
	// the tunnel is built as a shell rather than as a box with its ends taken
	// off - see the scene's own note.
	//
	// **Measured against the floor and the ceiling rather than against 0 and
	// 8.** The shell stands `INSIDE` above the plain outside it so that its
	// floor is not coplanar with a baseplate, and heights pinned to absolutes
	// would call that lift a regression while a crack along the bottom of every
	// pane - the exact fault the shell exists to avoid - still passed.
	const float floorTop = floorPlacement->Frame.Position.Y + floorBounds->HalfExtent.Y;
	const float ceilingBottom = ceilingPlacement->Frame.Position.Y - ceilingBounds->HalfExtent.Y;
	CHECK(panePlacement->Frame.Position.Y - paneBounds->HalfExtent.Y == Approx(floorTop).margin(1.0e-4f));
	CHECK(
		panePlacement->Frame.Position.Y + paneBounds->HalfExtent.Y == Approx(ceilingBottom).margin(1.0e-4f)
	);
	CHECK(ceilingBottom - floorTop == Approx(8.0f).margin(1.0e-4f));

	// And the shell stands clear of the plain it is set into, or those two are
	// the coplanar pair instead of the plain and a baseplate.
	const Entity plain = InScene(store, "Ground");
	REQUIRE(plain != engine::ecs::NULL_ENTITY);
	const auto *plainPlacement = store.Get<engine::scene::Transform>(plain);
	const auto *plainBounds = store.Get<engine::scene::Bounds>(plain);
	REQUIRE(plainPlacement != nullptr);
	REQUIRE(plainBounds != nullptr);
	CHECK(floorTop > plainPlacement->Frame.Position.Y + plainBounds->HalfExtent.Y);

	const Entity demoCharacter = InScene(store, "TunnelWalker");
	REQUIRE(demoCharacter != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(demoCharacter, "HumanoidRootPart") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(demoCharacter, "Humanoid") != engine::ecs::NULL_ENTITY);

	// Named views exist on both sides of both tunnels for independent Studio
	// viewports and deterministic captures. None is selected by default, so a
	// player still gets its character camera when Play starts.
	for (const char *name : {"long-north", "long-south", "short-north", "short-south"}) {
		const Entity camera = InScene(store, name);
		REQUIRE(camera != engine::ecs::NULL_ENTITY);
		CHECK(store.Get<engine::scene::Camera>(camera) != nullptr);
	}
	CHECK(InScene(store, "Viewer") == engine::ecs::NULL_ENTITY);
}

TEST_CASE("tunnel drifters stay local while switching portal legs", "[examples][scene]") {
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
	// These are the source and destination face positions at each route seam.
	// The scripted blocks switch local parts here because portal cuts use the
	// face, rather than the centre, of the quarter-stud pane slab.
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
	// approach and was the first thing in the picture when a pane was looked
	// through. The isolated corridor - the one space in the scene that only
	// exists on the far side of a hole - had one running its whole length.
	//
	// So the claim is a *volume*: down the middle of every walked space, from
	// above the floor markings to over a character's head, nothing stands.
	// `DRIFT_SIDE` is what the scene answers with, and this is what stops the
	// answer being quietly reverted.
	//
	// **The panes are the one exception and they are excluded by construction,
	// not by name.** A portal fills its cross-section - that is what makes it a
	// hole rather than a window with a frame - and it is authored
	// `CanCollide = false` so a walker passes through it. Anything else in the
	// channel is furniture in a doorway.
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
		float FromZ;
		float ToZ;
	};

	// Every space in this scene a body is meant to walk, including the six studs
	// of plain either side of each mouth - a prop parked outside a doorway
	// blocks the approach as surely as one inside it.
	const std::array<Corridor, 3> corridors{
		Corridor{"the west tunnel", -20.0f, -22.0f, 22.0f},
		Corridor{"the east tunnel", 20.0f, -8.0f, 8.0f},
		Corridor{"the isolated interior", 256.0f, -13.0f, 13.0f},
	};

	// Whether this part is a portal pane. Asked of the part rather than of its
	// name, because a pane is a part with a `Portal` on a child of it and that
	// is what every one of the six is.
	const auto isPane = [&store](Entity part) {
		bool found = false;
		store.EachChild(part, [&](Entity child) {
			found = found || store.Get<engine::scene::Portal>(child) != nullptr;
		});
		return found;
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
			if (isPane(part) || characterBody) {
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
				const bool throughY = at.Y + reach.Y > CHANNEL_FLOOR && at.Y - reach.Y < CHANNEL_CEILING;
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

	// And the props are still there rather than deleted, which is the other way
	// to make the channels clear and is not the fix.
	CHECK(CountNamed(store, "LongDrifter") == 1);
	CHECK(CountNamed(store, "ShortDrifter") == 1);
}

TEST_CASE("the slide gives the ramp and riders their intended friction", "[examples][scene][physics]") {
	const StagedAssets assets;
	Store store("slide.friction");
	Scheduler systems;

	std::string error;
	REQUIRE(LoadScene(store, systems, ExamplePath("Slide.luau"), error));
	systems.Tick(store, 0.5f);

	const auto propertiesOf = [&store](const char *name) {
		const Entity part = InScene(store, name);
		REQUIRE(part != engine::ecs::NULL_ENTITY);
		const auto *properties = store.Get<engine::scene::PhysicsProperties>(part);
		REQUIRE(properties != nullptr);
		return *properties;
	};

	const engine::scene::PhysicsProperties floor = propertiesOf("Baseplate");
	CHECK_FALSE(floor.Custom);

	const engine::scene::PhysicsProperties segment = propertiesOf("Segment_1");
	CHECK(segment.Custom);
	CHECK(segment.Friction == Approx(0.05f));

	const engine::scene::PhysicsProperties rail = propertiesOf("Rail_L_1");
	CHECK(rail.Custom);
	CHECK(rail.Friction == Approx(0.05f));

	const engine::scene::PhysicsProperties rider = propertiesOf("Block_1");
	CHECK(rider.Custom);
	CHECK(rider.Friction == Approx(0.2f));
}

TEST_CASE("the interface scene builds and connects its buttons", "[examples][scene][gui]") {
	const StagedAssets assets;

	Store store("interface");
	Scheduler systems;

	std::string error;
	const auto runtime = LoadWithClient(store, systems, "Interface.luau", error);
	INFO(error);
	REQUIRE(runtime != nullptr);
	REQUIRE(runtime->Heartbeat(0.0f));
	INFO(runtime->LastError());

	CHECK(CountPlayerGuiElements(store, "Confirm") == 1);
	CHECK(CountPlayerGuiElements(store, "Cancel") == 1);
	for (int index = 1; index <= 6; index++) {
		CHECK(CountPlayerGuiElements(store, "Swatch" + std::to_string(index)) == 1);
	}
	const Entity dragSelector = PlayerGuiElement(store, "DragSelector");
	REQUIRE(dragSelector != engine::ecs::NULL_ENTITY);
	const Entity dragDetector = store.FindFirstChild(dragSelector, "DragDetector");
	REQUIRE(dragDetector != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<engine::gui::DragDetector>(dragDetector) != nullptr);

	// The client script connected the buttons and wrote the click count onto
	// the player's copy.
	const Entity hint = PlayerGuiElement(store, "Hint");
	REQUIRE(hint != engine::ecs::NULL_ENTITY);
	const engine::gui::Label *label = store.Get<engine::gui::Label>(hint);
	REQUIRE(label != nullptr);
	CHECK(label->Text.find("0 clicks") != std::string::npos);

	engine::gui::Screen display;
	display.Width = 1920.0f;
	display.Height = 1080.0f;

	const size_t rendered = engine::gui::Layout(store, display);
	CHECK(rendered > 0);

	const Entity card = PlayerGuiElement(store, "Card");
	REQUIRE(card != engine::ecs::NULL_ENTITY);
	const engine::gui::Element *cardElement = store.Get<engine::gui::Element>(card);
	REQUIRE(cardElement != nullptr);
	CHECK(cardElement->Automatic == engine::gui::AutomaticSize::Y);
	const engine::gui::Resolved *cardPlacement = store.Get<engine::gui::Resolved>(card);
	REQUIRE(cardPlacement != nullptr);
	CHECK(cardPlacement->AbsoluteSize.Y == Approx(402.0f));

	const engine::gui::Resolved *placed = store.Get<engine::gui::Resolved>(hint);
	REQUIRE(placed != nullptr);
	CHECK(placed->Rendered);
	CHECK(placed->AbsoluteSize.X > 0.0f);

	const Entity close = PlayerGuiElement(store, "Close");
	REQUIRE(close != engine::ecs::NULL_ENTITY);

	// Every copy of the screen: the template, the player's source and the
	// player's local copy. Disabled, none of them is laid out.
	size_t screens = 0;
	store.Each<engine::gui::Layer>([&](Entity entity, engine::gui::Layer &layer) {
		if (store.InstanceNameOf(entity) != engine::core::Name("InterfaceExample")) return;
		CHECK(layer.Enabled);
		layer.Enabled = false;
		screens++;
	});
	REQUIRE(screens > 0);
	CHECK(engine::gui::Layout(store, display) == 0);
	CHECK_FALSE(store.Get<engine::gui::Resolved>(hint)->Rendered);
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
	drag(grab, grab + Vector2{60.0f, 0.0f});
	CHECK(store.Get<engine::gui::Element>(add)->Position.X.Offset == Approx(before + 60.0f));

	const auto *frame = store.Get<engine::gui::Resolved>(canvas);
	const Vector2 empty = frame->AbsolutePosition + frame->AbsoluteSize - Vector2{20.0f, 20.0f};
	drag(empty, empty - Vector2{50.0f, 30.0f});
	CHECK(store.Get<engine::gui::NodeCanvas>(canvas)->Pan.X == Approx(50.0f));
	CHECK(store.Get<engine::gui::NodeCanvas>(canvas)->Pan.Y == Approx(30.0f));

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

TEST_CASE("the node graph scene draws a script graph two ways", "[examples][scene][gui][nodecanvas]") {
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
	// The Dark theme paints the canvas true black, and the view names each
	// node's def and draws a label per port.
	const auto *background = store.Get<engine::gui::Background>(canvas);
	REQUIRE(background != nullptr);
	CHECK(background->Color == engine::core::Color3{0.0f, 0.0f, 0.0f});
	const Entity add = store.FindFirstChild(canvas, "add");
	REQUIRE(add != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<engine::gui::NodeCanvasNode>(add)->Type == engine::core::Name("math.add"));
	CHECK(store.FindFirstChild(add, "label:in:a") != engine::ecs::NULL_ENTITY);
	// The Divide node divides by zero, so its run failed and says why.
	const Entity divide = store.FindFirstChild(canvas, "divide");
	REQUIRE(divide != engine::ecs::NULL_ENTITY);
	const auto *status = store.Get<engine::gui::NodeCanvasNodeStatus>(divide);
	REQUIRE(status != nullptr);
	CHECK(status->State == engine::gui::NodeState::Failed);
	CHECK(status->Text.find("divide by zero") != std::string::npos);
	const Entity painted = FirstElement(store, "PaintedGraph");
	REQUIRE(painted != engine::ecs::NULL_ENTITY);
	size_t boxes = 0;
	store.EachChild(painted, [&](Entity) { ++boxes; });
	CHECK(boxes > 2);
}

TEST_CASE("the gui interaction scene mounts labels, images, and emulated buttons", "[examples][scene][gui]") {
	const StagedAssets assets;

	Store store("gui_interaction");
	Scheduler systems;

	std::string error;
	const auto runtime = LoadWithClient(store, systems, "GuiInteraction.luau", error);
	INFO(error);
	REQUIRE(runtime != nullptr);
	REQUIRE(runtime->Heartbeat(0.0f));
	INFO(runtime->LastError());
	const auto inPlayerGui = [&](const char *name) { return PlayerGuiElement(store, name); };
	const Entity panel = inPlayerGui("InteractionPanel");
	const Entity textLabel = inPlayerGui("TextLabel");
	const Entity imageLabel = inPlayerGui("ImageLabel");
	const Entity textButton = inPlayerGui("TextButton");
	const Entity imageButton = inPlayerGui("ImageButton");
	const Entity textBox = inPlayerGui("TextBox");
	const Entity status = inPlayerGui("InteractionStatus");
	REQUIRE(panel != engine::ecs::NULL_ENTITY);
	REQUIRE(textLabel != engine::ecs::NULL_ENTITY);
	REQUIRE(imageLabel != engine::ecs::NULL_ENTITY);
	REQUIRE(textButton != engine::ecs::NULL_ENTITY);
	REQUIRE(imageButton != engine::ecs::NULL_ENTITY);
	REQUIRE(textBox != engine::ecs::NULL_ENTITY);
	REQUIRE(status != engine::ecs::NULL_ENTITY);

	const engine::gui::Label *title = store.Get<engine::gui::Label>(textLabel);
	const engine::gui::Picture *picture = store.Get<engine::gui::Picture>(imageLabel);
	const engine::gui::Label *buttonText = store.Get<engine::gui::Label>(textButton);
	const engine::gui::Picture *buttonImage = store.Get<engine::gui::Picture>(imageButton);
	const engine::gui::Label *entryText = store.Get<engine::gui::Label>(textBox);
	const engine::gui::Label *result = store.Get<engine::gui::Label>(status);
	REQUIRE(title != nullptr);
	REQUIRE(picture != nullptr);
	REQUIRE(buttonText != nullptr);
	REQUIRE(buttonImage != nullptr);
	REQUIRE(entryText != nullptr);
	REQUIRE(result != nullptr);
	CHECK(title->Text == "GUI INTERACTION CHECK");
	CHECK(picture->Image == Name("engine.Checker"));
	CHECK(buttonText->Text == "TEXT BUTTON");
	CHECK(buttonImage->Image == Name("engine.Checker"));
	CHECK(entryText->Text == "TextBox component");
	CHECK(result->Text == "PASS  TextButton 1   ImageButton 1");

	engine::gui::Screen display;
	display.Width = 1280.0f;
	display.Height = 720.0f;
	CHECK(engine::gui::Layout(store, display) > 0);
	const engine::gui::Resolved *placed = store.Get<engine::gui::Resolved>(panel);
	REQUIRE(placed != nullptr);
	CHECK(placed->Rendered);
}

TEST_CASE(
	"the image buffer demo imports formats into GUI, part and particle slots", "[examples][scene][image]"
) {
	const StagedAssets assets;
	Store store("image.buffers");
	Scheduler systems;
	std::shared_ptr<engine::script::Runtime> runtime;
	std::string error;
	REQUIRE(LoadScene(store, systems, ExamplePath("ImageBuffers.luau"), error, &runtime));
	INFO(error);
	REQUIRE(runtime != nullptr);
	CHECK(runtime->LastError().empty());
	const Entity rawImage = InScene(store, "RawBuffer");
	REQUIRE(rawImage != engine::ecs::NULL_ENTITY);
	const engine::scene::EditableImage *rawPixels = store.Get<engine::scene::EditableImage>(rawImage);
	REQUIRE(rawPixels != nullptr);
	CHECK(rawPixels->Width == 64);
	CHECK(rawPixels->Height == 64);
	CHECK(rawPixels->Space == engine::scene::EditableImageSpace::SRGB);
	const Entity pngImage = InScene(store, "PngBase64");
	REQUIRE(pngImage != engine::ecs::NULL_ENTITY);
	const engine::scene::EditableImage *pngPixels = store.Get<engine::scene::EditableImage>(pngImage);
	REQUIRE(pngPixels != nullptr);
	CHECK(pngPixels->Width == 2);
	CHECK(pngPixels->Height == 1);
	CHECK(pngPixels->Space == engine::scene::EditableImageSpace::SRGB);
	const Entity jpegImage = InScene(store, "JpegBase64");
	REQUIRE(jpegImage != engine::ecs::NULL_ENTITY);
	const engine::scene::EditableImage *jpegPixels = store.Get<engine::scene::EditableImage>(jpegImage);
	REQUIRE(jpegPixels != nullptr);
	CHECK(jpegPixels->Width == 16);
	CHECK(jpegPixels->Height == 16);
	CHECK(jpegPixels->Space == engine::scene::EditableImageSpace::SRGB);

	for (const char *name : {"RGBA export", "PNG Base64", "PNG buffer", "JPEG Base64", "JPEG buffer"}) {
		const Entity imageLabel = FirstElement(store, name);
		REQUIRE(imageLabel != engine::ecs::NULL_ENTITY);
		const engine::gui::Picture *picture = store.Get<engine::gui::Picture>(imageLabel);
		REQUIRE(picture != nullptr);
		CHECK(picture->Image.Text().starts_with("editable-image://"));
	}

	const Entity mesh = InScene(store, "PngMeshPart");
	REQUIRE(mesh != engine::ecs::NULL_ENTITY);
	const engine::scene::SurfaceAppearance *meshAppearance =
		store.Get<engine::scene::SurfaceAppearance>(mesh);
	REQUIRE(meshAppearance != nullptr);
	CHECK(meshAppearance->ColourMap.Text().starts_with("editable-image://"));

	const Entity texturedPart = InScene(store, "RawTexturePart");
	REQUIRE(texturedPart != engine::ecs::NULL_ENTITY);
	const Entity texture = store.FindFirstChild(texturedPart, "RawRGBA");
	REQUIRE(texture != engine::ecs::NULL_ENTITY);
	Name textureContent;
	REQUIRE(store.GetProperty(texture, Name("Texture"), &textureContent, sizeof(textureContent)));
	CHECK(textureContent.Text().starts_with("editable-image://"));

	const Entity particleHost = InScene(store, "JpegParticleHost");
	REQUIRE(particleHost != engine::ecs::NULL_ENTITY);
	const Entity emitter = store.FindFirstChild(particleHost, "JpegParticles");
	REQUIRE(emitter != engine::ecs::NULL_ENTITY);
	const engine::effects::ParticleEmitter *particles = store.Get<engine::effects::ParticleEmitter>(emitter);
	REQUIRE(particles != nullptr);
	CHECK(particles->Texture.Text().starts_with("editable-image://"));
}

TEST_CASE("the world interface scene contains every collector and a nested scene", "[examples][scene][gui]") {
	const StagedAssets assets;
	Store store("interface_world");
	Scheduler systems;

	std::string error;
	INFO(error);
	REQUIRE(LoadSceneForViewer(store, systems, ExamplePath("InterfaceWorld.luau"), error));

	const Entity pane = InScene(store, "SurfacePanel");
	const Entity marker = InScene(store, "BillboardMarker");
	const Entity previewPane = InScene(store, "ViewportPanel");
	REQUIRE(pane != engine::ecs::NULL_ENTITY);
	REQUIRE(marker != engine::ecs::NULL_ENTITY);
	REQUIRE(previewPane != engine::ecs::NULL_ENTITY);

	const Entity surface = store.FindFirstChild(pane, "WorldControls");
	const Entity billboard = store.FindFirstChild(marker, "MarkerLabel");
	const Entity previewSurface = store.FindFirstChild(previewPane, "ViewportSurface");
	const Entity viewport = store.FindFirstChild(previewSurface, "NestedScene");
	REQUIRE(surface != engine::ecs::NULL_ENTITY);
	REQUIRE(billboard != engine::ecs::NULL_ENTITY);
	REQUIRE(viewport != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<engine::gui::Surface>(surface) != nullptr);
	CHECK(store.Get<engine::gui::Billboard>(billboard) != nullptr);

	const engine::gui::Viewport *scene = store.Get<engine::gui::Viewport>(viewport);
	REQUIRE(scene != nullptr);
	CHECK(store.Get<engine::scene::Camera>(scene->CurrentCamera) != nullptr);
	const Entity previewWorld = store.FindFirstChild(viewport, "PreviewWorld");
	REQUIRE(previewWorld != engine::ecs::NULL_ENTITY);
	CHECK(store.IsA(previewWorld, Classes::Find(Name("WorldRoot"))));
	CHECK(store.FindFirstChild(previewWorld, "PreviewFloor") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(previewWorld, "PreviewCube") != engine::ecs::NULL_ENTITY);

	engine::gui::Screen display;
	display.Width = 1280.0f;
	display.Height = 720.0f;
	CHECK(engine::gui::Layout(store, display) > 0);
	const engine::gui::Resolved *placed = store.Get<engine::gui::Resolved>(viewport);
	REQUIRE(placed != nullptr);
	CHECK(placed->Rendered);
	CHECK(placed->AbsoluteSize.X == Approx(640.0f));
	CHECK(placed->AbsoluteSize.Y == Approx(360.0f));
}

TEST_CASE("the value object demo loads every typed leaf", "[examples][scene][values]") {
	const StagedAssets assets;
	Store store("value_objects");
	Scheduler systems;

	std::string error;
	INFO(error);
	REQUIRE(LoadScene(store, systems, ExamplePath("ValueObjects.luau"), error));

	const Entity target = InScene(store, "ValueTarget");
	REQUIRE(target != engine::ecs::NULL_ENTITY);
	const engine::ecs::ClassId valueBase = Classes::Find(Name("ValueBase"));
	for (const char *name :
		 {"Enabled", "Placement", "Tint", "Score", "Ratio", "Target", "Message", "Direction"}) {
		const Entity value = store.FindFirstChild(target, name);
		INFO(name);
		REQUIRE(value != engine::ecs::NULL_ENTITY);
		CHECK(store.IsA(value, valueBase));
	}

	const Entity object = store.FindFirstChild(target, "Target");
	REQUIRE(store.Get<engine::scene::ObjectValue>(object) != nullptr);
	CHECK(store.Get<engine::scene::ObjectValue>(object)->Value == target);
	CHECK(store.Get<engine::scene::IntValue>(store.FindFirstChild(target, "Score"))->Value == 9000000000ll);
	CHECK(
		store.Get<engine::scene::TextContent>(store.FindFirstChild(target, "Message"))->Value ==
		"value objects are live"
	);
}

TEST_CASE("the adornment demo loads every concrete decoration", "[examples][scene][adornments]") {
	const StagedAssets assets;
	Store store("adornments");
	Scheduler systems;

	std::string error;
	INFO(error);
	REQUIRE(LoadScene(store, systems, ExamplePath("Adornments.luau"), error));

	for (const char *klass : {
			 "SelectionBox",
			 "SelectionSphere",
			 "BoxHandleAdornment",
			 "SphereHandleAdornment",
			 "CylinderHandleAdornment",
			 "LineHandleAdornment",
			 "ConeHandleAdornment",
			 "Handles",
			 "ArcHandles",
		 }) {
		INFO(klass);
		CHECK(CountOfClass(store, klass) == 1);
	}

	size_t linked = 0;
	store.Each<const engine::gui::Adornment>([&](Entity, const engine::gui::Adornment &adornment) {
		if (adornment.Adornee != engine::ecs::NULL_ENTITY && store.Alive(adornment.Adornee)) {
			linked++;
		}
	});
	CHECK(linked == 9);
}

TEST_CASE("the weld demo loads both rigid joint families", "[examples][scene][welds]") {
	const StagedAssets assets;
	Store store("welds");
	Scheduler systems;

	std::string error;
	INFO(error);
	REQUIRE(LoadScene(store, systems, ExamplePath("Welds.luau"), error));

	const Entity legacyRoot = InScene(store, "LegacyRoot");
	const Entity directRoot = InScene(store, "DirectRoot");
	REQUIRE(legacyRoot != engine::ecs::NULL_ENTITY);
	REQUIRE(directRoot != engine::ecs::NULL_ENTITY);

	const Entity legacy = store.FindFirstChild(legacyRoot, "OffsetWeld");
	const Entity first = store.FindFirstChild(directRoot, "FirstLink");
	REQUIRE(legacy != engine::ecs::NULL_ENTITY);
	REQUIRE(first != engine::ecs::NULL_ENTITY);
	const auto *joint = store.Get<engine::scene::JointInstance>(legacy);
	const auto *constraint = store.Get<engine::scene::WeldConstraint>(first);
	REQUIRE(joint != nullptr);
	REQUIRE(constraint != nullptr);
	CHECK(joint->Part0 == legacyRoot);
	CHECK(constraint->Part0 == directRoot);
	CHECK(CountOfClass(store, "WeldConstraint") == 2);
}

TEST_CASE("the four-world mirrors scene varies by world", "[examples][scene][worlds]") {
	const StagedAssets assets;

	const auto casterCount = [&](const char *worldName) {
		Store store(worldName);
		Scheduler systems;

		std::string error;
		const bool loaded = LoadScene(store, systems, ExamplePath("Mirrors-4-worlds.luau"), error);
		INFO(error);
		REQUIRE(loaded);

		CHECK(CountNamed(store, "Baseplate") == 1);
		CHECK(CountNamed(store, "Mirror") == 1);

		size_t surfaces = 0;
		store.Each<const SurfaceCamera>([&](Entity, const SurfaceCamera &) { surfaces++; });
		CHECK(surfaces == 1);

		return CountNamed(store, "Caster");
	};

	CHECK(casterCount("client.world") == 6);
	CHECK(casterCount("client.world.1") == 9);
	CHECK(casterCount("client.world.2") == 12);
	CHECK(casterCount("client.world.3") == 15);

	CHECK(casterCount("client.world.4") == 6);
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

		const Entity material = store.FindFirstChild(part, "PlanetMaterial");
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

TEST_CASE("the PBR stone demo binds every map to its relief meshes", "[examples][scene][pbr]") {
	const StagedAssets assets;

	Store store("pbr.shader.material");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadSceneForViewer(store, systems, ExamplePath("PbrShaderMaterialDemo.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	// Each relief mesh commits through the deterministic editable-mesh barrier,
	// so advance past the four authored transactions before inspecting their
	// bound material routes.
	for (size_t tick = 0; tick < 4; tick++) {
		systems.Tick(store, 1.0f / 60.0f);
	}

	const auto *active = store.Resource<ActiveCamera>();
	REQUIRE(active != nullptr);
	const Entity camera = active->Entity;
	REQUIRE(store.Alive(camera));
	CHECK(store.InstanceNameOf(camera) == Name("PbrShaderMaterialCamera"));
	CHECK(Store::IsPredicted(camera));
	CHECK(engine::ecs::IsClientLocalInstance(store, camera));
	const auto *lens = store.Get<engine::scene::Camera>(camera);
	REQUIRE(lens != nullptr);
	CHECK(lens->FieldOfViewRadians == Approx(40.0f * std::numbers::pi_v<float> / 180.0f));
	const auto *pose = store.Get<engine::scene::Transform>(camera);
	REQUIRE(pose != nullptr);
	CHECK(pose->Frame.Position == engine::core::Vector3{-5, 4.8f, 10});

	// The renderer owns material resolution, so the generic scene loader leaves
	// it unscheduled. Resolve once here to inspect the same derived draw inputs
	// the client's pre-render phase consumes.
	REQUIRE(engine::scene::ResolveMaterials(store) == 0);

	const Entity sharedAssets =
		engine::scene::ServiceOf(store, engine::ecs::Classes::Find(Name("ReplicatedStorage")));
	REQUIRE(sharedAssets != engine::ecs::NULL_ENTITY);
	const std::array maps{
		"PbrDemo_Colour",
		"PbrDemo_Normal",
		"PbrDemo_Roughness",
		"PbrDemo_Occlusion",
		"PbrDemo_Metalness",
		"PbrDemo_Emissive",
	};
	std::array<engine::core::Name, std::tuple_size_v<decltype(maps)>> contentIds{};
	for (size_t index = 0; index < maps.size(); index++) {
		const Entity image = store.FindFirstChild(sharedAssets, maps[index]);
		REQUIRE(image != engine::ecs::NULL_ENTITY);
		CHECK(store.ParentOf(image) == sharedAssets);
		const auto *editable = store.Get<engine::scene::EditableImage>(image);
		REQUIRE(editable != nullptr);
		CHECK(editable->Width == 256);
		CHECK(editable->Height == 256);
		CHECK(editable->Revision > 0);
		if (index < 4) {
			const auto stonePixel = editable->Pixels.begin() + (160 * 256 + 160) * 4;
			CHECK_FALSE(std::equal(editable->Pixels.begin(), editable->Pixels.begin() + 4, stonePixel));
		}
		contentIds[index] = engine::scene::EditableImageContentName(store, image);
	}

	for (const char *meshName :
		 {"DefaultPbr_ReliefMesh",
		  "CoolStonePbr_ReliefMesh",
		  "FillStonePbr_ReliefMesh",
		  "WarmStonePbr_ReliefMesh"}) {
		const Entity meshEntity = store.FindFirstChild(sharedAssets, meshName);
		REQUIRE(meshEntity != engine::ecs::NULL_ENTITY);
		CHECK(store.ParentOf(meshEntity) == sharedAssets);
		const auto *mesh = store.Get<engine::scene::EditableMesh>(meshEntity);
		REQUIRE(mesh != nullptr);
		CHECK(mesh->Positions.size() == 85 * 113);
		CHECK(mesh->Indices.size() == 84 * 112 * 6);
		const auto radius = [](const engine::core::Vector3 &point) { return point.Magnitude(); };
		const auto [minimum, maximum] = std::minmax_element(
			mesh->Positions.begin(), mesh->Positions.end(), [&](const auto &left, const auto &right) {
				return radius(left) < radius(right);
			}
		);
		REQUIRE(minimum != mesh->Positions.end());
		REQUIRE(maximum != mesh->Positions.end());
		CHECK(radius(*maximum) - radius(*minimum) > 0.07f);
		const auto &a = mesh->Positions[mesh->Indices[29 * 3]];
		const auto &b = mesh->Positions[mesh->Indices[29 * 3 + 1]];
		const auto &c = mesh->Positions[mesh->Indices[29 * 3 + 2]];
		CHECK((b - a).Cross(c - a).Dot(a) > 0.0f);
	}

	for (const char *partName : {"DefaultPbr", "CoolStonePbr", "FillStonePbr", "WarmStonePbr"}) {
		const Entity part = InScene(store, partName);
		REQUIRE(part != engine::ecs::NULL_ENTITY);
		const auto *lod = store.Get<engine::scene::LODAuto>(part);
		CHECK(lod == nullptr);
	}

	const auto mapsOf = [&](const char *partName) {
		const Entity part = InScene(store, partName);
		REQUIRE(part != engine::ecs::NULL_ENTITY);
		const auto *appearance = store.Get<engine::scene::SurfaceAppearance>(part);
		REQUIRE(appearance != nullptr);
		CHECK(appearance->ColourMap == contentIds[0]);
		CHECK(appearance->NormalMap == contentIds[1]);
		CHECK(appearance->RoughnessMap == contentIds[2]);
		CHECK(appearance->OcclusionMap == contentIds[3]);
		CHECK_FALSE(appearance->HeightMap.IsValid());
		CHECK(appearance->MetalnessMap == contentIds[4]);
		CHECK(appearance->EmissiveMap == contentIds[5]);
		CHECK(appearance->EmissiveStrength == Approx(2.2f));
		return part;
	};

	const Entity defaultPbr = mapsOf("DefaultPbr");
	const auto *defaultAppearance = store.Get<engine::scene::SurfaceAppearance>(defaultPbr);
	REQUIRE(defaultAppearance != nullptr);
	CHECK(!defaultAppearance->Shader.IsValid());

	for (const char *partName : {"CoolStonePbr", "FillStonePbr", "WarmStonePbr"}) {
		const Entity part = mapsOf(partName);
		const auto *appearance = store.Get<engine::scene::SurfaceAppearance>(part);
		REQUIRE(appearance != nullptr);
		CHECK_FALSE(appearance->Shader.IsValid());
	}

	for (const auto &[lampName, kind, brightness] : std::array{
			 std::tuple{"CoolPointLamp", engine::scene::LightKind::Point, 260.0f},
			 std::tuple{"WarmSpotLamp", engine::scene::LightKind::Spot, 100.0f},
			 std::tuple{"StoneFillLamp", engine::scene::LightKind::Point, 110.0f},
		 }) {
		const Entity lamp = InScene(store, lampName);
		REQUIRE(lamp != engine::ecs::NULL_ENTITY);
		bool found = false;
		store.EachChild(lamp, [&](Entity child) {
			const auto *light = store.Get<engine::scene::Light>(child);
			if (light == nullptr) {
				return;
			}
			found = true;
			CHECK(light->Kind == kind);
			CHECK(light->Brightness == Approx(brightness));
			CHECK(light->Enabled);
		});
		CHECK(found);
	}
}

TEST_CASE("the packaged particle flipbook resolves without a CDN", "[examples][scene][particles]") {
	const StagedAssets assets;
	const std::filesystem::path path = engine::core::Paths::Assets() / "examples/effects/fox_dance.atex";
	std::ifstream input(path, std::ios::binary | std::ios::ate);
	REQUIRE(input.good());
	const size_t size = static_cast<size_t>(input.tellg());
	std::vector<std::byte> bytes(size);
	input.seekg(0);
	input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
	REQUIRE(input.good());

	engine::assets::TextureData atlas;
	engine::core::ByteReader reader(bytes);
	REQUIRE(engine::assets::Texture::Read(reader, atlas));
	CHECK(atlas.IsFlipbook());
	CHECK(atlas.FlipbookSide == 8);
	CHECK(atlas.FlipbookFrames == 64);
	CHECK(atlas.FlipbookFrameRate == Approx(24.0f).margin(0.1f));

	Store store("particle.flipbook.packaged");
	Scheduler systems;
	std::shared_ptr<engine::script::Runtime> runtime;
	std::string error;
	REQUIRE(LoadScene(store, systems, ExamplePath("ParticleFlipbooks.luau"), error, &runtime));
	REQUIRE(runtime != nullptr);
	REQUIRE(
		engine::scene::RecordTexture(
			store,
			Name("effects/fox_dance.atex"),
			{.Side = atlas.FlipbookSide,
			 .Frames = atlas.FlipbookFrames,
			 .FrameRate = atlas.FlipbookFrameRate,
			 .FrameDurations = atlas.FlipbookFrameDurations,
			 .CumulativeEnds = {}}
		)
	);
	systems.Tick(store, 1.0f / 60.0f);
	CHECK(runtime->LastError().empty());
}

TEST_CASE("the terrain scene builds a coloured heightfield mesh", "[examples][scene]") {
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

	// Each chunk is painted into its own sRGB texture, named by the part's
	// `TextureID`: 65 by 65 (one texel per vertex), or 260 by 260 once the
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

	const Entity origin = InScene(store, "Terrain_0_0");
	REQUIRE(origin != engine::ecs::NULL_ENTITY);
	const auto *appearance = store.Get<engine::scene::SurfaceAppearance>(origin);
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
}

TEST_CASE("terrain chunks agree along their seams", "[examples][scene]") {
	const StagedAssets assets;
	Store store("terrain.seams");
	Scheduler systems;

	std::string error;
	REQUIRE(LoadSceneForViewer(store, systems, ExamplePath("Terrain.luau"), error));
	BuildTerrain(store, systems, 49);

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

	// The chunks near the subject are repainted at four texels a stud. Their
	// texels sit on one world lattice of quarter studs, so a detailed chunk's
	// last four columns are the same world points as its detailed neighbour's
	// first four, and must hold the same colours.
	const auto detailed = [&](int cx, int cz) {
		const TerrainChunk chunk = FindTerrainChunk(store, cx, cz);
		return chunk.Image != nullptr && chunk.Image->Width == 260 ? chunk.Image : nullptr;
	};
	const std::vector<uint8_t> originBase = origin.Image->Pixels;
	bool eastPair = false;
	bool southPair = false;
	for (int tick = 0; tick < 600 && !(eastPair && southPair); tick++) {
		systems.Tick(store, 1.0f / 60.0f);
		for (int cz = -4; cz <= 4; cz++) {
			for (int cx = -4; cx <= 8; cx++) {
				const engine::scene::EditableImage *here = detailed(cx, cz);
				if (here == nullptr) continue;
				if (const engine::scene::EditableImage *right = detailed(cx + 1, cz);
					right != nullptr && !eastPair) {
					eastPair = true;
					for (size_t row = 0; row < 260; row++)
						for (size_t k = 0; k < 4; k++)
							CHECK(texel(*here, 256 + k, row) == texel(*right, k, row));
				}
				if (const engine::scene::EditableImage *below = detailed(cx, cz + 1);
					below != nullptr && !southPair) {
					southPair = true;
					for (size_t column = 0; column < 260; column++)
						for (size_t k = 0; k < 4; k++)
							CHECK(texel(*here, column, 256 + k) == texel(*below, column, k));
				}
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

	const Entity holder = store.CreateInstance(engine::script::ScriptClass(), std::string("LibrariesScene"));
	REQUIRE(holder != engine::ecs::NULL_ENTITY);
	REQUIRE(store.FindFirstChild(holder, "MagicCore") == engine::ecs::NULL_ENTITY);

	CHECK(engine::examples::MountSceneLibraries(store, holder, "Libraries.luau") == 2);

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
	CHECK(engine::examples::MountSceneLibraries(store, holder, "Libraries.luau") == 0);

	size_t named = 0;
	store.EachChild(holder, [&](Entity child) {
		named += store.InstanceNameOf(child) == Name("MagicCore") ? 1 : 0;
	});
	CHECK(named == 1);
}

// A scene with no modules of its own gets none, which is every scene but three.
TEST_CASE("a scene with no modules mounts nothing", "[examples][scene]") {
	const StagedAssets assets;

	Store store("libraries.none");
	engine::scene::RegisterSceneClasses();

	const Entity holder = store.CreateInstance(engine::script::ScriptClass(), std::string("RingsScene"));
	REQUIRE(holder != engine::ecs::NULL_ENTITY);

	CHECK(engine::examples::MountSceneLibraries(store, holder, "Rings.luau") == 0);
}

TEST_CASE("the shipped Luau libraries mount and run", "[examples][scene]") {
	const StagedAssets assets;

	Store store("libraries");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadScene(store, systems, ExamplePath("Libraries.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	// **Mounted under the script that requires them**, which is Rojo's own
	// arrangement and the contract every `require(script.Parent.X)` inside the
	// ported libraries was written against.
	const Entity holder = InScene(store, "Libraries");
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

	// Scene loading reached the generated voxel geometry.
	CHECK(CountNamed(store, "Voxels") > 0);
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
}

TEST_CASE("the magic scene fires spells that crater terrain", "[examples][scene]") {
	const StagedAssets assets;

	Store store("magic");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadScene(store, systems, ExamplePath("Magic.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	// The arena exists before the first beat.
	const size_t terrainBefore = CountNamed(store, "Voxels");
	CHECK(terrainBefore > 500);

	// A changed voxel mesh proves the spell reached the world.
	size_t sampled = terrainBefore;
	bool changed = false;
	for (int tick = 0; tick < 60 * 8 && !changed; tick++) {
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
	for (int tick = 0; tick < 60 * 25; tick++) {
		systems.Tick(store, 1.0f / 60.0f);
	}

	CHECK(CountNamed(store, "TerrainCacheFresh") == 1);
	CHECK(CountNamed(store, "TerrainCacheStale") == 0);
}

TEST_CASE("the magic scene draws the effects its presets author", "[examples][scene]") {
	// **The assertion that would have caught the gap this case was written for.**
	// `MagicRuntime` was written when the engine had `Part` and none of the
	// classes an effect is made of, and it went on building only a `Part` after
	// `effects` landed - so every spell in the demo solved correctly, cratered
	// the terrain, and drew a coloured cube. The case above passes either way,
	// because a crater is a fact about the data and not about what is drawn.
	//
	// Counted by class rather than asserted on a screenshot: whether a particle
	// is *painted* needs a GPU and `mono.engine/examples/AGENTS.md` refuses to
	// answer it with a mock. Whether the scene built the things a renderer would
	// paint is a question about the world, and this is it.
	const StagedAssets assets;

	Store store("magic.effects");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadScene(store, systems, ExamplePath("Magic.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	// Nothing is in the air at load: the first cast is deliberately delayed so
	// the arena is standing before anything crosses it.
	CHECK(CountOfClass(store, "ParticleEmitter") == 0);

	// Long enough for the first lane to fire and its projectile to exist. The
	// loop stops at the first frame that has emitters rather than running on,
	// so a scene that got faster does not start failing.
	size_t emitters = 0;
	for (int tick = 0; tick < 60 * 8 && emitters == 0; tick++) {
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
}

TEST_CASE("the player list names everybody in the world", "[examples][scene][players]") {
	// **The first scene that reads `Players` at all**, and the assertion is that
	// it reads it *per player*. The panel is built into each player's own
	// `PlayerGui` rather than into `StarterGui`, because a `StarterGui` is a
	// template that `gui::ResetPlayerGui` clones at spawn - a list built there
	// is correct for exactly one instant per player and stale for ever after.
	//
	// This is what a GPU is not needed for: whether the *rows exist* and say the
	// right names is a question about the world, and whether they are painted
	// is the one `AGENTS.md` refuses to answer with a mock renderer.
	const StagedAssets assets;

	Store store("playerlist");
	Scheduler systems;

	// **Players before the script runs**, which is the arrangement a hosted
	// world is actually in: `Server::OnAdmitted` adds a player when a client is
	// admitted, and a scene loaded afterwards has to find whoever is already
	// there rather than waiting for a `PlayerAdded` that has already fired.
	engine::scene::RegisterSceneComponents();
	engine::scene::InstallServices(store);

	const Entity first = engine::scene::AddPlayer(store, "Player1");
	const Entity second = engine::scene::AddPlayer(store, "Player2");
	REQUIRE(first != engine::ecs::NULL_ENTITY);
	REQUIRE(second != engine::ecs::NULL_ENTITY);
	const Entity camera = store.CreateInstance(engine::scene::CameraClass(), "PlayerListTestCamera");
	REQUIRE(camera != engine::ecs::NULL_ENTITY);
	store.Set<engine::scene::Transform>(
		camera, engine::scene::Transform{engine::core::CFrame(engine::core::Vector3{0.0f, 7.0f, -18.0f})}
	);
	store.SetResource(ActiveCamera{camera});

	std::string error;
	const bool loaded = LoadSceneForViewer(store, systems, ExamplePath("PlayerList.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	// Past the one-second repair clock. A stale table entry used to make that
	// path build another ScreenGui every time it ran.
	for (int tick = 0; tick < 70; tick++) {
		systems.Tick(store, 1.0f / 60.0f);
	}

	// Camera motion used to be coupled to the list's visibility. Move the live
	// camera through the same transform row the controls system writes, then let
	// the scene run another tick before inspecting both private player layers.
	const ActiveCamera *active = store.Resource<ActiveCamera>();
	REQUIRE(active != nullptr);
	REQUIRE(active->Entity != engine::ecs::NULL_ENTITY);
	store.Set<engine::scene::Transform>(
		active->Entity,
		engine::scene::Transform{engine::core::CFrame(engine::core::Vector3{18.0f, 9.0f, -24.0f})}
	);
	systems.Tick(store, 1.0f / 60.0f);

	// One panel per player, in that player's own container - not two in one, and
	// not one shared.
	for (const Entity player : {first, second}) {
		INFO(store.InstanceNameOf(player).Text());

		const Entity container = store.FindFirstChild(player, "PlayerGui");
		REQUIRE(container != engine::ecs::NULL_ENTITY);

		size_t screens = 0;
		store.EachChild(container, [&](Entity child) {
			if (store.InstanceNameOf(child) == Name("PlayerList")) {
				screens++;
			}
		});
		CHECK(screens == 1);

		const Entity screen = store.FindFirstChild(container, "PlayerList");
		REQUIRE(screen != engine::ecs::NULL_ENTITY);
		const auto *layer = store.Get<engine::gui::Layer>(screen);
		REQUIRE(layer != nullptr);
		CHECK(layer->Enabled);

		const Entity card = store.FindFirstChild(screen, "Card");
		REQUIRE(card != engine::ecs::NULL_ENTITY);

		const Entity rows = store.FindFirstChild(card, "Rows");
		REQUIRE(rows != engine::ecs::NULL_ENTITY);

		// Two players, two rows. **Counted under this player's own panel**,
		// which is what makes the count mean "everybody" rather than "somebody"
		// - a global count of rows named `Row1` would be two whether the second
		// panel held one row or none.
		size_t named = 0;
		store.EachChild(rows, [&](Entity row) {
			const Entity label = store.FindFirstChild(row, "Name");
			if (label == engine::ecs::NULL_ENTITY) {
				return;
			}
			const auto *text = store.Get<engine::gui::Label>(label);
			if (text == nullptr) {
				return;
			}
			if (text->Text == "Player1" || text->Text == "Player2") {
				named++;
			}
		});
		CHECK(named == 2);
	}
}

TEST_CASE("the portal lighting scenes author lamps a seam can carry", "[examples][scene]") {
	// **What a scene gets wrong about portal lighting is placement, and it is
	// silent.** The transport is the renderer's seam-light capture, and
	// `mono.client/tests/PortalLighting.cpp` asserts its eligible portal views;
	// what belongs here is that the two shipped scenes hand that pass what it
	// needs - a linked pair
	// of mouths, every lamp inside its own seam's reach, and a world dark
	// enough that a capture of the far room measures transported light rather
	// than the sun. A lamp authored a stud out of range would load, render,
	// and quietly turn the far room into the dark frame the capture script
	// calls a failure.
	const StagedAssets assets;

	struct Lamp {
		engine::core::Vector3 Position;
		float Range = 0.0f;
	};

	struct Authoring {
		const char *Scene;
		size_t Lamps;
	};

	for (const Authoring &expected : {Authoring{"PortalLightOut.luau", 1}, {"PortalLightMix.luau", 2}}) {
		INFO(expected.Scene);

		Store store("portal-lighting");
		Scheduler systems;

		std::string error;
		const bool loaded = LoadScene(store, systems, ExamplePath(expected.Scene), error);
		INFO(error);
		REQUIRE(loaded);

		// A linked pair, neither mouth crossing worlds, both enabled.
		static thread_local std::vector<engine::scene::PortalSeam> seams;
		REQUIRE(engine::scene::GatherPortalSeams(store, seams) == 2);
		for (const engine::scene::PortalSeam &seam : seams) {
			CHECK(!seam.Crosses);
		}

		// Every lamp within reach of at least one seam, or nothing crosses.
		std::vector<Lamp> lamps;
		store.Each<const engine::scene::Light>([&](Entity bulb, const engine::scene::Light &light) {
			const auto *fitting = store.Get<engine::scene::Transform>(store.ParentOf(bulb));
			REQUIRE(fitting != nullptr);
			lamps.push_back({fitting->Frame.Position, light.Range});
		});
		REQUIRE(lamps.size() == expected.Lamps);

		for (const Lamp &lamp : lamps) {
			float nearest = std::numeric_limits<float>::infinity();
			for (const engine::scene::PortalSeam &seam : seams) {
				nearest = std::min(nearest, engine::scene::SeamDistance(seam, lamp.Position));
			}
			CHECK(nearest < lamp.Range);
		}

		// No sun and no ambient, so the far room's floor answers for the seam
		// alone - the property both capture reports lean on.
		bool dark = false;
		store.Each<const engine::scene::LightingServiceComponent>(
			[&](Entity, const engine::scene::LightingServiceComponent &lighting) {
				dark = lighting.Brightness == 0.0f && lighting.Ambient.R == 0.0f &&
					   lighting.OutdoorAmbient.R == 0.0f;
			}
		);
		CHECK(dark);
	}
}

TEST_CASE("the recursive mirror demo moves through a bounded history corridor", "[examples][scene]") {
	const StagedAssets assets;
	Store store("recursive_mirrors");
	Scheduler systems;

	std::string error;
	REQUIRE(LoadScene(store, systems, ExamplePath("RecursiveMirrors.luau"), error));

	const Entity cube = InScene(store, "RecursiveCube");
	REQUIRE(cube != engine::ecs::NULL_ENTITY);
	const engine::core::CFrame before = store.Get<engine::scene::Transform>(cube)->Frame;
	systems.Tick(store, 0.25f);
	const engine::core::CFrame after = store.Get<engine::scene::Transform>(cube)->Frame;
	CHECK((after.Position - before.Position).Magnitude() > 0.1f);

	static thread_local std::vector<engine::scene::SurfacePane> panes;
	REQUIRE(engine::scene::GatherSurfacePanes(store, panes) == 2);
	for (const engine::scene::SurfacePane &pane : panes) {
		REQUIRE(store.Has<engine::scene::SurfaceCamera>(pane.Camera));
		CHECK(store.Get<engine::scene::SurfaceCamera>(pane.Camera)->FPS == Approx(60.0f));
	}
	CHECK(engine::scene::SurfaceBouncesOf(store) == 3);
	CHECK(engine::scene::SurfaceLimitOf(store) == 2);
}

// One triangle mirror cell of a demo: its part and its outer triangle in world
// space.
struct MirrorFacet {
	Entity Part = engine::ecs::NULL_ENTITY;
	std::array<engine::core::Vector3, 3> Corners;
};

// The triangle mirror cells whose names start with `prefix`. Each cell is a
// `MeshPart` whose editable mesh is centred on its own box, with the reflecting
// triangle on the box's front (-Z) face; this checks both and returns that
// triangle's corners in world space.
std::vector<MirrorFacet> MirrorFacetsOf(Store &store, std::string_view prefix, float epsilon) {
	std::vector<std::pair<Name, const engine::scene::EditableMesh *>> meshes;
	store.Each<const engine::scene::EditableMesh>([&](Entity entity, const engine::scene::EditableMesh &mesh) {
		meshes.emplace_back(engine::scene::EditableMeshContentName(store, entity), &mesh);
	});
	std::vector<MirrorFacet> facets;
	store.Each<const engine::scene::Transform, const engine::scene::Bounds, const Visual>(
		[&](Entity part,
			const engine::scene::Transform &transform,
			const engine::scene::Bounds &bounds,
			const Visual &visual) {
			if (store.InstanceNameOf(part).Text().rfind(prefix, 0) != 0) {
				return;
			}
			const auto found = std::find_if(meshes.begin(), meshes.end(), [&](const auto &entry) {
				return entry.first == visual.Mesh;
			});
			REQUIRE(found != meshes.end());
			const auto &positions = found->second->Positions;
			REQUIRE(!positions.empty());

			// Centred on its own box, and the part is that box, so the renderer
			// draws it at scale one.
			engine::core::Vector3 least = positions.front();
			engine::core::Vector3 most = positions.front();
			for (const auto &at : positions) {
				least = least.Min(at);
				most = most.Max(at);
			}
			CHECK(((least + most) * 0.5f).Magnitude() < epsilon);
			CHECK(((most - least) * 0.5f - bounds.HalfExtent).Magnitude() < epsilon);

			MirrorFacet facet;
			facet.Part = part;
			size_t corners = 0;
			for (const auto &at : positions) {
				if (at.Z - least.Z > epsilon) {
					continue;
				}
				const auto world = transform.Frame.PointToWorldSpace(at);
				const bool seen = std::any_of(
					facet.Corners.begin(), facet.Corners.begin() + corners, [&](const auto &corner) {
						return (corner - world).Magnitude() < epsilon;
					}
				);
				if (!seen) {
					REQUIRE(corners < 3);
					facet.Corners[corners++] = world;
				}
			}
			REQUIRE(corners == 3);
			facets.push_back(facet);
		}
	);
	return facets;
}

// The ray a mirror's capture rendered at the picture coordinate a world point
// on its pane samples, for a viewer at `eye`. A planar mirror must render the
// viewer's ray to the point reflected through the pane's world plane.
engine::core::Vector3 CapturedRay(
	const engine::scene::SurfacePane &pane, const engine::core::Vector3 &eye, const engine::core::Vector3 &point
) {
	const auto reflected = engine::scene::ReflectCamera(pane, engine::core::CFrame(eye), {});
	REQUIRE(reflected.Renders);
	const glm::mat4 viewProjection =
		engine::scene::ResolveSurfaceCamera(
			reflected.Frame, engine::scene::SurfaceProjection(reflected.Lens, reflected.Frame)
		)
			.ViewProjection;
	const glm::vec4 clip = viewProjection * glm::vec4(point.X, point.Y, point.Z, 1.0f);
	REQUIRE(clip.w > 0.0f);
	glm::vec4 far = glm::inverse(viewProjection) * glm::vec4(clip.x / clip.w, clip.y / clip.w, 1.0f, 1.0f);
	far /= far.w;
	return (engine::core::Vector3{far.x, far.y, far.z} - point).Unit();
}

// The mirror ball is a closed geodesic shell of triangle mirrors over a disco floor.
//
// Every facet's outer triangle has its corners on one sphere and shares each
// edge with exactly one neighbour, so the shell has no gaps and no overlaps.
// Every pane faces away from the centre: a pane facing inward reflects the
// ball's inside, which looks exactly like a pane that reflects nothing.
//
// The bounce depth is pinned at one. Every pane of a ball can see most of the
// others, so the automatic depth would climb every level and the passes would
// multiply.
TEST_CASE(
	"the mirror ball is a closed sphere of outward triangle mirrors", "[examples][scene][mirrors]"
) {
	const StagedAssets assets;

	Store store("mirrorball");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadScene(store, systems, ExamplePath("StressMirrors.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	// Studs. The vertices pass through single-precision mesh positions and part
	// frames, so this allows a few rounding steps at a radius of about twenty.
	constexpr float EPSILON = 1.0e-4f;

	const std::vector<MirrorFacet> facets = MirrorFacetsOf(store, "Facet_", EPSILON);
	using Facet = MirrorFacet;

	// Three subdivisions of an icosahedron.
	REQUIRE(facets.size() == 1280);

	// The centre by symmetry, then every corner at one radius from it.
	engine::core::Vector3 centre;
	for (const Facet &facet : facets)
		for (const auto &corner : facet.Corners)
			centre = centre + corner * (1.0f / float(facets.size() * 3));
	const float radius = (facets.front().Corners[0] - centre).Magnitude();
	CHECK(radius > 1.0f);
	float worst = 0.0f;
	for (const Facet &facet : facets)
		for (const auto &corner : facet.Corners)
			worst = std::max(worst, std::abs((corner - centre).Magnitude() - radius));
	INFO("radius " << radius << ", worst corner off the sphere by " << worst);
	CHECK(worst < EPSILON);

	// Closed: every edge belongs to exactly two facets, and the shell is a
	// sphere by Euler's formula, 642 - 1920 + 1280 = 2.
	std::vector<engine::core::Vector3> distinct;
	const auto vertexOf = [&](const engine::core::Vector3 &corner) {
		for (size_t index = 0; index < distinct.size(); ++index)
			if ((distinct[index] - corner).Magnitude() < EPSILON) return index;
		distinct.push_back(corner);
		return distinct.size() - 1;
	};
	std::map<std::pair<size_t, size_t>, size_t> edges;
	for (const Facet &facet : facets) {
		std::array<size_t, 3> ids{};
		for (size_t corner = 0; corner < 3; ++corner)
			ids[corner] = vertexOf(facet.Corners[corner]);
		for (size_t edge = 0; edge < 3; ++edge) {
			const size_t from = ids[edge];
			const size_t to = ids[(edge + 1) % 3];
			++edges[{std::min(from, to), std::max(from, to)}];
		}
	}
	CHECK(distinct.size() == 642);
	CHECK(edges.size() == 1920);
	size_t unmatched = 0;
	for (const auto &[edge, sharing] : edges)
		unmatched += sharing == 2 ? 0 : 1;
	CHECK(unmatched == 0);

	// Every facet mirrors, through a pane on its own triangle's plane that faces out.
	static thread_local std::vector<engine::scene::SurfacePane> panes;
	REQUIRE(engine::scene::GatherSurfacePanes(store, panes) == facets.size());
	CHECK(engine::scene::SurfaceLimitOf(store) == static_cast<int32_t>(facets.size()));
	std::vector<engine::scene::SurfaceSlot> slots;
	REQUIRE(engine::scene::GatherSurfaceSlots(store, slots) == facets.size());
	for (const auto &slot : slots)
		CHECK(slot.Index >= 0);
	for (const engine::scene::SurfacePane &pane : panes) {
		REQUIRE(store.Get<engine::scene::SurfaceCamera>(pane.Camera) != nullptr);
		CHECK(store.Get<engine::scene::SurfaceCamera>(pane.Camera)->FPS == Approx(60.0f));
		const auto facet = std::find_if(facets.begin(), facets.end(), [&](const Facet &candidate) {
			return candidate.Part == pane.Part;
		});
		REQUIRE(facet != facets.end());
		CHECK((pane.Centre - centre).Dot(pane.Normal) > 0.0f);
		for (const auto &corner : facet->Corners)
			CHECK(std::abs((corner - pane.Centre).Dot(pane.Normal)) < EPSILON);
		const auto eye = pane.Centre + pane.Normal * 8.0f;
		const auto reflection = engine::scene::ReflectCamera(pane, engine::core::CFrame{eye}, {});
		CHECK(reflection.Renders);
		CHECK((reflection.Frame.Position - (pane.Centre - pane.Normal * 8.0f)).Magnitude() < 0.0001f);
	}

	CHECK(engine::scene::SurfaceBouncesOf(store) == 1);

	// What each facet facing the demo camera shows it is the camera's ray
	// reflected through that facet's world plane, at its middle and towards each
	// corner. Facets the camera sees within the edge-on margin draw nothing.
	const engine::core::Vector3 camera = centre + engine::core::Vector3{0.0f, -3.0f, 44.0f};
	size_t misdirected = 0;
	for (const engine::scene::SurfacePane &pane : panes) {
		const auto facet = std::find_if(facets.begin(), facets.end(), [&](const Facet &candidate) {
			return candidate.Part == pane.Part;
		});
		if (facet == facets.end() || (camera - pane.Centre).Dot(pane.Normal) <= 0.5f) {
			continue;
		}
		const auto middle = (facet->Corners[0] + facet->Corners[1] + facet->Corners[2]) * (1.0f / 3.0f);
		for (const auto &point : {middle,
								  middle + (facet->Corners[0] - middle) * 0.9f,
								  middle + (facet->Corners[1] - middle) * 0.9f,
								  middle + (facet->Corners[2] - middle) * 0.9f}) {
			const auto incoming = (point - camera).Unit();
			const auto expected = incoming - pane.Normal * (2.0f * incoming.Dot(pane.Normal));
			misdirected += (CapturedRay(pane, camera, point) - expected).Magnitude() < 1.0e-3f ? 0 : 1;
		}
	}
	CHECK(misdirected == 0);

	// The disco floor is 1x1-stud tiles, few enough for a stress scene to keep.
	size_t tiles = 0;
	store.Each<const engine::scene::Bounds>([&](Entity part, const engine::scene::Bounds &bounds) {
		if (store.InstanceNameOf(part).Text() != "DiscoTile") {
			return;
		}
		++tiles;
		CHECK(bounds.HalfExtent.X == Approx(0.5f));
		CHECK(bounds.HalfExtent.Z == Approx(0.5f));
	});
	CHECK(tiles > 1000);
	CHECK(tiles < 2000);
}

// The mirror ball's facets laid flat on one plane reflect exactly like one large
// mirror: each cell's capture renders, at every point of its triangle, the same
// ray a single pane over the whole net renders there. The cells come from the
// module the ball itself is built with, so a construction the mirror path
// mishandled (a facet's turn in its plane, its winding or its shared mesh)
// would show up here as a cell rendering a different ray.
TEST_CASE("the mirror ball's facets laid flat reflect like one mirror", "[examples][scene][mirrors]") {
	const StagedAssets assets;

	Store store("mirrortriangles");
	Scheduler systems;
	std::string error;
	const bool loaded = LoadScene(store, systems, ExamplePath("MirrorTriangles.luau"), error);
	INFO(error);
	REQUIRE(loaded);

	constexpr float EPSILON = 1.0e-4f;
	// The script's camera eye.
	const engine::core::Vector3 eye{5.0f, 13.0f, 34.0f};

	const std::vector<MirrorFacet> facets = MirrorFacetsOf(store, "Facet_", EPSILON);
	REQUIRE(facets.size() == 1280);

	// Every corner on the plane z = 0, and one pane over all of them.
	engine::core::Vector3 least{1.0e9f, 1.0e9f, 0.0f};
	engine::core::Vector3 most{-1.0e9f, -1.0e9f, 0.0f};
	for (const MirrorFacet &facet : facets) {
		for (const auto &corner : facet.Corners) {
			CHECK(std::abs(corner.Z) < EPSILON);
			least = least.Min(corner);
			most = most.Max(corner);
		}
	}
	engine::scene::SurfacePane whole;
	whole.Centre = (least + most) * 0.5f;
	whole.Centre.Z = 0.0f;
	whole.Normal = {0.0f, 0.0f, 1.0f};
	whole.First = {(most.X - least.X) * 0.5f, 0.0f, 0.0f};
	whole.Second = {0.0f, (most.Y - least.Y) * 0.5f, 0.0f};

	static thread_local std::vector<engine::scene::SurfacePane> panes;
	REQUIRE(engine::scene::GatherSurfacePanes(store, panes) == facets.size());
	size_t different = 0;
	for (const engine::scene::SurfacePane &pane : panes) {
		CHECK((pane.Normal - whole.Normal).Magnitude() < EPSILON);
		const auto facet = std::find_if(facets.begin(), facets.end(), [&](const MirrorFacet &candidate) {
			return candidate.Part == pane.Part;
		});
		REQUIRE(facet != facets.end());
		const auto centre = (facet->Corners[0] + facet->Corners[1] + facet->Corners[2]) * (1.0f / 3.0f);
		for (const auto &point : {centre,
								  centre + (facet->Corners[0] - centre) * 0.95f,
								  centre + (facet->Corners[1] - centre) * 0.95f,
								  centre + (facet->Corners[2] - centre) * 0.95f}) {
			different += (CapturedRay(pane, eye, point) - CapturedRay(whole, eye, point)).Magnitude() < 1.0e-3f
							 ? 0
							 : 1;
		}
	}
	CHECK(different == 0);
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

	const std::vector<std::string> scenes = engine::examples::ExampleScenes();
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
			std::filesystem::create_directories(Root / "client" / "DemoCameras");
		}
		~Files() {
			std::filesystem::remove_all(Root);
		}
	} files;
	for (const bool javascript : {false, true}) {
		const auto builder = files.Root / (javascript ? "Fixture.js" : "Fixture.luau");
		const auto companion = files.Root / "client" / "DemoCameras" /
							   (javascript ? "Fixture.client.js" : "Fixture.client.luau");
		const auto stagedBuilder =
			std::filesystem::path(ExamplePath(javascript ? "ForestVillage.js" : "ForestVillage.luau"));
		const auto stagedCompanion = stagedBuilder.parent_path() / "client" / "DemoCameras" /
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
			engine::scene::UpdateCameraControl(store);
			engine::scene::FollowOwnCharacter(store);
			engine::scene::PlaceCamera(store);
			checkActiveCamera("active camera after camera systems");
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
