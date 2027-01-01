// The fixtures a world is furnished with, and the one property that matters
// about furnishing it: doing it twice changes nothing.
//
// **Idempotence is the whole contract.** The studio calls `InstallServices` on
// every world it makes *and* on every world it loads, because a game file
// written before services existed has none and one written after has them all.
// If the second call created a second `Workspace`, every author who opened an
// old game would get a duplicate holding none of their scene - and the first
// symptom would be a script resolving the empty one.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/SceneCount.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <vector>

TEST_SUITE_ID("engine.scene.services")
TEST_TIER("fast")

using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::InstallServices;
using engine::scene::LightingServiceComponent;
using engine::scene::ServiceComponent;
using engine::scene::ServiceScope;
using engine::scene::WorkspaceOf;

namespace services_test {
	void Ready() {
		engine::scene::RegisterSceneClasses();
	}

	// How many children a container holds. `Store::HasChildren` answers whether
	// there are any and nothing answers how many, because nothing in the engine
	// needs the number - a test does, and counting the walk here is cheaper than
	// widening a public header for it.
	size_t Children(const Store &store, Entity container) {
		size_t found = 0;
		store.EachChild(container, [&](Entity) { found++; });
		return found;
	}

	size_t RootsNamed(const Store &store, std::string_view name) {
		size_t found = 0;
		store.EachRoot([&](Entity root) {
			if (store.InstanceNameOf(root) == Name(name)) {
				found++;
			}
		});
		return found;
	}

	const engine::scene::ClientVisibilityException *
	VisibilityException(const std::vector<engine::scene::ClientVisibilityException> &rows, Entity entity) {
		const auto found = std::find_if(rows.begin(), rows.end(), [entity](const auto &row) {
			return row.EntityId == entity.Id;
		});
		return found == rows.end() ? nullptr : &*found;
	}

	// Brings `ecs::Replicate` current, as a host does before it selects, then
	// checks the batch against the single-instance answer.
	std::vector<uint8_t>
	SelectWithScalarParity(Store &store, Entity player, std::span<const Entity> instances) {
		(void)engine::scene::SyncReplicate(store);
		std::vector<uint8_t> accepted(instances.size(), 0xff);
		engine::scene::SelectVisibleToPlayer(store, player, instances, accepted);
		for (size_t index = 0; index < instances.size(); ++index) {
			const Entity instance = instances[index];
			const Entity owner = engine::scene::PrivatePlayerOwning(store, instance);
			const bool expected =
				engine::scene::VisibleToClients(store, instance) && (owner == NULL_ENTITY || owner == player);
			INFO("instance=" << instance.Id << " player=" << player.Id);
			CHECK(accepted[index] == static_cast<uint8_t>(expected));
		}
		return accepted;
	}
}

TEST_CASE("a furnished world has every fixture, once", "[scene][services]") {
	services_test::Ready();

	Store store("services.once");
	const Entity workspace = InstallServices(store);

	REQUIRE(workspace != NULL_ENTITY);
	CHECK(workspace == WorkspaceOf(store));
	CHECK(Classes::IsA(store.ClassOf(workspace), Classes::Find(Name("WorldRoot"))));
	CHECK(Classes::IsA(Classes::Find(Name("WorldRoot")), Classes::Find(Name("Model"))));
	CHECK(Classes::IsA(Classes::Find(Name("WorldModel")), Classes::Find(Name("WorldRoot"))));
	CHECK_FALSE(Classes::Describe(Classes::Find(Name("WorldRoot"))).Creatable);
	CHECK(Classes::Describe(Classes::Find(Name("WorldModel"))).Creatable);
	CHECK_FALSE(Classes::Describe(store.ClassOf(workspace)).Creatable);
	CHECK_FALSE(Classes::Describe(Classes::Find(Name("Lighting"))).Creatable);
	const Entity terrain = store.FindFirstChild(workspace, "Terrain");
	REQUIRE(terrain != NULL_ENTITY);
	CHECK_FALSE(Classes::Describe(Classes::Find(Name("Terrain"))).Creatable);
	CHECK(store.Protected(terrain));
	CHECK_FALSE(store.DestroyAuthored(terrain));
	CHECK(store.Alive(terrain));

	for (const std::string_view name :
		 {"Workspace",
		  "Lighting",
		  "ReplicatedFirst",
		  "ReplicatedStorage",
		  "ServerScriptService",
		  "ServerStorage",
		  "StarterGui",
		  "ChangeHistoryService",
		  "StarterPack",
		  "StarterPlayer",
		  "SoundService"}) {
		CHECK(services_test::RootsNamed(store, name) == 1);
	}

	// **Neither is a root.** Roblox nests both under `StarterPlayer` and so
	// does this; a `StarterPlayerScripts` beside its owner is one a client would
	// not find where it looks for it.
	CHECK(services_test::RootsNamed(store, "StarterPlayerScripts") == 0);
	CHECK(services_test::RootsNamed(store, "StarterCharacterScripts") == 0);
	const Entity starterPlayer = store.FindFirstRoot("StarterPlayer");
	REQUIRE(starterPlayer != NULL_ENTITY);
	CHECK(store.FindFirstChild(starterPlayer, "StarterPlayerScripts") != NULL_ENTITY);
	CHECK(store.FindFirstChild(starterPlayer, "StarterCharacterScripts") != NULL_ENTITY);

	const Entity camera = store.FindFirstChild(workspace, "Camera");
	REQUIRE(camera != NULL_ENTITY);
	CHECK(store.IsA(camera, engine::scene::CameraClass()));
	REQUIRE(store.Resource<engine::scene::ActiveCamera>() != nullptr);
	CHECK(store.Resource<engine::scene::ActiveCamera>()->Entity == camera);
}

TEST_CASE("reinstalling services finds every fixture and changes nothing", "[scene][services]") {
	services_test::Ready();

	Store store("services.twice");
	const Entity workspace = InstallServices(store);
	REQUIRE(workspace != NULL_ENTITY);
	const Entity terrain = store.FindFirstChild(workspace, "Terrain");
	const Entity lighting = store.FindFirstRoot("Lighting");
	REQUIRE(terrain != NULL_ENTITY);
	REQUIRE(lighting != NULL_ENTITY);

	// Something an author put in the workspace, which is what a duplicate
	// `Workspace` would strand.
	store.SetParent(store.CreateInstance(engine::scene::PartClass(), "Floor"), workspace);

	store.Observe<ServiceComponent>();
	store.Observe<engine::ecs::InstanceName>();
	store.ClearChanges();
	const auto version = store.ComponentChangeVersion<ServiceComponent>();
	const auto nameVersion = store.ComponentChangeVersion<engine::ecs::InstanceName>();

	// A second install is what a reopened world gets: everything is found, not
	// created, and nothing found is marked changed.
	REQUIRE(InstallServices(store) == workspace);
	CHECK(services_test::RootsNamed(store, "Workspace") == 1);
	CHECK(services_test::RootsNamed(store, "Lighting") == 1);
	CHECK(store.FindFirstChild(workspace, "Floor") != NULL_ENTITY);
	size_t cameras = 0;
	store.EachChild(workspace, [&](Entity child) {
		if (store.InstanceNameOf(child) == Name("Camera")) {
			cameras++;
		}
	});
	CHECK(cameras == 1);

	CHECK(store.ComponentChangeVersion<ServiceComponent>() == version);
	CHECK_FALSE(store.Changed<ServiceComponent>(workspace));
	CHECK(store.ComponentChangeVersion<engine::ecs::InstanceName>() == nameVersion);
	CHECK_FALSE(store.Changed<engine::ecs::InstanceName>(terrain));

	// Protection holds on found fixtures as well as minted ones, so a saved
	// world is guarded as a new one is.
	CHECK(store.Protected(workspace));
	CHECK(store.Protected(lighting));
	CHECK_FALSE(store.DestroyAuthored(lighting));

	// A mutable pointer to the tree columns turns off, for the store's
	// lifetime, the locality memo every script property read uses, and reads
	// get several times slower with nothing failing.
	CHECK_FALSE(store.ComponentMutationEscaped(engine::ecs::Components::Of<engine::ecs::Hierarchy>()));
	CHECK_FALSE(store.ComponentMutationEscaped(engine::ecs::Components::Of<engine::ecs::InstanceClass>()));
}

TEST_CASE("world cameras stay local to their authority", "[scene][services][camera]") {
	services_test::Ready();
	Store first("services.camera.first");
	Store second("services.camera.second");
	const Entity workspace = InstallServices(first);
	InstallServices(second);
	const Entity camera = engine::scene::WorldCameraOf(first);
	const Entity other = engine::scene::WorldCameraOf(second);
	REQUIRE(camera != NULL_ENTITY);
	REQUIRE(other != NULL_ENTITY);
	first.GetMutable<engine::scene::Camera>(camera)->FieldOfViewRadians = 0.6f;
	CHECK(second.Get<engine::scene::Camera>(other)->FieldOfViewRadians != 0.6f);
	CHECK(first.ParentOf(camera) == workspace);
	CHECK_FALSE(engine::scene::VisibleToClients(first, camera));

	const Entity child = first.CreateInstance(engine::scene::PartClass(), "CameraChild");
	REQUIRE(first.SetParent(child, camera));
	CHECK_FALSE(engine::scene::VisibleToClients(first, child));
	const std::array entities{workspace, camera, child};
	const auto accepted = services_test::SelectWithScalarParity(first, NULL_ENTITY, entities);
	CHECK(accepted[0] == 1);
	CHECK(accepted[1] == 0);
	CHECK(accepted[2] == 0);
}

