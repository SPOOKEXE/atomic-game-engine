// The client half of a Play run, which is the one part of it a test can reach.
//
// **`PlayLink` was built precisely so this file could exist.** Everything else
// about Play needs a window, a device and an imgui frame - `Widgets.cpp` says so
// at the top and `mono.studio/AGENTS.md` carries the invariants a test cannot.
// What a viewport shows is not testable here; whether there is anything correct
// *to* show is, and that is the half that can be silently wrong.
//
// The question every case below asks in a different way: **does state actually
// cross?** A client view that draws the server's own rows would pass any test
// about pixels and would be worthless, because the whole value of the panel is
// the difference between the two sides.

#include "PlayedInput.hpp"

#include <engine/core/Paths.hpp>
#include <engine/deform/ClothSystem.hpp>
#include <engine/deform/SoftBodySystem.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/examples/DemosLoader.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/game/Game.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/WorkBudget.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/portal/PortalImageHost.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Wire.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Device.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/InputAutomation.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/content/ShaderLens.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/SoftBody.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/LightEmitter.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/environment/WeatherClock.hpp>
#include <engine/scene/environment/WeatherCompute.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/script/Debugger.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/PortalTransfer.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/weather/Clock.hpp>
#include <engine/weather/Runtime.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/Universe.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_events.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <client/Replicated.hpp>
#include <client/Scene.hpp>
#include <cmath>
#include <filesystem>
#include <imgui.h>
#include <imgui_internal.h>
#include <numbers>
#include <optional>
#include <studio/Editor.hpp>
#include <studio/PlayLink.hpp>
#include <studio/Viewports.hpp>
#include <utility>

TEST_SUITE_ID("studio.playlink")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::Bounds;
using engine::scene::Transform;
using engine::scene::Visual;
using engine::world::Universe;
using engine::world::WorldId;
using engine::world::WorldSettings;
using studio::PlayLink;

namespace {
	// Removes the default `PlayerScriptsLoader` so the client runs no camera or
	// control script; `PlayerModule` stays for the character controller.
	void DropPlayerScriptsLoader(Store &store, Entity playerModule) {
		REQUIRE(playerModule != engine::ecs::NULL_ENTITY);
		const Entity loader =
			store.FindFirstChild(store.ParentOf(playerModule), "PlayerScriptsLoader", false);
		if (loader != engine::ecs::NULL_ENTITY) store.DestroyInstance(loader);
	}

	constexpr double TICK_RATE = 60.0;
	constexpr float FRAME_SECONDS = 1.0f / static_cast<float>(TICK_RATE);

	// How far a position may move by crossing, and it is not a fudge factor.
	//
	// **A pose is quantised on the wire and this is the documented bound**:
	// the position grid has a 3.125 cm per-axis error. A three-dimensional
	// comparison needs the square root of three times that; 1.75 is a small,
	// constexpr-safe upper bound.
	//
	// Stated as the engine's own bound rather than as whatever the run happened
	// to produce: a tolerance fitted to an observed error stops being a check
	// the moment the grid changes.
	constexpr float WIRE_POSITION_TOLERANCE_METRES = engine::scene::WIRE_POSITION_ERROR_METRES * 1.75f;

	// A universe with one authored world in it, as the editor would have.
	struct Fixture {
		Universe Worlds;
		WorldId Authority;

		Fixture() {
			engine::parallel::Jobs::Start(1);
			engine::scene::RegisterSceneComponents();

			WorldSettings settings;
			settings.Name = Name("Scene");
			settings.TickRate = TICK_RATE;
			Authority = Worlds.Create(settings);

			// The dirty bits a delta is built from. Without these the
			// `Observed` half of the replication table finds nothing - silently
			// and for ever, which is exactly the failure `ChangeDetection`
			// documents.
			//
			// **Stated here because this fixture builds no physics, and in a real
			// world it is physics that states it**: `physics::PreparePhysicsWorld`
			// observes `scene::Transform`, and `Editor::BuildWorld` calls it for
			// every world. So this is the fixture standing in for the pipeline it
			// does not install, rather than a switch production forgot -
			// `scene::Motion` is the one that genuinely has no observer outside
			// `mono.server`, and the walking case below is what would notice.
			Worlds.Enter(Authority, [](Store &store) {
				store.Observe<Transform>();
				store.Observe<engine::scene::Motion>();
			});
		}

		~Fixture() {
			engine::parallel::Jobs::Stop();
		}

		Fixture(const Fixture &) = delete;
		Fixture &operator=(const Fixture &) = delete;

		// One drawable row on the authority, at `x`.
		Entity Spawn(float x) {
			Entity entity;
			Worlds.Enter(Authority, [&entity, x](Store &store) {
				entity = store.Create();
				store.Set<Transform>(entity, Transform{CFrame(Vector3{x, 0.0f, 0.0f})});
				store.Set<Bounds>(entity, Bounds{Vector3{0.5f, 0.5f, 0.5f}});
				store.Set<Visual>(entity, Visual{});
			});
			return entity;
		}

		// A step of the link followed by a tick of the universe, which is the
		// order `Editor::Simulate` uses - and the order is the whole of why the
		// "written after the join" case below exists.
		//
		// A world clears its change bits at the *start* of a tick. Publishing
		// first means a value written between two ticks is still marked when it
		// is read, and the tick then clears exactly what was sent. Publishing
		// after the tick instead loses every write an author makes, because
		// nothing in an editor happens inside a system.
		void Step(PlayLink &link, int times = 1) {
			for (int index = 0; index < times; index++) {
				link.Step(Worlds);
				Worlds.Tick(FRAME_SECONDS);
			}
		}

		// Where one entity is on the replica, or nothing when it never arrived.
		std::optional<float> ReplicaX(const PlayLink &link, Entity entity) {
			std::optional<float> found;
			Worlds.Enter(link.ReplicaWorld(), [&found, entity](Store &store) {
				if (const auto *transform = store.Get<Transform>(entity)) {
					found = transform->Frame.Position.X;
				}
			});
			return found;
		}
	};

	// Places the replica's eye as the default camera script would for the local
	// player: `distance` behind the drawn head, turned by `yaw` then `pitch`,
	// with the subject on the active character. Zero distance is first person.
	void
	PlaceFollowingEye(Store &store, Entity player, float distance, float yaw = 0.0f, float pitch = 0.0f) {
		const auto *active = store.Resource<engine::scene::ActiveCamera>();
		REQUIRE(active != nullptr);
		const auto *rig = store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, player));
		REQUIRE(rig != nullptr);
		auto *subject = store.GetMutable<engine::scene::CameraSubject>(active->Entity);
		REQUIRE(subject != nullptr);
		subject->Target = rig->Humanoid;
		CFrame root;
		REQUIRE(engine::scene::RenderFrameOf(store, rig->Root, root));
		const CFrame orientation = CFrame::Angles(0.0f, yaw, 0.0f) * CFrame::Angles(pitch, 0.0f, 0.0f);
		const Vector3 head = root.Position + Vector3::YAxis * 1.5f;
		store.Set(
			active->Entity,
			Transform{CFrame(head - orientation.LookVector() * distance, orientation.Rotation())}
		);
	}

	// Looks through the same two script-visible homes as the example tests. A
	// procedural asset may be deliberately detached while it only supplies a
	// ContentId, so restricting this to Workspace would make the test miss the
	// exact rows PBR needs to replicate.
	Entity InScene(Store &store, std::string_view name) {
		const Entity workspace = engine::scene::WorkspaceOf(store);
		if (workspace != engine::ecs::NULL_ENTITY) {
			if (const Entity child = store.FindFirstChild(workspace, name, true);
				child != engine::ecs::NULL_ENTITY) {
				return child;
			}
		}
		return store.FindFirstRoot(name);
	}

	// A Studio Play authority starts scripts after the editor has furnished its
	// world. Keep this route separate from examples::LoadScene: that loader has
	// a standalone scheduler and would not exercise the PlayLink boundary.
	void StartStudioAuthorityDemo(Fixture &fixture, std::string_view scriptName) {
		// Editor registers the complete class tree before it creates its first
		// world. The fixture only needs components for most link cases, but these
		// demos construct EditableImage, EditableMesh, and GravitationalLens by
		// class name at script runtime.
		engine::scene::RegisterSceneClasses();
		const std::string script(scriptName);
		fixture.Worlds.Enter(fixture.Authority, [&script](Store &store, engine::ecs::Scheduler &systems) {
			client::InstallPresentation(store, systems, 256);
			engine::scene::InstallServices(store);
			// As `Editor::BuildWorld` does, so each joining client runs the
			// default camera and controls.
			(void)engine::script::InstallDefaultPlayerScripts(store);
			engine::physics::PreparePhysicsWorld(store);
			engine::physics::RegisterPhysicsSystems(systems);
			engine::scene::PrepareGravity(store);
			engine::scene::RegisterGravitySystem(systems);
			engine::scene::RegisterOwnershipSystem(systems);

			// A Script runs from ServerScriptService.
			const Entity program =
				engine::script::MakeScript(store, engine::examples::ExamplePath(script), script);
			REQUIRE(program != engine::ecs::NULL_ENTITY);
			REQUIRE(store.SetParent(program, store.FindFirstRoot("ServerScriptService")));
			(void)engine::examples::MountSceneLibraries(store, program, script);
			REQUIRE(
				engine::examples::MountDemoCamera(store, engine::examples::ExamplePath(script)) !=
				engine::ecs::NULL_ENTITY
			);
			engine::script::RuntimeLimits limits;
			limits.Role = engine::script::HostRole{.Server = true, .Client = true, .Studio = true};
			std::string error;
			REQUIRE(engine::game::StartWorldScripts(store, systems, limits, error) != nullptr);
			INFO(error);
			REQUIRE(error.empty());
		});
	}

	struct RestoreAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		~RestoreAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};
}

TEST_CASE("each play client keeps its own local cameras", "[studio][playlink][camera]") {
	SECTION("studio play keeps its player camera through the non-euclidean preview") {
		const RestoreAssets restoreAssets;
		engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base());
		Fixture fixture;
		engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		StartStudioAuthorityDemo(fixture, "NonEuclidean.luau");

		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		INFO(error);
		REQUIRE(error.empty());

		for (int frame = 0; frame < 192; ++frame) {
			fixture.Step(link);
		}
		fixture.Worlds.Present(link.ReplicaWorld(), FRAME_SECONDS, 1.0f);

		Entity root;
		CFrame authorityInitialRoot;
		CFrame initialRoot;
		CFrame initialCamera;
		fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
			const auto *active = store.Resource<engine::scene::ActiveCamera>();
			const auto *character =
				store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, link.Player()));
			REQUIRE(active != nullptr);
			REQUIRE(character != nullptr);
			CHECK(store.ParentOf(active->Entity) == engine::scene::WorkspaceOf(store));
			size_t cameraCount = 0;
			store.Each<const engine::scene::Camera>([&](Entity entity, const engine::scene::Camera &) {
				if (store.ClassOf(entity) == engine::scene::CameraClass()) ++cameraCount;
			});
			CHECK(cameraCount == 1);
			const auto *subject = store.Get<engine::scene::CameraSubject>(active->Entity);
			REQUIRE(subject != nullptr);
			CHECK(subject->Automatic);
			CHECK(subject->Target == character->Humanoid);
			CHECK(engine::scene::CameraSubjectRoot(store, active->Entity) == character->Root);
			root = character->Root;
			initialRoot = store.Get<Transform>(root)->Frame;
			initialCamera = store.Get<Transform>(active->Entity)->Frame;
			// The camera script's default zoom, behind a head 1.5 above the root.
			CHECK((initialCamera.Position - initialRoot.Position).Magnitude() <= 13.6f);
		});
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			authorityInitialRoot = store.Get<Transform>(root)->Frame;
		});

		// The spawn is deliberately beyond the former +-64 m wire edge. Rendering
		// the authority world through a camera whose replica root was clamped there
		// made the view look detached even though CameraSubject metadata was right.
		CHECK(authorityInitialRoot.Position.X > 64.0f);
		CHECK(
			(initialRoot.Position - authorityInitialRoot.Position).Magnitude() <=
			WIRE_POSITION_TOLERANCE_METRES
		);

		// A camera subject can survive while its rendered pose is stale. Move the
		// authority body after the initial snapshot and require the local viewer to
		// follow the received root across several presentation frames.
		const Vector3 displacement{-6.0f, 0.0f, -3.0f};
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			store.Set(
				root,
				Transform{
					CFrame{authorityInitialRoot.Position + displacement, authorityInitialRoot.Rotation()}
				}
			);
		});
		fixture.Step(link, 8);
		CFrame authorityMovedRoot;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			authorityMovedRoot = store.Get<Transform>(root)->Frame;
		});
		for (int frame = 0; frame < 4; ++frame) {
			fixture.Worlds.Present(link.ReplicaWorld(), FRAME_SECONDS, 1.0f);
		}

		fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
			const auto *active = store.Resource<engine::scene::ActiveCamera>();
			REQUIRE(active != nullptr);
			const CFrame replicatedRoot = store.Get<Transform>(root)->Frame;
			const CFrame movedCamera = store.Get<Transform>(active->Entity)->Frame;
			CHECK(
				(replicatedRoot.Position - authorityMovedRoot.Position).Magnitude() <=
				WIRE_POSITION_TOLERANCE_METRES
			);
			const Vector3 rootMovement = replicatedRoot.Position - initialRoot.Position;
			const Vector3 cameraMovement = movedCamera.Position - initialCamera.Position;
			CHECK(rootMovement.Magnitude() > 5.0f);
			CHECK((cameraMovement - rootMovement).Magnitude() <= WIRE_POSITION_TOLERANCE_METRES * 3.0f);
			CHECK((movedCamera.Position - replicatedRoot.Position).Magnitude() <= 13.6f);
		});

		link.Stop(fixture.Worlds);
	}

	SECTION("each play client starts with its own predicted camera") {
		Fixture fixture;
		PlayLink first;
		PlayLink second;
		std::string error;
		REQUIRE(first.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "client 1"));
		error = "earlier failure";
		REQUIRE(second.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "client 2"));

		engine::ecs::Entity firstCamera;
		engine::ecs::Entity secondCamera;
		fixture.Worlds.Enter(first.ReplicaWorld(), [&](const Store &store) {
			firstCamera = studio::RuntimeCameraOf(store);
		});
		fixture.Worlds.Enter(second.ReplicaWorld(), [&](const Store &store) {
			secondCamera = studio::RuntimeCameraOf(store);
		});
		CHECK(firstCamera != engine::ecs::NULL_ENTITY);
		CHECK(secondCamera != engine::ecs::NULL_ENTITY);

		// Handles are local to their stores, so equal numbers would not mean shared
		// state. Move one and ensure the other client's camera remains untouched.
		fixture.Worlds.Enter(first.ReplicaWorld(), [&](Store &store) {
			store.Set(firstCamera, Transform{CFrame(Vector3{3.0f, 2.0f, 1.0f})});
		});
		fixture.Worlds.Enter(second.ReplicaWorld(), [&](const Store &store) {
			CHECK(store.Get<Transform>(secondCamera)->Frame.Position != Vector3{3.0f, 2.0f, 1.0f});
		});
	}

	SECTION("server and client viewport cameras stay local through a play link") {
		Fixture fixture;
		fixture.Worlds.Enter(fixture.Authority, [](Store &store) { engine::scene::InstallServices(store); });

		studio::ViewportCameraPose serverPose = studio::DefaultViewportCamera();
		serverPose.Frame.Position = Vector3{31.0f, 17.0f, -9.0f};
		Entity serverCamera;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			serverCamera = studio::CreateRuntimeCamera(store, serverPose);
		});
		REQUIRE(serverCamera != engine::ecs::NULL_ENTITY);

		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "client 1"));
		fixture.Step(link, 32);

		Entity clientCamera;
		fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
			clientCamera = studio::RuntimeCameraOf(store);
			REQUIRE(clientCamera != engine::ecs::NULL_ENTITY);
			CHECK(engine::scene::WorldCameraOf(store) == engine::ecs::NULL_ENTITY);
			// Entity numbers are local to each store; count and inspect this client's own eye.
			size_t cameras = 0;
			store.Each<const engine::scene::Camera>([&](Entity entity, const engine::scene::Camera &) {
				if (store.ClassOf(entity) == engine::scene::CameraClass()) {
					++cameras;
					CHECK(entity == clientCamera);
				}
			});
			CHECK(cameras == 1);
			CHECK(Store::IsPredicted(clientCamera));
			CHECK(store.InstanceNameOf(clientCamera) == Name("Camera"));
			CHECK(store.Has<engine::ecs::ClientLocal>(clientCamera));
			CHECK(store.Get<Transform>(clientCamera)->Frame.Position != serverPose.Frame.Position);
		});

		// Viewport cameras can also be created after the replica has joined, such
		// as when focus returns to a panel. They must be filtered from the live
		// structure update just like the server camera in the initial snapshot.
		studio::ViewportCameraPose focusedPose = studio::DefaultViewportCamera();
		focusedPose.Frame.Position = Vector3{8.0f, 41.0f, -16.0f};
		Entity focusedCamera;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			focusedCamera = studio::CreateRuntimeCamera(store, focusedPose);
		});
		REQUIRE(focusedCamera != engine::ecs::NULL_ENTITY);
		fixture.Step(link, 4);
		fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
			size_t cameras = 0;
			store.Each<const engine::scene::Camera>([&](Entity entity, const engine::scene::Camera &) {
				if (store.ClassOf(entity) == engine::scene::CameraClass()) {
					++cameras;
					CHECK(entity == clientCamera);
				}
			});
			CHECK(cameras == 1);
			CHECK(store.Get<Transform>(clientCamera)->Frame.Position != focusedPose.Frame.Position);
		});

		const Vector3 serverMoved{47.0f, 3.0f, 12.0f};
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			store.Set(serverCamera, Transform{CFrame(serverMoved)});
		});
		fixture.Step(link, 4);
		fixture.Worlds.Enter(link.ReplicaWorld(), [&](const Store &store) {
			CHECK(store.Get<Transform>(clientCamera)->Frame.Position != serverMoved);
		});

		const Vector3 clientMoved{-14.0f, 22.0f, 5.0f};
		fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
			store.Set(clientCamera, Transform{CFrame(clientMoved)});
		});
		fixture.Step(link, 4);
		fixture.Worlds.Enter(fixture.Authority, [&](const Store &store) {
			CHECK(store.Get<Transform>(serverCamera)->Frame.Position == serverMoved);
			CHECK(store.Get<Transform>(serverCamera)->Frame.Position != clientMoved);
		});
	}
}

TEST_CASE(
	"play carries procedural PBR, lenses and particle pools into its replica",
	"[studio][playlink][pbr][lens][particles]"
) {
	SECTION("studio play carries procedural PBR content into its replica") {
		// The presentation installer resolves shader paths from beside the staged
		// test binary, while the authority script lives in the staged examples tree.
		// That is the same split Editor::BeginRun crosses in a packaged Studio.
		const RestoreAssets restoreAssets;
		engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base());
		Fixture fixture;
		engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		StartStudioAuthorityDemo(fixture, "Materials.luau");

		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		INFO(error);
		REQUIRE(error.empty());

		// No socket carries the join, so a scene with megabytes of maps is there
		// almost at once.
		for (int frame = 0; frame < 32; ++frame)
			fixture.Step(link);
		fixture.Worlds.Enter(link.ReplicaWorld(), [](Store &store) {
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
			std::array<Name, std::tuple_size_v<decltype(maps)>> mapContent{};
			for (size_t index = 0; index < maps.size(); index++) {
				const Entity imageEntity = store.FindFirstChild(sharedAssets, maps[index]);
				REQUIRE(imageEntity != engine::ecs::NULL_ENTITY);
				CHECK(store.ParentOf(imageEntity) == sharedAssets);
				const auto *image = store.Get<engine::scene::EditableImage>(imageEntity);
				REQUIRE(image != nullptr);
				CHECK(image->Width == 256);
				CHECK(image->Height == 256);
				CHECK(image->Pixels.size() == static_cast<size_t>(256 * 256 * 4));
				CHECK(image->Revision > 0);
				mapContent[index] = engine::scene::EditableImageContentName(store, imageEntity);
			}

			// A server writes no maps onto a part until it is asked to.
			(void)engine::scene::ResolveMaterials(store);
			for (const char *partName : {"DefaultPbr", "CoolStonePbr", "FillStonePbr", "WarmStonePbr"}) {
				const Entity meshEntity =
					store.FindFirstChild(sharedAssets, std::string(partName) + "_ReliefMesh");
				REQUIRE(meshEntity != engine::ecs::NULL_ENTITY);
				CHECK(store.ParentOf(meshEntity) == sharedAssets);
				const auto *mesh = store.Get<engine::scene::EditableMesh>(meshEntity);
				REQUIRE(mesh != nullptr);
				CHECK(mesh->Positions.size() == 85 * 113);
				CHECK(mesh->Indices.size() == 84 * 112 * 6);
				CHECK(mesh->Revision > 0);

				const Entity partEntity = InScene(store, partName);
				REQUIRE(partEntity != engine::ecs::NULL_ENTITY);
				const auto *visual = store.Get<Visual>(partEntity);
				const auto *appearance = store.Get<engine::scene::SurfaceAppearance>(partEntity);
				REQUIRE(visual != nullptr);
				REQUIRE(appearance != nullptr);
				CHECK(visual->Mesh == engine::scene::EditableMeshContentName(store, meshEntity));
				CHECK(
					std::array{
						appearance->ColourMap,
						appearance->NormalMap,
						appearance->RoughnessMap,
						appearance->OcclusionMap,
						appearance->MetalnessMap,
						appearance->EmissiveMap,
					} == mapContent
				);
				// Relief comes from the EditableMesh. The demo deliberately does not
				// publish a separate height texture alongside that geometry.
				CHECK_FALSE(appearance->HeightMap.IsValid());
			}
		});
	}

	SECTION("studio play carries a gravitational lens into its replica presentation") {
		const RestoreAssets restoreAssets;
		engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base());
		Fixture fixture;
		engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		StartStudioAuthorityDemo(fixture, "BlackHoleSimulator.luau");

		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		INFO(error);
		REQUIRE(error.empty());
		// The lens travels in the Black Hole scene's first snapshot, alongside its
		// light program and ships, rather than being special-cased as a
		// presentation-only local row.
		fixture.Step(link, 32);

		fixture.Worlds.Enter(link.ReplicaWorld(), [](Store &store) {
			const Entity lensEntity = InScene(store, "Black Hole Lens");
			REQUIRE(lensEntity != engine::ecs::NULL_ENTITY);
			const auto *lens = store.Get<engine::scene::ShaderLens>(lensEntity);
			REQUIRE(lens != nullptr);
			CHECK(lens->Shader == Name("hole-light"));
			CHECK(engine::scene::LensShaderTextOf(store, lens->Shader).Found);
			CHECK(lens->Radius > 20.0f);
			CHECK(lens->InnerRadius > 0.0f);
			CHECK(lens->Enabled);

			// The glow of the wormhole beside it is a LightEmitter and crosses with it.
			std::array<engine::scene::ShaderLensState, 2> resolved{};
			REQUIRE(engine::scene::ResolveShaderLenses(store, resolved) == 2);
			CHECK(resolved[0].Shader == Name("hole-light"));
			CHECK(resolved[0].Radius == lens->Radius);
			CHECK(resolved[0].Strength == lens->Strength);
			CHECK(resolved[1].Shader == engine::scene::LightFieldShader());
		});
	}

	SECTION("world residency releases a particle pool after it grows") {
		studio::Editor editor;
		editor.Universe = std::make_unique<Universe>();
		engine::scene::RegisterSceneClasses();
		engine::effects::RegisterEffectClasses();

		WorldSettings settings;
		settings.Name = Name("particle-stress");
		const WorldId world = editor.Universe->Create(settings);
		REQUIRE(world.IsValid());

		editor.Universe->Enter(world, [](Store &store) {
			engine::effects::InstallParticles(store, 64, 128);
			engine::scene::PartDesc partDescription;
			partDescription.Simulated = false;
			const Entity part = engine::scene::MakePart(store, partDescription);
			for (int index = 0; index < 7; index++) {
				const Entity emitter =
					store.CreateInstance(engine::ecs::Classes::Find(Name("ParticleEmitter")));
				REQUIRE(store.SetParent(emitter, part));
				auto *settings = store.GetMutable<engine::effects::ParticleEmitter>(emitter);
				REQUIRE(settings != nullptr);
				settings->Rate = 10.0f;
				settings->Lifetime = engine::core::NumberRange{2.0f, 2.0f};
			}

			engine::scene::ResolveAttachments(store);
			engine::effects::RefreshEmitters(store);
			const auto *particles = store.Resource<engine::effects::ParticleSystem>();
			REQUIRE(particles != nullptr);
			REQUIRE(particles->Capacity == 128);
			REQUIRE(particles->Instances.capacity() >= 128);
		});

		editor.ReleaseWorldResidency(world);
		editor.Universe->Enter(world, [](Store &store) {
			CHECK(store.Resource<engine::effects::ParticleSystem>() == nullptr);
		});
		CHECK(editor.Universe->NameOf(world) == Name("particle-stress"));
	}
}

// The Planet demo's flight: a client with no body, whose script puts the eye somewhere each tick.
TEST_CASE("the origin goes along with the eye of a play client", "[studio][playlink][world-origin]") {
	namespace world = engine::world;
	Fixture fixture;
	fixture.Worlds.Enter(fixture.Authority, [](Store &store, engine::ecs::Scheduler &systems) {
		engine::scene::RegisterSceneClasses();
		engine::scene::InstallServices(store);
		REQUIRE(store.SetParent(
			store.CreateInstance(engine::ecs::Classes::Find(Name("TerrainPlanet"))),
			engine::scene::TerrainInstanceOf(store)
		));
		engine::scene::RegisterWorldOriginSystem(systems);
	});
	PlayLink link;
	std::string error;
	REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
	PlayLink *const links[] = {&link};
	// The order of `Editor::Simulate`.
	const auto frame = [&] {
		PlayLink::StepMany(fixture.Worlds, links);
		PlayLink::TellEyes(fixture.Worlds, links);
		fixture.Worlds.Tick(FRAME_SECONDS);
		PlayLink::AlignOrigins(fixture.Worlds, links);
	};
	const auto originOf = [&](WorldId id) {
		world::WorldOrigin origin;
		fixture.Worlds.Enter(id, [&](const Store &store) { origin = world::WorldOriginOf(store); });
		return origin;
	};
	for (int index = 0; index < 8; ++index)
		frame();

	uint32_t moved = 0;
	for (int index = 0; index < 60; ++index) {
		// A kilometre a tick, a thousand kilometres out.
		const world::WorldPoint wanted{-671'620.0 - 1'000.0 * index, -685'185.03, 671'172.41};
		fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
			const Entity eye = studio::RuntimeCameraOf(store);
			REQUIRE(eye != engine::ecs::NULL_ENTITY);
			store.Set(eye, Transform{CFrame(world::LocalPositionOf(store, wanted))});
		});
		const auto before = originOf(fixture.Authority).Steps;
		frame();
		const world::WorldOrigin authority = originOf(fixture.Authority);
		moved += authority.Steps != before ? 1 : 0;
		// Both agree in each picture, also in the one whose tick moved the origin.
		REQUIRE(authority.Steps == originOf(link.ReplicaWorld()).Steps);
		if (index == 0) continue;
		fixture.Worlds.Enter(link.ReplicaWorld(), [&](const Store &store) {
			const Vector3 eye = store.Get<Transform>(studio::RuntimeCameraOf(store))->Frame.Position;
			CHECK(eye.Magnitude() < world::EXACT_REACH);
			const world::WorldPoint at = world::WorldPointOf(store, eye);
			CHECK(std::abs(at.X - wanted.X) < 0.001);
			CHECK(std::abs(at.Y - wanted.Y) < 0.001);
			CHECK(std::abs(at.Z - wanted.Z) < 0.001);
		});
	}
	CHECK(moved > 15);
	link.Stop(fixture.Worlds);
}

TEST_CASE("a play client's own scripts reach the editor's breakpoints", "[studio][playlink][debugger]") {
	using engine::script::BreakAction;
	Fixture fixture;
	fixture.Worlds.Enter(fixture.Authority, [](Store &store) {
		REQUIRE(engine::scene::InstallServices(store) != engine::ecs::NULL_ENTITY);
		const Entity script = engine::script::MakeScript(store, "client/probe.luau", "Probe", true);
		const Entity first =
			engine::scene::ServiceOf(store, engine::ecs::Classes::Find(Name("ReplicatedFirst")));
		REQUIRE(store.SetParent(script, first));
		engine::script::SourceCache sources;
		sources.Set(Name("client/probe.luau"), "local count = 41\ncount += 1\nlocal seen = count\n");
		store.SetResource(sources);
		engine::script::SourceMirror mirror;
		engine::script::MirrorSourcePrograms(store, mirror);
	});

	engine::script::Debugger list;
	REQUIRE(list.Add("client/probe.luau", 3, BreakAction::Capture | BreakAction::Profile));
	PlayLink link;
	link.SetBreakpoints(&list);
	std::string error;
	REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
	fixture.Step(link, 32);

	const auto runtime = link.ReplicaRuntime();
	REQUIRE(runtime != nullptr);
	const auto captures = runtime->Debug().Latest();
	REQUIRE(captures.size() == 1);
	CHECK(captures.front()->Source == "client/probe.luau");
	REQUIRE_FALSE(captures.front()->Frames.front().Locals.empty());
	CHECK(captures.front()->Frames.front().Locals.front().Value == "42");
	// The hits are the run's. The editor's list only says where to break.
	CHECK_FALSE(list.HasCaptures());
	link.Stop(fixture.Worlds);
}

TEST_CASE("a play client can require a module from its first frame", "[studio][playlink][scripting]") {
	Fixture fixture;
	Entity module;
	std::shared_ptr<engine::script::Runtime> server;
	fixture.Worlds.Enter(fixture.Authority, [&](Store &store, engine::ecs::Scheduler &systems) {
		engine::scene::RegisterSceneClasses();
		engine::scene::InstallServices(store);
		engine::script::SourceCache sources;
		sources.Set(Name("lib/shared.luau"), "return 42\n");
		sources.Set(
			Name("client/user.luau"),
			"local shared = game:GetService('ReplicatedStorage'):WaitForChild('Shared')\n"
			"local log = Instance.new('Folder')\n"
			"log.Name = 'Answer'\n"
			"log:SetAttribute('Value', require(shared))\n"
			"log.Parent = workspace\n"
		);
		store.SetResource(sources);

		module = store.CreateInstance(engine::script::ModuleScriptClass(), "Shared");
		engine::script::SetSourcePath(store, module, Name("lib/shared.luau"));
		REQUIRE(store.SetParent(
			module, engine::scene::ServiceOf(store, engine::ecs::Classes::Find(Name("ReplicatedStorage")))
		));
		const Entity user = engine::script::MakeScript(store, "client/user.luau", "User", true);
		REQUIRE(store.SetParent(
			user, engine::scene::ServiceOf(store, engine::ecs::Classes::Find(Name("ReplicatedFirst")))
		));

		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole{.Server = true, .Client = false, .Studio = true};
		std::string error;
		server = engine::game::StartWorldScripts(store, systems, limits, error);
		INFO(error);
		REQUIRE(server != nullptr);
		// Play publishes this world before it ticks it.
		CHECK(store.Get<engine::script::Program>(module) != nullptr);
	});

	PlayLink link;
	std::string error;
	REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
	bool answered = false;
	for (int step = 0; step < 32; step++) {
		fixture.Step(link);
		fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
			// Never an instance whose source is still to come.
			if (store.Alive(module)) CHECK(store.Get<engine::script::Program>(module) != nullptr);
			answered |= InScene(store, "Answer") != engine::ecs::NULL_ENTITY;
		});
	}
	REQUIRE(link.ReplicaRuntime() != nullptr);
	INFO(link.ReplicaRuntime()->LastError());
	CHECK(answered);
	link.Stop(fixture.Worlds);
}

TEST_CASE("play client panels grow and close independently", "[studio][playlink][viewport]") {
	studio::Editor editor;
	editor.Universe = std::make_unique<Universe>();

	engine::parallel::Jobs::Start(1);
	engine::scene::RegisterSceneComponents();

	WorldSettings settings;
	settings.Name = Name("Scene");
	settings.TickRate = TICK_RATE;
	const WorldId authority = editor.Universe->Create(settings);
	editor.Active = authority;

	editor.Universe->Enter(authority, [](Store &store, engine::ecs::Scheduler &systems) {
		engine::scene::RegisterSceneClasses();
		engine::scene::InstallServices(store);
		engine::physics::PreparePhysicsWorld(store);
		engine::physics::RegisterPhysicsSystems(systems);
		engine::scene::PrepareGravity(store);
		engine::scene::RegisterGravitySystem(systems);
		engine::scene::RegisterOwnershipSystem(systems);
		engine::physics::RegisterCharacterSystems(systems);
	});

	studio::Editor::WorldRun run;
	run.World = authority;
	run.Mode = studio::RunMode::Play;

	auto first = std::make_unique<PlayLink>();
	auto second = std::make_unique<PlayLink>();
	std::string error;
	REQUIRE(first->Start(*editor.Universe, authority, TICK_RATE, error, "client 1"));
	REQUIRE(second->Start(*editor.Universe, authority, TICK_RATE, error, "client 2"));
	const WorldId firstReplica = first->ReplicaWorld();
	const WorldId secondReplica = second->ReplicaWorld();
	run.Links.push_back(std::move(first));
	run.Links.push_back(std::move(second));
	editor.Runs.push_back(std::move(run));

	const size_t firstPanel = editor.AddViewportBeside(0);
	studio::Editor::ViewportState *firstView = editor.ExtraAt(firstPanel);
	REQUIRE(firstView != nullptr);
	firstView->World = firstReplica;
	firstView->SplitBeside = 1;

	REQUIRE(editor.Extras.size() >= 1);
	CHECK(editor.Extras[0].Open);
	CHECK(editor.Extras[0].World == firstReplica);
	CHECK(editor.Extras[0].SplitBeside == 1);

	// The next client grows from the first client's panel. Its source is kept
	// as a panel index because imgui has not made either client dock node yet.
	const size_t secondPanel = editor.AddViewportBeside(firstPanel);
	studio::Editor::ViewportState *secondView = editor.ExtraAt(secondPanel);
	REQUIRE(secondView != nullptr);
	secondView->World = secondReplica;
	secondView->SplitBeside = firstPanel + 1;

	REQUIRE(editor.Extras.size() >= 2);
	CHECK(editor.Extras[1].Open);
	CHECK(editor.Extras[1].World == secondReplica);
	CHECK(editor.Extras[1].SplitBeside == 2);

	// Removing one client removes its generated split instead of leaving an
	// empty viewport behind that silently falls back to the server world.
	editor.CloseClientViewports(secondReplica);
	CHECK_FALSE(editor.Extras[1].Open);
	CHECK_FALSE(editor.Extras[1].World.IsValid());
	CHECK(editor.Extras[1].SplitBeside == 0);

	editor.EndRun(authority);
	CHECK_FALSE(editor.Extras[0].Open);
	CHECK_FALSE(editor.Extras[0].World.IsValid());
	CHECK(editor.Extras[0].SplitBeside == 0);

	editor.Universe.reset();
	engine::parallel::Jobs::Stop();
}

// --- the studio's own half --------------------------------------------------
//
// **The header above says a viewport needs a window and a device, and that is
// half true.** What a viewport *draws* does. What it does with the keyboard does
// not: `Editor::DrivePlayer` is imgui state and store writes, and imgui runs
// perfectly well with a context, a font atlas and no backend at all. So the one
// step of "press W and the character walks" that had no test - the editor
// deciding that this panel's keyboard belongs to that client - is testable, and
// the gap is why "I click the client viewport and nothing happens" could not be
// reproduced anywhere but by hand.

namespace {
	// An imgui context with no backend, and a frame open on it.
	//
	// The font atlas is built explicitly because `NewFrame` asserts on one that
	// is not - a backend would have done it while uploading the texture, and
	// there is no backend here.
	struct Frame {
		ImGuiContext *Context = nullptr;
		bool Open = false;

		Frame() {
			Context = ImGui::CreateContext();
			ImGuiIO &io = ImGui::GetIO();
			io.DisplaySize = ImVec2{1280.0f, 720.0f};
			io.DeltaTime = FRAME_SECONDS;

			unsigned char *pixels = nullptr;
			int width = 0;
			int height = 0;
			io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
			io.Fonts->SetTexID(static_cast<ImTextureID>(1));
		}

		~Frame() {
			if (Context != nullptr) {
				ImGui::SetCurrentContext(Context);
				if (Open && GImGui->WithinFrameScope) {
					// `HoldKey` deliberately leaves the input frame open for
					// `DrivePlayer`. Close it before another suite reuses ImGui.
					ImGui::EndFrame();
				}
				ImGui::DestroyContext(Context);
			}
		}

		Frame(const Frame &) = delete;
		Frame &operator=(const Frame &) = delete;

		// Holds `key` the way a real keyboard does: an SDL event into the
		// editor's translator, which is where `DrivePlayer` reads keys from.
		// Leaves an imgui frame open for the flags `DrivePlayer` still reads.
		void HoldKey(studio::Editor &editor, SDL_Keycode key, bool down) {
			SDL_Event event{};
			event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
			event.key.key = key;
			event.key.down = down;
			// The frame before this one has read what it was given.
			editor.PlayedInput->Translator.ConsumePresentation();
			editor.PlayedInput->Scripted.ConsumePresentation();
			editor.PlayedInput->Translator.HandleEvent(event);
			if (Open) ImGui::EndFrame();
			ImGui::NewFrame();
			Open = true;
		}

		void HoldPointer(bool down, float wheel) {
			if (Open) {
				ImGui::EndFrame();
				Open = false;
			}
			ImGui::NewFrame();
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::GetIO().AddMouseWheelEvent(0.0f, wheel);
			ImGui::EndFrame();
			ImGui::NewFrame();
			Open = true;
		}
	};
}