TEST_CASE(
	"reinstalling services keeps a cleared current camera and replaces a destroyed one",
	"[scene][services][camera]"
) {
	services_test::Ready();
	Store store("services.camera.reinstall");
	const Entity workspace = InstallServices(store);
	const Entity camera = engine::scene::WorldCameraOf(store);
	REQUIRE(camera != NULL_ENTITY);

	// Cleared on purpose is a choice the install respects.
	REQUIRE(store.SetProperty(workspace, Name("CurrentCamera"), &NULL_ENTITY, sizeof(Entity)));
	REQUIRE(store.Resource<engine::scene::ActiveCamera>()->Entity == NULL_ENTITY);
	InstallServices(store);
	CHECK(engine::scene::WorldCameraOf(store) == camera);
	CHECK(store.Resource<engine::scene::ActiveCamera>()->Entity == NULL_ENTITY);

	// A destroyed selection is not, so the world camera stands in.
	const Entity selected = store.CreateInstance(engine::scene::CameraClass(), "OtherCamera");
	REQUIRE(selected != NULL_ENTITY);
	REQUIRE(store.SetParent(selected, workspace));
	REQUIRE(store.SetProperty(workspace, Name("CurrentCamera"), &selected, sizeof(selected)));
	store.DestroyInstance(selected);
	REQUIRE_FALSE(store.Alive(selected));
	InstallServices(store);
	CHECK(store.Resource<engine::scene::ActiveCamera>()->Entity == camera);
}

TEST_CASE("a service carries its scope and Lighting carries more", "[scene][services]") {
	services_test::Ready();
	CHECK(ServiceComponent{}.Scope == ServiceScope::Shared);

	Store store("services.components");
	InstallServices(store);

	// **The shared component is what makes "is this a fixture" a query.** Nine
	// class-name comparisons at each call site is the version that drifts the
	// first time a tenth service is added.
	const Entity storage = store.FindFirstRoot("ServerStorage");
	REQUIRE(storage != NULL_ENTITY);

	const ServiceComponent *service = store.Get<ServiceComponent>(storage);
	REQUIRE(service != nullptr);
	CHECK(service->Scope == ServiceScope::Server);
	CHECK(service->Fixture);

	const Entity replicated = store.FindFirstRoot("ReplicatedStorage");
	REQUIRE(store.Get<ServiceComponent>(replicated) != nullptr);
	CHECK(store.Get<ServiceComponent>(replicated)->Scope == ServiceScope::Shared);

	CHECK(store.Get<ServiceComponent>(store.FindFirstRoot("StarterGui"))->Scope == ServiceScope::Client);
	CHECK(
		store.Get<ServiceComponent>(store.FindFirstRoot("ChangeHistoryService"))->Scope ==
		ServiceScope::Client
	);

	// Lighting alone carries solar and ambient settings on its second component.
	const Entity lighting = store.FindFirstRoot("Lighting");
	REQUIRE(lighting != NULL_ENTITY);
	const LightingServiceComponent *lightingState = store.Get<LightingServiceComponent>(lighting);
	REQUIRE(lightingState != nullptr);
	CHECK(lightingState->Ambient == engine::core::Color3{0.078f, 0.078f, 0.078f});
	CHECK(lightingState->OutdoorAmbient == engine::core::Color3{0.058f, 0.058f, 0.058f});
	CHECK(lightingState->Brightness == 0.440f);
	CHECK(lightingState->ClockTime == 14.0f);
	CHECK(store.Get<LightingServiceComponent>(storage) == nullptr);

	// The scope reads back as a word through the property surface, which is
	// what a script and a properties panel both see.
	Name scope;
	REQUIRE(store.GetProperty(storage, Name("Scope"), &scope, sizeof(scope)));
	CHECK(scope == Name("Server"));

	const Name shared("Shared");
	REQUIRE(store.SetProperty(storage, Name("Scope"), &shared, sizeof(shared)));
	CHECK(store.Get<ServiceComponent>(storage)->Scope == ServiceScope::Shared);
	InstallServices(store);
	CHECK(store.Get<ServiceComponent>(storage)->Scope == ServiceScope::Shared);
}

TEST_CASE("fixture identity is read-only and Lighting inputs are bounded", "[scene][services]") {
	services_test::Ready();

	Store store("services.properties");
	InstallServices(store);

	const Entity storage = store.FindFirstRoot("ServerStorage");
	const Entity lighting = store.FindFirstRoot("Lighting");
	REQUIRE(storage != NULL_ENTITY);
	REQUIRE(lighting != NULL_ENTITY);

	bool fixture = false;
	REQUIRE(store.GetProperty(storage, Name("Fixture"), &fixture, sizeof(fixture)));
	CHECK(fixture);
	fixture = false;
	CHECK_FALSE(store.SetProperty(storage, Name("Fixture"), &fixture, sizeof(fixture)));
	CHECK(store.Get<ServiceComponent>(storage)->Fixture);

	const float negativeBrightness = -4.0f;
	const float lateClock = 31.0f;
	const float impossibleLatitude = 120.0f;
	REQUIRE(store.SetProperty(lighting, Name("Brightness"), &negativeBrightness, sizeof(float)));
	REQUIRE(store.SetProperty(lighting, Name("ClockTime"), &lateClock, sizeof(float)));
	REQUIRE(store.SetProperty(lighting, Name("GeographicLatitude"), &impossibleLatitude, sizeof(float)));

	const LightingServiceComponent *state = store.Get<LightingServiceComponent>(lighting);
	REQUIRE(state != nullptr);
	CHECK(state->Brightness == 0.0f);
	CHECK(state->ClockTime == 24.0f);
	CHECK(state->GeographicLatitude == 90.0f);

	const uint32_t everyBit = UINT32_MAX;
	const uint32_t post = engine::scene::FeatureBit(engine::scene::RenderFeature::PostProcessing);
	REQUIRE(store.SetProperty(lighting, Name("RenderFeatureEnableMask"), &everyBit, sizeof(everyBit)));
	REQUIRE(store.SetProperty(lighting, Name("RenderFeatureDisableMask"), &post, sizeof(post)));
	CHECK(state->RenderFeatures.Enable == engine::scene::ALL_RENDER_FEATURES);
	CHECK(state->RenderFeatures.Disable == post);

	// Ambient occlusion quality is chosen by name, and an unknown name is
	// refused.
	Name quality;
	REQUIRE(store.GetProperty(lighting, Name("AmbientOcclusionQuality"), &quality, sizeof(quality)));
	CHECK(quality == Name("Full"));
	CHECK_FALSE(engine::scene::LightingOf(store).HalfResolutionAmbientOcclusion);
	const Name half("Half");
	REQUIRE(store.SetProperty(lighting, Name("AmbientOcclusionQuality"), &half, sizeof(half)));
	REQUIRE(store.GetProperty(lighting, Name("AmbientOcclusionQuality"), &quality, sizeof(quality)));
	CHECK(quality == half);
	CHECK(engine::scene::LightingOf(store).HalfResolutionAmbientOcclusion);
	const Name unknown("Quarter");
	CHECK_FALSE(store.SetProperty(lighting, Name("AmbientOcclusionQuality"), &unknown, sizeof(unknown)));
	CHECK(engine::scene::LightingOf(store).HalfResolutionAmbientOcclusion);

	// How finely and how far the sun's shade is drawn: off until a world asks, and in range.
	CHECK(engine::scene::LightingOf(store).SunShadows == engine::scene::SunShadowSettings{});
	const auto shade = [&](const char *name, float value) {
		return store.SetProperty(lighting, Name(name), &value, sizeof(value));
	};
	REQUIRE(shade("ContactShadowLength", 0.4f));
	REQUIRE(shade("MicroShadows", 3.0f));
	REQUIRE(shade("ShadowDistance", 1.0e9f));
	REQUIRE(shade("FineShadowDistance", 0.5f));
	CHECK_FALSE(shade("ShadowDistance", std::numeric_limits<float>::quiet_NaN()));
	CHECK(
		engine::scene::LightingOf(store).SunShadows ==
		engine::scene::SunShadowSettings{
			0.4f, 1.0f, engine::scene::MAXIMUM_SHADOW_DISTANCE, engine::scene::MINIMUM_FINE_SHADOW_DISTANCE
		}
	);
	float metres = 0.0f;
	REQUIRE(store.GetProperty(lighting, Name("ShadowDistance"), &metres, sizeof(metres)));
	CHECK(metres == engine::scene::MAXIMUM_SHADOW_DISTANCE);
	REQUIRE(shade("FineShadowDistance", -3.0f));
	CHECK(engine::scene::LightingOf(store).SunShadows.FineDistance == 0.0f);

	// The sun is white until it is given a colour, which multiplies its brightness.
	const float bright = 2.0f, noon = 12.0f, equator = 0.0f;
	REQUIRE(store.SetProperty(lighting, Name("Brightness"), &bright, sizeof(bright)));
	REQUIRE(store.SetProperty(lighting, Name("ClockTime"), &noon, sizeof(noon)));
	REQUIRE(store.SetProperty(lighting, Name("GeographicLatitude"), &equator, sizeof(equator)));
	const auto sun = [&] { return engine::scene::LightingOf(store).Direct; };
	CHECK(sun().R == Catch::Approx(2.0f));
	CHECK(sun().B == Catch::Approx(2.0f));
	const auto tint = [&](engine::core::Color3 color) {
		return store.SetProperty(lighting, Name("SunColor"), &color, sizeof(color));
	};
	REQUIRE(tint({1.0f, 0.7f, -4.0f}));
	CHECK(sun().R == Catch::Approx(2.0f));
	CHECK(sun().G == Catch::Approx(1.4f));
	CHECK(sun().B == 0.0f);
	CHECK_FALSE(tint({std::numeric_limits<float>::quiet_NaN(), 1.0f, 1.0f}));
	engine::core::Color3 shown;
	REQUIRE(store.GetProperty(lighting, Name("SunColor"), &shown, sizeof(shown)));
	CHECK(shown == engine::core::Color3{1.0f, 0.7f, 0.0f});
}

TEST_CASE("a server-scoped service and everything under it is hidden from clients", "[scene][services]") {
	// The rule that keeps a game's server scripts and unreleased content off
	// every client; `replication::Authority::Interest` is where a host hangs it.
	services_test::Ready();

	Store store("services.scope");
	REQUIRE(InstallServices(store) != NULL_ENTITY);
	(void)engine::scene::SyncReplicate(store);

	const Entity serverStorage = store.FindFirstRoot("ServerStorage");
	const Entity serverScripts = store.FindFirstRoot("ServerScriptService");
	const Entity replicated = store.FindFirstRoot("ReplicatedStorage");
	const Entity workspace = WorkspaceOf(store);

	REQUIRE(serverStorage != NULL_ENTITY);
	REQUIRE(serverScripts != NULL_ENTITY);
	REQUIRE(replicated != NULL_ENTITY);

	CHECK_FALSE(engine::scene::VisibleToClients(store, serverStorage));
	CHECK_FALSE(engine::scene::VisibleToClients(store, serverScripts));
	CHECK(engine::scene::VisibleToClients(store, replicated));
	CHECK(engine::scene::VisibleToClients(store, workspace));

	// **Containment decides, and a reparent moves the answer.** The same
	// instance moved from one service to another changes answer with nothing
	// else edited, once the sync has placed it.
	const Entity secret = store.CreateInstance(Classes::Find(Name("Part")), "Secret");
	REQUIRE(secret != NULL_ENTITY);

	store.SetParent(secret, serverStorage);
	(void)engine::scene::SyncReplicate(store);
	CHECK_FALSE(store.Has<engine::ecs::Replicate>(secret));
	CHECK_FALSE(engine::scene::VisibleToClients(store, secret));

	store.SetParent(secret, workspace);
	(void)engine::scene::SyncReplicate(store);
	CHECK(store.Has<engine::ecs::Replicate>(secret));
	CHECK(engine::scene::VisibleToClients(store, secret));

	// A sync that finds nothing to change changes nothing.
	CHECK(engine::scene::SyncReplicate(store) == 0);

	// An orphan a script has not parented yet reads as Shared, which looks
	// backwards: calling it Server would hide it, and a client that skipped it
	// would still miss it once parented into Workspace, since nothing changed
	// on the row. It is not replicated until it is somewhere.
	const Entity loose = store.CreateInstance(Classes::Find(Name("Part")), "Loose");
	REQUIRE(loose != NULL_ENTITY);
	CHECK(engine::scene::ScopeOfInstance(store, loose) == ServiceScope::Shared);
	CHECK_FALSE(engine::scene::VisibleToClients(store, loose));
}

TEST_CASE("Replicates false keeps an instance and its subtree on the server", "[scene][services]") {
	services_test::Ready();

	Store store("services.replicates");
	const Entity workspace = InstallServices(store);
	const Entity serverStorage = store.FindFirstRoot("ServerStorage");
	const auto folder = Classes::Find(Name("Folder"));
	const Entity model = store.CreateInstance(folder, "Model");
	const Entity inner = store.CreateInstance(folder, "Inner");
	REQUIRE(store.SetParent(model, workspace));
	REQUIRE(store.SetParent(inner, model));
	(void)engine::scene::SyncReplicate(store);
	CHECK(engine::scene::VisibleToClients(store, inner));

	// Through the property a script or the properties panel writes.
	const engine::ecs::PropertyDescriptor *replicates = nullptr;
	for (const auto &property : Classes::Describe(store.ClassOf(model)).Properties)
		if (property.Name == Name("Replicates")) replicates = &property;
	REQUIRE(replicates != nullptr);
	bool value = true;
	REQUIRE(replicates->Get(store, model, &value));
	CHECK(value);
	value = false;
	REQUIRE(replicates->Set(store, model, &value));
	value = true;
	REQUIRE(replicates->Get(store, model, &value));
	CHECK_FALSE(value);

	CHECK_FALSE(engine::scene::VisibleToClients(store, model));
	CHECK_FALSE(engine::scene::VisibleToClients(store, inner));
	std::vector<engine::scene::ClientVisibilityException> rows;
	engine::scene::CollectClientVisibilityExceptions(store, rows);
	CHECK(services_test::VisibilityException(rows, inner) != nullptr);
	const std::array instances{model, inner};
	const auto accepted = services_test::SelectWithScalarParity(store, NULL_ENTITY, instances);
	CHECK(accepted[0] == 0);
	CHECK(accepted[1] == 0);

	// The author's answer survives a trip through somewhere that does not
	// replicate, so moving it back does not publish it.
	REQUIRE(store.SetParent(model, serverStorage));
	(void)engine::scene::SyncReplicate(store);
	REQUIRE(store.Has<engine::ecs::Replicate>(model));
	CHECK_FALSE(store.Has<engine::ecs::Replicate>(inner));
	REQUIRE(store.SetParent(model, workspace));
	(void)engine::scene::SyncReplicate(store);
	CHECK_FALSE(engine::scene::VisibleToClients(store, inner));

	value = true;
	REQUIRE(replicates->Set(store, model, &value));
	CHECK(engine::scene::VisibleToClients(store, model));
	CHECK(engine::scene::VisibleToClients(store, inner));
}

// `ReplicateDescendants` false shows the instance and hides everything under
// it, through the same row presence `Replicates` and the services use, so the
// host's interest predicate and its cache see a toggle as a subtree moving.
TEST_CASE("ReplicateDescendants false keeps a subtree on the server", "[scene][services]") {
	services_test::Ready();

	Store store("services.replicate-descendants");
	const Entity workspace = InstallServices(store);
	const Entity serverStorage = store.FindFirstRoot("ServerStorage");
	engine::scene::ClientVisibilityCache::Observe(store);
	const auto folder = Classes::Find(Name("Folder"));
	const Entity gate = store.CreateInstance(folder, "Gate");
	const Entity inner = store.CreateInstance(folder, "Inner");
	const Entity deep = store.CreateInstance(folder, "Deep");
	const Entity loose = store.CreateInstance(folder, "Loose");
	REQUIRE(store.SetParent(gate, workspace));
	REQUIRE(store.SetParent(inner, gate));
	REQUIRE(store.SetParent(deep, inner));
	REQUIRE(store.SetParent(loose, workspace));

	const engine::ecs::PropertyDescriptor *descendants = nullptr;
	for (const auto &property : Classes::Describe(store.ClassOf(gate)).Properties)
		if (property.Name == Name("ReplicateDescendants")) descendants = &property;
	REQUIRE(descendants != nullptr);
	const auto write = [&](Entity instance, bool wanted) {
		REQUIRE(descendants->Set(store, instance, &wanted));
		bool read = !wanted;
		REQUIRE(descendants->Get(store, instance, &read));
		CHECK(read == wanted);
	};

	// Every answer below is checked three ways: the single-instance rule, the
	// batch (which `SelectWithScalarParity` holds to the first) and the cache.
	const std::array instances{gate, inner, deep, loose};
	engine::scene::ClientVisibilityCache cache;
	const auto shown = [&](std::array<uint8_t, 4> expected) {
		const auto batch = services_test::SelectWithScalarParity(store, NULL_ENTITY, instances);
		std::array<uint8_t, 4> cached{};
		cache.Select(store, NULL_ENTITY, instances, cached);
		for (size_t index = 0; index < instances.size(); index++) {
			INFO("instance " << index);
			CHECK(batch[index] == expected[index]);
			CHECK(cached[index] == expected[index]);
		}
	};
	shown({1, 1, 1, 1});

	// Off: the instance stays, its whole subtree goes.
	write(gate, false);
	shown({1, 0, 0, 1});
	CHECK_FALSE(store.Has<engine::ecs::Replicate>(inner));
	CHECK_FALSE(store.Has<engine::ecs::Replicate>(deep));
	std::vector<engine::scene::ClientVisibilityException> rows;
	engine::scene::CollectClientVisibilityExceptions(store, rows);
	CHECK(services_test::VisibilityException(rows, gate) == nullptr);
	CHECK(services_test::VisibilityException(rows, inner) != nullptr);
	CHECK(services_test::VisibilityException(rows, deep) != nullptr);

	// The nearest withholding ancestor wins: a descendant's own defaults, or
	// its own switch, cannot put its subtree back.
	write(inner, true);
	shown({1, 0, 0, 1});
	write(inner, false);
	shown({1, 0, 0, 1});
	write(inner, true);

	// Reparenting into a withheld subtree hides; out of it shows again.
	REQUIRE(store.SetParent(loose, gate));
	shown({1, 0, 0, 0});
	REQUIRE(store.SetParent(deep, workspace));
	shown({1, 0, 1, 0});
	REQUIRE(store.SetParent(deep, inner));
	REQUIRE(store.SetParent(loose, workspace));
	shown({1, 0, 0, 1});

	// The author's answer survives a trip through somewhere that does not
	// replicate, so moving the instance back does not publish its subtree.
	REQUIRE(store.SetParent(gate, serverStorage));
	shown({0, 0, 0, 1});
	REQUIRE(store.SetParent(gate, workspace));
	shown({1, 0, 0, 1});

	// `Replicates` false on the instance still hides the instance too.
	bool replicates = false;
	for (const auto &property : Classes::Describe(store.ClassOf(gate)).Properties)
		if (property.Name == Name("Replicates")) REQUIRE(property.Set(store, gate, &replicates));
	shown({0, 0, 0, 1});
	replicates = true;
	for (const auto &property : Classes::Describe(store.ClassOf(gate)).Properties)
		if (property.Name == Name("Replicates")) REQUIRE(property.Set(store, gate, &replicates));

	// On again: the subtree is shown.
	write(gate, true);
	shown({1, 1, 1, 1});
	CHECK(engine::scene::SyncReplicate(store) == 0);
}