TEST_CASE(
	"played characters take input only from their selected client viewport",
	"[studio][playlink][device][input]"
) {
	SECTION("a played character walks where the keyboard points it") {
		// **The half above this one stops at `Humanoid::MoveDirection`.** That is a
		// field, not a displacement: everything from the key to the field can be
		// perfect and the character still stand still, because walking needs the
		// authority to have been furnished with a physics world, a weight, and the
		// character passes that turn a direction into a velocity. The case above
		// asserts the field; this one asserts the metres, and the two together are
		// the whole of what "press W and it walks" means.
		//
		// **The world is furnished the way `Editor::BuildWorld` furnishes one**, and
		// naming the same calls in the same order is the point - a studio that stops
		// installing one of them is a studio where Play looks exactly like this test
		// failing.
		Fixture fixture;

		fixture.Worlds.Enter(fixture.Authority, [](Store &store, engine::ecs::Scheduler &systems) {
			engine::scene::RegisterSceneClasses();

			// **`InstallPresentation` first, exactly as `Editor::BuildWorld` calls
			// it, and leaving it out is what made this case pass through the bug it
			// was written to catch.** It brings `client::InstallControls` with it,
			// and that installs `character-control` on the *authority*, which has no
			// local player and must write nothing over what `PlayLink` applies.
			//
			// A fixture that listed only the calls below had no second writer, so
			// the humanoid's `MoveDirection` was whatever `PlayLink` last applied
			// and the character walked. In the editor the local pass ran a few
			// systems later and wrote its empty direction over it every tick.
			// Naming the same calls in the same order is not a tidiness rule here;
			// it is the only reason this test can see the failure at all.
			client::InstallPresentation(store, systems, 256);

			engine::scene::InstallServices(store);
			// The engine's default player scripts, as `Editor::PrepareWorld` installs
			// them: the character controller the Play run binds moves the walker.
			(void)engine::script::InstallDefaultPlayerScripts(store);

			engine::physics::PreparePhysicsWorld(store);
			engine::physics::RegisterPhysicsSystems(systems);

			engine::scene::PrepareGravity(store);
			engine::scene::RegisterGravitySystem(systems);

			engine::scene::RegisterOwnershipSystem(systems);

			// Something to stand on. Without it the character falls for the whole
			// test and `Humanoid::Grounded` is never true, which is a different
			// failure wearing the same face.
			engine::scene::PartDesc floor;
			floor.Size = Vector3{200.0f, 4.0f, 200.0f};
			floor.Frame = CFrame(Vector3{0.0f, -2.0f, 0.0f});
			floor.Simulated = false;

			const Entity ground = engine::scene::MakePart(store, floor);
			store.SetInstanceName(ground, "SpawnLocation");
			store.SetParent(ground, engine::scene::WorkspaceOf(store));

			// The authority's scripts, as `Editor::BeginRun` starts them: what binds
			// the character controller that walks the body.
			engine::script::RuntimeLimits limits;
			limits.Role = engine::script::HostRole::OfServer();
			std::string failure;
			REQUIRE(engine::game::StartWorldScripts(store, systems, limits, failure) != nullptr);
		});

		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));

		const Entity player = link.Player();
		REQUIRE(player != engine::ecs::NULL_ENTITY);

		Entity root;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			const auto *rig = store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, player));
			REQUIRE(rig != nullptr);
			root = rig->Root;
		});

		// Let it settle onto the floor first, so what is measured below is walking
		// and not the tail of the drop.
		fixture.Step(link, 30);

		Vector3 before;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			const auto *placement = store.Get<Transform>(root);
			REQUIRE(placement != nullptr);
			before = placement->Frame.Position;

			const auto *body = store.Get<engine::scene::Humanoid>(
				store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, player))->Humanoid
			);
			REQUIRE(body != nullptr);

			// **Standing on the floor, and this is not a formality.** `Grounded` is
			// the whole of what gates a jump, and the controller's step commits it
			// from a capsule sweep that must not count the character's own collider.
			CHECK(body->Grounded);
		});

		// W, as the replica's `ControlModule` turns it into `Player:Move`.
		fixture.Worlds.Enter(link.ReplicaWorld(), [](Store &store) {
			REQUIRE(engine::scene::SetLocalMove(store, Vector3{0.0f, 0.0f, -1.0f}, true));
		});

		fixture.Step(link, 30);

		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			const auto *placement = store.Get<Transform>(root);
			REQUIRE(placement != nullptr);

			const Vector3 walked = placement->Frame.Position - before;

			// **Half a second at `WalkSpeed`, so metres and not millimetres.** A
			// character that drifted a hair would pass a "not equal" check and would
			// still be a character that does not walk.
			CHECK(Vector3{walked.X, 0.0f, walked.Z}.Magnitude() > 2.0f);
		});

		// **And the client sees it, which is the half somebody actually looks at.**
		// The authority moving its own row proves the simulation; a person pressing
		// W is watching a *replica*, and the two are only the same picture if the
		// new pose is sent. It is not sent unless the authority is observing
		// `scene::Transform` - the delta for an `Observed` component is built from
		// the dirty bits and from nothing else - so a world nobody declared that on
		// replicates its join snapshot and then never moves again. Which is a
		// character that walks everywhere except on the screen.
		fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
			const auto *seen = store.Get<Transform>(root);
			REQUIRE(seen != nullptr);

			const Vector3 there = seen->Frame.Position;
			const Vector3 shown = Vector3{there.X - before.X, 0.0f, there.Z - before.Z};
			CHECK(shown.Magnitude() > 2.0f);
		});

		// --- and the space bar leaves the ground -----------------------------
		//
		// **The other key a player presses, and the one that fails on its own.**
		// Walking writes a horizontal velocity whatever the ground says; jumping
		// reads `Humanoid::Grounded` and does nothing without it. So a broken ground
		// query is invisible to every check above and is the whole of the bug to
		// somebody holding the space bar.
		//
		// **From a standstill**, the commonest case there is: somebody stands
		// still and then presses space. The character's root is a kinematic body
		// its controller moves, so it never sleeps; standing is a grounded,
		// still `CharacterState`.
		fixture.Worlds.Enter(link.ReplicaWorld(), [](Store &store) {
			REQUIRE(engine::scene::SetLocalMove(store, Vector3{}, false));
		});

		fixture.Step(link, 180);

		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			const auto *rig = store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, player));
			REQUIRE(rig != nullptr);
			CHECK(engine::scene::CharacterStateOf(store, rig->Humanoid) == Name("Idle"));
		});

		// Space, as the `ControlModule` turns it into `Humanoid.Jump = true`.
		fixture.Worlds.Enter(link.ReplicaWorld(), [](Store &store) {
			REQUIRE(engine::scene::SetLocalJump(store, true));
		});

		// **The whole arc, not the first half.** A jump is up *and* down, and the
		// two halves fail apart: the rise is `Humanoid::JumpSpeed` and `Grounded`,
		// and the return is gravity still reaching a body that is touching nothing.
		// Sampled every tick because the apex is between two of them.
		//
		// Two seconds is the budget, and it is a statement about the numbers rather
		// than a guess. `JumpSpeed` is chosen against `CHARACTER_HEIGHT` and
		// `scene::Gravity` so that the whole arc takes well under a second and a
		// half - a jump that has not landed by now is one whose speed and gravity
		// disagree about what units they are in, which is exactly the state that
		// reads as a character frozen in the air.
		// **Released after one frame, and forgetting to was worth catching.** A
		// held jump is wanted every tick, so a test that sets it once and walks away
		// has the character jump again the tick it lands. Which looks a great deal
		// like a bug in the jump and is a bug in the harness.
		fixture.Step(link);
		fixture.Worlds.Enter(link.ReplicaWorld(), [](Store &store) {
			REQUIRE(engine::scene::SetLocalJump(store, false));
		});

		float apex = before.Y;
		float landed = before.Y;
		for (int beat = 0; beat < 120; beat++) {
			fixture.Step(link);
			fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
				if (const auto *placement = store.Get<Transform>(root)) {
					apex = std::max(apex, placement->Frame.Position.Y);
					landed = placement->Frame.Position.Y;
				}
			});
		}

		// Clear of where it stood, rather than merely different: a character bobbing
		// on a contact would pass anything tighter. And under a storey, because a
		// jump measured in tens of metres is the units mistake this bounds.
		CHECK(apex > before.Y + 1.0f);
		CHECK(apex < before.Y + 10.0f);

		// **And it is back on the floor**, which is the half that catches the hang.
		CHECK_THAT(landed, Catch::Matchers::WithinAbs(before.Y, 0.5));

		// **The client watched the whole arc, and this is the case somebody
		// actually reported.** A jumping character touches nothing, and
		// `physics::Publish` used to mark `scene::Transform` changed only for the
		// bodies the solver had a manifold for - so the moment it left the ground it
		// stopped replicating. The client saw it rise for the two or three ticks the
		// floor contact survived take-off, and then hang at that height until it
		// landed and a contact put it back on the wire. Which reads exactly as "it
		// jumps, then freezes in mid-air and never comes down".
		fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
			const auto *seen = store.Get<Transform>(root);
			REQUIRE(seen != nullptr);
			CHECK_THAT(seen->Frame.Position.Y, Catch::Matchers::WithinAbs(landed, 0.5));
		});

		link.Stop(fixture.Worlds);
	}

	SECTION("a client viewport hands its keyboard to the character") {
		Frame frame;

		studio::Editor editor;
		editor.Universe = std::make_unique<Universe>();

		engine::parallel::Jobs::Start(1);
		engine::scene::RegisterSceneComponents();

		WorldSettings settings;
		settings.Name = Name("Scene");
		settings.TickRate = TICK_RATE;
		const WorldId authority = editor.Universe->Create(settings);

		// Furnished as `Editor::BuildWorld` furnishes one, which is what makes the
		// answer below an answer about the editor rather than about this fixture.
		editor.Universe->Enter(authority, [](Store &store, engine::ecs::Scheduler &systems) {
			engine::scene::RegisterSceneClasses();
			engine::scene::InstallServices(store);
			engine::physics::PreparePhysicsWorld(store);
			engine::physics::RegisterPhysicsSystems(systems);
			engine::scene::PrepareGravity(store);
			engine::scene::RegisterGravitySystem(systems);
			engine::scene::RegisterOwnershipSystem(systems);
			engine::physics::RegisterCharacterSystems(systems);

			engine::scene::PartDesc floor;
			floor.Size = Vector3{200.0f, 4.0f, 200.0f};
			floor.Frame = CFrame(Vector3{0.0f, -2.0f, 0.0f});
			floor.Simulated = false;

			const Entity ground = engine::scene::MakePart(store, floor);
			store.SetInstanceName(ground, "SpawnLocation");
			store.SetParent(ground, engine::scene::WorkspaceOf(store));
		});

		auto link = std::make_unique<PlayLink>();
		std::string error;
		REQUIRE(link->Start(*editor.Universe, authority, TICK_RATE, error, "client 1"));

		const WorldId replica = link->ReplicaWorld();

		// **Recorded as a run, because that is how the editor knows a world is a
		// client's.** `Editor::IsReplicaWorld` walks `Runs` and nothing else, so a
		// link the editor is not holding is a panel `DrivePlayer` refuses on its
		// first line - which is indistinguishable, from the outside, from a
		// keyboard that is simply ignored.
		studio::Editor::WorldRun run;
		run.World = authority;
		run.Mode = studio::RunMode::Play;
		run.Links.push_back(std::move(link));
		editor.Runs.push_back(std::move(run));

		PlayLink &live = *editor.Runs.front().Links.front();

		// `DrivePlayer` refuses a client whose player has not crossed yet.
		for (int beat = 0; beat < 8; beat++) {
			live.Step(*editor.Universe);
			editor.Universe->Tick(FRAME_SECONDS);
		}

		editor.Universe->Enter(replica, [](Store &store) {
			const auto *local = store.Resource<engine::scene::LocalPlayer>();
			REQUIRE(local != nullptr);
			INFO("the client never learned which player is its own");
			REQUIRE(engine::scene::CharacterOf(store, local->Instance) != engine::ecs::NULL_ENTITY);
		});

		frame.HoldKey(editor, SDLK_W, true);

		// Selection owns the keyboard. Pointer ownership adds mouse input, but a
		// hovered panel cannot make a client walk until that viewport is selected.
		CHECK(editor.DrivePlayer(replica, true, false, true));

		editor.Universe->Enter(replica, [](Store &store) {
			const auto *input = store.Resource<engine::scene::InputState>();
			REQUIRE(input != nullptr);

			// **The two facts the control script needs and the editor is the only
			// source of.** Focus, because `ControlModule` stops on an unfocused
			// window; and the key, because that is the whole message.
			CHECK(input->Focused);
			CHECK(input->IsKeyDown(engine::scene::KeyCode::W));
		});

		// A selected viewport keeps the keyboard while the pointer moves elsewhere,
		// but it must not receive that other panel's buttons or wheel.
		frame.HoldPointer(true, 1.0f);
		CHECK(editor.DrivePlayer(replica, false, false, true));
		editor.Universe->Enter(replica, [](Store &store) {
			const auto *input = store.Resource<engine::scene::InputState>();
			REQUIRE(input != nullptr);
			CHECK(input->Buttons == 0);
			CHECK(input->WheelDelta == 0.0f);
		});

		// Over its own panel the motion reaches scripts with no button but the
		// left one held, which is how an interface hears a drag.
		ImGui::GetIO().MouseDelta = ImVec2(3.0f, -2.0f);
		CHECK(editor.DrivePlayer(replica, true, false, true));
		ImGui::GetIO().MouseDelta = ImVec2(0.0f, 0.0f);
		editor.Universe->Enter(replica, [](Store &store) {
			const auto *input = store.Resource<engine::scene::InputState>();
			REQUIRE(input != nullptr);
			CHECK(input->IsButtonDown(engine::scene::MouseButton::Left));
			CHECK(input->MouseDelta.X == 3.0f);
			CHECK(input->MouseDelta.Y == -2.0f);
		});

		// A game with no body to walk, such as one that is a car, hears its keys
		// all the same.
		editor.Universe->Enter(authority, [](Store &store) {
			const Entity players = engine::scene::PlayersOf(store);
			store.GetMutable<engine::scene::PlayersServiceComponent>(players)->CharacterAutoLoads = false;
			store.EachChild(players, [&](Entity player) { engine::scene::RemoveCharacter(store, player); });
		});
		for (int beat = 0; beat < 8; beat++) {
			live.Step(*editor.Universe);
			editor.Universe->Tick(FRAME_SECONDS);
		}
		editor.Universe->Enter(replica, [](Store &store) {
			const auto *local = store.Resource<engine::scene::LocalPlayer>();
			REQUIRE(local != nullptr);
			REQUIRE(engine::scene::CharacterOf(store, local->Instance) == engine::ecs::NULL_ENTITY);
		});
		frame.HoldKey(editor, SDLK_E, true);
		CHECK(editor.DrivePlayer(replica, true, false, true));
		editor.Universe->Enter(replica, [](Store &store) {
			const auto *input = store.Resource<engine::scene::InputState>();
			REQUIRE(input != nullptr);
			CHECK(input->IsKeyDown(engine::scene::KeyCode::E));
		});

		// Clearing selection releases held input and any press edges that have not
		// reached a simulation tick yet.
		editor.Universe->Enter(replica, [](Store &store) {
			auto *input = store.ResourceMutable<engine::scene::InputState>();
			auto *controllers = store.ResourceMutable<engine::scene::ControllerState>();
			REQUIRE(input != nullptr);
			REQUIRE(controllers != nullptr);
			input->Pressed.Set(engine::scene::KeyCode::Space, true);
			input->PressedButtons = 1;
			controllers->Slots[0].Buttons = 1;
			controllers->Slots[0].PressedButtons = 1;
		});
		CHECK_FALSE(editor.DrivePlayer(replica, false, false, false));
		editor.Universe->Enter(replica, [](Store &store) {
			const auto *input = store.Resource<engine::scene::InputState>();
			const auto *controllers = store.Resource<engine::scene::ControllerState>();
			REQUIRE(input != nullptr);
			REQUIRE(controllers != nullptr);
			CHECK_FALSE(input->Focused);
			CHECK_FALSE(input->Pressed.Has(engine::scene::KeyCode::Space));
			CHECK(input->PressedButtons == 0);
			CHECK(controllers->Slots[0].Buttons == 0);
			CHECK(controllers->Slots[0].PressedButtons == 0);
		});

		// A world that is not a client's is never played, whatever is held over it:
		// the authority's own panel is the server's view and WASD flies its camera.
		CHECK_FALSE(editor.DrivePlayer(authority, true, false, true));

		editor.Runs.clear();
		editor.Universe.reset();
		engine::parallel::Jobs::Stop();
	}

	SECTION("a script's input goes to the focused client panel and nowhere else") {
		using namespace engine::scene;
		Frame frame;

		studio::Editor editor;
		editor.Universe = std::make_unique<Universe>();

		engine::parallel::Jobs::Start(1);
		RegisterSceneComponents();

		WorldSettings settings;
		settings.Name = Name("Scene");
		settings.TickRate = TICK_RATE;
		const WorldId authority = editor.Universe->Create(settings);
		editor.Universe->Enter(authority, [](Store &store, engine::ecs::Scheduler &systems) {
			RegisterSceneClasses();
			InstallServices(store);
			engine::physics::PreparePhysicsWorld(store);
			engine::physics::RegisterPhysicsSystems(systems);
			engine::physics::RegisterCharacterSystems(systems);

			PartDesc floor;
			floor.Size = Vector3{200.0f, 4.0f, 200.0f};
			floor.Frame = CFrame(Vector3{0.0f, -2.0f, 0.0f});
			floor.Simulated = false;
			const Entity ground = MakePart(store, floor);
			store.SetInstanceName(ground, "SpawnLocation");
			store.SetParent(ground, WorkspaceOf(store));
		});

		auto link = std::make_unique<PlayLink>();
		std::string error;
		REQUIRE(link->Start(*editor.Universe, authority, TICK_RATE, error, "client 1"));
		const WorldId replica = link->ReplicaWorld();
		studio::Editor::WorldRun run;
		run.World = authority;
		run.Mode = studio::RunMode::Play;
		run.Links.push_back(std::move(link));
		editor.Runs.push_back(std::move(run));
		PlayLink &live = *editor.Runs.front().Links.front();
		for (int beat = 0; beat < 8; beat++) {
			live.Step(*editor.Universe);
			editor.Universe->Tick(FRAME_SECONDS);
		}

		// The main panel shows the server and an extra one the client, in front.
		editor.Active = authority;
		const size_t panel = editor.AddExtraViewport();
		editor.ExtraAt(panel)->World = replica;
		editor.FocusedIsViewport = true;
		editor.FocusedViewport = panel;
		REQUIRE(panel < editor.Overlays.size());
		editor.Overlays[panel].Width = 640.0f;
		editor.Overlays[panel].Height = 480.0f;

		const AutomationOwner owner{77, {}};
		const auto refused = [&] {
			AutomationRefusal answer{};
			editor.Universe->Enter(replica, [&](Store &store) {
				answer = EnsureAutomation(store).Blocked();
			});
			return answer;
		};
		const auto press = [&](KeyCode key) {
			editor.Universe->Enter(replica, [&](Store &store) {
				InputAutomationEvent down;
				down.Kind = InputAutomationKind::Key;
				down.State = InputAutomationState::Down;
				down.Code = key;
				InputAutomationEvent move;
				move.Kind = InputAutomationKind::MouseMove;
				move.X = 320.0f;
				move.Y = 200.0f;
				InputAutomationEvent button;
				button.Kind = InputAutomationKind::MouseButton;
				button.State = InputAutomationState::Down;
				button.Button = "left";
				const uint64_t tick = store.Time().Tick;
				auto &automation = EnsureAutomation(store);
				automation.Queue("key", {{0, down}}, 0, tick, owner);
				automation.Queue("mouse", {{0, move}, {0, button}}, 0, tick, owner);
			});
		};
		// Whether the person's pointer is over the played panel.
		bool over = true;
		// One frame of the editor's, as far as it concerns input.
		const auto beat = [&](bool selected) {
			frame.HoldKey(editor, SDLK_F9, false);
			editor.DriveScriptInput();
			(void)editor.DrivePlayer(replica, selected && over, false, selected);
			live.Step(*editor.Universe);
			editor.Universe->Tick(FRAME_SECONDS);
		};
		const auto seen = [&](auto &&read) {
			editor.Universe->Enter(replica, [&](Store &store) { read(*store.Resource<InputState>()); });
		};

		beat(true);
		REQUIRE(refused() == AutomationRefusal::None);
		editor.Universe->Enter(replica, [](Store &store) {
			CHECK(EnsureAutomation(store).Viewport().X == 640.0f);
			CHECK(EnsureAutomation(store).Viewport().Y == 480.0f);
		});

		press(KeyCode::W);
		for (int count = 0; count < 3; count++)
			beat(true);
		seen([](const InputState &input) {
			CHECK(input.IsKeyDown(KeyCode::W));
			CHECK(input.IsButtonDown(MouseButton::Left));
		});
		CHECK(editor.ScriptOwnsPointer(panel));
		CHECK_FALSE(editor.ScriptOwnsPointer(0));
		CHECK_FALSE(editor.PlayedInput->ScriptNotice.Text().empty());
		// Studio's own interface heard none of it.
		CHECK_FALSE(ImGui::GetIO().MouseDown[0]);
		CHECK_FALSE(editor.PlayedInput->Translator.State().IsKeyDown(KeyCode::W));

		// Another panel in front takes the input away, and it does not come back held.
		editor.FocusedViewport = 0;
		beat(false);
		CHECK(refused() == AutomationRefusal::NotFocused);
		CHECK_FALSE(editor.PlayedInput->Scripted.State().Down.Any());
		editor.FocusedViewport = panel;
		beat(true);
		CHECK(refused() == AutomationRefusal::None);
		seen([](const InputState &input) {
			CHECK_FALSE(input.IsKeyDown(KeyCode::W));
			CHECK_FALSE(input.IsButtonDown(MouseButton::Left));
		});

		// The person's key stops it until it is pressed again.
		press(KeyCode::D);
		for (int count = 0; count < 3; count++)
			beat(true);
		seen([](const InputState &input) { CHECK(input.IsKeyDown(KeyCode::D)); });
		editor.PlayedInput->ScriptNotice.Toggle(0.0);
		beat(true);
		CHECK(refused() == AutomationRefusal::StoppedByUser);
		seen([](const InputState &input) { CHECK_FALSE(input.IsKeyDown(KeyCode::D)); });
		editor.PlayedInput->ScriptNotice.Toggle(0.0);
		beat(true);

		// A named action hears the script and the person as one player.
		using engine::inputactions::ActionsOf;
		uint64_t read = 0;
		editor.Universe->Enter(replica, [&](Store &store) {
			std::vector<engine::inputactions::MapIssue> issues;
			auto map = engine::inputactions::ParseMap(
				R"({"version": 1, "name": "Test", "actions": [
					{"name": "Fire", "bindings": ["keyboard/e"]},
					{"name": "Boost", "bindings": ["gamepad/button/west"]},
					{"name": "Aim", "bindings": ["mouse/button/secondary"]}]})",
				issues
			);
			REQUIRE(map.has_value());
			REQUIRE(ActionsOf(store) != nullptr);
			REQUIRE(ActionsOf(store)->SetLayer("test", 0, std::move(*map), issues));
		});
		const auto heard = [&] {
			std::string text;
			editor.Universe->Enter(replica, [&](Store &store) {
				const auto &ring = ActionsOf(store)->Transitions();
				for (; read < ring.Written; read++) {
					const engine::inputactions::ActionTransition &row = ring.At(read);
					const std::string_view name = row.Action.Text();
					if (row.Kind == engine::inputactions::TransitionKind::Changed ||
						(name != "Fire" && name != "Boost" && name != "Aim"))
						continue;
					if (!text.empty()) text += ' ';
					text += std::string(name) + ":" + std::string(engine::inputactions::Describe(row.Kind));
				}
			});
			return text;
		};
		const auto ask =
			[&](InputAutomationKind kind, InputAutomationState state, KeyCode code, uint64_t by) {
				editor.Universe->Enter(replica, [&](Store &store) {
					InputAutomationEvent event;
					event.Kind = kind;
					event.State = state;
					event.Code = code;
					event.Button = "right";
					EnsureAutomation(store).Queue("one", {{0, event}}, 0, store.Time().Tick, {by, {}});
				});
			};
		const auto beats = [&](bool selected = true) {
			for (int count = 0; count < 4; count++)
				beat(selected);
			return heard();
		};
		constexpr auto KEY = InputAutomationKind::Key;
		constexpr auto DOWN = InputAutomationState::Down;
		constexpr auto UP = InputAutomationState::Up;
		(void)beats();

		// Pressed once and let go of once, however many frames that takes.
		ask(KEY, DOWN, KeyCode::E, 77);
		CHECK(beats() == "Fire:Started Fire:Performed");
		ask(KEY, UP, KeyCode::E, 77);
		CHECK(beats() == "Fire:Completed");

		// Both hold the key: the first press and the last release are the action's.
		frame.HoldKey(editor, SDLK_E, true);
		CHECK(beats() == "Fire:Started Fire:Performed");
		ask(KEY, DOWN, KeyCode::E, 77);
		CHECK(beats() == "");
		frame.HoldKey(editor, SDLK_E, false);
		CHECK(beats() == "");
		// The person stops the script, and what it held is cancelled once.
		editor.PlayedInput->ScriptNotice.Toggle(0.0);
		CHECK(beats() == "Fire:Cancelled");
		editor.PlayedInput->ScriptNotice.Toggle(0.0);
		CHECK(beats() == "");

		// While the person holds it too, a stop says nothing.
		ask(KEY, DOWN, KeyCode::E, 77);
		CHECK(beats() == "Fire:Started Fire:Performed");
		frame.HoldKey(editor, SDLK_E, true);
		editor.PlayedInput->ScriptNotice.Toggle(0.0);
		CHECK(beats() == "");
		editor.PlayedInput->ScriptNotice.Toggle(0.0);
		frame.HoldKey(editor, SDLK_E, false);
		CHECK(beats() == "Fire:Completed");

		// Another panel in front cancels it once, and it does not come back.
		ask(KEY, DOWN, KeyCode::E, 77);
		CHECK(beats() == "Fire:Started Fire:Performed");
		editor.FocusedViewport = 0;
		CHECK(beats(false) == "Fire:Cancelled");
		editor.FocusedViewport = panel;
		CHECK(beats() == "");

		// A script that ends lets go in the same way.
		ask(KEY, DOWN, KeyCode::E, 77);
		CHECK(beats() == "Fire:Started Fire:Performed");
		editor.Universe->Enter(replica, [](Store &store) {
			EnsureAutomation(store).ReleaseRuntime(77, store.Time().Tick);
		});
		CHECK(beats() == "Fire:Cancelled");

		// A script's mouse is heard though the person's is over another panel, and the
		// person's clicks over there are not.
		over = false;
		SDL_Event click{};
		click.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
		click.button.button = SDL_BUTTON_RIGHT;
		click.button.down = true;
		editor.PlayedInput->Translator.HandleEvent(click);
		CHECK(beats() == "");
		click.type = SDL_EVENT_MOUSE_BUTTON_UP;
		click.button.down = false;
		editor.PlayedInput->Translator.HandleEvent(click);
		CHECK(beats() == "");
		ask(InputAutomationKind::MouseButton, DOWN, KeyCode::Unknown, 77);
		CHECK(beats() == "Aim:Started Aim:Performed");
		ask(InputAutomationKind::MouseButton, UP, KeyCode::Unknown, 77);
		CHECK(beats() == "Aim:Completed");

		// The script's pad takes the first free place of the panel's controllers.
		ask(InputAutomationKind::GamepadButton, DOWN, KeyCode::ButtonX, 77);
		CHECK(beats() == "Boost:Started Boost:Performed");
		ask(InputAutomationKind::GamepadButton, UP, KeyCode::ButtonX, 77);
		CHECK(beats() == "Boost:Completed");
		ask(InputAutomationKind::GamepadButton, DOWN, KeyCode::ButtonX, 77);
		CHECK(beats() == "Boost:Started Boost:Performed");
		editor.PlayedInput->ScriptNotice.Toggle(0.0);
		CHECK(beats() == "Boost:Cancelled");
		editor.PlayedInput->ScriptNotice.Toggle(0.0);

		// Stop takes the world away while a key is held.
		beat(true);
		press(KeyCode::A);
		for (int count = 0; count < 3; count++)
			beat(true);
		CHECK(editor.PlayedInput->Scripted.State().Down.Any());
		editor.Runs.front().Links.front()->Stop(*editor.Universe);
		editor.Runs.clear();
		frame.HoldKey(editor, SDLK_F9, false);
		editor.DriveScriptInput();
		CHECK_FALSE(editor.PlayedInput->Scripted.State().Down.Any());
		CHECK_FALSE(editor.PlayedInput->AutomatedWorld.IsValid());

		editor.Universe.reset();
		engine::parallel::Jobs::Stop();
	}

	SECTION("an emulated console plays the keyboard as a pad") {
		Frame frame;

		studio::Editor editor;
		editor.Universe = std::make_unique<Universe>();

		engine::parallel::Jobs::Start(1);
		engine::scene::RegisterSceneComponents();

		WorldSettings settings;
		settings.Name = Name("Scene");
		settings.TickRate = TICK_RATE;
		const WorldId authority = editor.Universe->Create(settings);
		editor.Universe->Enter(authority, [](Store &store, engine::ecs::Scheduler &systems) {
			engine::scene::RegisterSceneClasses();
			engine::scene::InstallServices(store);
			engine::physics::PreparePhysicsWorld(store);
			engine::physics::RegisterPhysicsSystems(systems);
			engine::scene::PrepareGravity(store);
			engine::scene::RegisterGravitySystem(systems);
			engine::scene::RegisterOwnershipSystem(systems);
			engine::physics::RegisterCharacterSystems(systems);

			engine::scene::PartDesc floor;
			floor.Size = Vector3{200.0f, 4.0f, 200.0f};
			floor.Frame = CFrame(Vector3{0.0f, -2.0f, 0.0f});
			floor.Simulated = false;
			const Entity ground = engine::scene::MakePart(store, floor);
			store.SetInstanceName(ground, "SpawnLocation");
			store.SetParent(ground, engine::scene::WorkspaceOf(store));
		});

		auto link = std::make_unique<PlayLink>();
		std::string error;
		REQUIRE(link->Start(*editor.Universe, authority, TICK_RATE, error, "client 1"));
		const WorldId replica = link->ReplicaWorld();
		studio::Editor::WorldRun run;
		run.World = authority;
		run.Mode = studio::RunMode::Play;
		run.Links.push_back(std::move(link));
		editor.Runs.push_back(std::move(run));
		PlayLink &live = *editor.Runs.front().Links.front();

		studio::DeviceEmulation console;
		console.Select(*studio::FindDevicePreset("console-1080"));

		// The device reaches the world before the body does: a control script
		// picks its scheme on start.
		CHECK_FALSE(editor.DrivePlayer(replica, false, false, true, &console));
		editor.Universe->Enter(replica, [](Store &store) {
			const auto *device = store.Resource<engine::scene::DeviceProfile>();
			REQUIRE(device != nullptr);
			CHECK(device->TenFoot);
			CHECK(device->Has(engine::scene::DeviceInput::Gamepad));
		});

		for (int beat = 0; beat < 8; beat++) {
			live.Step(*editor.Universe);
			editor.Universe->Tick(FRAME_SECONDS);
		}

		frame.HoldKey(editor, SDLK_W, true);
		frame.HoldKey(editor, SDLK_SPACE, true);
		CHECK(editor.DrivePlayer(replica, true, false, true, &console));
		editor.Universe->Enter(replica, [](Store &store) {
			const auto *input = store.Resource<engine::scene::InputState>();
			const auto *controllers = store.Resource<engine::scene::ControllerState>();
			REQUIRE(input != nullptr);
			REQUIRE(controllers != nullptr);
			// A console has no keyboard, so the keys are not keys...
			CHECK_FALSE(input->IsKeyDown(engine::scene::KeyCode::W));
			// ...they are the pad.
			const engine::scene::ControllerSlot &pad = controllers->Slots[0];
			CHECK(pad.Connected);
			CHECK(pad.IsDown(engine::scene::ControllerButton::A));
			CHECK(pad.Axes[static_cast<size_t>(engine::scene::ControllerAxis::LeftY)] == -1.0f);
			CHECK(input->LastSource == engine::scene::InputSource::Gamepad1);
		});

		// A real pad that is plugged in but idle keeps slot 0, and the keyboard's
		// pad moves to the next slot rather than going away.
		SDL_Event plugged{};
		plugged.type = SDL_EVENT_GAMEPAD_ADDED;
		plugged.gdevice.which = 42;
		REQUIRE(editor.PlayedInput->Translator.HandleEvent(plugged));
		frame.HoldKey(editor, SDLK_SPACE, false);
		CHECK(editor.DrivePlayer(replica, true, false, true, &console));
		editor.Universe->Enter(replica, [](Store &store) {
			const auto *input = store.Resource<engine::scene::InputState>();
			const auto *controllers = store.Resource<engine::scene::ControllerState>();
			REQUIRE(input != nullptr);
			REQUIRE(controllers != nullptr);
			CHECK(controllers->Slots[0].Connected);
			CHECK(
				controllers->Slots[0].Axes[static_cast<size_t>(engine::scene::ControllerAxis::LeftY)] == 0.0f
			);
			const engine::scene::ControllerSlot &pad = controllers->Slots[1];
			CHECK(pad.Connected);
			CHECK(pad.Axes[static_cast<size_t>(engine::scene::ControllerAxis::LeftY)] == -1.0f);
			CHECK(input->LastSource == engine::scene::InputSource::Gamepad2);
		});

		// Back to the panel preset: the device goes and the keyboard is a keyboard.
		console.Select(0);
		CHECK(editor.DrivePlayer(replica, true, false, true, &console));
		editor.Universe->Enter(replica, [](Store &store) {
			CHECK_FALSE(store.HasResource<engine::scene::DeviceProfile>());
			const auto *input = store.Resource<engine::scene::InputState>();
			REQUIRE(input != nullptr);
			CHECK(input->IsKeyDown(engine::scene::KeyCode::W));
		});

		// A headset writes its tracked poses into the world.
		studio::DeviceEmulation headset;
		headset.Select(*studio::FindDevicePreset("vr-pc"));
		headset.Headset.Yaw = 0.5f;
		CHECK(editor.DrivePlayer(replica, true, false, true, &headset));
		editor.Universe->Enter(replica, [](Store &store) {
			const auto *tracked = store.Resource<engine::scene::HeadsetState>();
			REQUIRE(tracked != nullptr);
			CHECK(tracked->Tracked[static_cast<size_t>(engine::scene::UserCFrame::Head)]);
			CHECK(tracked->Pose(engine::scene::UserCFrame::Head).LookVector().X < 0.0f);
		});

		// A phone's fingers are the translator's, copied whole into the world.
		studio::DeviceEmulation phone;
		phone.Select(*studio::FindDevicePreset("phone-island"));
		editor.PlayedInput->Translator.SetTouchSurface(engine::core::Vector2{393.0f, 852.0f});
		SDL_Event finger{};
		finger.type = SDL_EVENT_FINGER_DOWN;
		finger.tfinger.touchID = 7;
		finger.tfinger.fingerID = 1;
		finger.tfinger.x = 0.5f;
		finger.tfinger.y = 0.25f;
		REQUIRE(editor.PlayedInput->Translator.HandleSyntheticEvent(finger));
		CHECK(editor.DrivePlayer(replica, true, false, true, &phone));
		editor.Universe->Enter(replica, [](Store &store) {
			CHECK_FALSE(store.HasResource<engine::scene::HeadsetState>());
			const auto *touches = store.Resource<engine::scene::TouchState>();
			REQUIRE(touches != nullptr);
			CHECK(touches->Enabled);
			CHECK(touches->Active == 1);
			REQUIRE(touches->Written > 0);
			const engine::scene::TouchEvent &started = touches->At(touches->Written - 1);
			CHECK(started.Position.X == 196.5f);
			CHECK(started.Position.Y == 213.0f);
		});

		// Played no more, the panel hears its finger lift and nothing after it,
		// and playing it again does not replay what it missed.
		const auto heard = [&] {
			uint64_t written = 0;
			editor.Universe->Enter(replica, [&](Store &store) {
				written = store.Resource<engine::scene::TouchState>()->Written;
			});
			return written;
		};
		finger.type = SDL_EVENT_FINGER_UP;
		REQUIRE(editor.PlayedInput->Translator.HandleSyntheticEvent(finger));
		CHECK_FALSE(editor.DrivePlayer(replica, false, false, false, &phone));
		editor.Universe->Enter(replica, [](Store &store) {
			const auto *touches = store.Resource<engine::scene::TouchState>();
			CHECK(touches->Active == 0);
			bool ended = false;
			for (uint64_t at = touches->Oldest(); at < touches->Written; at++)
				ended = ended || touches->At(at).Kind == engine::scene::TouchEventKind::Ended;
			CHECK(ended);
		});
		const uint64_t after = heard();
		finger.type = SDL_EVENT_FINGER_DOWN;
		REQUIRE(editor.PlayedInput->Translator.HandleSyntheticEvent(finger));
		CHECK_FALSE(editor.DrivePlayer(replica, false, false, false, &phone));
		CHECK(editor.DrivePlayer(replica, true, false, true, &phone));
		CHECK(heard() == after);

		// Fingers injected while the server's panel has the focus, as it has when
		// Play starts, go to the panel that shows the client.
		editor.Active = authority;
		editor.FocusedIsViewport = true;
		editor.FocusedViewport = 0;
		const size_t panel = editor.AddExtraViewport();
		editor.ExtraAt(panel)->World = replica;
		CHECK(editor.TouchViewport() == 0);
		editor.PanelPreview(panel).Device.Select(*studio::FindDevicePreset("phone-island"));
		CHECK(editor.TouchViewport() == panel);
		editor.ExtraAt(panel)->Open = false;
		CHECK(editor.TouchViewport() == 0);

		editor.Runs.clear();
		editor.Universe.reset();
		engine::parallel::Jobs::Stop();
	}

	SECTION("only the selected client viewport receives input") {
		// Hovering or panning another viewport must not redirect input away from
		// the selected client. The unselected world is still visited to release
		// anything it received before selection moved.
		Frame frame;

		studio::Editor editor;
		editor.Universe = std::make_unique<Universe>();

		engine::parallel::Jobs::Start(1);
		engine::scene::RegisterSceneComponents();

		WorldSettings settings;
		settings.Name = Name("Scene");
		settings.TickRate = TICK_RATE;
		const WorldId authority = editor.Universe->Create(settings);

		editor.Universe->Enter(authority, [](Store &store, engine::ecs::Scheduler &systems) {
			engine::scene::RegisterSceneClasses();
			engine::scene::InstallServices(store);
			engine::physics::PreparePhysicsWorld(store);
			engine::physics::RegisterPhysicsSystems(systems);
			engine::scene::PrepareGravity(store);
			engine::scene::RegisterGravitySystem(systems);
			engine::scene::RegisterOwnershipSystem(systems);
			engine::physics::RegisterCharacterSystems(systems);

			engine::scene::PartDesc floor;
			floor.Size = Vector3{200.0f, 4.0f, 200.0f};
			floor.Frame = CFrame(Vector3{0.0f, -2.0f, 0.0f});
			floor.Simulated = false;

			const Entity ground = engine::scene::MakePart(store, floor);
			store.SetInstanceName(ground, "SpawnLocation");
			store.SetParent(ground, engine::scene::WorkspaceOf(store));
		});

		// Two clients, because one cannot show either half of this.
		studio::Editor::WorldRun run;
		run.World = authority;
		run.Mode = studio::RunMode::Play;
		for (int client = 0; client < 2; client++) {
			auto link = std::make_unique<PlayLink>();
			std::string error;
			REQUIRE(link->Start(
				*editor.Universe, authority, TICK_RATE, error, "client " + std::to_string(client + 1)
			));
			run.Links.push_back(std::move(link));
		}
		editor.Runs.push_back(std::move(run));

		const WorldId first = editor.Runs.front().Links[0]->ReplicaWorld();
		const WorldId second = editor.Runs.front().Links[1]->ReplicaWorld();

		for (int beat = 0; beat < 8; beat++) {
			for (const std::unique_ptr<PlayLink> &link : editor.Runs.front().Links) {
				link->Step(*editor.Universe);
			}
			editor.Universe->Tick(FRAME_SECONDS);
		}

		// Two panels, one per client, laid out the way `Editor::SpawnPlayer` lays
		// them out. A fresh editor deliberately starts with one panel, so this
		// fixture creates the two additional panel records it needs.
		editor.Extras.resize(2);
		REQUIRE(editor.Extras.size() >= 2);
		editor.Extras[0].Open = true;
		editor.Extras[0].World = first;
		editor.Extras[1].Open = true;
		editor.Extras[1].World = second;

		// The pointer is in the first panel and the second has a drag in progress.
		editor.Extras[0].Hovered = true;
		editor.Extras[1].Panning = true;
		editor.FocusedViewport = 1;
		editor.FocusedIsViewport = true;

		const auto intentIn = [&editor](WorldId world) {
			float magnitude = 0.0f;
			bool focused = false;
			editor.Universe->Enter(world, [&](Store &store) {
				// What the control script would walk: W held in a focused window.
				const auto *input = store.Resource<engine::scene::InputState>();
				focused = input->Focused;
				magnitude = focused && input->IsKeyDown(engine::scene::KeyCode::W) ? 1.0f : 0.0f;
			});
			return std::pair<float, bool>{magnitude, focused};
		};

		frame.HoldKey(editor, SDLK_W, true);
		editor.DriveCamera();

		const auto [walking, hasKeyboard] = intentIn(first);
		CHECK(hasKeyboard);
		CHECK(walking > 0.5f);

		const auto [idle, stuck] = intentIn(second);
		CHECK_FALSE(stuck);
		CHECK(idle < 0.01f);

		// Moving the pointer over the second viewport does not hand the keyboard to
		// it. The first remains selected until the person explicitly selects another
		// viewport.
		editor.Extras[0].Hovered = false;
		editor.DriveCamera();

		CHECK(intentIn(first).first > 0.5f);
		CHECK(intentIn(second).first < 0.01f);

		// Selection changes ownership. The first world releases its held key on the
		// same frame that the second starts receiving it.
		editor.FocusedViewport = 2;
		editor.DriveCamera();

		CHECK(intentIn(second).first > 0.5f);
		CHECK(intentIn(first).first < 0.01f);

		// Nothing under the pointer and no viewport focused: everybody lets go.
		// Alt-tabbing away while holding W must not leave a character walking.
		editor.Extras[1].Panning = false;
		editor.FocusedIsViewport = false;
		editor.DriveCamera();

		CHECK(intentIn(first).first < 0.01f);
		CHECK(intentIn(second).first < 0.01f);

		editor.Runs.clear();
		editor.Universe.reset();
		engine::parallel::Jobs::Stop();
	}

	SECTION("the default player scripts walk and jump from a selected client viewport") {
		// The whole keyboard path Studio Play uses, with nothing standing in: SDL
		// key events into the editor's translator, `Editor::DriveCamera` choosing
		// the selected panel, the replica's own `PlayerScriptsLoader` running
		// `ControlModule` at render step, `PlayLink` sending the move, and the
		// authority's `CharacterController` walking the body. The panel stays
		// unselected for a while first, and two frames are drawn per tick, so a
		// focus edge that only lives for one frame is lost here as it is on a
		// screen faster than the tick rate.
		Frame frame;

		studio::Editor editor;
		editor.Universe = std::make_unique<Universe>();

		engine::parallel::Jobs::Start(1);
		engine::scene::RegisterSceneComponents();

		WorldSettings settings;
		settings.Name = Name("Scene");
		settings.TickRate = TICK_RATE;
		const WorldId authority = editor.Universe->Create(settings);

		editor.Universe->Enter(authority, [](Store &store, engine::ecs::Scheduler &systems) {
			engine::scene::RegisterSceneClasses();
			client::InstallPresentation(store, systems, 256);
			engine::scene::InstallServices(store);
			REQUIRE(engine::script::InstallDefaultPlayerScripts(store) != engine::ecs::NULL_ENTITY);
			engine::physics::PreparePhysicsWorld(store);
			engine::physics::RegisterPhysicsSystems(systems);
			engine::scene::PrepareGravity(store);
			engine::scene::RegisterGravitySystem(systems);
			engine::scene::RegisterOwnershipSystem(systems);

			engine::scene::PartDesc floor;
			floor.Size = Vector3{200.0f, 4.0f, 200.0f};
			floor.Frame = CFrame(Vector3{0.0f, -2.0f, 0.0f});
			floor.Simulated = false;
			const Entity ground = engine::scene::MakePart(store, floor);
			store.SetInstanceName(ground, "SpawnLocation");
			store.SetParent(ground, engine::scene::WorkspaceOf(store));

			// `Editor::BeginRun`'s roles for Play.
			engine::script::RuntimeLimits limits;
			limits.Role = engine::script::HostRole{.Server = true, .Client = true, .Studio = true};
			std::string failure;
			REQUIRE(engine::game::StartWorldScripts(store, systems, limits, failure) != nullptr);
			INFO(failure);
			REQUIRE(failure.empty());
		});

		auto started = std::make_unique<PlayLink>();
		std::string error;
		REQUIRE(started->Start(*editor.Universe, authority, TICK_RATE, error, "client 1"));
		const WorldId replica = started->ReplicaWorld();
		studio::Editor::WorldRun run;
		run.World = authority;
		run.Mode = studio::RunMode::Play;
		run.Links.push_back(std::move(started));
		editor.Runs.push_back(std::move(run));
		PlayLink &link = *editor.Runs.front().Links.front();

		// One client panel, laid out as `Editor::SpawnPlayer` lays it out.
		editor.ShowViewport = false;
		editor.Extras.resize(1);
		editor.Extras[0].Open = true;
		editor.Extras[0].World = replica;
		editor.FocusedViewport = 1;
		editor.FocusedIsViewport = false;

		// One tick: two drawn frames, each pumping the translator, driving the
		// panels and running the replica's render step, as `Editor` does.
		const auto tick = [&](std::optional<std::pair<SDL_Keycode, bool>> key = std::nullopt) {
			for (int drawn = 0; drawn < 2; drawn++) {
				editor.PlayedInput->Translator.BeginFrame();
				if (key && drawn == 0) {
					SDL_Event event{};
					event.type = key->second ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
					event.key.key = key->first;
					event.key.down = key->second;
					editor.PlayedInput->Translator.HandleEvent(event);
				}
				if (frame.Open) ImGui::EndFrame();
				ImGui::NewFrame();
				frame.Open = true;
				editor.DriveCamera();
				editor.PlayedInput->Translator.ConsumePresentation();
				editor.PlayedInput->Scripted.ConsumePresentation();
				(void)editor.Universe->Present(replica, FRAME_SECONDS * 0.5f, 1.0f);
			}
			link.Step(*editor.Universe);
			editor.Universe->Tick(FRAME_SECONDS);
		};

		const auto rootIn = [&](WorldId world) {
			std::optional<Vector3> found;
			editor.Universe->Enter(world, [&](Store &store) {
				const auto *rig =
					store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, link.Player()));
				if (rig == nullptr) return;
				if (const auto *placement = store.Get<Transform>(rig->Root))
					found = placement->Frame.Position;
			});
			return found;
		};

		// The body crosses, the loader starts the player module and the character
		// settles, all while another panel has the keyboard.
		for (int beat = 0; beat < 90; beat++)
			tick();
		const std::optional<Vector3> standing = rootIn(authority);
		REQUIRE(standing.has_value());

		editor.FocusedIsViewport = true;
		tick(std::pair{SDLK_W, true});
		for (int beat = 0; beat < 60; beat++)
			tick();

		const std::optional<Vector3> walked = rootIn(authority);
		const std::optional<Vector3> seen = rootIn(replica);
		REQUIRE(walked.has_value());
		REQUIRE(seen.has_value());
		INFO("authority " << walked->X << "," << walked->Y << "," << walked->Z);
		CHECK(Vector3{walked->X - standing->X, 0.0f, walked->Z - standing->Z}.Magnitude() > 3.0f);
		CHECK(Vector3{seen->X - standing->X, 0.0f, seen->Z - standing->Z}.Magnitude() > 3.0f);

		// Space from a standstill leaves the ground.
		tick(std::pair{SDLK_W, false});
		for (int beat = 0; beat < 60; beat++)
			tick();
		const float ground = rootIn(authority)->Y;
		tick(std::pair{SDLK_SPACE, true});
		float highest = ground;
		for (int beat = 0; beat < 30; beat++) {
			tick();
			highest = std::max(highest, rootIn(authority)->Y);
		}
		tick(std::pair{SDLK_SPACE, false});
		CHECK(highest > ground + 1.0f);

		editor.Runs.clear();
		editor.Universe.reset();
		engine::parallel::Jobs::Stop();
	}
}