TEST_CASE("an unscoped visibility survey clears restrictions and reuses capacity", "[scene][services]") {
	services_test::Ready();
	Store store("services.visibility-unscoped");
	const Entity loose = store.CreateInstance(Classes::Find(Name("Folder")), "Loose");
	store.Set(loose, engine::ecs::ClientLocal{});
	std::vector<engine::scene::ClientVisibilityException> rows;
	rows.reserve(64);
	const size_t capacity = rows.capacity();
	rows.push_back({loose.Id, engine::scene::ClientVisibilityExceptionKind::Hidden, {}});
	CHECK_FALSE(engine::scene::VisibleToClients(store, loose));
	engine::scene::CollectClientVisibilityExceptions(store, rows);
	CHECK(rows.empty());
	CHECK(rows.capacity() == capacity);

	store.Set(loose, ServiceComponent{});
	engine::scene::CollectClientVisibilityExceptions(store, rows);
	REQUIRE(rows.size() == 1);
	CHECK(rows[0].EntityId == loose.Id);
	store.Remove<ServiceComponent>(loose);
	engine::scene::CollectClientVisibilityExceptions(store, rows);
	CHECK(rows.empty());
	CHECK(rows.capacity() == capacity);
}

TEST_CASE("visibility surveys use exact service classes and fresh nearest scopes", "[scene][services]") {
	services_test::Ready();
	Store store("services.visibility-scopes");
	std::vector<Entity> services;
	for (const char *name :
		 {"Workspace",
		  "Lighting",
		  "ReplicatedFirst",
		  "ReplicatedStorage",
		  "StarterGui",
		  "StarterPack",
		  "Players",
		  "Teams",
		  "StarterPlayerScripts",
		  "StarterCharacterScripts",
		  "SoundService"}) {
		const Entity service = store.CreateInstance(Classes::Find(Name(name)), name);
		REQUIRE(service != NULL_ENTITY);
		store.Set(service, ServiceComponent{ServiceScope::Shared, false});
		services.push_back(service);
	}
	std::vector<engine::scene::ClientVisibilityException> rows;
	engine::scene::CollectClientVisibilityExceptions(store, rows);
	for (const Entity service : services) {
		CHECK(engine::scene::VisibleToClients(store, service));
		CHECK(services_test::VisibilityException(rows, service) == nullptr);
	}

	const Entity outer = services[0];
	const Entity nearest = services[3];
	const Entity child = store.CreateInstance(Classes::Find(Name("Folder")), "Child");
	REQUIRE(store.SetParent(nearest, outer));
	REQUIRE(store.SetParent(child, nearest));
	store.Set(outer, ServiceComponent{ServiceScope::Server, false});
	engine::scene::CollectClientVisibilityExceptions(store, rows);
	CHECK(engine::scene::VisibleToClients(store, child));
	CHECK(services_test::VisibilityException(rows, child) == nullptr);
	store.Set(nearest, ServiceComponent{ServiceScope::Server, false});
	engine::scene::CollectClientVisibilityExceptions(store, rows);
	CHECK_FALSE(engine::scene::VisibleToClients(store, child));
	REQUIRE(services_test::VisibilityException(rows, child) != nullptr);
	CHECK(
		services_test::VisibilityException(rows, child)->Kind ==
		engine::scene::ClientVisibilityExceptionKind::Hidden
	);
	store.Set(nearest, ServiceComponent{ServiceScope::Client, false});
	engine::scene::CollectClientVisibilityExceptions(store, rows);
	CHECK(engine::scene::VisibleToClients(store, child));
	CHECK(services_test::VisibilityException(rows, child) == nullptr);

	const auto subclass =
		Classes::Register("VisibilityWorkspaceSubclass", Classes::Find(Name("Workspace")), {});
	const Entity other = store.CreateInstance(subclass, "OtherService");
	store.Set(other, ServiceComponent{ServiceScope::Shared, false});
	REQUIRE(store.SetParent(child, other));
	engine::scene::CollectClientVisibilityExceptions(store, rows);
	CHECK_FALSE(engine::scene::VisibleToClients(store, child));
	REQUIRE(services_test::VisibilityException(rows, child) != nullptr);
	REQUIRE(store.SetParent(child, NULL_ENTITY));
	engine::scene::CollectClientVisibilityExceptions(store, rows);
	CHECK_FALSE(engine::scene::VisibleToClients(store, child));
	REQUIRE(services_test::VisibilityException(rows, child) != nullptr);
}

TEST_CASE("visibility surveys refresh raw markers and exact runtime-local ancestry", "[scene][services]") {
	services_test::Ready();
	Store store("services.visibility-local");
	const Entity workspace = InstallServices(store);
	const Entity child = store.CreateInstance(Classes::Find(Name("Folder")), "Child");
	REQUIRE(store.SetParent(child, workspace));
	std::vector<engine::scene::ClientVisibilityException> rows;
	const auto checkChild = [&](bool visible) {
		engine::scene::CollectClientVisibilityExceptions(store, rows);
		CHECK(engine::scene::VisibleToClients(store, child) == visible);
		CHECK((services_test::VisibilityException(rows, child) == nullptr) == visible);
		const std::array instances{child};
		CHECK(services_test::SelectWithScalarParity(store, NULL_ENTITY, instances)[0] == visible);
	};
	checkChild(true);

	const Entity raw = store.Create();
	store.Set(raw, engine::ecs::Hierarchy{});
	store.Set(raw, engine::ecs::ClientLocal{});
	REQUIRE_FALSE(store.Has<engine::ecs::InstanceClass>(raw));
	REQUIRE(store.SetParent(raw, workspace));
	REQUIRE(store.SetParent(child, raw));
	checkChild(false);
	store.Remove<engine::ecs::ClientLocal>(raw);
	checkChild(true);
	REQUIRE(store.SetParent(child, workspace));
	store.Destroy(raw);
	checkChild(true);

	const Entity camera = store.CreatePredictedInstance(engine::scene::CameraClass(), "BareCamera");
	REQUIRE(camera != NULL_ENTITY);
	REQUIRE_FALSE(store.Has<engine::ecs::ClientLocal>(camera));
	REQUIRE(store.SetParent(camera, workspace));
	REQUIRE(store.SetParent(child, camera));
	checkChild(false);
	REQUIRE(store.SetParent(child, workspace));
	checkChild(true);
	store.DestroyInstance(camera);
	checkChild(true);
	const auto cameraSubclass =
		Classes::Register("VisibilityCameraSubclass", engine::scene::CameraClass(), {});
	REQUIRE_FALSE(Classes::Describe(cameraSubclass).RuntimeLocal);
	const Entity derivedCamera = store.CreatePredictedInstance(cameraSubclass, "DerivedCamera");
	REQUIRE(derivedCamera != NULL_ENTITY);
	REQUIRE_FALSE(store.Has<engine::ecs::ClientLocal>(derivedCamera));
	REQUIRE(store.SetParent(derivedCamera, workspace));
	REQUIRE(store.SetParent(child, derivedCamera));
	checkChild(true);
	REQUIRE(store.SetParent(child, workspace));
	store.DestroyInstance(derivedCamera);

	const auto changingClass =
		Classes::Register("VisibilityChangingLocality", Classes::Find(Name("Folder")), {});
	const Entity changing = store.CreateInstance(changingClass, "Changing");
	REQUIRE(store.SetParent(changing, workspace));
	REQUIRE(store.SetParent(child, changing));
	checkChild(true);
	Classes::SetRuntimeLocal(changingClass, true);
	checkChild(false);
	Classes::SetRuntimeLocal(changingClass, false);
	checkChild(true);
	store.DestroyInstance(changing);
	engine::scene::CollectClientVisibilityExceptions(store, rows);
	CHECK(services_test::VisibilityException(rows, changing) == nullptr);
	CHECK(services_test::VisibilityException(rows, child) == nullptr);
}