TEST_CASE("a player's character follows it in, across worlds and out", "[studio][playlink]") {
	SECTION("a game that loads no characters gets a player and no body") {
		Fixture fixture;
		fixture.Worlds.Enter(fixture.Authority, [](Store &store) {
			engine::scene::RegisterSceneClasses();
			engine::scene::InstallServices(store);
			store.GetMutable<engine::scene::PlayersServiceComponent>(engine::scene::PlayersOf(store))
				->CharacterAutoLoads = false;
		});

		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		REQUIRE(link.Player() != engine::ecs::NULL_ENTITY);
		fixture.Worlds.Enter(fixture.Authority, [&link](Store &store) {
			CHECK(engine::scene::CharacterOf(store, link.Player()) == engine::ecs::NULL_ENTITY);
		});
	}

	SECTION("a play link admits a player and gives it a body") {
		// **What made Play "both halves" rather than one half wearing both hats.**
		// A link has held an authority and a replica since v0.7 and nobody was in
		// the replica - it received state and had no player, no character and no way
		// to move one. These are the three facts that changed, and each of them is
		// silently wrong in a different way if it is missing:
		//
		//   * no player, and the client is a spectator;
		//   * no `LocalPlayer` in the replica, and the client cannot tell which of
		//     the characters it is looking at is its own;
		//   * no route for its intent, and the keyboard reaches nothing.
		Fixture fixture;

		// A player is a child of the `Players` service, so furnish the test world
		// before admitting one.
		fixture.Worlds.Enter(fixture.Authority, [](Store &store) {
			engine::scene::RegisterSceneClasses();
			engine::scene::InstallServices(store);
		});

		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));

		const Entity player = link.Player();
		REQUIRE(player != engine::ecs::NULL_ENTITY);

		Entity root;
		Entity humanoid;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			const Entity model = engine::scene::CharacterOf(store, player);
			REQUIRE(model != engine::ecs::NULL_ENTITY);

			const auto *rig = store.Get<engine::scene::Character>(model);
			REQUIRE(rig != nullptr);
			root = rig->Root;
			humanoid = rig->Humanoid;

			// Handed to the player, which is what makes a client's own movement
			// authoritative and nobody else's.
			CHECK(engine::scene::NetworkOwnerOf(store, root) == player);
		});

		// The replica is told which player is its own. It cannot be replicated - a
		// resource is one row and the answer differs per client - so this is the
		// studio's version of `game::JoinNotice`.
		fixture.Worlds.Enter(link.ReplicaWorld(), [player](Store &store) {
			const auto *local = store.Resource<engine::scene::LocalPlayer>();
			REQUIRE(local != nullptr);
			CHECK(local->Instance == player);
		});

		// The character crosses whole, which is a stronger claim than "rows
		// arrived": `Character` names two entities, and a replica holding the
		// component without the rows it points at is a character with no body.
		fixture.Step(link, 6);
		fixture.Worlds.Enter(link.ReplicaWorld(), [player](Store &store) {
			const Entity model = engine::scene::CharacterOf(store, player);
			REQUIRE(model != engine::ecs::NULL_ENTITY);
			REQUIRE(store.Get<engine::scene::Character>(model) != nullptr);
			CHECK(store.Alive(store.Get<engine::scene::Character>(model)->Root));
		});

		// --- and the control script's request reaches it ----------------------
		//
		// The replica's `ControlModule` turns W into `Player:Move(forward, true)`;
		// what that writes is an ordinary resource, so a test writes the same thing
		// and the rest of the path is the real one - `game::ReadLocalMove` in the
		// replica, the codec, `ApplyMoveInput` on the authority.
		fixture.Worlds.Enter(link.ReplicaWorld(), [](Store &store) {
			REQUIRE(engine::scene::SetLocalMove(store, Vector3{0.0f, 0.0f, -1.0f}, true));
		});

		fixture.Step(link);

		fixture.Worlds.Enter(fixture.Authority, [humanoid](Store &store) {
			const auto *body = store.Get<engine::scene::Humanoid>(humanoid);
			REQUIRE(body != nullptr);

			// **Non-zero and normalised**, which is the two halves of the contract:
			// the intent crossed at all, and the host normalised it rather than
			// trusting whatever length arrived.
			CHECK_THAT(
				engine::scene::CommandOf(store, humanoid).Move.Magnitude(),
				Catch::Matchers::WithinAbs(1.0, 0.001)
			);
		});

		// Stopping takes the player with it, or a body is owned for ever by
		// somebody who has gone - which is the case `scene.ownership`'s reclaim
		// exists for and the one this must not create.
		link.Stop(fixture.Worlds);
		fixture.Worlds.Enter(fixture.Authority, [player, root](Store &store) {
			CHECK_FALSE(store.Alive(player));
			CHECK_FALSE(store.Alive(root));
		});
	}

	SECTION("a teleport wakes the world it arrives in, even outside the run") {
		// **A client walking onto a teleport pad used to end that client**, and the
		// three facts that make it happen are all ordinary on their own.
		//
		// The source world destroys the player once the router has delivered the
		// teleport, whether or not the destination has admitted them yet. The
		// arrival is a payload sitting in the destination's inbox. And a world that
		// is not part of the run is suspended, so it never ticks, so it never
		// drains that inbox.
		//
		// The player therefore exists nowhere: destroyed in the source, unbuilt in
		// the destination. `Editor::FollowTeleports` searches every world for
		// `LOST_FRAMES`, finds nobody, and reports the client gone - which is what
		// the studio's own Playground does, because its pad names Arena and Arena
		// is not the scene being played.
		//
		// `UpdateWorldLifecycle` already knew how to answer this: a suspended world
		// with something in its letterbox is resumed, and it even says so in the
		// output log. It simply refused to look at a world outside the run before
		// deciding, which is the ordering this case pins.
		studio::Editor editor;
		editor.Universe = std::make_unique<Universe>();

		engine::parallel::Jobs::Start(1);
		engine::scene::RegisterSceneComponents();

		WorldSettings played;
		played.Name = Name("Scene");
		played.TickRate = TICK_RATE;
		const WorldId authority = editor.Universe->Create(played);

		// The destination, which nobody is playing. Exactly Arena's position in the
		// studio's new-game template.
		WorldSettings elsewhere;
		elsewhere.Name = Name("Arena");
		elsewhere.TickRate = TICK_RATE;
		const WorldId destination = editor.Universe->Create(elsewhere);

		editor.Universe->SetState(destination, engine::world::WorldState::Suspended);
		REQUIRE(editor.Universe->StateOf(destination) == engine::world::WorldState::Suspended);

		studio::Editor::WorldRun run;
		run.World = authority;
		run.Mode = studio::RunMode::Play;
		editor.Runs.push_back(std::move(run));

		// **Nothing has arrived yet, so the closed world stays closed.** Without
		// this half the case would pass against an editor that simply woke
		// everything, which is the fix nobody wants: it restarts scenes the author
		// deliberately stopped.
		editor.UpdateWorldLifecycle();
		CHECK(editor.Universe->StateOf(destination) == engine::world::WorldState::Suspended);

		// A teleport, as the router leaves one: a payload in the destination's
		// inbox, addressed from the world the player left.
		editor.Universe->Enter(destination, [](Store &store) {
			engine::world::Delivery arrival;
			arrival.Bus = engine::world::BusKind::Teleport;
			arrival.Key = Name("client 1");
			arrival.From = Name("Scene");

			// The resource itself is the driver's to create, and a world that has
			// never been delivered anything has none - so the arrival brings it,
			// exactly as the first delivery would.
			engine::world::Inbox inbox;
			inbox.Arrived.push_back(std::move(arrival));
			store.SetResource(std::move(inbox));
		});

		editor.UpdateWorldLifecycle();

		INFO("the arrival is still sitting in a world that will never tick to read it");
		CHECK(editor.Universe->StateOf(destination) == engine::world::WorldState::Active);

		editor.Runs.clear();
		editor.Universe.reset();
		engine::parallel::Jobs::Stop();
	}

	SECTION("a client that leaves takes its character with it") {
		// **A body outstays its owner and nothing ever collects it.** The character
		// is a `Model` under Workspace, so it is not reachable from the `Player`
		// once that instance is gone - `RemoveCharacter` is the only thing that
		// knows the two are connected, and it has to run *before* the player is
		// destroyed or the link between them is already cut.
		//
		// Left behind, it is a rig with a `Humanoid` nobody drives, a root part the
		// solver keeps awake, and six limbs `PoseCharacters` follows for the rest of
		// the session. Two clients joining and leaving leave two of them standing on
		// the spawn.
		// Furnished as `Editor::BuildWorld` furnishes one, so the rig under test is
		// the seven-part one a real client gets rather than whatever a bare store
		// happens to build.
		Fixture fixture;

		fixture.Worlds.Enter(fixture.Authority, [](Store &store, engine::ecs::Scheduler &systems) {
			engine::scene::RegisterSceneClasses();
			client::InstallPresentation(store, systems, 256);
			engine::scene::InstallServices(store);

			engine::physics::PreparePhysicsWorld(store);
			engine::physics::RegisterPhysicsSystems(systems);
			engine::scene::PrepareGravity(store);
			engine::scene::RegisterGravitySystem(systems);
			engine::scene::RegisterOwnershipSystem(systems);

			engine::scene::PartDesc floor;
			floor.Size = Vector3{200.0f, 4.0f, 200.0f};
			floor.Frame = CFrame(Vector3{0.0f, -2.0f, 0.0f});
			floor.Simulated = false;

			const Entity ground = engine::scene::MakePart(store, floor);
			store.SetInstanceName(ground, "SpawnLocation");
			store.SetParent(ground, engine::scene::WorkspaceOf(store));
		});

		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "client 1"));

		const Entity player = link.Player();
		REQUIRE(player != engine::ecs::NULL_ENTITY);

		fixture.Step(link, 8);

		Entity model = engine::ecs::NULL_ENTITY;
		size_t limbs = 0;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			model = engine::scene::CharacterOf(store, player);
			store.Each<const engine::scene::Humanoid>([&limbs](Entity, const engine::scene::Humanoid &) {
				limbs++;
			});
		});
		REQUIRE(model != engine::ecs::NULL_ENTITY);
		REQUIRE(limbs == 1);

		link.Stop(fixture.Worlds);

		// A tick after, because a rig torn down by a destroy has to survive the
		// systems that walk it - `PoseCharacters` follows a root it may no longer
		// have, and a limb outliving its model is exactly what this is looking for.
		fixture.Worlds.Tick(FRAME_SECONDS);

		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			CHECK_FALSE(store.Alive(player));

			INFO("the character is still standing there with nobody in it");
			CHECK_FALSE(store.Alive(model));

			// **The limbs and not only the model**, because destroying the root
			// alone leaves six parts following an entity that is not alive.
			size_t left = 0;
			store.Each<const engine::scene::Humanoid>([&left](Entity, const engine::scene::Humanoid &) {
				left++;
			});
			INFO("a humanoid outlived the player it belonged to");
			CHECK(left == 0);
		});
	}

	SECTION("a player destroyed by anything else loses its character too") {
		// **The registration, not the function.** `scene::ReclaimOrphanedCharacters`
		// has its own cases in `mono.engine/scene/tests/characters/Characters.cpp`; what this
		// one asks is whether anything ever calls it - which is the failure mode
		// that produced it, since the rule existed twice as a line two callers had
		// to remember and nowhere as a rule.
		//
		// So the player goes the way a script's `player:Destroy()` or an author
		// deleting one in the explorer would take it: no `RemoveCharacter`, no
		// `PlayLink::Stop`, just the instance gone and a tick afterwards.
		Fixture fixture;

		fixture.Worlds.Enter(fixture.Authority, [](Store &store, engine::ecs::Scheduler &systems) {
			engine::scene::RegisterSceneClasses();
			client::InstallPresentation(store, systems, 256);
			engine::scene::InstallServices(store);

			// **Prepared even though this case never simulates anything**, and
			// leaving it out is a fault that lands in a different test. Installing
			// the character systems installs the ground query, which reaches for
			// `physics::PhysicsWorld` - and reaching for a component *names* it, so
			// a world that never prepared one registers the name implicitly. The
			// next suite to call `PreparePhysicsWorld` then registers it explicitly,
			// which is an abort: "a type has one name". Catch2 shuffles, so it
			// aborts in whichever case happened to run afterwards.
			engine::physics::PreparePhysicsWorld(store);
		});

		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "client 1"));

		const Entity player = link.Player();
		REQUIRE(player != engine::ecs::NULL_ENTITY);

		fixture.Step(link, 4);

		Entity model = engine::ecs::NULL_ENTITY;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			model = engine::scene::CharacterOf(store, player);
		});
		REQUIRE(model != engine::ecs::NULL_ENTITY);

		fixture.Worlds.Enter(fixture.Authority, [player](Store &store) { store.DestroyInstance(player); });

		fixture.Worlds.Tick(FRAME_SECONDS);

		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			INFO("nothing in the tick collects a character whose player is gone");
			CHECK_FALSE(store.Alive(model));
		});

		link.Stop(fixture.Worlds);
	}

	SECTION("a client that crossed once can be found in the world it came from") {
		// **The return leg, which failed while the outbound one worked.** Walking
		// from the run's own scene into another arrived; walking back reported the
		// client gone, and the character it left behind stood there with nobody in
		// it.
		//
		// `Editor::Claimed` is what separates an arrival from a namesake - every run
		// names its clients the same way, so a universe with a client in seven
		// worlds holds seven players called "client 1". It filtered by the *run's*
		// world, and a run keeps the scene an author pressed Play on for its whole
		// life while the link inside it re-homes on every crossing. After one
		// teleport the two disagree.
		//
		// Which turned it into a comparison of `ecs::Entity` handles across a world
		// boundary. An entity is an index and a generation *within one store*, so
		// two worlds allocate the same numbers - and two worlds built by the same
		// script in the same order allocate them in the same order. The arriving
		// player matched the far world's player by number and read as already
		// claimed.
		studio::Editor editor;
		editor.Universe = std::make_unique<Universe>();

		engine::parallel::Jobs::Start(1);
		engine::scene::RegisterSceneComponents();

		const auto furnish = [](Store &store) {
			engine::scene::RegisterSceneClasses();
			engine::scene::InstallServices(store);
			engine::physics::PreparePhysicsWorld(store);
		};

		WorldSettings first;
		first.Name = Name("here");
		first.TickRate = TICK_RATE;
		const WorldId here = editor.Universe->Create(first);
		editor.Universe->Enter(here, furnish);

		WorldSettings second;
		second.Name = Name("there");
		second.TickRate = TICK_RATE;
		const WorldId there = editor.Universe->Create(second);
		editor.Universe->Enter(there, furnish);

		// A link started on `here`, as pressing Play makes one.
		auto link = std::make_unique<PlayLink>();
		std::string error;
		REQUIRE(link->Start(*editor.Universe, here, TICK_RATE, error, "client 1"));

		const Entity mine = link->Player();
		REQUIRE(mine != engine::ecs::NULL_ENTITY);

		studio::Editor::WorldRun run;
		run.World = here;
		run.Mode = studio::RunMode::Play;
		run.Links.push_back(std::move(link));
		editor.Runs.push_back(std::move(run));

		// Its own player, in its own world, is claimed. That is the whole job.
		CHECK(editor.Claimed(here, mine));

		// **And the same number in another world is not.** This is the assertion the
		// bug failed: nothing about `there` is claimed by a link living in `here`,
		// however the two stores happen to have numbered their rows.
		INFO("an entity handle only means something inside the store that minted it");
		CHECK_FALSE(editor.Claimed(there, mine));

		// Now the crossing: the link re-homes onto `there`, exactly as
		// `FollowTeleports` re-homes one, while its run keeps naming `here`.
		editor.Runs.front().Links.front()->Stop(*editor.Universe);

		auto moved = std::make_unique<PlayLink>();
		REQUIRE(moved->Start(*editor.Universe, there, TICK_RATE, error, "client 1"));
		const Entity theirs = moved->Player();
		editor.Runs.front().Links.front() = std::move(moved);

		REQUIRE(editor.Runs.front().World == here);
		REQUIRE(editor.Runs.front().Links.front()->AuthorityWorld() == there);

		CHECK(editor.Claimed(there, theirs));

		// **The return leg.** A player arriving back in `here` is not this link's,
		// wherever its number lands - and `theirs` is passed deliberately, because a
		// handle minted in `there` is exactly what used to match here by accident.
		INFO("the arrival read as already claimed, so no destination was found");
		CHECK_FALSE(editor.Claimed(here, theirs));

		editor.Runs.clear();
		editor.Universe.reset();
		engine::parallel::Jobs::Stop();
	}

	SECTION("stopping a world takes the clients that walked into it too") {
		// **A run owns a client and a client plays a world, and a portal is what
		// makes those two different worlds.** `FollowTeleports` re-homes a
		// `PlayLink` onto the scene its character walked into and leaves it in the
		// run an author pressed Play on, so after one crossing the run names one
		// world and the link plays another - which `Editor::Claimed` already had to
		// be taught.
		//
		// `EndRun` read the run's list, so it stopped the clients that left this
		// world and not the ones that arrived. Stop the server and its client stays
		// open: a live replica of an authority that is being destroyed and rebuilt
		// under it, listed under some other run, named after a scene it is no longer
		// in. That is the report, and this is it in two worlds.
		studio::Editor editor;
		editor.Universe = std::make_unique<Universe>();

		engine::parallel::Jobs::Start(1);
		engine::scene::RegisterSceneComponents();

		const auto furnish = [](Store &store) {
			engine::scene::RegisterSceneClasses();
			engine::scene::InstallServices(store);
			engine::physics::PreparePhysicsWorld(store);
		};

		WorldSettings first;
		first.Name = Name("here");
		first.TickRate = TICK_RATE;
		const WorldId here = editor.Universe->Create(first);
		editor.Universe->Enter(here, furnish);

		WorldSettings second;
		second.Name = Name("there");
		second.TickRate = TICK_RATE;
		const WorldId there = editor.Universe->Create(second);
		editor.Universe->Enter(there, furnish);

		// The client that crossed: started on `here`, playing `there`, still in
		// `here`'s run. This is the shape `FollowTeleports` leaves behind.
		auto crossed = std::make_unique<PlayLink>();
		std::string error;
		REQUIRE(crossed->Start(*editor.Universe, there, TICK_RATE, error, "client 1"));

		const WorldId replica = crossed->ReplicaWorld();
		REQUIRE(replica.IsValid());

		studio::Editor::WorldRun home;
		home.World = here;
		home.Mode = studio::RunMode::Play;
		home.Links.push_back(std::move(crossed));
		editor.Runs.push_back(std::move(home));

		// And the run for the world about to be stopped, which owns no client of
		// its own - the only one in the universe is somebody else's.
		studio::Editor::WorldRun destination;
		destination.World = there;
		destination.Mode = studio::RunMode::Play;
		editor.Runs.push_back(std::move(destination));

		const auto worldIsAlive = [&editor](WorldId id) {
			const std::vector<WorldId> &live = editor.Universe->Worlds();
			return std::find(live.begin(), live.end(), id) != live.end();
		};

		REQUIRE(worldIsAlive(replica));

		editor.EndRun(there);

		// **The client is gone, and its world with it.** Not "eventually", and not
		// "when its own run stops" - the authority it was watching is being taken
		// apart in this call.
		CHECK_FALSE(worldIsAlive(replica));

		REQUIRE(editor.Runs.size() == 1);
		CHECK(editor.Runs.front().World == here);
		CHECK(editor.Runs.front().Links.empty());

		editor.Runs.clear();
		editor.Universe.reset();
		engine::parallel::Jobs::Stop();
	}
}