TEST_CASE("batched player visibility preserves scopes and private ownership", "[scene][services]") {
	services_test::Ready();
	Store store("services.visibility-batch");
	const Entity workspace = InstallServices(store);
	const Entity mine = engine::scene::AddPlayer(store, "Mine");
	const Entity theirs = engine::scene::AddPlayer(store, "Theirs");
	REQUIRE(mine != NULL_ENTITY);
	REQUIRE(theirs != NULL_ENTITY);
	const auto folder = Classes::Find(Name("Folder"));
	const Entity ordinary = store.CreateInstance(folder, "PublicChild");
	REQUIRE(store.SetParent(ordinary, theirs));
	const std::array publicRows{workspace, mine, theirs, ordinary};
	for (const Entity viewer : {mine, theirs, NULL_ENTITY}) {
		const auto accepted = services_test::SelectWithScalarParity(store, viewer, publicRows);
		CHECK(std::all_of(accepted.begin(), accepted.end(), [](uint8_t value) { return value == 1; }));
	}

	for (const std::string_view name :
		 {engine::scene::PLAYER_GUI_NAME,
		  engine::scene::PLAYER_SCRIPTS_NAME,
		  engine::scene::BACKPACK_NAME,
		  engine::scene::STARTER_GEAR_NAME}) {
		const Entity container = store.FindFirstChild(theirs, name);
		REQUIRE(container != NULL_ENTITY);
		const Entity child = store.CreateInstance(folder, "PrivateChild");
		REQUIRE(store.SetParent(child, container));
		const std::array privateRows{container, child};
		for (const Entity viewer : {mine, theirs, NULL_ENTITY}) {
			const auto accepted = services_test::SelectWithScalarParity(store, viewer, privateRows);
			CHECK(accepted[0] == (viewer == theirs));
			CHECK(accepted[1] == (viewer == theirs));
		}
		REQUIRE(store.SetInstanceName(container, "PublicContainer"));
		CHECK(services_test::SelectWithScalarParity(store, mine, privateRows)[1] == 1);
		REQUIRE(store.SetInstanceName(container, name));
		REQUIRE(store.SetParent(child, ordinary));
		CHECK(services_test::SelectWithScalarParity(store, mine, privateRows)[1] == 1);
		REQUIRE(store.SetParent(child, container));
		CHECK(services_test::SelectWithScalarParity(store, mine, privateRows)[1] == 0);
	}

	const Entity child = store.CreateInstance(folder, "ScopedChild");
	for (const char *name :
		 {"Workspace",
		  "Lighting",
		  "ReplicatedFirst",
		  "ReplicatedStorage",
		  "StarterGui",
		  "StarterPack",
		  "Players",
		  "Teams",
		  "StarterPlayerScripts",
		  "StarterCharacterScripts",
		  "SoundService"}) {
		const Entity service = store.CreateInstance(Classes::Find(Name(name)), name);
		store.Set(service, ServiceComponent{ServiceScope::Shared, false});
		REQUIRE(store.SetParent(service, workspace));
		REQUIRE(store.SetParent(child, service));
		const std::array instances{service, child};
		for (const auto scope : {ServiceScope::Shared, ServiceScope::Server, ServiceScope::Client}) {
			store.Set(service, ServiceComponent{scope, false});
			const auto accepted = services_test::SelectWithScalarParity(store, mine, instances);
			CHECK(accepted[0] == (scope != ServiceScope::Server));
			CHECK(accepted[1] == (scope != ServiceScope::Server));
		}
	}
	const auto subclass = Classes::Register("BatchWorkspaceSubclass", Classes::Find(Name("Workspace")), {});
	const Entity other = store.CreateInstance(subclass, "OtherService");
	store.Set(other, ServiceComponent{ServiceScope::Shared, false});
	REQUIRE(store.SetParent(child, other));
	std::array instances{other, child};
	CHECK(services_test::SelectWithScalarParity(store, mine, instances)[1] == 0);
	REQUIRE(store.SetParent(child, NULL_ENTITY));
	CHECK(services_test::SelectWithScalarParity(store, mine, instances)[1] == 0);
	store.DestroyInstance(child);
	instances = {NULL_ENTITY, child};
	const auto accepted = services_test::SelectWithScalarParity(store, mine, instances);
	CHECK(accepted[0] == 0);
	CHECK(accepted[1] == 0);

	// An output span of the wrong length is cleared rather than half written.
	std::array<uint8_t, 2> mismatched{0xff, 0xff};
	const std::array single{workspace};
	engine::scene::SelectVisibleToPlayer(store, NULL_ENTITY, single, mismatched);
	CHECK(mismatched == std::array<uint8_t, 2>{0, 0});
	mismatched.fill(0xff);
	engine::scene::SelectVisibleToPlayer(store, NULL_ENTITY, {}, mismatched);
	CHECK(mismatched == std::array<uint8_t, 2>{0, 0});
	engine::scene::SelectVisibleToPlayer(store, NULL_ENTITY, single, {});
	engine::scene::SelectVisibleToPlayer(store, NULL_ENTITY, {}, {});
}

TEST_CASE("the client visibility cache reuses an answer only while the tree holds", "[scene][services]") {
	services_test::Ready();
	Store store("services.visibility-cache");
	const Entity workspace = InstallServices(store);
	const Entity server = store.FindFirstRoot("ServerStorage");
	const Entity part = store.CreateInstance(Classes::Find(Name("Folder")), "Moved");
	REQUIRE(store.SetParent(part, workspace));
	const std::array instances{part};
	std::array<uint8_t, 1> accepted{};

	// Unobserved inputs could change without a version moving, so nothing is cached.
	engine::scene::ClientVisibilityCache cache;
	cache.Select(store, NULL_ENTITY, instances, accepted);
	cache.Select(store, NULL_ENTITY, instances, accepted);
	CHECK_FALSE(cache.Reused());

	engine::scene::ClientVisibilityCache::Observe(store);
	(void)engine::scene::SyncReplicate(store);
	cache.Select(store, NULL_ENTITY, instances, accepted);
	CHECK(accepted[0] == 1);
	cache.Select(store, NULL_ENTITY, instances, accepted);
	CHECK(cache.Reused());
	CHECK(accepted[0] == 1);

	REQUIRE(store.SetParent(part, server));
	(void)engine::scene::SyncReplicate(store);
	cache.Select(store, NULL_ENTITY, instances, accepted);
	CHECK_FALSE(cache.Reused());
	CHECK(accepted[0] == 0);
}

// The cache answers a changed tree by selecting only new and written rows.
// Each step must agree with a full selection, including a moved subtree whose
// children were not written themselves.
TEST_CASE("the client visibility cache updates a changed tree in place", "[scene][services]") {
	services_test::Ready();
	Store store("services.visibility-incremental");
	const Entity workspace = InstallServices(store);
	const Entity server = store.FindFirstRoot("ServerStorage");
	engine::scene::ClientVisibilityCache::Observe(store);
	const engine::ecs::ClassId folder = Classes::Find(Name("Folder"));
	std::vector<Entity> made;
	for (int index = 0; index < 8; index++) {
		made.push_back(store.CreateInstance(folder, "Item"));
		REQUIRE(store.SetParent(made.back(), workspace));
	}
	const Entity group = store.CreateInstance(folder, "Group");
	REQUIRE(store.SetParent(group, workspace));
	const Entity inner = store.CreateInstance(folder, "Inner");
	REQUIRE(store.SetParent(inner, group));

	engine::scene::ClientVisibilityCache cache;
	const auto check = [&] {
		std::vector<Entity> instances;
		store.EachEntity([&](Entity entity) {
			if (store.Alive(entity)) instances.push_back(entity);
		});
		std::sort(instances.begin(), instances.end(), [](Entity a, Entity b) { return a.Id < b.Id; });
		std::vector<uint8_t> cached(instances.size()), full(instances.size());
		(void)engine::scene::SyncReplicate(store);
		cache.Select(store, NULL_ENTITY, instances, cached);
		engine::scene::SelectVisibleToPlayer(store, NULL_ENTITY, instances, full);
		CHECK(cached == full);
	};
	check();
	store.ClearChanges();

	// New rows, a destroyed row and a row moved out of sight.
	made.push_back(store.CreateInstance(folder, "Late"));
	REQUIRE(store.SetParent(made.back(), workspace));
	store.DestroyInstance(made[0]);
	REQUIRE(store.SetParent(made[1], server));
	check();

	// A subtree moved out of sight: only its root was written.
	REQUIRE(store.SetParent(group, server));
	check();
	store.ClearChanges();
	REQUIRE(store.SetParent(group, workspace));
	check();

	// A subtree withheld and shown again: only its root's `Replicate` changed.
	const auto set = [&](const char *property, bool value) {
		for (const auto &described : Classes::Describe(store.ClassOf(group)).Properties)
			if (described.Name == Name(property)) REQUIRE(described.Set(store, group, &value));
	};
	store.ClearChanges();
	set("ReplicateDescendants", false);
	check();
	store.ClearChanges();
	set("ReplicateDescendants", true);
	check();
	store.ClearChanges();
	set("Replicates", false);
	check();
	set("Replicates", true);
	check();
}

TEST_CASE(
	"visibility restrictions preserve player privacy and sort complete entity ids", "[scene][services]"
) {
	services_test::Ready();
	Store store("services.visibility-owners");
	const Entity workspace = InstallServices(store);
	const Entity player = engine::scene::AddPlayer(store, "Owner");
	const Entity otherPlayer = engine::scene::AddPlayer(store, "Other");
	REQUIRE(player != NULL_ENTITY);
	REQUIRE(otherPlayer != NULL_ENTITY);
	const Entity publicPart = store.CreateInstance(Classes::Find(Name("Folder")), "Public");
	const Entity playerPart = store.CreateInstance(Classes::Find(Name("Folder")), "PlayerChild");
	REQUIRE(store.SetParent(publicPart, workspace));
	REQUIRE(store.SetParent(playerPart, player));
	const Entity high{(uint64_t{7} << 32) | 400};
	const Entity low{(uint64_t{1} << 32) | 500};
	REQUIRE(store.CreateAt(high));
	REQUIRE(store.CreateAt(low));
	store.Set(high, engine::ecs::ClientLocal{});
	store.Set(low, engine::ecs::ClientLocal{});
	std::vector<engine::scene::ClientVisibilityException> rows;
	engine::scene::CollectClientVisibilityExceptions(store, rows);
	CHECK(std::is_sorted(rows.begin(), rows.end(), [](const auto &left, const auto &right) {
		return left.EntityId < right.EntityId;
	}));
	REQUIRE(services_test::VisibilityException(rows, high) != nullptr);
	REQUIRE(services_test::VisibilityException(rows, low) != nullptr);
	CHECK(rows.back().EntityId == high.Id);
	CHECK(services_test::VisibilityException(rows, publicPart) == nullptr);
	CHECK(services_test::VisibilityException(rows, player) == nullptr);
	CHECK(services_test::VisibilityException(rows, otherPlayer) == nullptr);
	const auto *required = services_test::VisibilityException(rows, playerPart);
	REQUIRE(required != nullptr);
	CHECK(required->Kind == engine::scene::ClientVisibilityExceptionKind::RequirePlayer);
	CHECK(required->Owner == NULL_ENTITY);
	for (const Entity owner : {player, otherPlayer}) {
		for (const char *name : {"PlayerGui", "PlayerScripts", "Backpack", "StarterGear"}) {
			const Entity container = store.FindFirstChild(owner, name);
			REQUIRE(container != NULL_ENTITY);
			const auto *entry = services_test::VisibilityException(rows, container);
			REQUIRE(entry != nullptr);
			CHECK(entry->Kind == engine::scene::ClientVisibilityExceptionKind::OwnerOnly);
			CHECK(entry->Owner == owner);
		}
	}
}

TEST_CASE("what is under a player belongs to that player alone", "[scene][services]") {
	// Scope cannot say this, which is why there are two predicates. `Players`
	// is Shared because both halves of a game need the list of who is
	// connected, but a second client shown somebody else's `PlayerGui` gets an
	// interface it cannot use. Asserted in both directions, since a predicate
	// that let everybody see everything would pass the one-sided check.
	services_test::Ready();

	Store store("services.owned");
	REQUIRE(InstallServices(store) != NULL_ENTITY);
	const Entity mine = engine::scene::AddPlayer(store, "Mine");
	const Entity theirs = engine::scene::AddPlayer(store, "Theirs");
	REQUIRE(mine != NULL_ENTITY);
	REQUIRE(theirs != NULL_ENTITY);

	// A player's own row is nobody's private business: `GetPlayers` is how a
	// game knows who is in it.
	CHECK(engine::scene::PlayerOwning(store, mine) == mine);
	CHECK(engine::scene::PlayerOwning(store, theirs) == theirs);

	(void)engine::scene::SyncReplicate(store);
	for (const std::string_view container :
		 {engine::scene::PLAYER_GUI_NAME,
		  engine::scene::PLAYER_SCRIPTS_NAME,
		  engine::scene::BACKPACK_NAME,
		  engine::scene::STARTER_GEAR_NAME}) {
		const Entity ours = store.FindFirstChild(mine, container);
		const Entity other = store.FindFirstChild(theirs, container);
		REQUIRE(ours != NULL_ENTITY);
		REQUIRE(other != NULL_ENTITY);
		CHECK(engine::scene::PlayerOwning(store, ours) == mine);
		CHECK(engine::scene::PlayerOwning(store, other) == theirs);
		// Still shared scope, because the service is: the two rules answer
		// different questions and both hold.
		CHECK(engine::scene::VisibleToClients(store, ours));
	}

	const Entity gui = store.FindFirstChild(mine, engine::scene::PLAYER_GUI_NAME);
	const Entity label = store.CreateInstance(Classes::Find(Name("Instance")), "Label");
	REQUIRE(label != NULL_ENTITY);
	store.SetParent(label, gui);
	CHECK(engine::scene::PlayerOwning(store, label) == mine);

	// Everything else answers nobody, or the world would be hidden from every
	// client but one.
	CHECK(engine::scene::PlayerOwning(store, WorkspaceOf(store)) == NULL_ENTITY);
	CHECK(engine::scene::PlayerOwning(store, store.FindFirstRoot("Players")) == NULL_ENTITY);
}

TEST_CASE("a renamed fixture is still the fixture", "[scene][services]") {
	// Fixtures are found by class, not by name. By name, a script renaming the
	// workspace would make `WorkspaceOf` answer nothing and `InstallServices`
	// mint a second `Workspace` beside the one holding the scene.
	services_test::Ready();

	Store store("services.renamed");
	const Entity workspace = InstallServices(store);
	REQUIRE(workspace != NULL_ENTITY);

	const Entity floor = store.CreateInstance(engine::scene::PartClass(), "Floor");
	store.SetParent(floor, workspace);

	REQUIRE(store.SetInstanceName(workspace, "TheWorld"));
	REQUIRE(store.SetInstanceName(store.FindFirstRoot("Players"), "Everybody"));

	// Both still resolve, which is what a class lookup buys.
	CHECK(WorkspaceOf(store) == workspace);
	CHECK(engine::scene::PlayersOf(store) != NULL_ENTITY);

	// And furnishing again finds them rather than building beside them.
	CHECK(InstallServices(store) == workspace);
	CHECK(services_test::RootsNamed(store, "Workspace") == 0);
	CHECK(services_test::RootsNamed(store, "TheWorld") == 1);
	CHECK(store.FindFirstChild(workspace, "Floor") == floor);

	// The nested pair is found the same way, so a renamed `StarterPlayer` does
	// not strand the two containers under it either.
	const Entity starterPlayer = store.FindFirstRoot("StarterPlayer");
	REQUIRE(starterPlayer != NULL_ENTITY);
	REQUIRE(store.SetInstanceName(starterPlayer, "Everyone"));
	REQUIRE(InstallServices(store) == workspace);
	CHECK(services_test::RootsNamed(store, "StarterPlayer") == 0);
	CHECK(services_test::Children(store, starterPlayer) == 2);
}

TEST_CASE("a join builds four containers and copies two templates", "[scene][services]") {
	// **The join half of the `Starter*` pipeline, and the two copies it makes
	// are once-only by design.** `StarterPlayerScripts` is the client's own code
	// and `StarterPack` is the gear a game starts somebody with; a respawn
	// refills `Backpack` from `StarterGear` and never touches either of these
	// again, which is what makes a tool granted at run time survive a death.
	services_test::Ready();

	Store store("services.join");
	REQUIRE(InstallServices(store) != NULL_ENTITY);

	const auto plain = Classes::Find(Name("Instance"));
	const Entity starterPlayer = store.FindFirstRoot("StarterPlayer");
	const Entity playerScripts = store.FindFirstChild(starterPlayer, "StarterPlayerScripts");
	const Entity pack = store.FindFirstRoot("StarterPack");
	REQUIRE(playerScripts != NULL_ENTITY);
	REQUIRE(pack != NULL_ENTITY);

	store.SetParent(store.CreateInstance(plain, "CameraScript"), playerScripts);
	store.SetParent(store.CreateInstance(plain, "Sword"), pack);

	const Entity player = engine::scene::AddPlayer(store, "First");
	REQUIRE(player != NULL_ENTITY);

	for (const std::string_view container :
		 {engine::scene::PLAYER_GUI_NAME,
		  engine::scene::PLAYER_SCRIPTS_NAME,
		  engine::scene::BACKPACK_NAME,
		  engine::scene::STARTER_GEAR_NAME}) {
		CHECK(store.FindFirstChild(player, container) != NULL_ENTITY);
	}

	CHECK(store.FindFirstChild(store.FindFirstChild(player, "PlayerScripts"), "CameraScript") != NULL_ENTITY);
	CHECK(store.FindFirstChild(store.FindFirstChild(player, "StarterGear"), "Sword") != NULL_ENTITY);

	// **The backpack is empty on a join**, because filling it is the *spawn's*
	// step and a player who joins with `CharacterAutoLoads` off has no life yet.
	CHECK(services_test::Children(store, store.FindFirstChild(player, "Backpack")) == 0);

	// **Cloned rather than moved**, so the next occupant gets the same start.
	CHECK(services_test::Children(store, playerScripts) == 1);
	CHECK(services_test::Children(store, pack) == 1);

	const Entity second = engine::scene::AddPlayer(store, "Second");
	REQUIRE(second != NULL_ENTITY);

	// Their own copies rather than shared handles: a script editing one
	// player's gear must not edit everybody's.
	const Entity firstSword = store.FindFirstChild(store.FindFirstChild(player, "StarterGear"), "Sword");
	const Entity secondSword = store.FindFirstChild(store.FindFirstChild(second, "StarterGear"), "Sword");
	REQUIRE(secondSword != NULL_ENTITY);
	CHECK(firstSword != secondSword);
}

TEST_CASE("a player has an identity and the world is bounded", "[scene][services]") {
	// **Three properties that had no reader until they had one.** `MaxPlayers`
	// is enforced by the one door a player arrives through, `UserId` is handed
	// out by a counter on the world so two runs of a recording agree, and
	// `NumPlayers` is counted rather than kept - a field incremented on arrival
	// is the copy that goes wrong the first time a script destroys somebody.
	services_test::Ready();

	Store store("services.identity");
	REQUIRE(InstallServices(store) != NULL_ENTITY);

	const Entity players = engine::scene::PlayersOf(store);
	auto *settings = store.GetMutable<engine::scene::PlayersServiceComponent>(players);
	REQUIRE(settings != nullptr);
	settings->MaxPlayers = 2;
	settings->RespawnTime = 3.0f;

	const Entity first = engine::scene::AddPlayer(store, "First");
	const Entity second = engine::scene::AddPlayer(store, "Second", false, 4242);
	REQUIRE(first != NULL_ENTITY);
	REQUIRE(second != NULL_ENTITY);

	// **Refused rather than admitted past the cap**, which is what makes the
	// property a rule instead of a label.
	CHECK(engine::scene::AddPlayer(store, "Third") == NULL_ENTITY);
	CHECK(engine::scene::PlayerCount(store) == 2);

	const auto *identity = store.Get<engine::scene::PlayerIdentity>(first);
	REQUIRE(identity != nullptr);
	CHECK(identity->UserId == 1);
	CHECK(identity->DisplayName == Name("First"));

	// The world's respawn delay is what a new occupant starts from, and their
	// own copy is what they actually wait.
	CHECK(identity->RespawnTime == 3.0f);

	const auto *network = store.Get<engine::scene::PlayerNetworkComponent>(first);
	REQUIRE(network != nullptr);
	CHECK(network->LocalSimulatedNetworkLatency == 0.0f);

	// A number the host supplied wins, and the counter is not spent on it.
	CHECK(store.Get<engine::scene::PlayerIdentity>(second)->UserId == 4242);
	CHECK(engine::scene::PlayerByUserId(store, 1) == first);
	CHECK(engine::scene::PlayerByUserId(store, 4242) == second);
	CHECK(engine::scene::PlayerByUserId(store, 7) == NULL_ENTITY);

	// Nobody gets a number somebody here has.
	store.DestroyInstance(first);
	const Entity again = engine::scene::AddPlayer(store, "Again", false, 4242);
	REQUIRE(again != NULL_ENTITY);
	CHECK(store.Get<engine::scene::PlayerIdentity>(again)->UserId == 2);
	CHECK(engine::scene::PlayerByUserId(store, 4242) == second);
}