TEST_CASE(
	"portal arrivals keep separate replicas until the destination joins",
	"[studio][playlink][portal][portal-incarnation]"
) {
	SECTION("arriving clients with the same label keep separate replica worlds") {
		Fixture fixture;
		PlayLink resident;
		PlayLink arriving;
		std::string error;
		REQUIRE(resident.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "same label"));
		const WorldId residentReplica = resident.ReplicaWorld();
		REQUIRE(arriving.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "same label"));
		REQUIRE(arriving.ReplicaWorld() != residentReplica);
		arriving.Stop(fixture.Worlds);
		CHECK(fixture.Worlds.NameOf(residentReplica).IsValid());
		CHECK(resident.IsRunning());
		resident.Stop(fixture.Worlds);
	}

	SECTION("a play link refuses a missing or non-player adoption before creating a replica") {
		Fixture fixture;
		Entity adopt = fixture.Spawn(1.0f);
		SECTION("the named entity is not a player") {}
		SECTION("the player reference is stale") {
			fixture.Worlds.Enter(fixture.Authority, [&](Store &store) { store.Destroy(adopt); });
		}
		const size_t worlds = fixture.Worlds.Count();
		PlayLink link;
		std::string error;
		CHECK_FALSE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "arriving", adopt));
		CHECK_FALSE(error.empty());
		CHECK_FALSE(link.IsRunning());
		CHECK(fixture.Worlds.Count() == worlds);
	}

	SECTION("portal handoff keeps its old replica until the exact chunked destination joins") {
		using namespace engine::scene;
		const bool removeDestination = GENERATE(false, true);
		Fixture fixture;
		RegisterSceneClasses();
		engine::script::RegisterPortalTransferComponents();
		WorldSettings destinationSettings;
		destinationSettings.Name = Name("OtherRoom");
		destinationSettings.TickRate = TICK_RATE;
		const WorldId destination = fixture.Worlds.Create(destinationSettings);
		for (const auto world : {fixture.Authority, destination}) {
			fixture.Worlds.Enter(world, [&](Store &store, engine::ecs::Scheduler &systems) {
				InstallServices(store);
				REQUIRE(engine::script::ConfigurePortalTransfers(store, world == destination ? 902 : 901));
				engine::script::RegisterTeleportAdmission(systems);
			});
		}
		// Real destination content makes the initial snapshot exceed one local
		// publish. The image keeps this assertion tied to the payload that used to
		// expose the portal join budget, rather than to a test-only link setting.
		std::vector<Entity> destinationGeometry;
		Entity destinationImage;
		std::vector<uint8_t> painted;
		fixture.Worlds.Enter(destination, [&](Store &store) {
			for (int index = 0; index < 128; ++index) {
				PartDesc part;
				part.Frame =
					CFrame(Vector3{static_cast<float>(index % 16), 1, static_cast<float>(index / 16)});
				part.Simulated = false;
				const Entity entity = MakePart(store, part);
				REQUIRE(entity != engine::ecs::NULL_ENTITY);
				store.SetParent(entity, WorkspaceOf(store));
				store.SetInstanceName(entity, "ArrivalGeometry" + std::to_string(index));
				destinationGeometry.push_back(entity);
			}
			destinationImage = store.CreateInstance(engine::scene::EditableImageClass(), "ArrivalImage");
			REQUIRE(destinationImage != engine::ecs::NULL_ENTITY);
			REQUIRE(store.SetParent(destinationImage, WorkspaceOf(store)));
			(void)engine::scene::SyncReplicate(store);
			REQUIRE(VisibleToClients(store, destinationImage));
			REQUIRE(engine::scene::ResizeEditableImage(store, destinationImage, 1024, 1024));
			auto *image = store.GetMutable<engine::scene::EditableImage>(destinationImage);
			REQUIRE(image != nullptr);
			// Noise, so compression leaves a join that takes several ticks.
			uint32_t noise = 1;
			for (uint8_t &byte : image->Pixels) {
				noise = noise * 1664525u + 1013904223u;
				byte = static_cast<uint8_t>(noise >> 24);
			}
			painted = image->Pixels;
			image->Revision++;
		});
		PlayLink departing;
		PlayLink resident;
		std::string error;
		REQUIRE(departing.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "shared label"));
		REQUIRE(resident.Start(fixture.Worlds, destination, TICK_RATE, error, "shared label"));
		fixture.Step(departing, 32);
		std::optional<CameraContinuation> original;
		fixture.Worlds.Enter(departing.ReplicaWorld(), [&](Store &store) {
			const Entity eye = client::AimReplicaViewer(store, {}, Camera{});
			REQUIRE(eye != engine::ecs::NULL_ENTITY);
			float distance = 5.0f;
			SECTION("first person") {
				distance = 0.0f;
			}
			SECTION("third person") {}
			PlaceFollowingEye(store, departing.Player(), distance, 0.7f, 0.15f);
			original = CaptureCameraContinuation(store);
			REQUIRE(original.has_value());
		});
		const PortalTransform through{
			CFrame(Vector3{10, 4, -8}) * CFrame::Angles(0.35f, 1.1f, 0.4f), {}, 0.7f
		};
		engine::script::PortalTransferId receipt;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			const auto *rig = store.Get<Character>(CharacterOf(store, departing.Player()));
			REQUIRE(rig != nullptr);
			store.GetMutable<Humanoid>(rig->Humanoid)->Health = 23;
			REQUIRE(
				engine::script::BeginPortalTransfer(
					store, departing.Player(), "OtherRoom", through, receipt, error
				)
			);
		});
		departing.ObservePortalTransfer(fixture.Worlds);
		REQUIRE(departing.PortalTransfer().has_value());
		CHECK(departing.PortalTransfer()->Id == receipt);
		CHECK_FALSE(departing.FindPortalArrival(fixture.Worlds).has_value());
		PlayLink unavailable;
		const size_t initialWorlds = fixture.Worlds.Count();
		CHECK_FALSE(unavailable.StartAfterPortal(fixture.Worlds, departing, TICK_RATE, error));
		CHECK(fixture.Worlds.Count() == initialWorlds);
		CHECK(departing.IsRunning());
		for (int tick = 0; tick < 12 && !departing.FindPortalArrival(fixture.Worlds); ++tick) {
			fixture.Step(departing);
			departing.ObservePortalTransfer(fixture.Worlds);
		}
		const auto arrival = departing.FindPortalArrival(fixture.Worlds);
		REQUIRE(arrival.has_value());
		CHECK(arrival->World == destination);
		CHECK(arrival->Player != resident.Player());
		const WorldId oldReplica = departing.ReplicaWorld();
		const Name oldReplicaName = fixture.Worlds.NameOf(oldReplica);
		const auto existingWorlds = fixture.Worlds.Worlds();
		auto successor = departing.AdvancePortalArrival(fixture.Worlds, TICK_RATE, error);
		REQUIRE(error.empty());
		REQUIRE(successor == nullptr);
		CHECK(departing.ReplicaWorld() == oldReplica);
		CHECK(fixture.Worlds.Find(oldReplicaName) == oldReplica);
		CHECK(fixture.Worlds.Count() == existingWorlds.size() + 1);
		WorldId joining;
		for (const WorldId world : fixture.Worlds.Worlds()) {
			if (std::find(existingWorlds.begin(), existingWorlds.end(), world) == existingWorlds.end())
				joining = world;
		}
		REQUIRE(joining.IsValid());
		fixture.Worlds.Enter(joining, [&](const Store &store) {
			CHECK_FALSE(store.Has<Transform>(destinationGeometry.back()));
			const auto *image = store.Get<engine::scene::EditableImage>(destinationImage);
			CHECK((image == nullptr || image->Pixels.size() < 1024u * 1024u * 4u));
		});
		if (removeDestination) {
			fixture.Worlds.Destroy(destination);
			successor = departing.AdvancePortalArrival(fixture.Worlds, TICK_RATE, error);
			CHECK(successor == nullptr);
			CHECK_FALSE(error.empty());
			CHECK(departing.ReplicaWorld() == oldReplica);
			CHECK(fixture.Worlds.Find(oldReplicaName) == oldReplica);
			CHECK_FALSE(fixture.Worlds.NameOf(joining).IsValid());
			departing.Stop(fixture.Worlds);
			resident.Stop(fixture.Worlds);
			return;
		}

		for (int frame = 0; frame < 128 && !successor; ++frame) {
			successor = departing.AdvancePortalArrival(fixture.Worlds, TICK_RATE, error);
			REQUIRE(error.empty());
			CHECK(departing.IsRunning());
			CHECK(fixture.Worlds.NameOf(departing.ReplicaWorld()).IsValid());
			fixture.Worlds.Tick(FRAME_SECONDS);
		}
		REQUIRE(successor != nullptr);
		PlayLink &arriving = *successor;
		CHECK(arriving.ReplicaWorld() == joining);
		CHECK(arriving.Report().TotalMessages > engine::replication::AuthoritySettings{}.ChunksPerTick);
		fixture.Worlds.Enter(joining, [&](const Store &store) {
			const size_t received =
				std::count_if(destinationGeometry.begin(), destinationGeometry.end(), [&](Entity entity) {
					return store.Has<Transform>(entity);
				});
			CHECK(received == destinationGeometry.size());
			const auto *image = store.Get<engine::scene::EditableImage>(destinationImage);
			REQUIRE(image != nullptr);
			CHECK(image->Width == 1024);
			CHECK(image->Height == 1024);
			CHECK(image->Pixels.size() == 1024u * 1024u * 4u);
			CHECK(store.ParentOf(destinationImage) == WorkspaceOf(store));
			CHECK((image->Pixels == painted));
		});
		CHECK(arriving.Player() == arrival->Player);
		CHECK(arriving.ReplicaWorld() != resident.ReplicaWorld());
		fixture.Worlds.Enter(arriving.ReplicaWorld(), [&](Store &store) {
			const auto *active = store.Resource<ActiveCamera>();
			REQUIRE(active != nullptr);
			const auto *rig = store.Get<Character>(CharacterOf(store, arriving.Player()));
			REQUIRE(rig != nullptr);
			const auto *subject = store.Get<CameraSubject>(active->Entity);
			REQUIRE(subject != nullptr);
			CHECK(subject->Target == rig->Humanoid);
			CHECK(subject->Automatic == original->Automatic);
			const CFrame expected = through.Place(original->Frame);
			const auto checkFrame = [&] {
				const CFrame actual = store.Get<Transform>(active->Entity)->Frame;
				CHECK((actual.Position - expected.Position).Magnitude() < 3 * WIRE_POSITION_TOLERANCE_METRES);
				CHECK((actual.LookVector() - expected.LookVector()).Magnitude() < 0.0001f);
				CHECK((actual.UpVector() - expected.UpVector()).Magnitude() < 0.0001f);
			};
			checkFrame();
		});
		departing.Stop(fixture.Worlds);
		fixture.Step(arriving, 32);
		fixture.Worlds.Enter(destination, [&](Store &store) {
			CHECK(PlayerCount(store) == 2);
			const auto *rig = store.Get<Character>(CharacterOf(store, arriving.Player()));
			REQUIRE(rig != nullptr);
			CHECK(store.Get<Humanoid>(rig->Humanoid)->Health == 23);
		});

		std::optional<CameraContinuation> returningCamera;
		fixture.Worlds.Enter(arriving.ReplicaWorld(), [&](Store &store) {
			returningCamera = CaptureCameraContinuation(store);
			REQUIRE(returningCamera.has_value());
		});
		const PortalTransform back{
			through.Frame.Inverse(), through.Point(through.Origin), 1.0f / through.Scale
		};
		REQUIRE(MapCameraContinuation(*returningCamera, back));
		engine::script::PortalTransferId returnReceipt;
		fixture.Worlds.Enter(destination, [&](Store &store) {
			REQUIRE(
				engine::script::BeginPortalTransfer(
					store, arriving.Player(), "Scene", back, returnReceipt, error
				)
			);
		});
		arriving.ObservePortalTransfer(fixture.Worlds);
		std::unique_ptr<PlayLink> returned;
		for (int frame = 0; frame < 128 && !returned; ++frame) {
			fixture.Step(arriving);
			arriving.ObservePortalTransfer(fixture.Worlds);
			returned = arriving.AdvancePortalArrival(fixture.Worlds, TICK_RATE, error);
			REQUIRE(error.empty());
			CHECK(fixture.Worlds.NameOf(arriving.ReplicaWorld()).IsValid());
		}
		REQUIRE(returned != nullptr);
		CHECK(returned->AuthorityWorld() == fixture.Authority);
		for (int frame = 0; frame < 16; ++frame) {
			if (frame != 0) fixture.Step(*returned);
			fixture.Worlds.Enter(returned->ReplicaWorld(), [&](Store &store) {
				const auto *active = store.Resource<ActiveCamera>();
				REQUIRE(active != nullptr);
				const auto *rig = store.Get<Character>(CharacterOf(store, returned->Player()));
				REQUIRE(rig != nullptr);
				const auto *subject = store.Get<CameraSubject>(active->Entity);
				REQUIRE(subject != nullptr);
				CHECK(subject->Target == rig->Humanoid);
				const auto actual = store.Get<Transform>(active->Entity)->Frame;
				CHECK(
					(actual.Position - returningCamera->Frame.Position).Magnitude() <
					6 * WIRE_POSITION_TOLERANCE_METRES
				);
				CHECK((actual.LookVector() - returningCamera->Frame.LookVector()).Magnitude() < 0.0001f);
				CHECK((actual.UpVector() - returningCamera->Frame.UpVector()).Magnitude() < 0.0001f);
			});
		}
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			CHECK(PlayerCount(store) == 1);
			CHECK(engine::script::PortalTransferPlayer(store, returnReceipt) == returned->Player());
		});
		arriving.Stop(fixture.Worlds);
		returned->Stop(fixture.Worlds);
		CHECK(resident.IsRunning());
		resident.Stop(fixture.Worlds);
	}

	SECTION("Studio portal incarnation survives restore and changes when its world is recreated") {
		studio::Editor editor;
		editor.Universe = std::make_unique<Universe>();
		engine::scene::RegisterSceneClasses();
		WorldSettings settings;
		settings.Name = Name("PortalIncarnationLifecycle");
		const WorldId original = editor.Universe->Create(settings);
		editor.PrepareWorldIn(original);
		const auto incarnation = [&](WorldId world) {
			uint64_t token = 0;
			editor.Universe->Enter(world, [&](const Store &store) {
				token = engine::script::PortalTransferIncarnation(store);
			});
			return token;
		};
		const uint64_t initial = incarnation(original);
		REQUIRE(initial != 0);
		editor.PrepareWorldIn(original);
		CHECK(incarnation(original) == initial);
		engine::core::ByteWriter snapshot;
		editor.Universe->Enter(original, [&](const Store &store) { REQUIRE(store.Save(snapshot)); });
		editor.Universe->Enter(original, [&](Store &store) {
			engine::core::ByteReader reader(snapshot.Bytes());
			REQUIRE(store.Load(reader));
		});
		editor.PrepareWorldIn(original);
		CHECK(incarnation(original) == initial);
		editor.Universe->Destroy(original);
		const WorldId recreated = editor.Universe->Create(settings);
		CHECK(recreated.Index == original.Index);
		editor.PrepareWorldIn(recreated);
		CHECK(incarnation(recreated) != 0);
		CHECK(incarnation(recreated) != initial);
	}
}

namespace {
	struct PortalWalkImages {
		engine::render::Renderer Render;
		engine::render::PortalImageHost Images;
		std::filesystem::path Directory;
		bool AuthorityVisual = false;
		WorldId ViewerWorld;
		Entity ViewerCamera;
		size_t Frame = 0;
		size_t ImportedFrames = 0;
		size_t GreenFrames = 0;
		size_t DestinationFrames = 0;
		explicit PortalWalkImages(Universe &worlds, bool firstPerson, bool authorityVisual)
			: Images(worlds, Render), AuthorityVisual(authorityVisual) {
			REQUIRE(SDL_Init(SDL_INIT_VIDEO));
			REQUIRE(Render.Initialise(nullptr));
			REQUIRE(worlds.ConfigurePresentation(700));
			const std::string prefix = authorityVisual ? "authority-" : "";
			Directory = engine::core::Paths::Base() / "portal-walk-gpu" /
						(prefix + (firstPerson ? "first" : "third"));
			std::filesystem::create_directories(Directory);
			engine::assets::MeshData mesh;
			mesh.Vertices = {
				{{-.5f, -.5f, 0}, {0, 0, 1}, {0, 1}},
				{{.5f, -.5f, 0}, {0, 0, 1}, {1, 1}},
				{{.5f, .5f, 0}, {0, 0, 1}, {1, 0}},
				{{-.5f, .5f, 0}, {0, 0, 1}, {0, 0}}
			};
			mesh.Indices = {0, 1, 2, 0, 2, 3, 2, 1, 0, 3, 2, 0};
			mesh.ComputeBounds();
			REQUIRE(Render.AddMesh(Name("walk-marker"), mesh));
			Vector3 extent;
			REQUIRE(Render.MeshExtentOf(Name("walk-marker"), extent));
			REQUIRE_FALSE(Render.MeshExtentOf(Name("walk-marker"), extent, Name("OtherRoom")));
			engine::assets::TextureData white;
			white.Width = white.Height = 1;
			white.Format = engine::assets::TextureFormat::RGBA8;
			white.Pixels.assign(4, std::byte{255});
			REQUIRE(Render.AddTexture(Name("walk-white"), white));
		}
		~PortalWalkImages() {
			Images.Clear();
			Render.Shutdown();
			SDL_QuitSubSystem(SDL_INIT_VIDEO);
		}
		void Draw(
			Universe &worlds,
			const PlayLink &link,
			bool expectDestination = false,
			bool backward = false,
			bool checkMarker = false
		) {
			using namespace engine;
			render::View view;
			auto visual = AuthorityVisual ? link.AuthorityWorld() : link.ReplicaWorld();
			render::SceneTarget target{65, 65};
			view.Target = &target;
			render::DrawList drawn;
			worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
				const auto *camera = store.Resource<scene::ActiveCamera>();
				REQUIRE(camera != nullptr);
				view.CameraFrame = store.Get<scene::Transform>(camera->Entity)->Frame;
				view.Camera = *store.Get<scene::Camera>(camera->Entity);
			});
			if (AuthorityVisual) {
				ViewerWorld = visual;
				worlds.Enter(visual, [&](Store &store) {
					if (!store.Alive(ViewerCamera)) {
						ViewerCamera = store.CreateInstance(scene::CameraClass(), "PortalWalkViewer");
						REQUIRE(ViewerCamera != ecs::NULL_ENTITY);
						store.Set(ViewerCamera, scene::TransientComponent{});
						store.SetParent(ViewerCamera, scene::WorkspaceOf(store));
					}
					store.Set(ViewerCamera, scene::Transform{view.CameraFrame});
					store.Set(ViewerCamera, view.Camera);
					store.SetResource(scene::ActiveCamera{ViewerCamera});
				});
			}
			for (auto world : worlds.Worlds()) {
				if (worlds.IsRemote(world)) continue;
				// This fixture's custom assets share the renderer's global residency.
				Images.SetContentOwner(world, {});
				worlds.Present(world, 0, 1);
			}
			INFO("image frame " << Frame);
			view.World = visual.Index;
			view.WorldName = worlds.NameOf(visual);
			if (AuthorityVisual || visual != link.ReplicaWorld()) {
				if (ViewerWorld.IsValid() && ViewerWorld != visual) {
					worlds.Enter(ViewerWorld, [&](Store &store) { store.Destroy(ViewerCamera); });
					ViewerCamera = ecs::NULL_ENTITY;
				}
				ViewerWorld = visual;
				worlds.Enter(visual, [&](Store &store) {
					// Match Editor::EnsureViewerCamera: an authority viewer is a
					// transient editor entity, outside the replica's predicted range.
					if (!store.Alive(ViewerCamera)) {
						ViewerCamera = store.CreateInstance(scene::CameraClass(), "PortalWalkViewer");
						REQUIRE(ViewerCamera != ecs::NULL_ENTITY);
						store.Set(ViewerCamera, scene::TransientComponent{});
						store.SetParent(ViewerCamera, scene::WorkspaceOf(store));
					}
					store.Set(ViewerCamera, scene::Transform{view.CameraFrame});
					store.Set(ViewerCamera, view.Camera);
					store.SetResource(scene::ActiveCamera{ViewerCamera});
				});
				worlds.Present(visual, 0, 1);
			}
			worlds.Enter(visual, [&](Store &store) {
				view.Lighting = scene::LightingOf(store);
				view.OverrideLighting = true;
				const auto *list = store.Resource<render::DrawList>();
				REQUIRE(list != nullptr);
				drawn.Instances = list->Instances;
				drawn.JointFrames = list->JointFrames;
			});
			view.Instances = drawn.Instances;
			view.JointFrames = drawn.JointFrames;
			std::vector<render::SurfaceView> surfaces;
			std::vector<render::WormholeImportedFace> faces;
			worlds.Enter(visual, [&](Store &store) {
				(void)client::CollectSurfaceViews(store, surfaces, &view);
			});
			client::UpdatePortalImages(
				worlds,
				Images,
				visual,
				view,
				{.Width = 65, .Height = 65, .MaximumExtent = 64},
				1,
				std::chrono::steady_clock::now(),
				{},
				&faces
			);
			view.Surfaces = surfaces;
			view.WormholeFaces = faces;
			bool imported = false;
			for (const auto &face : faces)
				imported = imported || face.Image != 0;
			ImportedFrames += imported;
			const auto path = Directory / (std::to_string(Frame++) + ".bmp");
			std::filesystem::remove(path);
			render::RequestSceneCapture(Render, path, 0);
			render::OverlayImage overlay;
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
			do {
				(void)Render.Render(std::span(&view, 1), overlay, nullptr, true);
				if (render::CapturePending(Render)) SDL_Delay(1);
			} while (render::CapturePending(Render) && std::chrono::steady_clock::now() < deadline);
			REQUIRE_FALSE(render::CapturePending(Render));
			INFO(path.string());
			std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> bitmap(
				SDL_LoadBMP(path.string().c_str()), SDL_DestroySurface
			);
			REQUIRE(bitmap != nullptr);
			std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> rgba(
				SDL_ConvertSurface(bitmap.get(), SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface
			);
			REQUIRE(rgba != nullptr);
			REQUIRE(rgba->w == 65);
			REQUIRE(rgba->h == 65);
			int probeX = 20, probeY = 20;
			if (backward) {
				// Keep the reverse probe on one authored point of the green panel
				// as its projected area shrinks away from the retreating camera.
				const auto marker = view.CameraFrame.PointToObjectSpace(Vector3{-5, 7, -14});
				REQUIRE(marker.Z < 0);
				const float extent = -marker.Z * std::tan(view.Camera.FieldOfViewRadians * .5f);
				probeX = std::clamp(int((.5f + marker.X / (2 * extent)) * 65), 10, 54);
				probeY = std::clamp(int((.5f - marker.Y / (2 * extent)) * 65), 10, 54);
			}
			const auto *pixel =
				static_cast<const uint8_t *>(rgba->pixels) + probeY * rgba->pitch + probeX * 4;
			const bool green = pixel[1] > pixel[0] + 30 && pixel[1] > pixel[2] + 30;
			GreenFrames += green;
			size_t destinationPixels = 0;
			for (int y = 0; y < rgba->h; ++y)
				for (int x = 0; x < rgba->w; ++x) {
					const auto *sample = static_cast<const uint8_t *>(rgba->pixels) + y * rgba->pitch + x * 4;
					const bool marker =
						sample[0] > sample[1] * 2 && sample[2] > sample[1] * 2 && sample[0] + sample[2] > 120;
					destinationPixels += marker;
				}
			if (checkMarker) DestinationFrames += destinationPixels > 8;
			INFO(
				"world " << view.WorldName.Text() << " rgb " << int(pixel[0]) << "," << int(pixel[1]) << ","
						 << int(pixel[2])
			);
			INFO("eye z " << view.CameraFrame.Position.Z << " imported " << imported);
			INFO("transfer stage " << (link.PortalTransfer() ? int(link.PortalTransfer()->Stage) : -1));
			if (expectDestination) CHECK(green);
		}
	};
}

static void
WalkTunnelsPortal(bool gpu, bool authorityVisual = false, bool diagonal = true, bool shortTunnel = true) {
	// Load the shipped scene rather than rebuilding its panes. Both tunnel pairs
	// keep a replica camera attached while their physical walk changes length.
	struct RestoreAssets {
		std::filesystem::path Previous;
		~RestoreAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};
	const RestoreAssets restoreAssets{engine::core::Paths::Assets()};
	// The renderer reads its shaders while it starts. The test binary stages those
	// beside itself; examples are staged under the parent assets directory.
	engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base());
	Fixture fixture;
	std::unique_ptr<PortalWalkImages> images;
	if (gpu) images = std::make_unique<PortalWalkImages>(fixture.Worlds, false, authorityVisual);
	engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
	// As the editor does before its first world: the demo makes images by class name.
	engine::scene::RegisterSceneClasses();
	fixture.Worlds.Enter(fixture.Authority, [](Store &store, engine::ecs::Scheduler &systems) {
		// This is Editor::PrepareWorld's order. `LoadScene` is deliberately not
		// used here because it installs the standalone loader's own schedule;
		// Studio stores the authored script, then BeginRun starts it once.
		client::InstallPresentation(store, systems, 256);
		engine::scene::InstallServices(store);
		// The engine's default player scripts, as `Editor::PrepareWorld` installs
		// them, for the character controller the run binds. Without the loader:
		// this case aims the eye and holds the move itself.
		DropPlayerScriptsLoader(store, engine::script::InstallDefaultPlayerScripts(store));
		engine::physics::PreparePhysicsWorld(store);
		engine::physics::RegisterPhysicsSystems(systems);
		engine::scene::PrepareGravity(store);
		engine::scene::RegisterGravitySystem(systems);
		engine::scene::RegisterOwnershipSystem(systems);
		const Entity program =
			engine::script::MakeScript(store, engine::examples::ExamplePath("Tunnels.luau"), "Tunnels");
		REQUIRE(program != engine::ecs::NULL_ENTITY);
		REQUIRE(store.SetParent(program, store.FindFirstRoot("ServerScriptService")));
		// What stands round the tunnels comes from here, so the walk is through the whole demo.
		REQUIRE(engine::examples::MountSceneLibraries(store, program, "Tunnels.luau") > 0);
		REQUIRE(
			engine::examples::MountDemoCamera(store, engine::examples::ExamplePath("Tunnels.luau")) !=
			engine::ecs::NULL_ENTITY
		);
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole{.Server = true, .Client = true, .Studio = true};
		std::string error;
		REQUIRE(engine::game::StartWorldScripts(store, systems, limits, error) != nullptr);
		INFO(error);
		REQUIRE(error.empty());
	});
	fixture.Worlds.Enter(fixture.Authority, [](Store &store) {
		const Entity floor = store.FindFirstChild(engine::scene::WorkspaceOf(store), "ShortInteriorFloor");
		REQUIRE(floor != engine::ecs::NULL_ENTITY);
		const auto *collider = store.Get<engine::scene::Collider>(floor);
		REQUIRE(collider != nullptr);
		// The isolated room has no plain below it. Its own floor must therefore
		// remain a solid collider after the script builds the portal pair.
		CHECK_FALSE(collider->Trigger);
	});
	if (gpu) {
		fixture.Worlds.Enter(fixture.Authority, [shortTunnel](Store &store) {
			// This exists only in the GPU fixture. It is visible only from the far side
			// of the forward portal, so its pixels prove the destination is visible
			// through the pane before the player body crossed.
			engine::scene::PartDesc marker;
			marker.Mesh = Name("walk-marker");
			marker.Frame = CFrame(shortTunnel ? Vector3{0.0f, -37.0f, 10.0f} : Vector3{-20.0f, 3.0f, -15.5f});
			marker.Size = {8.0f, 6.0f, .01f};
			const Entity panel = engine::scene::MakePart(store, marker);
			store.SetParent(panel, engine::scene::WorkspaceOf(store));
			store.GetMutable<engine::scene::Collider>(panel)->Trigger = true;
			store.GetMutable<engine::scene::Visual>(panel)->Tint = engine::core::Color3{1.0f, .02f, .8f};
			const Entity white = store.CreateInstance(engine::scene::MaterialClass(), "WalkWhite");
			const Name map("walk-white");
			REQUIRE(store.SetProperty(white, Name("ColorMap"), &map, sizeof(map)));
			REQUIRE(store.SetParent(white, store.FindFirstRoot("ReplicatedStorage")));
			REQUIRE(store.SetProperty(panel, Name("MaterialInstance"), &white, sizeof(white)));
		});
	}

	PlayLink link;
	std::string error;
	REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
	fixture.Step(link, 30);

	Entity root;
	fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
		const auto *rig =
			store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, link.Player()));
		REQUIRE(rig != nullptr);
		root = rig->Root;
		const Vector3 start = shortTunnel
								  ? (diagonal ? Vector3{15.86f, 3.0f, 7.0f} : Vector3{20.0f, 3.0f, 7.0f})
								  : Vector3{-20.0f, 3.0f, 15.5f};
		store.Set(root, Transform{CFrame(start)});
		if (auto *motion = store.GetMutable<engine::scene::Motion>(root)) {
			motion->Linear = {};
			motion->Angular = {};
		}
	});
	fixture.Step(link, 8);

	// The route from the spawn at (0, 30) to the east mouth approaches from the
	// north west. The aligned variant keeps the player in the centre of the
	// remote corridor after the crossing.
	const float yaw = shortTunnel && diagonal ? -0.60375f : 0.0f;
	const Entity player = link.Player();
	fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
		REQUIRE(client::AimReplicaViewer(store, {}, engine::scene::Camera{}) != engine::ecs::NULL_ENTITY);
		PlaceFollowingEye(store, player, 12.0f, yaw);
		// W held, as the `ControlModule` turns it into `Player:Move`.
		REQUIRE(engine::scene::SetLocalMove(store, Vector3{0.0f, 0.0f, -1.0f}, true));
	});
	{
		fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
			PlaceFollowingEye(store, player, 0.0f, yaw);
		});
		fixture.Worlds.Present(link.ReplicaWorld(), FRAME_SECONDS, 1.0f);
		if (images) images->Draw(fixture.Worlds, link, false, false, true);
		fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
			PlaceFollowingEye(store, player, 12.0f, yaw);
		});
	}

	bool crossed = false;
	int crossedTick = -1;
	Vector3 crossingPosition;
	float lowestY = 1000.0f;
	for (int tick = 0; tick < 240 && (!crossed || tick < crossedTick + 60); ++tick) {
		INFO("walk tick " << tick);
		fixture.Step(link);
		// The eye the camera script keeps behind the walking body.
		if (images)
			fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
				PlaceFollowingEye(store, player, 12.0f, yaw);
			});
		fixture.Worlds.Present(link.ReplicaWorld(), FRAME_SECONDS, 1.0f);
		if (images) images->Draw(fixture.Worlds, link, false, false, !crossed);
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			const auto *placement = store.Get<Transform>(root);
			REQUIRE(placement != nullptr);
			lowestY = std::min(lowestY, placement->Frame.Position.Y);
			const auto *transit = store.Get<engine::scene::PortalTransit>(root);
			if (!crossed && transit != nullptr && transit->Serial > 0) {
				crossed = true;
				crossedTick = tick;
				crossingPosition = placement->Frame.Position;
			}
		});
		if (!crossed) continue;

		fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
			const auto *active = store.Resource<engine::scene::ActiveCamera>();
			REQUIRE(active != nullptr);
			const auto *rig =
				store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, link.Player()));
			REQUIRE(rig != nullptr);
			CHECK(engine::scene::CameraSubjectRoot(store, active->Entity) == rig->Root);
		});
	}

	CHECK(crossed);
	if (shortTunnel) {
		CHECK(crossingPosition.X > -0.1f);
		CHECK(crossingPosition.X < 0.1f);
		CHECK(crossingPosition.Z < 13.0f);
		CHECK(crossingPosition.Z > 12.0f);
	} else {
		CHECK(crossingPosition.X > -20.1f);
		CHECK(crossingPosition.X < -19.9f);
		CHECK(crossingPosition.Z < -13.9f);
		CHECK(crossingPosition.Z > -14.5f);
	}
	// The east tunnel's interior is buried with its floor at y = -40.
	CHECK(lowestY > (shortTunnel ? -39.0f : 1.0f));
	if (images) CHECK(images->DestinationFrames > 3);
}