TEST_CASE("only ReplicatedFirst is replicated first", "[scene][services]") {
	// A loading screen in ReplicatedFirst has to arrive before the world it
	// covers. The predicate is containment rather than a flag, for
	// `ScopeOfInstance`'s reason: moving something out of the service changes
	// the answer with nothing else being edited.
	services_test::Ready();

	Store store("services.first");
	REQUIRE(InstallServices(store) != NULL_ENTITY);

	const Entity first = store.FindFirstRoot("ReplicatedFirst");
	const Entity shared = store.FindFirstRoot("ReplicatedStorage");
	REQUIRE(first != NULL_ENTITY);
	const engine::ecs::ClassId replicatedFirst = Classes::Find(Name("ReplicatedFirst"));
	REQUIRE(replicatedFirst.IsValid());

	const auto plain = Classes::Find(Name("Instance"));
	const Entity screen = store.CreateInstance(plain, "LoadingScreen");
	store.SetParent(screen, first);

	const Entity deep = store.CreateInstance(plain, "Logo");
	store.SetParent(deep, screen);

	const Entity workspace = WorkspaceOf(store);
	const std::array<Entity, 5> candidates{first, shared, workspace, screen, deep};
	// Resolve per candidate to preserve the pre-hoist result as the oracle.
	const auto legacyContains = [&](Entity entity) {
		const engine::ecs::ClassId klass = Classes::Find(Name("ReplicatedFirst"));
		if (!klass.IsValid()) {
			return false;
		}
		for (Entity at = entity; at != engine::ecs::NULL_ENTITY; at = store.ParentOf(at)) {
			if (store.IsA(at, klass)) {
				return true;
			}
		}
		return false;
	};
	const auto ordered = [&](bool useCachedClass) {
		std::vector<Entity> result(candidates.begin(), candidates.end());
		const auto contains = [&](Entity entity) {
			return useCachedClass ? engine::scene::InReplicatedFirst(store, entity, replicatedFirst)
								  : legacyContains(entity);
		};
		std::sort(result.begin(), result.end(), [&](Entity left, Entity right) {
			const bool leftFirst = contains(left);
			const bool rightFirst = contains(right);
			if (leftFirst != rightFirst) {
				return leftFirst;
			}
			return left.Id < right.Id;
		});
		return result;
	};
	const auto checkOrderParity = [&] {
		for (const Entity entity : candidates) {
			CHECK(legacyContains(entity) == engine::scene::InReplicatedFirst(store, entity, replicatedFirst));
		}
		const std::vector<Entity> legacyOrder = ordered(false);
		CHECK(legacyOrder == ordered(true));
		CHECK(legacyOrder[0] == first);
		if (legacyContains(screen)) {
			CHECK(legacyOrder[1] == screen);
			CHECK(legacyOrder[2] == deep);
		}
	};

	checkOrderParity();
	CHECK(engine::scene::InReplicatedFirst(store, first));
	CHECK(engine::scene::InReplicatedFirst(store, screen));
	CHECK(engine::scene::InReplicatedFirst(store, deep));
	CHECK(!engine::scene::InReplicatedFirst(store, shared));
	CHECK(!engine::scene::InReplicatedFirst(store, workspace));

	// A script in it needs the services and the players to exist, not their contents.
	const Entity player = engine::scene::AddPlayer(store, "First");
	const Entity held = store.CreateInstance(plain, "Held");
	store.SetParent(held, shared);
	CHECK(engine::scene::ArrivesFirst(store, deep));
	CHECK(engine::scene::ArrivesFirst(store, shared));
	CHECK(engine::scene::ArrivesFirst(store, workspace));
	CHECK(engine::scene::ArrivesFirst(store, player));
	CHECK(!engine::scene::ArrivesFirst(store, held));

	// Reparenting changes the answer immediately and the next ordering follows it.
	store.SetParent(screen, shared);
	checkOrderParity();
	CHECK(!engine::scene::InReplicatedFirst(store, screen));
	CHECK(!engine::scene::InReplicatedFirst(store, deep));

	store.SetParent(screen, first);
	checkOrderParity();
	CHECK(engine::scene::InReplicatedFirst(store, screen));
	CHECK(engine::scene::InReplicatedFirst(store, deep));
}

TEST_CASE(
	"an author may not destroy or reparent a fixture, and may remove anything else",
	"[scene][services][fixture]"
) {
	// A world with no `Workspace` turns every `game:GetService` into a runtime
	// error a long way from the delete that caused it, so the authored doors
	// refuse a fixture. The guard is narrow: a part is not a fixture.
	services_test::Ready();

	Store store("fixtures");
	const Entity workspace = InstallServices(store);
	REQUIRE(workspace != NULL_ENTITY);
	const Entity lighting = store.FindFirstRoot("Lighting");
	REQUIRE(lighting != NULL_ENTITY);

	const Entity part = store.CreateInstance(engine::scene::PartClass(), "Block");
	REQUIRE(part != NULL_ENTITY);
	REQUIRE(store.SetParentAuthored(part, workspace));
	CHECK_FALSE(store.Protected(part));
	CHECK(store.SetParentAuthored(part, NULL_ENTITY));
	CHECK(store.DestroyAuthored(part));
	CHECK_FALSE(store.Alive(part));

	CHECK(store.Protected(workspace));
	CHECK(store.Protected(lighting));
	CHECK_FALSE(store.DestroyAuthored(lighting));
	CHECK(store.Alive(lighting));
	CHECK_FALSE(store.SetParentAuthored(lighting, workspace));
	CHECK(store.ParentOf(lighting) == NULL_ENTITY);

	// The engine's own move still goes through: `studio::PlayLink` destroying a
	// player, `Debris` draining its queue and `RojoSync` rebuilding a subtree
	// are all this call.
	store.DestroyInstance(lighting);
	CHECK_FALSE(store.Alive(lighting));
}

TEST_CASE(
	"service lookup follows root identity through authored mutations", "[scene][services][service-lookup]"
) {
	services_test::Ready();
	Store store("services.lookup.transitions");
	const auto lighting = Classes::Find(Name("Lighting"));
	const auto workspace = Classes::Find(Name("Workspace"));
	CHECK(engine::scene::ServiceOf(store, engine::ecs::ClassId{}) == NULL_ENTITY);
	CHECK(engine::scene::ServiceOf(store, lighting) == NULL_ENTITY);
	const Entity first = store.CreateInstance(lighting, "Z duplicate");
	const Entity other = store.CreateInstance(workspace, "Unrelated");
	const Entity second = store.CreateInstance(lighting, "A duplicate");
	REQUIRE(first != NULL_ENTITY);
	REQUIRE(second != NULL_ENTITY);
	REQUIRE(other != NULL_ENTITY);
	CHECK(engine::scene::ServiceOf(store, lighting) == first);
	CHECK(engine::scene::ServiceOf(store, engine::scene::ServiceClass()) == first);
	REQUIRE(store.SetInstanceName(first, "Renamed"));
	CHECK(engine::scene::ServiceOf(store, lighting) == first);
	// Move the earlier instance into a different archetype; table iteration
	// order must not choose the later duplicate which remains in its old table.
	store.Set(first, engine::scene::Motion{});
	CHECK(engine::scene::ServiceOf(store, lighting) == first);
	REQUIRE(store.SetParent(first, other));
	CHECK(engine::scene::ServiceOf(store, lighting) == second);
	REQUIRE(store.SetParent(first, NULL_ENTITY));
	CHECK(engine::scene::ServiceOf(store, lighting) == first);
	store.Remove<engine::scene::Motion>(first);
	CHECK(engine::scene::ServiceOf(store, lighting) == first);
	store.Destroy(first);
	CHECK(engine::scene::ServiceOf(store, lighting) == second);
	// Reusing the freed slot gives it a newer generation. Root order follows
	// the complete handle, so the surviving duplicate stays ahead of it.
	const Entity replacement = store.CreateInstance(lighting, "Replacement");
	REQUIRE(replacement != NULL_ENTITY);
	REQUIRE(second.Id < replacement.Id);
	CHECK_FALSE(store.Alive(first));
	std::vector<Entity> matchingRoots;
	store.EachRoot([&](Entity root) {
		if (store.IsA(root, lighting)) matchingRoots.push_back(root);
	});
	REQUIRE(matchingRoots.size() == 2);
	CHECK(matchingRoots[0] == second);
	CHECK(matchingRoots[1] == replacement);
	CHECK(engine::scene::ServiceOf(store, lighting) == matchingRoots.front());
	store.Destroy(second);
	CHECK(engine::scene::ServiceOf(store, lighting) == replacement);
	store.Destroy(replacement);
	CHECK(engine::scene::ServiceOf(store, lighting) == NULL_ENTITY);
	CHECK(engine::scene::ServiceOf(store, workspace) == other);
}

TEST_CASE(
	"a remembered service answer is dropped when the tree changes in any world",
	"[scene][services][service-lookup]"
) {
	services_test::Ready();
	const auto lighting = Classes::Find(Name("Lighting"));
	const auto terrain = Classes::Find(Name("Terrain"));
	Store edit("services.lookup.edit");
	Store play("services.lookup.play");
	// Observed columns write through dirty bits; the earlier case covers the
	// unobserved path.
	play.Observe<engine::ecs::Hierarchy>();
	play.Observe<engine::ecs::InstanceClass>();
	const Entity editWorkspace = InstallServices(edit);
	const Entity playWorkspace = InstallServices(play);

	// Two worlds on one thread answer for themselves, however often each asks.
	for (int repeat = 0; repeat < 3; repeat++) {
		CHECK(WorkspaceOf(edit) == editWorkspace);
		CHECK(WorkspaceOf(play) == playWorkspace);
	}

	// Removed after a remembered answer, then made again.
	const Entity lit = engine::scene::ServiceOf(play, lighting);
	REQUIRE(lit != NULL_ENTITY);
	play.DestroyInstance(lit);
	CHECK(engine::scene::ServiceOf(play, lighting) == NULL_ENTITY);
	CHECK(engine::scene::ServiceOf(edit, lighting) != NULL_ENTITY);
	const Entity relit = play.CreateInstance(lighting, "Lighting");
	CHECK(engine::scene::ServiceOf(play, lighting) == relit);

	// Reparented away from the root and back.
	const Entity holder = play.CreateInstance(Classes::Find(Name("Folder")), "Holder");
	REQUIRE(play.SetParent(relit, holder));
	CHECK(engine::scene::ServiceOf(play, lighting) == NULL_ENTITY);
	REQUIRE(play.SetParent(relit, NULL_ENTITY));
	CHECK(engine::scene::ServiceOf(play, lighting) == relit);

	// A child lookup under a service follows the same rule.
	const Entity ground = engine::scene::TerrainInstanceOf(play);
	REQUIRE(ground != NULL_ENTITY);
	CHECK(engine::scene::ServiceUnder(play, playWorkspace, terrain) == ground);
	REQUIRE(play.SetParent(ground, holder));
	CHECK(engine::scene::TerrainInstanceOf(play) == NULL_ENTITY);
	REQUIRE(play.SetParent(ground, playWorkspace));
	CHECK(engine::scene::TerrainInstanceOf(play) == ground);

	// A cleared world has no services, even though its handle is the same.
	play.Clear();
	CHECK(WorkspaceOf(play) == NULL_ENTITY);
	CHECK(engine::scene::TerrainInstanceOf(play) == NULL_ENTITY);
	CHECK(WorkspaceOf(edit) == editWorkspace);
}