TEST_CASE(
	"Studio Play renders the Tunnels east doorway while its player crosses",
	"[studio][gpu][playlink][portal][demo][.]"
) {
	WalkTunnelsPortal(true, true);
}

TEST_CASE(
	"Studio Play projects the aligned Tunnels camera through its doorway",
	"[studio][gpu][playlink][portal][demo][.]"
) {
	WalkTunnelsPortal(true, true, false);
}

TEST_CASE(
	"Studio Play crosses the Tunnels doorways on foot and by camera", "[studio][playlink][portal][demo]"
) {
	SECTION("Studio Play keeps the player grounded through the Tunnels east doorway") {
		WalkTunnelsPortal(false);
	}

	SECTION("Studio Play projects the camera through the Tunnels west doorway") {
		WalkTunnelsPortal(false, false, false, false);
	}
}

TEST_CASE(
	"Studio Play renders the Tunnels west doorway while its player crosses",
	"[studio][gpu][playlink][portal][demo][.]"
) {
	WalkTunnelsPortal(true, true, false, false);
}

TEST_CASE(
	"a play link replicates the server's world to each client world",
	"[studio][playlink][work-budget][surfacebudget][input]"
) {
	SECTION("blocked physics never enters Play replica snapshots") {
		Fixture fixture;
		const Entity body = fixture.Spawn(1);
		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		SECTION("a pending join") {}
		SECTION("an established replica") {
			fixture.Step(link, 2);
			REQUIRE(fixture.ReplicaX(link, body).has_value());
		}
		const auto before = fixture.ReplicaX(link, body);
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			engine::physics::RegisterPhysicsComponents();
			engine::physics::PhysicsWorkBudget failed;
			failed.Blocked = true;
			failed.ExhaustedStage = engine::physics::PhysicsWorkStage::Solver;
			store.SetResource(failed);
			store.Set(body, Transform{CFrame{Vector3{40, 0, 0}}});
		});
		const auto messages = link.Report().TotalMessages;
		link.Step(fixture.Worlds);
		CHECK_FALSE(link.FlushPausedState(fixture.Worlds));
		CHECK(fixture.ReplicaX(link, body) == before);
		CHECK(link.Report().TotalMessages == messages);
		link.Stop(fixture.Worlds);
	}

	SECTION("a play link gives the run a second world") {
		Fixture fixture;
		PlayLink link;

		CHECK_FALSE(link.IsRunning());

		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		CHECK(error.empty());
		CHECK(link.IsRunning());

		// A real world in the same universe, and a different one from the
		// authority. Two views of one store cannot show a divergence, which is the
		// only thing this panel is for.
		REQUIRE(link.ReplicaWorld().IsValid());
		CHECK(link.ReplicaWorld() != fixture.Authority);
		CHECK(fixture.Worlds.NameOf(link.ReplicaWorld()) != fixture.Worlds.NameOf(fixture.Authority));
	}

	SECTION("the client view is marked as somebody else's world, both ways") {
		Fixture fixture;
		PlayLink link;

		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));

		// **Two records of one fact, and both are load-bearing.** `world::Replica`
		// refuses the bus writes at the call; `AdoptOnly` refuses minting an entity
		// in the storage. A replica that could mint one would allocate the index the
		// authority is about to allocate, and `Store::Apply` would then be right to
		// merge two different entities into one.
		bool refusesBus = false;
		bool refusesMinting = false;
		fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
			refusesBus = store.Resource<engine::world::Replica>() != nullptr;
			refusesMinting = store.AdoptOnly();
		});

		CHECK(refusesBus);
		CHECK(refusesMinting);
	}

	SECTION("what the server holds arrives on the client") {
		Fixture fixture;

		const Entity near = fixture.Spawn(1.0f);
		const Entity far = fixture.Spawn(9.0f);

		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));

		// Long enough for the join snapshot, which is deliberately spread over
		// several ticks rather than sent at once.
		fixture.Step(link, 32);

		// **The assertion the whole feature is for.** Not "a world exists" and not
		// "a message was produced" - the rows the authority holds are on the other
		// side, at the values it holds them at.
		const std::optional<float> nearX = fixture.ReplicaX(link, near);
		const std::optional<float> farX = fixture.ReplicaX(link, far);

		REQUIRE(nearX.has_value());
		REQUIRE(farX.has_value());
		CHECK_THAT(*nearX, Catch::Matchers::WithinAbs(1.0f, WIRE_POSITION_TOLERANCE_METRES));
		CHECK_THAT(*farX, Catch::Matchers::WithinAbs(9.0f, WIRE_POSITION_TOLERANCE_METRES));

		const studio::LinkReport &report = link.Report();
		CHECK(report.ServerEntities == 2);
		CHECK(report.ClientEntities == 3);

		// **One message, and that is the assertion rather than a disappointment.**
		// This world has no systems in it, so once the join has landed nothing
		// changes and there is nothing to send - a link that went on producing
		// deltas for a world at rest would be spending a client's bandwidth to tell
		// it what it already knows. `TotalMessages` is what says so.
		//
		// Deliberately *not* `Applied > 0`. This world was published before it had
		// ever ticked, so its snapshot is stamped tick 0 and a correct join leaves
		// `Applied` at zero - the assertion was written before that was understood
		// and it failed for a world that had replicated perfectly. See
		// `LinkReport::Applied`, which used to make the same claim.
		CHECK(report.TotalMessages == 1);
		CHECK(report.TotalBytes > 0);
	}

	SECTION("a value written after the join crosses too") {
		Fixture fixture;
		const Entity entity = fixture.Spawn(0.0f);

		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		fixture.Step(link, 32);

		const std::optional<float> joined = fixture.ReplicaX(link, entity);
		REQUIRE(joined.has_value());
		CHECK_THAT(*joined, Catch::Matchers::WithinAbs(0.0f, WIRE_POSITION_TOLERANCE_METRES));

		// **Through `Set`, because that is what marks it.** A system writing through
		// `Each`'s mutable reference marks nothing dirty - v0.3 wrote that up as one
		// of the four bugs a passing in-process suite could not see - so a test that
		// wrote the fast way would be asserting the delta path against a write the
		// delta path cannot see.
		fixture.Worlds.Enter(fixture.Authority, [entity](Store &store) {
			store.Set<Transform>(entity, Transform{CFrame(Vector3{42.0f, 0.0f, 0.0f})});
		});

		// Each step's traffic breakdown counts each message it delivered once.
		bool carried = false;
		for (int step = 0; step < 4; ++step) {
			fixture.Step(link, 1);
			carried = carried || link.Report().Bytes > 0;
			CHECK(link.Report().Downstream.TotalBytes() == link.Report().Bytes);
		}
		CHECK(carried);

		// The delta, rather than the snapshot. This is the half that fails when
		// nothing marks a write, and it fails by the client keeping a stale value
		// for ever rather than by anything reporting an error.
		const std::optional<float> moved = fixture.ReplicaX(link, entity);
		REQUIRE(moved.has_value());
		CHECK_THAT(*moved, Catch::Matchers::WithinAbs(42.0f, WIRE_POSITION_TOLERANCE_METRES));

		// A delta was built, sent and applied in full - which is what moves
		// `Applied` off the snapshot's tick, and the only unambiguous evidence that
		// this arrived as a change rather than in a fresh snapshot.
		CHECK(link.Report().Applied > 0);
		CHECK(link.Report().TotalMessages > 1);
	}

	SECTION("workspace surface resources cross snapshots and deltas") {
		Fixture fixture;
		engine::scene::RegisterSceneClasses();
		const auto replicated = engine::replication::DefaultReplicatedComponents();
		const auto limitRow = std::find_if(replicated.begin(), replicated.end(), [](const auto &component) {
			return component.Name == "scene.SurfaceLimit";
		});
		const auto bouncesRow = std::find_if(replicated.begin(), replicated.end(), [](const auto &component) {
			return component.Name == "scene.SurfaceBounces";
		});
		REQUIRE(limitRow != replicated.end());
		REQUIRE(bouncesRow != replicated.end());
		CHECK(limitRow->Resource);
		CHECK(bouncesRow->Resource);
		Entity workspace = engine::ecs::NULL_ENTITY;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			engine::scene::InstallServices(store);
			workspace = engine::scene::WorkspaceOf(store);
			int32_t panes = 320;
			int32_t bounces = 1;
			REQUIRE(store.SetProperty(workspace, Name("MaxSurfaces"), &panes, sizeof(panes)));
			REQUIRE(store.SetProperty(workspace, Name("SurfaceBounces"), &bounces, sizeof(bounces)));
		});

		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		fixture.Step(link, 32);

		auto replicaValues = [&]() {
			std::pair<int32_t, int32_t> values{};
			fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
				const auto *limit = store.Resource<engine::scene::SurfaceLimit>();
				const auto *depth = store.Resource<engine::scene::SurfaceBounces>();
				if (limit != nullptr) {
					values.first = limit->Panes;
				}
				if (depth != nullptr) {
					values.second = depth->Levels;
				}
			});
			return values;
		};

		CHECK((replicaValues() == std::pair<int32_t, int32_t>{320, 1}));

		fixture.Worlds.Enter(fixture.Authority, [workspace](Store &store) {
			int32_t panes = 96;
			int32_t bounces = 2;
			REQUIRE(store.SetProperty(workspace, Name("MaxSurfaces"), &panes, sizeof(panes)));
			REQUIRE(store.SetProperty(workspace, Name("SurfaceBounces"), &bounces, sizeof(bounces)));
		});
		fixture.Step(link, 4);
		CHECK((replicaValues() == std::pair<int32_t, int32_t>{96, 2}));
	}

	SECTION("stopping takes the client view away with it") {
		Fixture fixture;
		fixture.Spawn(3.0f);

		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		fixture.Step(link, 8);

		const WorldId replica = link.ReplicaWorld();
		const size_t before = fixture.Worlds.Count();

		link.Stop(fixture.Worlds);

		// **The world goes, and the handle stops naming it.** Everything that asks
		// `Editor::IsReplicaWorld` - the worlds panel, the lifecycle, the save path
		// - would otherwise be answering about a hole.
		CHECK_FALSE(link.IsRunning());
		CHECK_FALSE(link.ReplicaWorld().IsValid());
		CHECK(fixture.Worlds.Count() == before - 1);
		CHECK(fixture.Worlds.NameOf(replica) == Name{});

		// Stopping twice is not an error. Stop is reached from a menu, a keybind and
		// the editor shutting down, and the third one runs after the first two.
		link.Stop(fixture.Worlds);
		CHECK_FALSE(link.IsRunning());
	}

	SECTION("a link refuses to start twice and refuses a world that is not there") {
		Fixture fixture;
		PlayLink link;

		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));

		// A second start would leak the first replica world and leave the editor
		// holding a link to a world nothing would ever destroy.
		CHECK_FALSE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		CHECK_FALSE(error.empty());

		PlayLink other;
		std::string otherError;
		CHECK_FALSE(other.Start(fixture.Worlds, WorldId{}, TICK_RATE, otherError));
		CHECK_FALSE(otherError.empty());
		CHECK_FALSE(other.IsRunning());
	}

	// **A mirror crossing the wire, which is the whole of what a replica was
	// missing.** `REPLICATED` carried `Transform`, `Motion`, `Bounds` and `Visual`,
	// so a pane arrived with its `Surface` set and nothing on the client could
	// render into that surface: the camera was not replicated and neither was the
	// parent link that says which pane it projects off. Every mirror in a played
	// world was a plain white part, and it looked like the renderer.
	//
	// The three components below are what closed it. The *aim* is deliberately not
	// among them - see `client::AimReplicaViewer` - because a reflection is of the
	// viewer and every client has its own.
	SECTION("a mirror arrives on the client whole") {
		Fixture fixture;

		engine::scene::RegisterSceneClasses();

		Entity pane;
		Entity reflection;
		fixture.Worlds.Enter(fixture.Authority, [&pane, &reflection](Store &store) {
			pane = store.CreateInstance(engine::scene::PartClass(), "Pane");
			store.Set<Transform>(pane, Transform{CFrame(Vector3::Zero)});
			store.Set<Bounds>(pane, Bounds{Vector3{8.0f, 4.5f, 0.2f}});
			store.Set<Visual>(pane, Visual{});

			reflection =
				store.CreateInstance(engine::ecs::Classes::Find(Name("SurfaceCamera")), "Reflection");

			// **No slot set here, because nothing authors one.** A pane is a mirror
			// because a `SurfaceCamera` is parented to it, and
			// `scene::AimSurfaceCameras` hands the slots out - so what this fixture
			// has to get right is the face and the parent link, which are the two
			// things the wire has to carry.
			engine::scene::SurfaceCamera target;
			target.Face = engine::scene::NormalId::Front;
			store.Set(reflection, target);
			store.Set(reflection, engine::scene::Camera{});

			REQUIRE(store.SetParent(reflection, pane));
		});

		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		fixture.Step(link, 32);

		fixture.Worlds.Enter(link.ReplicaWorld(), [pane, reflection](Store &store) {
			// The camera itself, with the face it projects off.
			const auto *target = store.Get<engine::scene::SurfaceCamera>(reflection);
			REQUIRE(target != nullptr);
			CHECK(target->Face == engine::scene::NormalId::Front);

			// Its lens, without which there is no projection to render with.
			CHECK(store.Get<engine::scene::Camera>(reflection) != nullptr);

			// **And the tree, which is the one the old list had no way to carry.**
			// `SurfaceCamera` names a face; *whose* face comes from the parent link
			// and nowhere else, so a camera that arrived without one could not be
			// aimed at all. `ecs.Hierarchy` had only the automatic name
			// `Components::Of` mints from the compiler's spelling until v0.8, which
			// is unusable on a wire because nothing makes two processes agree on it.
			CHECK(store.ParentOf(reflection) == pane);
		});

		// **Aimed from the predicted camera created with this client.** A replica
		// may not mint an authoritative entity, so the call below reuses its local
		// camera and changes only its requested placement.
		fixture.Worlds.Enter(link.ReplicaWorld(), [](Store &store) {
			const Entity viewer =
				client::AimReplicaViewer(store, CFrame(Vector3{0.0f, 0.0f, 20.0f}), engine::scene::Camera{});
			REQUIRE(viewer != engine::ecs::NULL_ENTITY);

			CHECK(engine::scene::AimSurfaceCameras(store) == 1);
		});

		// The pane is told what it shows, on the client, by the client. The face is
		// at z = -0.2 and the eye at z = 20, so the reflection lands at z = -20.4 -
		// the same arithmetic `scene/tests/cameras/SurfaceCameras.cpp` pins, reached here
		// through the wire rather than through a parent set in this process.
		// **Slot 0, and derived rather than received.** The number is not on the
		// wire at all now - each end hands out slots in entity order, and a replica
		// matches entities by index and generation, so both arrive at the same
		// answer without sending it. One camera therefore means slot 0 on both
		// sides, and the two ends of the pairing are written from one variable.
		fixture.Worlds.Enter(link.ReplicaWorld(), [pane, reflection](Store &store) {
			CHECK(store.Get<Visual>(pane)->Surface == 0);
			CHECK(store.Get<engine::scene::SurfaceCamera>(reflection)->Surface == 0);

			const Vector3 placed = store.Get<Transform>(reflection)->Frame.Position;
			CHECK_THAT(placed.Z, Catch::Matchers::WithinAbs(-20.4f, 0.001f));
		});

		std::vector<engine::render::SurfaceView> views;
		fixture.Worlds.Enter(link.ReplicaWorld(), [&views](Store &store) {
			CHECK(client::CollectSurfaceViews(store, views) == 1);
		});

		REQUIRE(views.size() == 1);
		CHECK(views.front().Index == 0);
	}

	SECTION("two clients get two worlds with two names") {
		// **What multi-client Play is made of.** Each client is an independent
		// link with its own replica world, because the bug a second client exists
		// to catch is the two of them disagreeing - and two views of one store
		// cannot disagree.
		//
		// The names have to differ for rule 4's reason: a world's name is its
		// identity to the universe, the worlds panel and any recording, so two
		// clients sharing one would be two worlds nothing could tell apart.
		Fixture fixture;
		PlayLink first;
		PlayLink second;

		std::string error;
		REQUIRE(first.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "client 1"));
		REQUIRE(second.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "client 2"));

		REQUIRE(first.ReplicaWorld().IsValid());
		REQUIRE(second.ReplicaWorld().IsValid());

		CHECK(first.ReplicaWorld() != second.ReplicaWorld());
		CHECK(fixture.Worlds.NameOf(first.ReplicaWorld()) != fixture.Worlds.NameOf(second.ReplicaWorld()));

		// And both are replicas of the same authority, which is what makes them
		// comparable rather than two unrelated scenes.
		CHECK(fixture.Worlds.NameOf(first.ReplicaWorld()) != fixture.Worlds.NameOf(fixture.Authority));
		CHECK(fixture.Worlds.NameOf(second.ReplicaWorld()) != fixture.Worlds.NameOf(fixture.Authority));

		first.Stop(fixture.Worlds);
		second.Stop(fixture.Worlds);
	}

	SECTION("what the server holds arrives on every client") {
		// The property a single replica cannot demonstrate: the authority's state
		// reaches *each* client independently rather than one of them.
		Fixture fixture;
		PlayLink first;
		PlayLink second;

		std::string error;
		REQUIRE(first.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "client 1"));
		REQUIRE(second.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "client 2"));

		fixture.Spawn(2.0f);

		const std::array<PlayLink *, 2> links{&first, &second};
		for (int beat = 0; beat < 8; beat++) {
			fixture.Worlds.Tick(1.0f / static_cast<float>(TICK_RATE));
			PlayLink::StepMany(fixture.Worlds, links);
		}

		// Each replica also owns its predicted runtime camera. It is deliberately
		// local, so replication's report counts one more entity than the authority.
		CHECK(first.Report().ClientEntities == first.Report().ServerEntities + 1);
		CHECK(second.Report().ClientEntities == second.Report().ServerEntities + 1);
		CHECK(first.Report().ClientEntities > 0);
		CHECK(second.Report().ClientEntities > 0);

		first.Stop(fixture.Worlds);
		second.Stop(fixture.Worlds);
	}

	// `ReplicateDescendants` over a real link: the instance stays on every client
	// while its subtree is forgotten, resent, reparented through, and kept from a
	// client that joins while it is withheld.
	SECTION("ReplicateDescendants withholds a subtree from every client") {
		Fixture fixture;
		Entity workspace;
		Entity gate;
		Entity inner;
		Entity outside;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			engine::scene::RegisterSceneClasses();
			workspace = engine::scene::InstallServices(store);
			const auto part = engine::ecs::Classes::Find(Name("Part"));
			gate = store.CreateInstance(engine::ecs::Classes::Find(Name("Folder")), "Gate");
			inner = store.CreateInstance(part, "Inner");
			outside = store.CreateInstance(part, "Outside");
			REQUIRE(store.SetParent(gate, workspace));
			REQUIRE(store.SetParent(inner, gate));
			REQUIRE(store.SetParent(outside, workspace));
		});

		// Written through the property, as a script or the properties panel would.
		const auto withhold = [&](bool withheld) {
			fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
				for (const auto &property : engine::ecs::Classes::Describe(store.ClassOf(gate)).Properties) {
					if (property.Name != Name("ReplicateDescendants")) continue;
					const bool value = !withheld;
					REQUIRE(property.Set(store, gate, &value));
				}
			});
		};
		const auto reparent = [&](Entity entity, Entity parent) {
			fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
				REQUIRE(store.SetParent(entity, parent));
			});
		};
		const auto holds = [&](const PlayLink &link, Entity entity) {
			bool alive = false;
			fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) { alive = store.Alive(entity); });
			return alive;
		};
		// Steps until the client agrees, so a pass never depends on a tick count.
		const auto until = [&](PlayLink &link, Entity entity, bool alive) {
			for (int step = 0; step < 64 && holds(link, entity) != alive; step++)
				fixture.Step(link);
			return holds(link, entity) == alive;
		};

		PlayLink first;
		std::string error;
		REQUIRE(first.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "client 1"));
		fixture.Step(first, 32);
		REQUIRE(holds(first, gate));
		REQUIRE(holds(first, inner));

		// Off: what the client already held is forgotten, and the instance stays.
		withhold(true);
		REQUIRE(until(first, inner, false));
		CHECK(holds(first, gate));
		CHECK(holds(first, outside));

		// A write to the withheld row sends nothing.
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			store.Set<Transform>(inner, Transform{CFrame(Vector3{5.0f, 0.0f, 0.0f})});
		});
		fixture.Step(first, 8);
		CHECK_FALSE(holds(first, inner));

		// A late joiner is never shown the withheld subtree.
		PlayLink second;
		REQUIRE(second.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "client 2"));
		fixture.Step(second, 32);
		REQUIRE(holds(second, gate));
		CHECK_FALSE(holds(second, inner));

		// Reparented into the withheld subtree it is forgotten; out of it, resent.
		reparent(outside, gate);
		REQUIRE(until(first, outside, false));
		reparent(inner, workspace);
		REQUIRE(until(first, inner, true));
		REQUIRE(until(second, inner, true));
		reparent(inner, gate);
		REQUIRE(until(first, inner, false));

		// On: the subtree arrives again as a fresh spawn, at the server's values.
		withhold(false);
		REQUIRE(until(first, inner, true));
		REQUIRE(until(first, outside, true));
		REQUIRE(until(second, outside, true));
		const std::optional<float> moved = fixture.ReplicaX(first, inner);
		REQUIRE(moved.has_value());
		CHECK_THAT(*moved, Catch::Matchers::WithinAbs(5.0f, WIRE_POSITION_TOLERANCE_METRES));

		first.Stop(fixture.Worlds);
		second.Stop(fixture.Worlds);
	}

	SECTION("replica runtime identity changes across play link restarts") {
		Fixture fixture;
		PlayLink link;
		CHECK(link.ReplicaRuntimeIdentity() == 0);
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		const uint64_t first = link.ReplicaRuntimeIdentity();
		REQUIRE(first != 0);
		link.Stop(fixture.Worlds);
		CHECK(link.ReplicaRuntimeIdentity() == 0);
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		CHECK(link.ReplicaRuntimeIdentity() != 0);
		CHECK(link.ReplicaRuntimeIdentity() != first);
		link.Stop(fixture.Worlds);
	}
}

TEST_CASE(
	"paused play links finish joins and publish edits without simulating",
	"[studio][playlink][weather][paused-edit]"
) {
	SECTION("paused Play links finish joins and freeze weather without advancing simulation") {
		engine::weather::RegisterWeatherRuntimeComponents();
		Fixture fixture;
		Entity provider;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store, engine::ecs::Scheduler &systems) {
			provider = store.Create("WeatherLayer");
			store.Set(provider, engine::scene::WeatherCompute{});
			engine::weather::RegisterWeatherClockSystem(systems);
		});
		REQUIRE(fixture.Worlds.OnState([](WorldId, Store &store, engine::world::WorldState state) {
			(void)engine::weather::SetWeatherWorldPaused(
				store, state == engine::world::WorldState::Suspended
			);
		}));
		fixture.Worlds.Tick(0.1f);
		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		// Pause before the replica's initial snapshot has completed.
		REQUIRE(
			fixture.Worlds.SetState(fixture.Authority, engine::world::WorldState::Suspended) ==
			engine::world::WorldStatus::Ok
		);
		uint64_t weatherTick = 0;
		double sourceElapsed = 0;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			weatherTick = engine::scene::WeatherClockOf(store, provider).Tick;
			sourceElapsed = store.Time().Elapsed;
		});
		REQUIRE(link.FlushPausedState(fixture.Worlds));
		fixture.Worlds.Enter(fixture.Authority, [](Store &store) {
			store.SetResource(engine::scene::WeatherClockPublication{});
		});
		for (int flush = 0; flush < 64; ++flush)
			(void)link.FlushPausedState(fixture.Worlds);
		fixture.Worlds.Enter(link.ReplicaWorld(), [&](Store &store) {
			REQUIRE(store.Get<engine::scene::WeatherClock>(provider));
			const auto clock = engine::scene::WeatherClockOf(store, provider);
			CHECK(clock.Tick == weatherTick);
			CHECK_FALSE(clock.Paused);
			CHECK(clock.WorldPaused);
			CHECK(store.Time().Elapsed == 0);
		});
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			CHECK(store.Time().Elapsed == sourceElapsed);
			CHECK(engine::scene::WeatherClockOf(store, provider).Tick == weatherTick);
		});
		link.Stop(fixture.Worlds);
	}

	SECTION("Play links admit one heartbeat per client without a new simulation tick") {
		engine::weather::RegisterWeatherRuntimeComponents();
		Fixture fixture;
		Entity provider;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store, engine::ecs::Scheduler &systems) {
			provider = store.Create("HeartbeatLayer");
			store.Set(provider, engine::scene::WeatherCompute{});
			engine::weather::RegisterWeatherClockSystem(systems);
		});
		fixture.Worlds.Tick(0.1f);
		PlayLink first, second;
		std::string error;
		REQUIRE(first.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		REQUIRE(second.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		std::array<PlayLink *, 2> links{&first, &second};
		for (uint32_t frame = 0; frame < 64; ++frame)
			PlayLink::StepMany(fixture.Worlds, links);
		uint64_t expectedSequence = 0;
		uint64_t expectedTick = 0;
		uint64_t simulationTick = 0;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			auto clock = *store.Get<engine::scene::WeatherClock>(provider);
			clock.Tick += 20;
			store.Set(provider, clock);
			expectedTick = clock.Tick;
			expectedSequence = clock.Sequence + 1;
			simulationTick = store.Time().Tick;
			auto publication = *store.Resource<engine::scene::WeatherClockPublication>();
			publication.Pending = false;
			publication.NextHeartbeatSeconds = 0;
			store.SetResource(publication);
		});
		PlayLink::StepMany(fixture.Worlds, links);
		for (PlayLink *link : links) {
			fixture.Worlds.Enter(link->ReplicaWorld(), [&](Store &store) {
				const auto *clock = store.Get<engine::scene::WeatherClock>(provider);
				REQUIRE(clock);
				CHECK(clock->Sequence == expectedSequence);
				CHECK(clock->Tick == expectedTick);
			});
			CHECK_FALSE(link->FlushPausedState(fixture.Worlds));
		}
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			CHECK(store.Time().Tick == simulationTick);
			CHECK(store.Get<engine::scene::WeatherClock>(provider)->Sequence == expectedSequence);
		});
		first.Stop(fixture.Worlds);
		second.Stop(fixture.Worlds);
	}

	SECTION("paused Play links publish generic edits without advancing simulation") {
		Fixture fixture;
		Entity moved, removed, parent;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			moved = store.CreateInstance(engine::scene::PartClass(), "Moved");
			removed = store.CreateInstance(engine::scene::PartClass(), "Removed");
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			store.Set(moved, Transform{CFrame(Vector3{1, 0, 0})});
			store.Set(removed, Transform{CFrame(Vector3{2, 0, 0})});
			store.Set(parent, Transform{CFrame(Vector3{3, 0, 0})});
		});
		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		fixture.Step(link, 4);
		REQUIRE(fixture.ReplicaX(link, moved).has_value());
		REQUIRE(
			fixture.Worlds.SetState(fixture.Authority, engine::world::WorldState::Suspended) ==
			engine::world::WorldStatus::Ok
		);
		for (int flush = 0; flush < 8; ++flush)
			(void)link.FlushPausedState(fixture.Worlds);
		uint64_t tick = 0;
		Entity created;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			tick = store.Time().Tick;
			store.Set(moved, Transform{CFrame(Vector3{42, 0, 0})});
			auto visual = *std::as_const(store).Get<Visual>(moved);
			visual.Transparency = 0.75f;
			store.Set(moved, visual);
			REQUIRE(store.SetParent(moved, parent));
			store.Destroy(removed);
			created = store.CreateInstance(engine::scene::PartClass(), "Created");
			store.Set(created, Transform{CFrame(Vector3{17, 0, 0})});
			store.Set(created, Visual{});
		});
		REQUIRE(link.FlushPausedState(fixture.Worlds));
		for (int flush = 0; flush < 8; ++flush)
			(void)link.FlushPausedState(fixture.Worlds);
		fixture.Worlds.Enter(link.ReplicaWorld(), [&](const Store &store) {
			REQUIRE(store.Get<Transform>(moved));
			CHECK_THAT(
				store.Get<Transform>(moved)->Frame.Position.X,
				Catch::Matchers::WithinAbs(42.0f, WIRE_POSITION_TOLERANCE_METRES)
			);
			CHECK(store.Get<Visual>(moved)->Transparency == 0.75f);
			REQUIRE(store.Get<engine::ecs::Hierarchy>(moved));
			CHECK(store.Get<engine::ecs::Hierarchy>(moved)->Parent == parent);
			CHECK_FALSE(store.Alive(removed));
			REQUIRE(store.Get<Transform>(created));
			CHECK_THAT(
				store.Get<Transform>(created)->Frame.Position.X,
				Catch::Matchers::WithinAbs(17.0f, WIRE_POSITION_TOLERANCE_METRES)
			);
		});
		fixture.Worlds.Enter(fixture.Authority, [&](const Store &store) {
			CHECK(store.Time().Tick == tick);
		});
		link.Stop(fixture.Worlds);
	}

	SECTION("paused links share one explicit collection round and see later raw edits") {
		Fixture fixture;
		const Entity entity = fixture.Spawn(1);
		PlayLink first, second;
		std::string error;
		REQUIRE(first.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		REQUIRE(second.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		REQUIRE(
			fixture.Worlds.SetState(fixture.Authority, engine::world::WorldState::Suspended) ==
			engine::world::WorldStatus::Ok
		);
		std::array<PlayLink *, 2> links{&first, &second};
		for (int flush = 0; flush < 64; ++flush)
			(void)PlayLink::FlushPausedMany(fixture.Worlds, links);
		REQUIRE(fixture.ReplicaX(first, entity).has_value());
		REQUIRE(fixture.ReplicaX(second, entity).has_value());
		Visual *retained = nullptr;
		uint64_t tick = 0;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
			retained = store.GetMutable<Visual>(entity);
			tick = store.Time().Tick;
		});
		REQUIRE(retained);
		const auto expectTransparency = [&](PlayLink &link, float value) {
			fixture.Worlds.Enter(link.ReplicaWorld(), [&](const Store &store) {
				REQUIRE(store.Get<Visual>(entity));
				CHECK(store.Get<Visual>(entity)->Transparency == value);
			});
		};
		for (const float value : {0.25f, 0.75f}) {
			retained->Transparency = value;
			REQUIRE(PlayLink::FlushPausedMany(fixture.Worlds, links) == 2);
			CHECK(first.Report().SignedRows > 0);
			CHECK(second.Report().SignedRows == 0);
			CHECK(second.Report().SignedBytes == 0);
			expectTransparency(first, value);
			expectTransparency(second, value);
		}

		// Independent calls begin fresh rounds, even without a new simulation tick.
		retained->Transparency = 0.5f;
		REQUIRE(first.FlushPausedState(fixture.Worlds));
		expectTransparency(first, 0.5f);
		expectTransparency(second, 0.75f);
		retained->Transparency = 0.125f;
		REQUIRE(second.FlushPausedState(fixture.Worlds));
		CHECK(first.Report().SignedRows > 0);
		CHECK(second.Report().SignedRows > 0);
		expectTransparency(second, 0.125f);
		fixture.Worlds.Enter(fixture.Authority, [&](const Store &store) {
			CHECK(store.Time().Tick == tick);
		});
		first.Stop(fixture.Worlds);
		second.Stop(fixture.Worlds);
	}
}

TEST_CASE("a presenting authority's cloth drawing stays off the play link", "[studio][playlink]") {
	// **The default Play layout shows the server, so its world presents.** Its
	// cloth then writes a mesh, a transform and a box every tick for its own
	// panel, and a soft body deforming an authored mesh in place writes that
	// mesh; the client steps and draws its own of both. Against the same scene
	// served by an authority that draws nothing, as a real server, the link
	// must carry the same bytes every tick and the client must end up holding
	// the same rows to the bit, and what it needs (a part the cloth hangs
	// from, an authored colour and setting, an author's edit of the mesh) must
	// still cross.
	struct Run {
		std::vector<size_t> Bytes;
		size_t Chunks = 0;
		Vector3 ClientPole;
		engine::core::Color3 ClientColour;
		Vector3 ClientWind;
		std::vector<Vector3> ClientSheet, ClientSoft;
		bool ServerDrew = false;
		bool ServerDented = false;
		bool ClientDrawsItsOwn = false;
	};
	const auto run = [](bool present) {
		Run out;
		Fixture fixture;
		engine::scene::RegisterSceneClasses();
		Entity pole, group, lattice, mesh;
		std::vector<Vector3> authored;
		fixture.Worlds.Enter(fixture.Authority, [&](Store &store, engine::ecs::Scheduler &systems) {
			engine::deform::RegisterClothSystem(systems, present);
			engine::deform::RegisterSoftBodySystem(systems, present);
			pole = store.CreateInstance(engine::scene::PartClass());
			store.GetMutable<Transform>(pole)->Frame = CFrame(Vector3(0, 11, 0));
			group = store.CreateInstance(engine::scene::ClothGroupClass());
			store.GetMutable<engine::scene::ClothGroup>(group)->CollideWithParts = false;
			lattice = store.CreateInstance(engine::scene::ClothLatticeClass());
			REQUIRE(store.SetParent(lattice, group));
			auto *row = store.GetMutable<engine::scene::ClothLattice>(lattice);
			// 24 by 24 doubled is 1,152 vertices: a mesh no delta message holds.
			row->Columns = row->Rows = 24;
			row->Width = row->Height = 4;
			row->Origin = CFrame(Vector3(0, 10, 0));
			const Entity anchor = store.CreateInstance(engine::scene::ClothAnchorClass());
			REQUIRE(store.SetParent(anchor, lattice));
			store.GetMutable<engine::scene::ClothAnchor>(anchor)->Target = pole;

			// An octahedron a falling soft body deforms in place.
			mesh = store.CreateInstance(engine::ecs::Classes::Find(Name("EditableMesh")));
			engine::scene::EditableMeshGeometry geometry;
			geometry.Positions = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
			geometry.Normals = geometry.Positions;
			geometry.UVs.assign(6, engine::core::Vector2());
			geometry.Colours.assign(6, engine::core::Color3(1, 1, 1));
			geometry.Alphas.assign(6, 0.0f);
			geometry.Indices = {0, 2, 4, 2, 1, 4, 1, 3, 4, 3, 0, 4, 2, 0, 5, 1, 2, 5, 3, 1, 5, 0, 3, 5};
			REQUIRE(
				engine::scene::ReplaceEditableMesh(store, mesh, geometry) ==
				engine::scene::EditableMeshCommit::Applied
			);
			authored = geometry.Positions;
			const Entity part = store.CreateInstance(engine::ecs::Classes::Find(Name("MeshPart")));
			store.GetMutable<Visual>(part)->Mesh = engine::scene::EditableMeshContentName(store, mesh);
			store.GetMutable<Transform>(part)->Frame = CFrame(Vector3(5, 5, 0));
			store.GetMutable<Bounds>(part)->HalfExtent = Vector3(1, 1, 1);
			store.GetMutable<engine::scene::Collider>(part)->Trigger = true;
			const Entity body = store.CreateInstance(engine::scene::SoftBodyClass());
			auto *soft = store.GetMutable<engine::scene::SoftBody>(body);
			soft->Mesh = part;
			soft->DeformInPlace = true;
		});
		PlayLink link;
		std::string error;
		REQUIRE(link.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error));
		const auto chunk = static_cast<size_t>(engine::replication::MessageKind::SnapshotChunk);
		for (int frame = 0; frame < 90; ++frame) {
			// The pole swings the cloth, and halfway an author recolours it,
			// sets a wind and stretches the soft body's mesh: authoritative
			// state the client needs.
			fixture.Worlds.Enter(fixture.Authority, [&](Store &store) {
				store.GetMutable<Transform>(pole)->Frame =
					CFrame(Vector3(std::sin(static_cast<float>(frame) * 0.1f), 11, 0));
				if (frame == 45) {
					store.GetMutable<Visual>(lattice)->Tint = engine::core::Color3(1, 0, 0);
					store.GetMutable<engine::scene::ClothGroup>(group)->Wind = Vector3(5, 0, 0);
					// Whole: an edit of a few vertices would cross with the
					// server's picture under the rest of them, as it always
					// has, since the store holds nothing else.
					engine::scene::EditableMeshGeometry stretched;
					stretched.Positions = authored;
					stretched.Positions[0] = Vector3(2, 0, 0);
					stretched.Normals = authored;
					stretched.UVs.assign(6, engine::core::Vector2());
					stretched.Colours.assign(6, engine::core::Color3(1, 1, 1));
					stretched.Alphas.assign(6, 0.0f);
					stretched.Indices = store.Get<engine::scene::EditableMesh>(mesh)->Indices;
					REQUIRE(
						engine::scene::ReplaceEditableMesh(store, mesh, stretched) ==
						engine::scene::EditableMeshCommit::Applied
					);
					authored = stretched.Positions;
				}
			});
			fixture.Step(link);
			out.Bytes.push_back(link.Report().Bytes);
			out.Chunks += link.Report().Downstream.Messages[chunk];
		}
		fixture.Worlds.Enter(fixture.Authority, [&](const Store &store) {
			out.ServerDrew = !store.Get<engine::scene::EditableMesh>(lattice)->Positions.empty();
			out.ServerDented = store.Get<engine::scene::EditableMesh>(mesh)->Positions != authored;
		});
		fixture.Worlds.Enter(link.ReplicaWorld(), [&](const Store &store) {
			out.ClientPole = store.Get<Transform>(pole)->Frame.Position;
			out.ClientColour = store.Get<Visual>(lattice)->Tint;
			out.ClientWind = store.Get<engine::scene::ClothGroup>(group)->Wind;
			out.ClientSheet = store.Get<engine::scene::EditableMesh>(lattice)->Positions;
			out.ClientSoft = store.Get<engine::scene::EditableMesh>(mesh)->Positions;
			// The mesh holds the client's own particles, front sheet first.
			const auto particles = engine::deform::ParticlesOf(store, lattice);
			out.ClientDrawsItsOwn =
				particles && out.ClientSheet.size() == particles->Positions.size() * 2 &&
				std::equal(particles->Positions.begin(), particles->Positions.end(), out.ClientSheet.begin());
		});
		link.Stop(fixture.Worlds);
		return out;
	};
	const Run shown = run(true);
	const Run server = run(false);

	CHECK(shown.ServerDrew);
	CHECK(shown.ServerDented);
	CHECK_FALSE(server.ServerDrew);
	CHECK_FALSE(server.ServerDented);
	CHECK(shown.ClientDrawsItsOwn);
	// No mesh crosses as an overlay; only the join does, as for a real server.
	CHECK(shown.Chunks == server.Chunks);
	// Every tick weighs what a real server's does, but two. The first draw
	// names the drawn mesh in the lattice's `Visual`, and the recolour sends
	// that `Visual` with the name in it: the name the client's own draw
	// writes, so the client holds the same row either way.
	REQUIRE(shown.Bytes.size() == server.Bytes.size());
	for (size_t frame = 2; frame < shown.Bytes.size(); ++frame) {
		INFO("frame " << frame);
		if (frame == 45)
			CHECK(shown.Bytes[frame] - server.Bytes[frame] < 64);
		else
			CHECK(shown.Bytes[frame] == server.Bytes[frame]);
	}
	// The client's cloth and soft body, the author's edit among what shaped
	// it, are what a real server's client holds, to the bit.
	CHECK(shown.ClientSheet == server.ClientSheet);
	CHECK(shown.ClientSoft == server.ClientSoft);
	CHECK(shown.ClientSoft.size() == 6);
	CHECK(shown.ClientPole.X == server.ClientPole.X);
	CHECK(shown.ClientPole.X != 0.0f);
	CHECK(shown.ClientColour == engine::core::Color3(1, 0, 0));
	CHECK(shown.ClientWind == Vector3(5, 0, 0));
}

TEST_CASE(
	"a player who joins late, or joins again, sees the moment the others see", "[studio][playlink][workshop]"
) {
	const RestoreAssets restoreAssets;
	engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base());
	Fixture fixture;
	engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
	StartStudioAuthorityDemo(fixture, "Workshop.luau");

	// What a client made of the workshop: its vase's vertices and the pyramid's apex.
	struct Seen {
		size_t Vase = 0;
		float Apex = 0.0f;
	};
	const auto look = [&](WorldId world) {
		Seen seen;
		fixture.Worlds.Enter(world, [&](Store &store) {
			const Entity storage = store.FindFirstRoot("ReplicatedStorage");
			const auto *vase =
				store.Get<engine::scene::EditableMesh>(store.FindFirstChild(storage, "VaseMesh"));
			const auto *pyramid =
				store.Get<engine::scene::EditableMesh>(store.FindFirstChild(storage, "PyramidMesh"));
			if (vase == nullptr || pyramid == nullptr) return;
			seen.Vase = vase->Positions.size();
			seen.Apex = pyramid->Positions[4].Y;
		});
		return seen;
	};

	PlayLink first;
	PlayLink second;
	std::string error;
	REQUIRE(first.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "client 1"));
	fixture.Step(first, 60);
	const std::array links{&first, &second};
	for (const char *visit : {"late", "again"}) {
		INFO(visit);
		REQUIRE(second.Start(fixture.Worlds, fixture.Authority, TICK_RATE, error, "client 2"));
		for (int tick = 0; tick < 60; ++tick) {
			PlayLink::StepMany(fixture.Worlds, links);
			fixture.Worlds.Tick(FRAME_SECONDS);
		}
		const Seen one = look(first.ReplicaWorld()), other = look(second.ReplicaWorld());
		REQUIRE(one.Vase > 3);
		REQUIRE(other.Vase > 3);
		// Each stands at the last tick it heard of, so they may be a tick or two apart.
		CHECK(std::max(one.Vase, other.Vase) - std::min(one.Vase, other.Vase) <= 2);
		CHECK_THAT(one.Apex, Catch::Matchers::WithinAbs(other.Apex, 0.05));
		second.Stop(fixture.Worlds);
	}
	CHECK(look(fixture.Authority).Vase == 0);
	first.Stop(fixture.Worlds);
}