TEST_CASE(
	"a remembered root service survives parts made and parented but not a change to its roots",
	"[scene][services][service-lookup]"
) {
	services_test::Ready();
	const auto workspace = Classes::Find(Name("Workspace"));
	const auto lighting = Classes::Find(Name("Lighting"));
	const auto folder = Classes::Find(Name("Folder"));
	const auto part = Classes::Find(Name("Part"));
	Store store("services.lookup.roots");
	const Entity world = InstallServices(store);
	Entity lit = engine::scene::ServiceOf(store, lighting);
	REQUIRE(lit != NULL_ENTITY);
	REQUIRE(WorkspaceOf(store) == world);

	// A part made, parented deep and destroyed leaves no root of either class.
	const uint64_t before = store.RootRevision(workspace);
	const uint64_t lights = store.RootRevision(lighting);
	REQUIRE(before != 0);
	const Entity holder = store.CreateInstance(folder, "Holder");
	REQUIRE(store.SetParent(holder, world));
	for (int repeat = 0; repeat < 3; repeat++) {
		const Entity block = store.CreateInstance(part, "Block");
		REQUIRE(store.SetParent(block, holder));
		CHECK(WorkspaceOf(store) == world);
		store.DestroyInstance(block);
	}
	CHECK(store.RootRevision(workspace) == before);
	CHECK(engine::scene::ServiceOf(store, lighting) == lit);

	// Nor does one copied, with what is under it.
	const Entity model = store.CreateInstance(folder, "Model");
	REQUIRE(store.SetParent(store.CreateInstance(part, "Leaf"), model));
	for (int repeat = 0; repeat < 3; repeat++) {
		const Entity copy = store.CloneInstance(model);
		REQUIRE(copy != NULL_ENTITY);
		CHECK(store.RootRevision(workspace) == before);
		REQUIRE(store.SetParent(copy, holder));
	}
	CHECK(store.RootRevision(workspace) == before);

	// A copy of the service is a new root of its class.
	const Entity twin = store.CloneInstance(lit);
	REQUIRE(twin != NULL_ENTITY);
	CHECK(store.RootRevision(lighting) != lights);
	CHECK(engine::scene::ServiceOf(store, lighting) == lit);
	store.DestroyInstance(lit);
	CHECK(engine::scene::ServiceOf(store, lighting) == twin);
	lit = twin;

	// A new root of the class moves it, and so does one moved to the root.
	const Entity spare = store.CreateInstance(workspace, "Spare");
	CHECK(store.RootRevision(workspace) != before);
	CHECK(WorkspaceOf(store) == world);
	store.DestroyInstance(world);
	CHECK(WorkspaceOf(store) == spare);
	const Entity shelf = store.CreateInstance(folder, "Shelf");
	REQUIRE(store.SetParent(spare, shelf));
	CHECK(WorkspaceOf(store) == NULL_ENTITY);
	REQUIRE(store.SetParent(spare, NULL_ENTITY));
	CHECK(WorkspaceOf(store) == spare);

	// A root whose class is rewritten becomes the service.
	store.DestroyInstance(lit);
	CHECK(engine::scene::ServiceOf(store, lighting) == NULL_ENTITY);
	const Entity loose = store.CreateInstance(folder, "Loose");
	CHECK(engine::scene::ServiceOf(store, lighting) == NULL_ENTITY);
	store.Set(loose, engine::ecs::InstanceClass{lighting});
	CHECK(engine::scene::ServiceOf(store, lighting) == loose);

	// A snapshot applied over the world brings back what it held.
	engine::core::ByteWriter writer;
	REQUIRE(store.Save(writer));
	const std::vector<std::byte> saved(writer.Bytes().begin(), writer.Bytes().end());
	store.DestroyInstance(loose);
	CHECK(engine::scene::ServiceOf(store, lighting) == NULL_ENTITY);
	engine::core::ByteReader reader(saved);
	REQUIRE(store.Apply(reader, engine::ecs::ApplyMode::Authoritative));
	CHECK(engine::scene::ServiceOf(store, lighting) == loose);
}

TEST_CASE(
	"an authority-only subtree is hidden and costs the survey nothing while the tree is still",
	"[scene][services]"
) {
	services_test::Ready();
	const auto withheld = Classes::Register("ServicesTestAuthorityOnly", Classes::Find(Name("Instance")), {});
	Classes::SetAuthorityOnly(withheld, true);

	Store store("services.authority-only");
	const Entity workspace = InstallServices(store);
	const auto folder = Classes::Find(Name("Folder"));
	const Entity host = store.CreateInstance(withheld, "Host");
	REQUIRE(store.SetParent(host, workspace));
	std::vector<Entity> held;
	for (int index = 0; index < 64; index++) {
		const Entity child = store.CreateInstance(folder, "Held");
		REQUIRE(store.SetParent(child, host));
		held.push_back(child);
	}
	const Entity part = store.CreateInstance(Classes::Find(Name("Part")), "Moving");
	REQUIRE(store.SetParent(part, workspace));

	engine::scene::ClientVisibilitySurvey survey;
	CHECK(engine::scene::RefreshClientVisibility(store, survey));
	CHECK(services_test::VisibilityException(survey.Exceptions, host) != nullptr);
	for (const Entity child : held)
		CHECK(services_test::VisibilityException(survey.Exceptions, child) != nullptr);
	CHECK(services_test::VisibilityException(survey.Exceptions, part) == nullptr);

	// Property writes leave the tree as it was, so the last list stands.
	for (int tick = 0; tick < 8; tick++) {
		auto moved = *store.Get<engine::scene::Transform>(part);
		moved.Frame.Position.Y += 1.0f;
		store.Set(part, moved);
		CHECK_FALSE(engine::scene::RefreshClientVisibility(store, survey));
	}
	// Nor does a body that wakes or sleeps, which only moves it to another table.
	for (int tick = 0; tick < 4; tick++) {
		if (store.Has<engine::scene::Simulated>(part))
			store.Remove<engine::scene::Simulated>(part);
		else
			store.Set(part, engine::scene::Simulated{});
		CHECK_FALSE(engine::scene::RefreshClientVisibility(store, survey));
	}
	CHECK(survey.Collections == 1);

	// A tag that keeps an instance on this machine is news.
	store.Set(part, engine::ecs::ClientLocal{});
	CHECK(engine::scene::RefreshClientVisibility(store, survey));
	CHECK(services_test::VisibilityException(survey.Exceptions, part) != nullptr);
	store.Remove<engine::ecs::ClientLocal>(part);
	CHECK(engine::scene::RefreshClientVisibility(store, survey));
	CHECK(services_test::VisibilityException(survey.Exceptions, part) == nullptr);

	// A reparent out of the withheld subtree is seen on the next refresh.
	REQUIRE(store.SetParent(held.front(), workspace));
	CHECK(engine::scene::RefreshClientVisibility(store, survey));
	CHECK(services_test::VisibilityException(survey.Exceptions, held.front()) == nullptr);
	CHECK(services_test::VisibilityException(survey.Exceptions, held.back()) != nullptr);
	CHECK(survey.Collections == 4);
}

TEST_CASE("a scene's count leaves out every transient subtree once", "[scene][services]") {
	services_test::Ready();
	Store store("services.count");
	const Entity workspace = InstallServices(store);
	const Entity block = store.CreateInstance(engine::scene::PartClass(), "Block");
	REQUIRE(store.SetParent(block, workspace));
	const size_t scene = engine::scene::CountSceneInstances(store);
	CHECK(scene == store.CountMatching<engine::ecs::InstanceClass>());

	// A viewer's tree, with a tagged instance inside it and a tagged leaf in
	// the scene: each instance leaves the count once.
	const Entity viewer = store.CreateInstance(engine::scene::PartClass(), "Viewer");
	store.Set(viewer, engine::scene::TransientComponent{});
	const Entity inner = store.CreateInstance(engine::scene::PartClass(), "Inner");
	REQUIRE(store.SetParent(inner, viewer));
	store.Set(inner, engine::scene::TransientComponent{});
	const Entity leaf = store.CreateInstance(engine::scene::PartClass(), "Leaf");
	REQUIRE(store.SetParent(leaf, inner));
	const Entity eye = store.CreateInstance(engine::scene::PartClass(), "Eye");
	REQUIRE(store.SetParent(eye, workspace));
	store.Set(eye, engine::scene::TransientComponent{});

	CHECK(engine::scene::CountSceneInstances(store) == scene);
	CHECK(store.CountMatching<engine::ecs::InstanceClass>() == scene + 4);
}
