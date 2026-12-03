#include "EffectsPresentation.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/Random.hpp>
#include <engine/deform/ClothSystem.hpp>
#include <engine/deform/SoftBodySystem.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/game/CollisionContent.hpp>
#include <engine/game/PhysicalParticles.hpp>
#include <engine/game/WeatherGround.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineGraph.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/render/portal/PortalGeometryDraw.hpp>
#include <engine/render/presentation/Animation.hpp>
#include <engine/replication/SnapshotBuffer.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Wire.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/cameras/ViewEye.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/Skinning.hpp>
#include <engine/scene/content/Materials.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/scene/environment/GpuParticleField.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/portals/CameraPortalView.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/script/NodeGraphService.hpp>
#include <engine/script/PlayerGui.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/weather/Clock.hpp>
#include <engine/weather/Runtime.hpp>
#include <engine/weather/StatefulRuntime.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <client/Replicated.hpp>
#include <client/Scene.hpp>
#include <cmath>
#include <fstream>
#include <iterator>
#include <numbers>
#include <span>
#include <string>

namespace client {

	using engine::core::CFrame;
	using engine::core::Color3;
	using engine::core::Random;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::Phase;
	using engine::ecs::Scheduler;
	using engine::ecs::Store;
	using engine::ecs::SystemOrder;
	using engine::render::DrawList;
	using engine::scene::ActiveCamera;
	using engine::scene::DrawInstance;
	using engine::scene::Transform;
	using engine::scene::WorldBounds;

	namespace {
		// Whether the client's fallback camera should hold its authored view.
		// The loader derives this once after the script has finished building the
		// world, so a fallback camera does not walk the instance tree every tick.
		struct FallbackCameraState {
			bool Standing = false;
		};

		// Marks the camera owned by the client's fallback orbit. The orbit system
		// must stop when a script replaces `ActiveCamera` with an authored view.
		struct FallbackCameraMarker {};

		// The deterministic sequence used to be an integer mixer written out
		// here, and the same one again in mono.server/src/Simulation.cpp. It is
		// engine::core::Random now - same reason, one copy, and a specified
		// algorithm rather than three constants nobody can check.

		// --- systems -------------------------------------------------------
		//
		// Every one of these is a plain function. None captures anything,
		// because there is nothing outside the world for it to capture - which
		// is what makes them registerable from bindings, replayable from a
		// recording, and reusable by a second world.

		// The camera is part of the scene, so it moves in the simulation on
		// simulated time. Driving it from wall time would slide it past
		// everything it is looking at whenever the frame rate changed.
		//
		// It is a row like anything else with a place in the world: a
		// `scene::Camera` and a `scene::Transform` on an entity, with the
		// `ActiveCamera` resource naming which of a world's cameras is live.
		// That is what makes a second one - a spectator, a mirror - a create
		// rather than a rewrite of this function.
		void MoveCamera(Store &store) {
			const ActiveCamera *active = store.Resource<ActiveCamera>();
			if (active == nullptr || active->Entity == engine::ecs::NULL_ENTITY ||
				!store.Alive(active->Entity) || !store.Has<FallbackCameraMarker>(active->Entity)) {
				return;
			}

			const auto *control = store.Resource<engine::scene::CameraController>();
			if (control != nullptr && control->Mode == engine::scene::CameraMode::Scriptable) {
				return;
			}
			if (engine::scene::CameraSubjectRoot(store, active->Entity) != engine::ecs::NULL_ENTITY) {
				return;
			}

			// Read out before anything is written: `Set` may move the row this
			// resource's entity handle resolves to, and holding a pointer
			// across that is holding a pointer into storage that moved.
			const Entity entity = active->Entity;

			const auto now = static_cast<float>(store.Time().Elapsed);
			const float extent = store.Resource<WorldBounds>()->HalfExtent;

			// Far enough out that the whole scene fits, and drifting slowly so
			// that the depth buffer and the culling are visibly doing
			// something.
			const float distance = extent * 1.7f + 4.0f;

			// **Held still for a world somebody stands in, and it reads as a bug
			// otherwise.** The drift exists so that a scene with nothing moving
			// in it still shows the depth buffer and the culling working; a
			// world with a spawn pad has a character to do that. At 0.12 rad a
			// second a square plate like `Playground.luau` is a quarter turn
			// round within seven seconds of starting, which is exactly the
			// "sometimes the baseplate is rotated 45 degrees" report - the scene
			// is identical every run and how far it has turned by the time
			// anybody looks is not.
			//
			// The loader derives this after the script finishes authoring the
			// scene. Walking the instance tree here made the placeholder camera
			// cost grow with every part in every headless world.
			const auto *fallback = store.Resource<FallbackCameraState>();
			const bool standing = fallback != nullptr && fallback->Standing;
			const float angle = standing ? 0.6f : now * 0.12f;

			// The height drifts for the same reason the angle does, and is held
			// for the same reason: a world with a pad is looked at from one
			// place, so that two runs of it frame the scene identically.
			// Proportional to the scene rather than a constant, for the reason
			// `distance` already is: a fixed 6.5 studs is a grazing, nearly
			// edge-on look at anything the size of a baseplate, and the drifting
			// version only ever cleared that because it bobbed.
			const float height = standing ? extent * 0.55f + 6.0f : 5.0f + std::sin(now * 0.21f) * 3.5f;

			const Vector3 eye{
				std::cos(angle) * distance,
				height,
				std::sin(angle) * distance,
			};

			store.Set(entity, Transform{CFrame::LookAt(eye, Vector3::Zero)});

			if (engine::scene::Camera *lens = store.GetMutable<engine::scene::Camera>(entity)) {
				// The far plane follows the orbit rather than being a constant,
				// so growing the scene does not clip its far side away.
				lens->FarPlane = distance * 3.0f;
			}
		}

		// Brings the render gate in step with the tree.
		//
		// **`PreRender`, before `aim-surface-cameras` and collection**, because
		// what it produces is presentation state and this is the phase that
		// derives presentation state. The scheduler edges at registration make
		// that ordering explicit.
		//
		// **It is the one thing here that is structural**, which is worth
		// naming rather than hiding: adding or removing `Rendered` moves a row
		// to another archetype. That is acceptable because nothing in the
		// simulation reads `Rendered` - it exists to be a query term for the
		// draw list and for nothing else - and because every host derives it
		// the same way, so two runs of one scene still agree. The alternative
		// was `PostSimulation`, and it fails a world that presents without
		// ticking: the studio edits a suspended world, and it would have shown
		// nothing until somebody pressed play.
		// **Also once per tick, last.** Two ticks can run between rendered frames,
		// and the second one's clear would discard the first one's tree changes
		// before `PreRender` sees them, forcing a whole-tree walk. Syncing at the
		// end of each tick keeps the change records whole; a steady tick costs
		// the epoch check.
		void SyncVisibility(Store &store) {
			(void)engine::scene::SyncRendered(store);
		}

		// Places every surface camera parented to a part. See
		// `scene/SurfaceCameras.hpp` for the reflection and why it lives in
		// `scene` rather than in a script.
		//
		// **Before the draw list is collected, and that ordering matters here.**
		// Aiming a camera also writes its part's `Visual::Surface`, so a pass
		// that ran afterwards would publish a draw list built from last frame's
		// answer - a mirror would be one frame late to start showing anything,
		// which is invisible in a still scene and a flicker in a moving one.
		void AimSurfaces(Store &store) {
			(void)engine::scene::AimSurfaceCameras(store);
		}

	}

	// --- what the systems need, whoever built the entities --------------------
	//
	// Split out of `BuildDemoWorld` when the scene became loadable from a
	// script, and **`BuildDemoWorld` is gone now.** There is one path: a script
	// builds the world and a client installs the two systems it owns. Keeping
	// the C++ scene beside the Luau one would have been two ways to do one job,
	// which is the most expensive kind of debt in a monorepo because both
	// accumulate callers - and the scripted path is the one that proves the
	// bindings work.

	namespace {
		Entity InstallCamera(Store &store) {
			const Entity camera = store.CreatePredictedInstance(engine::scene::CameraClass(), "Camera");
			if (camera == engine::ecs::NULL_ENTITY) {
				return camera;
			}
			store.Set(camera, engine::ecs::ClientLocal{});
			store.Set(camera, engine::scene::TransientComponent{});
			const Entity workspace = engine::scene::WorkspaceOf(store);
			if (workspace != engine::ecs::NULL_ENTITY) {
				store.SetParent(camera, workspace);
			}
			store.Set<Transform>(camera, Transform{});
			store.Set<engine::scene::Camera>(camera, engine::scene::Camera{});
			store.Set<engine::scene::CameraSubject>(camera, {});
			store.Set<FallbackCameraMarker>(camera, FallbackCameraMarker{});
			return camera;
		}

		// Built-in mesh counts are available before scripts load, without delivery.
		void RecordBuiltinMeshes(Store &store) {
			engine::scene::RegisterSceneComponents();

			struct Counted {
				engine::core::Name Name;
				uint32_t Triangles = 0;
			};

			static const std::vector<Counted> BUILTINS = [] {
				std::vector<Counted> counted;
				for (uint8_t index = 0; index < engine::assets::BUILTIN_MESH_COUNT; index++) {
					const auto builtin = static_cast<engine::assets::BuiltinMesh>(index);
					const engine::assets::MeshData mesh = engine::assets::MakeBuiltin(builtin);
					counted.push_back(
						{engine::core::Name(engine::assets::BuiltinName(builtin)),
						 static_cast<uint32_t>(mesh.Indices.size() / 3)}
					);
				}
				return counted;
			}();

			for (const Counted &builtin : BUILTINS) {
				engine::scene::RecordMesh(store, builtin.Name, builtin.Triangles);
			}

			// **And what they collide as, which nothing else was ever going to
			// do.** `MakeBuiltin` generates the six rather than shipping files,
			// so they never travel the content path that bakes a hull for an
			// arriving mesh - a `MeshPart` set to `Cube` with a hull collider
			// resolved to nothing and fell back to its bound. The same six
			// shapes on every host, out of `game::AddBuiltinCollisionShapes`.
			engine::game::RecordBuiltinCollisionShapes(store);
		}

		void InstallResources(Store &store, Entity camera, float extent, uint32_t reserve) {
			store.SetResource(WorldBounds{extent});

			ActiveCamera live;
			live.Entity = camera;
			store.SetResource(live);
			store.SetResource(DrawList{});

			store.ResourceMutable<DrawList>()->Instances.reserve(reserve);
		}

	}

	size_t SurveyWorlds(engine::world::Universe &universe, std::vector<WorldIdentity> &worlds) {
		worlds.clear();

		for (const engine::world::WorldId candidate : universe.Worlds()) {
			WorldIdentity found;
			found.Id = candidate;
			found.Authored = universe.NameOf(candidate);
			found.IsRemote = universe.IsRemote(candidate);

			universe.Enter(candidate, [&found](Store &store) {
				const auto *replica = store.Resource<engine::world::Replica>();
				if (replica == nullptr || !replica->Active) {
					return;
				}
				found.IsReplica = true;
				found.View = replica->View;
				const auto *received = store.Resource<engine::replication::SnapshotBuffer>();
				found.Ready = received != nullptr && received->Newest() != 0;

				// **Only when it names one.** A `--connect` client's replica
				// mirrors a world in another process, so there is nothing here
				// for the name to mean and its own is the honest answer.
				if (replica->Of.IsValid()) {
					found.Authored = replica->Of;
				}
			});

			worlds.push_back(found);
		}

		return worlds.size();
	}

	engine::world::WorldId ResolveDestinationWorld(
		std::span<const WorldIdentity> worlds, engine::world::WorldId viewer, const engine::core::Name &wanted
	) {
		if (!wanted.IsValid()) {
			return {};
		}

		// Whose view is asking, so a copy can prefer a copy. A world that is not
		// a replica has an invalid `View`, and so does every authoritative
		// world - which is what makes the same comparison do both jobs.
		engine::core::Name view;
		engine::core::Name mine;
		for (const WorldIdentity &known : worlds) {
			if (known.Id == viewer) {
				view = known.View;
				mine = known.Authored;
				break;
			}
		}

		// **A pane naming its own world is nobody's destination**, which is the
		// rule this had before the survey and is worth keeping by name rather
		// than by handle: the check used to be `found == world`, and from inside
		// a replica the authority now answers to the same authored name and
		// would be found instead. What such a pane shows is this world - a
		// mirror, and visible as one.
		if (mine.IsValid() && mine == wanted) {
			return {};
		}

		// **Same view first, then a world in this process.** A local copy draws
		// any camera every frame from replicated state; a remote endpoint answers
		// each camera a round trip later and needs its topology first. Ties keep
		// registration order.
		//
		// **The fallback is deliberate rather than a leftover.** A client whose
		// universe holds one replica and the authority it mirrors has no second
		// copy to find, and showing the authority is a live room rather than
		// nothing.
		engine::world::WorldId best;
		int bestRank = -1;
		for (const WorldIdentity &known : worlds) {
			if (known.Id == viewer || known.Authored != wanted || !known.Ready) {
				continue;
			}
			const int rank = (known.View == view ? 2 : 0) + (known.IsRemote ? 0 : 1);
			if (rank > bestRank) {
				best = known.Id;
				bestRank = rank;
			}
		}
		return best;
	}

	engine::world::WorldId ResolveCameraPortalWorld(
		engine::world::Universe &universe,
		engine::world::WorldId inputWorld,
		engine::world::WorldId visualWorld,
		engine::core::CFrame &eye,
		engine::scene::Camera &lens,
		engine::render::PortalImageHost *images,
		engine::render::PortalImageHost::Time now,
		engine::world::WorldId topologyOwner
	) {
		using namespace engine;
		scene::CameraPortalView history;
		ecs::Entity camera = ecs::NULL_ENTITY;
		std::optional<core::CFrame> armInput;
		std::optional<core::CFrame> followingHead;
		bool subjectFollowing = false;
		universe.Enter(inputWorld, [&](Store &store) {
			if (const auto *active = store.Resource<scene::ActiveCamera>()) {
				camera = active->Entity;
				if (const auto *found = store.Get<scene::CameraPortalView>(camera)) history = *found;
				const auto *controller = store.Resource<scene::CameraController>();
				const ecs::Entity subject = scene::CameraSubjectRoot(store, camera);
				const auto *placement = store.Get<scene::Transform>(subject);
				if (controller == nullptr || placement == nullptr ||
					controller->Mode == scene::CameraMode::Scriptable)
					return;
				subjectFollowing = true;
				const core::Vector3 head =
					placement->Frame.Position + controller->Basis.UpVector() * controller->HeadHeight;
				followingHead = core::CFrame(head);
				const core::CFrame orbit = scene::CameraOrbit(
					*controller,
					placement->Frame.Position,
					controller->OccludedDistance >= 0.0f ? controller->OccludedDistance : controller->Distance
				);
				scene::SeamTransform pane;
				if (scene::PortalCrossing(store, head, orbit.Position, pane)) {
					core::CFrame placed = pane.Place(orbit);
					(void)scene::ClearOfPanes(store, placed.Position);
					if ((placed.Position - eye.Position).Magnitude() < .001f &&
						placed.LookVector().Dot(eye.LookVector()) > .9999f &&
						placed.UpVector().Dot(eye.UpVector()) > .9999f) {
						// **The mapped arm, and the reason is the guard above.** The
						// comparison only passes when `PlaceCamera` already produced
						// exactly this pose, so the authored input for the route has to
						// be the pose that carries, not the raw orbit behind it. The raw
						// orbit is the *pre-crossing* position: handing it to a route
						// whose own map is still identity returns it unchanged, and the
						// caller then holds an eye in the room the subject left while its
						// camera row says otherwise. Culling reads that eye and keeps the
						// wrong half of the world - the whole picture went black the
						// moment a same-world seam mapped the arm.
						armInput = placed;
					}
				}
			}
		});
		if (camera == ecs::NULL_ENTITY) return visualWorld;
		std::vector<WorldIdentity> worlds;
		SurveyWorlds(universe, worlds);
		core::Name authored;
		for (const auto &entry : worlds)
			if (entry.Id == inputWorld) authored = entry.Authored;
		if (!authored.IsValid()) return {};
		const auto sameMap = [](const scene::SeamTransform &left, const scene::SeamTransform &right) {
			const core::CFrame origin;
			const core::CFrame leftAtOrigin = left.Place(origin);
			const core::CFrame rightAtOrigin = right.Place(origin);
			return std::abs(left.Scale - right.Scale) < .0001f &&
				   (leftAtOrigin.Position - rightAtOrigin.Position).Magnitude() < .001f &&
				   std::abs(glm::dot(leftAtOrigin.Rotation(), rightAtOrigin.Rotation())) > .9999f;
		};
		// Following placement has already resolved its arm. After body continuation,
		// an empty local route must drop its old map instead of carrying that eye twice.
		if (subjectFollowing && history.Route.empty() && history.Started &&
			history.World == authored.Text() && !sameMap(history.FromInput, {}))
			history = {};
		// A route can start before a replica learns its authored name, and then
		// records the local one. Map a local name to the authored name it now
		// carries; without that the route would stop resolving for good once the
		// identity lands.
		auto resolve = [&](core::Name name) {
			for (const auto &entry : worlds)
				if (entry.Authored.IsValid() && universe.NameOf(entry.Id) == name) {
					name = entry.Authored;
					break;
				}
			if (name == authored) return visualWorld;
			return ResolveDestinationWorld(worlds, visualWorld, name);
		};
		// Resuming follow can place the eye across a foreign pane immediately.
		// Start in the subject's chart, then let the finite seam loop trace the
		// arm. A locally mapped arm already carries its pose and must not be retraced.
		if (!history.Started && followingHead && !armInput &&
			scene::StepCameraPortalView(history, authored.Text(), *followingHead, {}) ==
				scene::CameraPortalStep::Invalid)
			return {};
		std::vector<scene::PortalSeam> seams;
		const core::CFrame authoredInput = armInput.value_or(eye);
		for (size_t hop = 0; hop < scene::MAX_CAMERA_PORTAL_ROUTE_HOPS; ++hop) {
			const auto selected = history.Started ? resolve(core::Name(history.World)) : visualWorld;
			if (!selected.IsValid()) {
				ENGINE_LOG(
					core::LogLevel::Trace,
					"client",
					"camera route missing world {} from {}",
					history.World,
					authored.Text()
				);
				return {};
			}
			if (universe.IsRemote(selected)) {
				if (images == nullptr) return {};
				(void)images->RequestTopology(
					topologyOwner.IsValid() ? topologyOwner : inputWorld, selected, now
				);
				const auto *topology = images->Topology(selected, now);
				if (topology == nullptr) {
					ENGINE_LOG(
						core::LogLevel::Trace,
						"client",
						"camera route waiting for topology {} from {}",
						history.World,
						authored.Text()
					);
					return {};
				}
				seams = topology->Seams;
			} else {
				universe.Enter(selected, [&](Store &store) { scene::GatherPortalSeams(store, seams); });
			}
			const size_t routeDepth = history.Route.size();
			const auto step = scene::StepCameraPortalView(history, authored.Text(), authoredInput, seams);
			if (step == scene::CameraPortalStep::Invalid) {
				ENGINE_LOG(
					core::LogLevel::Trace,
					"client",
					"camera route invalid step in {} from {} at {},{},{}",
					history.World,
					authored.Text(),
					authoredInput.Position.X,
					authoredInput.Position.Y,
					authoredInput.Position.Z
				);
				return {};
			}
			if (step == scene::CameraPortalStep::Crossed) {
				// A return consumes its exact top-of-stack seam. Reusing the same
				// authored sample in another hop would immediately feed the returned
				// eye into a neighbouring same-world mouth.
				if (history.Route.size() < routeDepth) {
					const auto returned = resolve(core::Name(history.World));
					if (!returned.IsValid()) return {};
					// The mapped crossing plane can differ from the receiving face.
					// Consume the endpoint so the next frame cannot cross that gap again.
					history.Previous = history.FromInput.Place(authoredInput);
					universe.Enter(inputWorld, [&](Store &store) { store.Set(camera, history); });
					lens.NearPlane *= history.FromInput.Scale;
					lens.FarPlane *= history.FromInput.Scale;
					eye = history.FromInput.Place(authoredInput);
					return returned;
				}
				continue;
			}
			universe.Enter(inputWorld, [&](Store &store) { store.Set(camera, history); });
			// `PlaceCamera` may already have mapped a following arm. The route is
			// evaluated from that immutable authored arm, so its map produces the
			// same eye instead of applying a second crossing to the rendered pose.
			lens.NearPlane *= history.FromInput.Scale;
			lens.FarPlane *= history.FromInput.Scale;
			eye = history.FromInput.Place(authoredInput);
			return selected;
		}
		ENGINE_LOG(
			core::LogLevel::Trace,
			"client",
			"camera route hop limit in {} from {}",
			history.World,
			authored.Text()
		);
		return {};
	}

	namespace {
		// Six face demands per cross-world mouth in view range, each a square
		// 90 degree camera at the stand-in, which is where the far mouth is.
		// The pixel budget is shared with portal panes: faces take at most
		// half, split evenly, with each face between 32 and 256 texels.
		void AppendWormholeFaceDemands(
			engine::world::Universe &universe,
			engine::world::WorldId world,
			const engine::render::View &viewer,
			const engine::render::PortalImageDemandSettings &settings,
			std::span<const engine::scene::WormholeRoute> wormholes,
			std::vector<engine::render::PortalImageDemand> &demands,
			std::vector<engine::render::WormholeImportedFace> &faces
		) {
			constexpr uint32_t SMALLEST_FACE = 32;
			constexpr uint32_t LARGEST_FACE = 256;
			// Beyond this many lens radii a mouth is a few pixels and its cube is not asked for.
			constexpr float REQUEST_REACH = 64.0f;
			if (wormholes.empty()) return;
			const uint64_t perFace =
				std::max<uint64_t>(1, settings.PixelBudget / 2 / (engine::render::CUBE_FACE_COUNT * wormholes.size()));
			const uint32_t extent = std::clamp<uint32_t>(
				uint32_t(std::sqrt(double(perFace))), SMALLEST_FACE, std::min(LARGEST_FACE, settings.MaximumExtent)
			);
			const engine::core::Name sourceName = universe.NameOf(world);
			for (const auto &route : wormholes) {
				if ((route.StandInFrame.Position - viewer.CameraFrame.Position).Magnitude() >
					REQUEST_REACH * std::max(route.Reach, 1.0f))
					continue;
				for (uint8_t face = 0; face < engine::render::CUBE_FACE_COUNT; ++face) {
					engine::render::View camera;
					camera.CameraFrame = engine::render::WormholeCubeFaceFrame(route.StandInFrame, face);
					camera.Camera.FieldOfViewRadians = std::numbers::pi_v<float> * 0.5f;
					camera.Camera.NearPlane = 0.05f;
					camera.Camera.FarPlane = std::max(viewer.Camera.FarPlane, 1.0f);
					engine::render::PortalImageDemandSettings fitted = settings;
					fitted.Width = fitted.Height = fitted.MaximumExtent = extent;
					fitted.RecursionDepth = 0;
					const engine::core::Name key(
						"wormhole-" + std::to_string(route.StandIn.Id) + "-" + std::to_string(face)
					);
					engine::render::PortalImageDemand demand;
					if (engine::render::BuildPortalEyeDemand(key, camera, fitted, demand) !=
						engine::render::PortalDemandStatus::Ready)
						continue;
					demand.DestinationWorld = route.DestinationWorld;
					demand.Binding.World = world.Index;
					demand.Binding.WorldName = sourceName;
					demand.Binding.ViewSlot = viewer.Slot;
					demand.Binding.Portal = key;
					demands.push_back(std::move(demand));
					faces.push_back({route.StandIn.Id, face, 0, key});
				}
			}
		}
	}

	bool UpdatePortalImages(
		engine::world::Universe &universe,
		engine::render::PortalImageHost &images,
		engine::world::WorldId world,
		const engine::render::View &viewer,
		const engine::render::PortalImageDemandSettings &settings,
		std::vector<engine::render::PortalView> &portals,
		std::vector<engine::render::SurfaceView> &surfaces,
		float alpha,
		engine::render::PortalImageHost::Time now,
		PortalImageWorldSelection selection,
		std::vector<engine::render::WormholeImportedFace> *wormholeFaces
	) {
		ENGINE_PROFILE("product.portal images");
		bool requested = false;
		std::vector<engine::scene::WormholeRoute> wormholes;
		universe.Enter(world, [&](engine::ecs::Store &store) {
			store.Each<const engine::scene::Portal>([&](engine::ecs::Entity, const auto &portal) {
				requested = requested || (portal.Enabled && portal.DestinationWorld.IsValid());
			});
			if (wormholeFaces != nullptr) engine::scene::GatherWormholeRoutes(store, wormholes);
		});
		if (wormholeFaces != nullptr) wormholeFaces->clear();
		requested = requested || !wormholes.empty();
		if (!requested) {
			images.RemoveViewport(viewer.Slot);
			return true;
		}
		std::vector<engine::render::PortalImageDemand> demands;
		std::vector<engine::scene::DrawInstance> sourceRows;
		for (const auto &row : viewer.Instances) {
			if (!row.SourceWorld.IsValid() || row.SourceWorld == viewer.WorldName) {
				sourceRows.push_back(row);
			}
		}
		auto sourceView = viewer;
		sourceView.Instances = sourceRows;
		std::vector<WorldIdentity> worlds;
		SurveyWorlds(universe, worlds);
		const auto admitted = std::find_if(worlds.begin(), worlds.end(), [&](const auto &candidate) {
			return candidate.Id == selection.AdmittedDestination && candidate.Id != world &&
				   candidate.IsReplica && candidate.Ready && candidate.Authored.IsValid();
		});
		auto captureSettings = settings;
		captureSettings.ResidentDestinations = {};
		if (admitted != worlds.end()) captureSettings.ResidentDestinations = {&admitted->Authored, 1};
		universe.Enter(world, [&](engine::ecs::Store &store) {
			engine::render::CollectPortalImageDemands(store, sourceView, captureSettings, demands, portals);
		});
		const size_t paneDemands = demands.size();
		if (wormholeFaces != nullptr)
			AppendWormholeFaceDemands(universe, world, viewer, settings, wormholes, demands, *wormholeFaces);
		std::vector<engine::render::PortalImageDestination> routes;
		for (const auto &demand : demands) {
			if (std::any_of(routes.begin(), routes.end(), [&](const auto &route) {
					return route.Authored == demand.DestinationWorld;
				})) {
				continue;
			}
			auto destination = ResolveDestinationWorld(worlds, world, demand.DestinationWorld);
			const auto authority = universe.Find(demand.DestinationWorld);
			// Keep an authenticated image producer across local body-replica arrival.
			if (authority.IsValid() && universe.IsRemote(authority) &&
				universe.LookupPresentation(authority, engine::render::PORTAL_REQUEST_CHANNEL).Generation !=
					0)
				destination = authority;
			if (admitted != worlds.end() && admitted->Authored == demand.DestinationWorld)
				destination = admitted->Id;
			if (destination.IsValid()) {
				routes.push_back({demand.DestinationWorld, destination});
				// Fetch return seams while the entrance image is already demanded.
				if (universe.IsRemote(destination))
					(void)images.RequestTopology(
						selection.TopologyOwner.IsValid() ? selection.TopologyOwner : world, destination, now
					);
			}
		}
		const auto issued = images.Submit(world, viewer.Slot, demands, routes, now);
		const auto progress = images.Pump(0, alpha, now, world, selection.PresentedDestination);
		if (wormholeFaces != nullptr)
			for (auto &face : *wormholeFaces)
				face.Image = images.Image(viewer.Slot, face.Key);
		engine::core::Metrics::Count("product.portal.requests", issued);
		engine::core::Metrics::Count("product.portal.captures", progress.Rendered);
		engine::core::Metrics::Count("product.portal.replies", progress.Sent);
		engine::core::Metrics::Count(
			"product.portal.source-copy-bytes", sourceRows.size() * sizeof(engine::scene::DrawInstance)
		);
		for (auto &portal : portals) {
			if (portal.ExternalImage) {
				portal.ImportedImage = images.Image(viewer.Slot, portal.ImagePortal);
				if (portal.LightImagePortal.IsValid())
					portal.ImportedLightImage = images.Image(viewer.Slot, portal.LightImagePortal);
				const auto captured = images.Capture(viewer.Slot, portal.ImagePortal);
				if (!captured || captured->TransparentImages[0] == 0) continue;
				const auto demand = std::find_if(demands.begin(), demands.end(), [&](const auto &entry) {
					return entry.Binding.Portal == portal.ImagePortal;
				});
				if (demand == demands.end() || captured->EyePlayer.empty() ||
					captured->EyePlayer != demand->Request.EyePlayer)
					continue;
				std::vector<engine::scene::DrawInstance> copied, bodyRows;
				std::vector<engine::core::CFrame> joints;
				engine::render::PortalDrawSelection selected{captured->EyePlayer, {}};
				std::string error;
				if (!demand->Request.Geometry.empty() &&
					!engine::render::AppendPortalDraws(
						demand->Request.Geometry, viewer.WorldName, copied, joints, error, &selected
					))
					continue;
				const bool firstPerson =
					viewer.EyePlayer && std::to_string(*viewer.EyePlayer) == captured->EyePlayer;
				if (!firstPerson)
					for (const auto index : selected.Hidden)
						bodyRows.push_back(copied[index]);
				engine::render::SceneTarget target{settings.Width, settings.Height};
				engine::render::View body;
				body.World = viewer.World;
				body.WorldName = viewer.WorldName;
				body.Slot = viewer.Slot;
				body.Target = &target;
				body.Instances = bodyRows;
				body.JointFrames = joints;
				const auto composed = images.ComposeBodyImage(portal.ImagePortal, body);
				if (composed != 0) portal.ImportedImage = composed;
			}
		}
		std::erase_if(surfaces, [&](const engine::render::SurfaceView &surface) {
			return std::any_of(portals.begin(), portals.end(), [&](const auto &portal) {
				return portal.ExternalImage && portal.Index == surface.Index;
			});
		});
		// Wormhole faces are not panes: a missing one leaves its cube's last import.
		return std::all_of(demands.begin(), demands.begin() + paneDemands, [&](const auto &demand) {
			if (demand.SeamRadiance) return true;
			return std::any_of(portals.begin(), portals.end(), [&](const auto &portal) {
				return portal.ExternalImage && portal.ImagePortal == demand.Binding.Portal &&
					   portal.ImportedImage != 0;
			});
		});
	}

	size_t AppendForeignPortalClones(
		engine::world::Universe &universe,
		engine::world::WorldId world,
		std::vector<engine::scene::DrawInstance> &drawn,
		std::vector<engine::core::CFrame> *joints
	) {
		ENGINE_PROFILE("product.portal foreground");
		std::vector<engine::scene::PortalSeam> seams;
		universe.Enter(world, [&](Store &store) { engine::scene::GatherPortalSeams(store, seams); });
		std::vector<engine::core::Name> wanted;
		for (const auto &seam : seams) {
			if (seam.Crosses &&
				std::find(wanted.begin(), wanted.end(), seam.DestinationWorld) == wanted.end()) {
				wanted.push_back(seam.DestinationWorld);
			}
		}
		if (wanted.empty()) {
			return 0;
		}
		std::vector<WorldIdentity> surveyed;
		SurveyWorlds(universe, surveyed);
		const auto source = std::find_if(surveyed.begin(), surveyed.end(), [world](const auto &entry) {
			return entry.Id == world;
		});
		if (source == surveyed.end()) {
			return 0;
		}
		const auto here = source->Authored;
		const size_t first = drawn.size();
		std::vector<engine::world::WorldId> visited;
		for (const auto destination : wanted) {
			const auto far = ResolveDestinationWorld(surveyed, world, destination);
			if (!far.IsValid() || std::find(visited.begin(), visited.end(), far) != visited.end()) {
				continue;
			}
			visited.push_back(far);
			const auto farName = universe.NameOf(far);
			universe.Enter(far, [&](Store &store) {
				const auto *list = store.Resource<DrawList>();
				if (list == nullptr) {
					return;
				}
				engine::scene::GatherPortalSeams(store, seams);
				for (const auto &seam : seams) {
					if (!seam.Crosses || seam.DestinationWorld != here) {
						continue;
					}
					const size_t begin = drawn.size();
					engine::scene::AppendPortalClones(store, seam, list->Instances, drawn);
					auto clones = std::span(drawn).subspan(begin);
					for (auto &clone : clones) {
						clone.SourceWorld = farName;
						const engine::ecs::Entity body{clone.Rig != 0 ? clone.Rig : clone.Source};
						if (const auto *identity = store.Get<engine::scene::BodyIdentity>(body)) {
							clone.BodyKeyHigh = identity->Key.High;
							clone.BodyKeyLow = identity->Key.Low;
							clone.BodyGeneration = identity->Generation;
						}
					}
					if (joints != nullptr) {
						engine::render::RebaseSkinPalettes(clones, list->JointFrames, *joints);
					} else {
						for (auto &clone : clones) {
							clone.SkinFirst = 0;
							clone.SkinCount = 0;
						}
					}
				}
			});
		}
		return drawn.size() - first;
	}

	namespace {
		// The three effects systems, installed together because they are one
		// dependency chain and installing two of the three is a scene where
		// nothing emits.
		//
		// **`ResolveAttachments` first and in `PreSimulation`**, because an
		// emitter parented to an attachment reads that attachment's world frame
		// when it spawns - and spawning happens in the same phase. Resolving after
		// would emit from where the attachment was last frame, which on a fast
		// projectile is a visible lag between the rocket and its exhaust.
		//
		// **`RecordTrails` in the simulation and not here**, which is the one that
		// does not follow the pattern: a trail is a record of where something has
		// been, so sampling it at frame rate would make its length depend on the
		// machine drawing it. `Ribbon.hpp` carries the argument.
		void InstallEffects(
			Store &store, Scheduler &scheduler, uint32_t poolCapacity, uint32_t maximumPoolCapacity
		) {
			engine::effects::RegisterEffectClasses();

			if (!store.HasResource<engine::effects::ParticleSystem>()) {
				engine::effects::InstallParticles(store, poolCapacity, maximumPoolCapacity);
			}

			// **Every world a client installs is stepped on the device**, which
			// is what turns the ageing half of `StepParticles` off. A client has
			// a renderer by definition, and `render::Renderer` owns the pool: it
			// emits, integrates and shades on the device, then writes instances
			// straight into the draw stream. Nothing crosses the bus unless an
			// emitter's resident parameters change.
			//
			// The host-side pass is what a test asserts against and what a build
			// with no compute device would fall back on; it is not what a client
			// runs. See `ParticleSystem::DeviceStepped`.
			if (auto *particles = store.ResourceMutable<engine::effects::ParticleSystem>()) {
				particles->DeviceStepped = true;
			}
			if (!store.HasResource<engine::effects::RibbonBuffer>()) {
				store.SetResource(engine::effects::RibbonBuffer{});
			}

			// **Resolved in all three phases, and that is not a duplicate system.**
			// `ResolveAttachments` is a pure recompute of a cache - one multiply
			// per attachment, from state it does not own - so running it more than once
			// gives the same answer each time, which is what makes this safe where
			// two *different* systems writing one field would not be.
			//
			// Its consumers need different boundaries:
			//
			//   - `refresh-emitters-after-scripts` reads `Attachment::WorldFrame`
			//     after `script-heartbeat`, so particle properties and attachment
			//     transforms authored by a GUI callback reach the GPU before stepping.
			//   - `resolve-attachments` keeps the PreSimulation cache current for
			//     systems that run before scripts.
			//   - `render::CollectLights` reads it to place a lamp, and it runs
			//     at present time. A world that is being *authored* never ticks
			//     at all - `World::Present` runs `PreRender` alone - so
			//     resolving only at tick time left every attachment at the
			//     identity and every lamp in the studio lighting the origin.
			//
			// `Attachments.hpp` names the PreRender consumer; all three phases are
			// declared here because they serve different readers.
			scheduler.Add("resolve-attachments", Phase::PreSimulation, [](Store &world) {
				(void)engine::scene::ResolveAttachments(world);
			});
			scheduler.Add(
				"resolve-attachments-after-scripts",
				Phase::Simulation,
				[](Store &world) { (void)engine::scene::ResolveAttachments(world); },
				SystemOrder{{}, {}, {}, {"script-heartbeat"}}
			);
			scheduler.Add(
				"refresh-emitters-after-scripts",
				Phase::Simulation,
				[](Store &world) { (void)engine::effects::RefreshEmitters(world); },
				SystemOrder{
					{}, {"resolve-attachments-after-scripts", "step-particles"}, {}, {"script-heartbeat"}
				}
			);
			scheduler.Add("step-particles", Phase::Simulation, [](Store &world) {
				(void)engine::effects::StepParticles(world, static_cast<float>(world.Time().Delta));
			});
			scheduler.Add(
				"record-trails",
				Phase::Simulation,
				[](Store &world) {
					(void)engine::effects::RecordTrails(world, static_cast<float>(world.Time().Delta));
				},
				SystemOrder{{}, {"step-particles"}}
			);
			// The `PreRender` half of the pair above. `build-ribbons` depends on
			// it, so everything the host reads after `Present` -
			// `render::CollectLights`, `CollectParticleBatches` - see a frame
			// resolved against the transforms this frame is being drawn with.
			scheduler.Add("resolve-attachments", Phase::PreRender, [](Store &world) {
				(void)engine::scene::ResolveAttachments(world);
			});
			scheduler.Add(
				"build-ribbons",
				Phase::PreRender,
				[](Store &world) {
					const auto *active = world.Resource<ActiveCamera>();
					CFrame eye;
					const bool hasEye =
						active != nullptr && engine::scene::ResolveViewEye(world, active->Entity, eye);
					(void)engine::effects::BuildRibbons(
						world, hasEye ? eye.Position : Vector3::Zero, static_cast<float>(world.Time().Elapsed)
					);
				},
				SystemOrder{{}, {"resolve-attachments"}}
			);
		}

		// The two resources a script writes `UserInputService` through.
		//
		// **Created by the host and never by a script**, because a world with no
		// resource is one where every input query answers "nothing pressed" -
		// which is exactly right for a server and exactly wrong for a client that
		// forgot to install it. Creating it at install time makes the presence of
		// the resource mean "somebody is looking at this world".
		//
		// **Its own function because it has to happen before the scene script's
		// top-level chunk runs, and installing the systems there would be far too
		// early.** `UserInputService.MouseBehavior`, `MouseIconEnabled` and
		// `MouseDeltaSensitivity` are writes onto these two resources, and
		// `script::UserInputService` drops a write onto a world that has neither -
		// deliberately, so that a server does not mint a window's state. Until
		// v0.19 they were minted by `InstallControls`, which runs *after*
		// `LoadScene`, so a `--script` scene that locked the pointer at the top
		// level had the write silently dropped and only a write from inside a
		// `Heartbeat` took.
		//
		// Idempotent, and every caller relies on that: `InstallControls` calls it
		// again on a world that has already been through here, and a second
		// `SetResource` would throw away the pointer mode the script just set.
		void InstallInputResources(Store &store) {
			if (!store.HasResource<engine::scene::InputState>()) {
				store.SetResource(engine::scene::InputState{});
			}
			if (!store.HasResource<engine::scene::ControllerState>()) {
				store.SetResource(engine::scene::ControllerState{});
			}
			if (!store.HasResource<engine::scene::CameraController>()) {
				store.SetResource(engine::scene::CameraController{});
			}
		}

		// The camera and character systems, installed together.
		//
		// **The ground check is the client's rather than `scene`'s**, and that is
		// the tier doing its job: `scene` may not link `physics`, so
		// `StepCharacters` reads `Humanoid::Grounded` and this is what writes it.
		// The same split `replication::DistancePriority::Blocked` already has -
		// the arithmetic there, the query here.
		void InstallControls(Store &store, Scheduler &scheduler) {
			InstallInputResources(store);

			// **Camera control in `PreRender` and character control in
			// `Simulation`**, which is not an inconsistency. A camera is
			// presentation - it should turn at frame rate, because a mouse moves
			// at frame rate and a camera locked to the tick judders. A character
			// moves a body the physics step integrates, so it has to be on the
			// tick or two players at different frame rates would move at different
			// speeds.
			scheduler.Add("camera-control", Phase::PreRender, [](Store &world) {
				(void)engine::scene::UpdateCameraControl(world);
				(void)engine::scene::FollowOwnCharacter(world);

				// **Between the two, and that is the whole reason it is not a
				// separate scheduler entry.** It has to run after
				// `UpdateCameraControl` has settled the player's own distance
				// for this frame and before `PlaceCamera` reads
				// `CameraController::OccludedDistance` - two scheduler
				// entries in one phase have no ordering promise, and a lambda
				// does.
				(void)engine::physics::UpdatePoppercam(world);

				(void)engine::scene::PlaceCamera(world);
			});

			scheduler.Add("character-control", Phase::PreSimulation, [](Store &world) {
				(void)engine::scene::UpdateCharacterControl(world);
				if (auto *input = world.ResourceMutable<engine::scene::InputState>(); input != nullptr) {
					input->ConsumeKeyTaps();
				}
				if (auto *controllers = world.ResourceMutable<engine::scene::ControllerState>();
					controllers != nullptr) {
					controllers->ConsumeTaps();
				}
			});

			// **The other three are `physics`', because grounding needs a
			// query.** They used to be a static `GroundCharacters` in this file
			// plus two lambdas beside it, which meant a dedicated server hosting
			// the same world had no grounding at all and its characters could
			// never jump. `physics::RegisterCharacterSystems` is the one
			// installation, and a client, a server and the studio share it.
			engine::physics::RegisterCharacterSystems(scheduler);
		}

		// How many particle rows a world starts with and may grow to.
		//
		// **The client starts empty because its particle simulation is device
		// stepped.** Preallocating the old 524,288-row host pool cost 44 MiB per
		// world, then the first tick released both arrays without reading them.
		// `GrowFor` still raises the logical pool geometrically as emitters claim
		// blocks, so a quiet world costs no particle storage while the roadmap's
		// half-million-particle target remains below the same hard ceiling.
		//
		// **Measured before it was raised**: at 250,000 the stress scene's grid
		// starved after about 41,000 of its 102,400 emitters, and the symptom was
		// an effect that simply was not there rather than an error -
		// `ParticleStatistics::EmittersRefused` is the number that says so.
		constexpr uint32_t DEFAULT_PARTICLE_POOL = 0;
		constexpr uint32_t MAXIMUM_PARTICLE_POOL = 1048576;
	}

	void InstallEffectsPresentation(Store &store, Scheduler &scheduler) {
		InstallEffects(store, scheduler, DEFAULT_PARTICLE_POOL, MAXIMUM_PARTICLE_POOL);
	}

	bool BuildScriptedWorld(
		Store &store,
		Scheduler &scheduler,
		const std::string &path,
		uint32_t reserve,
		std::shared_ptr<engine::script::Runtime> *runtime,
		const engine::script::RuntimeLimits *limits
	) {
		// Before anything mints an automatic id for `DrawList`. See
		// `RegisterClientComponents`: `Components::Of<T>` caches its answer per
		// type per process, so an explicit registration that arrives second
		// aborts rather than quietly leaving two names for one thing.
		RegisterClientComponents();

		// **Before the script runs, not after.** `InstallEffects` below registers
		// the same classes and is too late: the script is what calls
		// `Instance.new("ParticleEmitter")`, and a class table that gains the name
		// afterwards is a scene whose emitters all failed to resolve.
		engine::effects::RegisterEffectClasses();

		// Register built-in metadata before the script can query it.
		RecordBuiltinMeshes(store);

		// **The viewer exists before the script and receives the completed template
		// after it.** A client compiles only `PlayerGui`; drawing `StarterGui`
		// directly would expose an editing template in a shipped game and would
		// render every player's interface together. The example loader installs
		// these same registries and services idempotently, but it also starts the
		// script, which is too late for a top-level `Players.LocalPlayer` read.
		const Entity localPlayer = EnsureLocalPlayer(store);
		if (localPlayer == engine::ecs::NULL_ENTITY) {
			ENGINE_ERROR("could not establish the single-player client");
			return false;
		}

		// **Before the script runs, for `RegisterEffectClasses`' reason with a
		// quieter failure.** A top-level `UserInputService.MouseBehavior` is a
		// write onto `scene::InputState`, and a write onto a world that has none
		// is dropped rather than refused - so the scene simply did not lock the
		// pointer and nothing said why. `InstallInputResources` states the whole
		// argument.
		InstallInputResources(store);

		// Startup source receives the same local eye as a replicated client.
		Entity startupFallback = engine::ecs::NULL_ENTITY;
		const auto *initial = store.Resource<ActiveCamera>();
		if (initial != nullptr && store.Alive(initial->Entity) &&
			store.ClassOf(initial->Entity) == engine::scene::WorldCameraClass()) {
			// A standalone client shares this world with its local authority.
			store.Set(initial->Entity, FallbackCameraMarker{});
		}
		if (initial == nullptr ||
			(initial->Entity != engine::ecs::NULL_ENTITY && !store.Alive(initial->Entity))) {
			const Entity camera = InstallCamera(store);
			if (camera == engine::ecs::NULL_ENTITY) {
				ENGINE_ERROR("could not establish the local camera");
				return false;
			}
			store.SetResource(ActiveCamera{camera});
			startupFallback = camera;
		}

		// The scene, the components and the systems that move it are the
		// engine's and every program's. What follows is the client's half.
		// Keep a host's clock settings, while making startup heartbeat queries
		// available on standalone scenes.
		if (engine::physics::PhysicsClockOf(store) == nullptr) engine::physics::PreparePhysicsWorld(store);
		std::string error;
		engine::script::RuntimeLimits standalone;
		standalone.Role = engine::script::HostRole::OfBoth();
		if (!engine::examples::LoadScene(
				store, scheduler, path, error, runtime, limits != nullptr ? limits : &standalone
			)) {
			ENGINE_ERROR("script '{}' failed:\n{}", path, error);
			return false;
		}
		if (const auto *active = store.Resource<ActiveCamera>();
			startupFallback != engine::ecs::NULL_ENTITY && active != nullptr &&
			active->Entity != engine::ecs::NULL_ENTITY && active->Entity != startupFallback &&
			store.Has<FallbackCameraMarker>(startupFallback)) {
			bool retained = false;
			const auto scripts = store.FindFirstChild(localPlayer, "PlayerScripts");
			const auto companion = store.FindFirstChild(scripts, "DemoCamera");
			store.EachChild(companion, [&](Entity marker) {
				Entity published{};
				if (store.InstanceNameOf(marker) == engine::core::Name("PublishedCamera") &&
					store.GetProperty(marker, engine::core::Name("Value"), &published, sizeof(published)))
					retained |= published == startupFallback;
			});
			// Only this call's temporary native eye is retired. A companion may
			// explicitly retain it among named views even while another is active.
			if (!retained) store.DestroyInstance(startupFallback);
		}

		// A standalone scripted client is an authority, not a passive replica.
		// The studio and game-file paths already furnish their worlds with these
		// systems, but `--script` stopped at presentation. A Humanoid could hold a
		// non-zero MoveDirection for ever while no integrator consumed the Motion
		// it produced. Anchored examples still cost no body work because they have
		// no Simulated rows.
		engine::physics::RegisterPhysicsSystems(scheduler);
		engine::scene::PrepareGravity(store);
		engine::scene::RegisterGravitySystem(scheduler);
		engine::deform::RegisterClothSystem(scheduler, true);
		engine::deform::RegisterSoftBodySystem(scheduler, true);
		engine::scene::RegisterOwnershipSystem(scheduler);
		engine::weather::RegisterWeatherClockSystem(scheduler);
		engine::game::RegisterWeatherGroundSystem(scheduler);
		engine::game::RegisterPhysicalParticleSystem(scheduler);

		// The script has now finished authoring `StarterGui`. Clone that completed
		// template rather than the empty service that existed before it ran. An
		// interactive local script may instead author directly into `PlayerGui`;
		// resetting an empty template would delete that live interface and replace
		// it with nothing.
		bool hasTemplate = false;
		const Entity starterGui = store.FindFirstRoot(engine::gui::STARTER_GUI);
		if (starterGui != engine::ecs::NULL_ENTITY) {
			store.EachChild(starterGui, [&hasTemplate](Entity) { hasTemplate = true; });
		}
		if (hasTemplate) {
			(void)engine::script::ResetPlayerGui(store, localPlayer);
		}

		const float extent = store.Resource<WorldBounds>()->HalfExtent;

		// Scripts can replace the initial local eye. Only the marked native
		// fallback receives orbit updates, and Scriptable mode suspends them.
		const auto *existing = store.Resource<ActiveCamera>();
		const bool scripted = existing != nullptr && existing->Entity != engine::ecs::NULL_ENTITY &&
							  store.Alive(existing->Entity);
		const bool cleared = existing != nullptr && existing->Entity == engine::ecs::NULL_ENTITY;

		const Entity camera = scripted	? existing->Entity
							  : cleared ? engine::ecs::NULL_ENTITY
										: InstallCamera(store);
		InstallResources(store, camera, extent, std::max<uint32_t>(reserve, 1));

		if (store.Has<FallbackCameraMarker>(camera)) {
			store.SetResource(
				FallbackCameraState{
					engine::scene::FindSpawn(store).Position != Vector3::Zero,
				}
			);
			scheduler.Add("move-camera", Phase::Simulation, MoveCamera);
		}

		// `PreRender`, ahead of the pass that reads it - `InstallPresentation`
		// carries the argument, and this is the same three lines.
		scheduler.Add("resolve-materials", Phase::PreRender, [](Store &world) {
			(void)engine::scene::ResolveMaterials(world);
		});
		scheduler.Add("sync-rendered", Phase::PreRender, SyncVisibility);
		scheduler.Add("sync-rendered-tick", Phase::Replication, SyncVisibility);
		scheduler.Add(
			"aim-surface-cameras", Phase::PreRender, AimSurfaces, SystemOrder{{}, {"sync-rendered"}}
		);

		// **Before the collection, and it was not.** Everything these two
		// install in `PreRender` produces what the draw list is built *from*:
		// `character.pose` puts a rig's limbs on its root, `resolve-attachments`
		// puts an emitter where its part is, `camera-control` settles the eye
		// the surfaces were just aimed at. A phase runs its systems in the order
		// they were added, so with these registered after `collect-instances`
		// every one of them was published a frame late - a character's limbs
		// drawn where the root was last frame, which is the judder that reads as
		// a rig lagging its own body. The collection dependencies below now
		// state that ordering directly.
		//
		// Three comments already asserted this order and none of them was true:
		// the `PreRender` half of `resolve-attachments` says "first in this
		// phase", `physics::RegisterCharacterSystems` says the pose runs before
		// the draw list is built, and `camera-control` says `PlaceCamera` sees
		// this frame's distance.
		InstallEffectsPresentation(store, scheduler);
		InstallControls(store, scheduler);
		engine::scene::RegisterAnimationClockSystem(scheduler);
		engine::render::RegisterAnimationPresentationSystems(scheduler);
		engine::scene::RegisterBoneControllerSystem(scheduler);

		scheduler.Add(
			"collect-instances",
			Phase::PreRender,
			[](engine::ecs::Store &store) { engine::render::CollectInstances(store); },
			SystemOrder{{}, {"resolve-materials", "aim-surface-cameras", "build-ribbons", "resolve-bones"}}
		);
		return true;
	}

	Entity EnsureLocalPlayer(Store &store) {
		engine::scene::RegisterSceneClasses();
		engine::gui::RegisterGuiClasses();
		(void)engine::scene::InstallServices(store);
		(void)engine::gui::InstallGuiServices(store);

		if (const auto *local = store.Resource<engine::scene::LocalPlayer>();
			local != nullptr && local->Instance != engine::ecs::NULL_ENTITY && store.Alive(local->Instance)) {
			return local->Instance;
		}

		return engine::scene::AddPlayer(store, "Player", true, 1);
	}

	bool InstallDefaultCamera(Store &store, Scheduler &scheduler) {
		RegisterClientComponents();

		const auto *existing = store.Resource<ActiveCamera>();
		Entity camera = engine::ecs::NULL_ENTITY;
		if (existing != nullptr && existing->Entity != engine::ecs::NULL_ENTITY &&
			store.Alive(existing->Entity)) {
			if (store.ClassOf(existing->Entity) != engine::scene::WorldCameraClass()) return false;
			camera = existing->Entity;
			if (store.Has<FallbackCameraMarker>(camera) && store.HasResource<FallbackCameraState>())
				return false;
			store.Set(camera, FallbackCameraMarker{});
		}

		ActiveCamera live;
		live.Entity = camera == engine::ecs::NULL_ENTITY ? InstallCamera(store) : camera;
		if (live.Entity == engine::ecs::NULL_ENTITY) {
			return false;
		}
		store.SetResource(live);
		store.SetResource(
			FallbackCameraState{
				engine::scene::FindSpawn(store).Position != Vector3::Zero,
			}
		);

		scheduler.Add("move-camera", Phase::Simulation, MoveCamera);
		return true;
	}

	bool RestoreDefaultCameraMovement(Store &store, Scheduler &scheduler) {
		RegisterClientComponents();
		const auto *active = store.Resource<ActiveCamera>();
		if (active == nullptr || active->Entity == engine::ecs::NULL_ENTITY || !store.Alive(active->Entity) ||
			!store.HasResource<FallbackCameraState>() || !store.Has<FallbackCameraMarker>(active->Entity)) {
			return false;
		}
		scheduler.Add("move-camera", Phase::Simulation, MoveCamera);
		return true;
	}

	std::shared_ptr<const engine::script::NodeGraphHost>
	PipelineGraphHost(const engine::graph::PipelineSet &profiles) {
		const engine::graph::PipelineSet *set = &profiles;
		return std::make_shared<engine::script::NodeGraphHost>(engine::script::NodeGraphHost{
			.Names = [set] { return engine::graph::PipelineGraphNames(*set); },
			.Open = [set](
						std::string_view name,
						engine::ang::Registry &types,
						engine::ang::Graph &graph,
						std::string &error
					) { return engine::graph::OpenPipelineGraph(*set, name, types, graph, error); },
		});
	}

	engine::core::Name InstallRenderingProfiles(
		const engine::graph::PipelineSet &profiles,
		engine::render::Renderer &renderer,
		uint64_t world,
		engine::core::Name selected
	) {
		return engine::render::InstallWorldPipeline(profiles, renderer, world, selected);
	}

	bool LoadRenderPipelineFile(
		const std::filesystem::path &path,
		engine::graph::PipelineSet &profiles,
		engine::core::Name &selected,
		std::string &error
	) {
		std::ifstream input(path, std::ios::binary);
		if (!input) {
			error = "could not open";
			return false;
		}
		const std::string text(std::istreambuf_iterator<char>(input), {});

		engine::graph::PipelineDocument document;
		engine::core::Name offender;
		const engine::graph::PipelineDocumentStatus read = engine::graph::Read(text, document, offender);
		if (read != engine::graph::PipelineDocumentStatus::Ok) {
			error = engine::graph::Describe(read);
			if (offender.IsValid()) error += ": " + std::string(offender.Text());
			return false;
		}

		engine::graph::RegisterRenderNodeKinds();
		engine::graph::RenderGraph graph;
		const engine::graph::PipelineDocumentStatus built = engine::graph::Build(document, graph, offender);
		if (built != engine::graph::PipelineDocumentStatus::Ok) {
			error = engine::graph::Describe(built);
			if (offender.IsValid()) error += ": " + std::string(offender.Text());
			return false;
		}

		const engine::core::Name name(COMMAND_LINE_RENDER_PIPELINE);
		if (!profiles.Set(name, std::move(document))) {
			error = "could not name the pipeline";
			return false;
		}
		selected = name;
		return true;
	}

	void RegisterClientComponents() {
		engine::weather::RegisterWeatherRuntimeComponents();
		// **The simulation's components, registered here because this program
		// was the only one not doing it.** `mono.server` calls this from
		// `Simulation.cpp` and `mono.studio` from `Editor.cpp`; the client
		// relied on `physics::Prepare` reaching `RegisterPhysicsComponents` the
		// first time a world was given physics, which happens *during the run*
		// rather than at start-up.
		//
		// That was invisible until the component table started being sealed:
		// registering a type mid-run takes an id decided by whichever world got
		// there first, which is the nondeterminism `Components::Seal` exists to
		// refuse. The same paragraph below about `DrawList` is this failure at
		// v0.7, one component earlier.
		engine::physics::RegisterPhysicsComponents();

		// **A `DrawList` is derived state, and its serialisation says so by
		// writing nothing.**
		//
		// It had no registration at all before v0.7, which meant
		// `Store::SetResource` minted one under the compiler's spelling of the
		// type - rule 4's exact failure, sitting unnoticed because nothing had
		// ever tried to snapshot a world that had one. The studio's Stop does:
		// it saves the universe when Play is pressed and restores it when Stop
		// is, and `Store::Save` refuses a resource with no serialisation rather
		// than writing bytes that cannot be read back. That refusal is correct
		// and this is the fix for it.
		//
		// Nothing is written and nothing is read because the list is rebuilt by
		// `collect-instances` in `PreRender`, every frame, before anything
		// looks at it. Writing a frame's worth of interpolated cubes into every
		// save file would be storing an answer that is recomputed before it is
		// ever used.
		engine::render::RegisterPresentationComponents();
		engine::ecs::Components::Register<FallbackCameraState>("client.FallbackCameraState");
		engine::ecs::Components::Register<FallbackCameraMarker>("client.FallbackCameraMarker");
		RegisterClientPredictionComponents();
	}

	void InstallPresentation(Store &store, Scheduler &scheduler, uint32_t reserve) {
		RegisterClientComponents();
		store.Observe<engine::scene::GpuParticleField>();
		store.Observe<engine::weather::StatefulWeatherCheckpoint>();

		// Game-file and studio worlds need the same built-in metadata.
		RecordBuiltinMeshes(store);

		if (!store.HasResource<DrawList>()) {
			store.SetResource(DrawList{});
			store.ResourceMutable<DrawList>()->Instances.reserve(reserve);
		}

		if (!store.HasResource<WorldBounds>()) {
			// A default rather than nothing. `WorldBounds` is what the
			// replication wire quantises against and what a camera would frame,
			// and a world opened in an editor has authored no such number - so
			// it gets the type's own default instead of a missing resource
			// somebody later reads through a null pointer.
			store.SetResource(WorldBounds{});
		}

		// **The same system `engine::examples` installs, from the same place.**
		// It moved into `scene` at v0.7 precisely so this call site could exist:
		// two copies of a system that writes `PreviousTransform` can both be
		// installed into one world, and the second wins silently every tick.
		scheduler.Add("capture-previous", Phase::PreSimulation, engine::scene::CapturePreviousTransforms);

		// **The other half of the same system, and it runs at the other end of
		// the frame.** `capture-previous` records where a body was when the tick
		// began; this cancels that record for anything that has been through a
		// hole since the last frame was drawn, because blending across a
		// teleport is a body streaking across the world. It has to be at
		// `PreRender` rather than beside its partner: what it reads is a serial
		// that arrives with a replication delta, and a delta lands after the
		// tick's `PreSimulation` has already run.
		//
		// **On every world this program presents, replica or not.** The
		// authority takes its own counter inside `CrossPortals`, so this is an
		// integer compare that finds nothing there - and a client, which never
		// runs `CrossPortals` at all, is exactly the case that needs it.
		scheduler.Add("snap-portal-transit", Phase::PreRender, [](Store &world) {
			(void)engine::scene::SnapPortalTransit(world);
		});

		// **Who a teleport brings in, and it must not depend on scripts.** A
		// destination is chosen by a script in *another* world, so a world can be
		// somebody's destination without containing a line of code - and
		// admitting used to happen inside the Luau runtime's own delivery pump.
		// A world with no runtime took the payload into its inbox and left it
		// there: destroyed in the world you left, never built in the world you
		// went to. `script::RegisterTeleportAdmission` carries the argument.
		engine::script::RegisterTeleportAdmission(scheduler);

		// **`PreRender`, ahead of everything that reads a `SurfaceAppearance`.**
		// A `Material` instance names an asset and the part it hangs off is what
		// the draw-list pass reads, so resolving after collection would draw last
		// frame's texture for a frame every time somebody changed one.
		//
		// **It was `PreSimulation`, and that made it do nothing at all in an
		// edited world.** `World::Present` runs `PreRender` alone and the studio
		// never ticks while somebody is authoring, so a `Material` dropped onto
		// a part changed the part's appearance only after Play was pressed -
		// which reads as the material not being loaded rather than as a pass
		// that did not run. The same mistake put every part at the origin
		// through `PreviousTransform`; `studio::PresentationAlpha` is that one.
		//
		// Nothing in the tick reads a `SurfaceAppearance`, so the phase this
		// belongs in is the one its only consumer runs in. It now costs once per
		// *frame* rather than once per tick, which is a walk of the material
		// instances - a handful in a scene, against a draw list of thousands.
		scheduler.Add("resolve-materials", Phase::PreRender, [](Store &world) {
			(void)engine::scene::ResolveMaterials(world);
		});

		scheduler.Add("sync-rendered", Phase::PreRender, SyncVisibility);
		scheduler.Add("sync-rendered-tick", Phase::Replication, SyncVisibility);

		// **And the mirrors, which only `BuildScriptedWorld` was installing.**
		// That is why a mirror worked under `--scene` and was a plain white
		// rectangle everywhere else: the studio, `--game` and an imported world
		// all come through here, and none of them was aiming anything.
		//
		// The visible half of that failure is not the camera at all - it is
		// step 4 of `scene/SurfaceCameras.hpp`. Aiming a camera is also what
		// writes `Visual::Surface` on the pane it is parented to, so without
		// this system the pane keeps the component's default of -1, samples no
		// texture, and draws as its own flat `Tint`. `Mirrors-1-world.luau`
		// tints its pane white, so the symptom was a white part beside a frame
		// that was rendering perfectly - which reads as a broken surface pass
		// rather than as a missing system.
		//
		// **Between the two, not beside them.** `sync-rendered` decides what is
		// drawn at all and `collect-instances` reads the `Visual` this writes,
		// so a mirror aimed after collection would publish last frame's answer.
		scheduler.Add(
			"aim-surface-cameras", Phase::PreRender, AimSurfaces, SystemOrder{{}, {"sync-rendered"}}
		);

		// **The same three systems `BuildScriptedWorld` installs, from the same
		// place.** This is the argument `aim-surface-cameras` already makes one
		// line up, arriving again: the studio, `--game` and an imported world all
		// come through here, and a world with emitters and no step is a world
		// whose effects are authored, saved, loaded and then motionless.
		//
		// **And before the collection, for the reason `BuildScriptedWorld`
		// gives at length**: what these install in `PreRender` is what the draw
		// list is built from. The collection dependencies state that order.
		InstallEffectsPresentation(store, scheduler);
		InstallControls(store, scheduler);
		engine::scene::RegisterAnimationClockSystem(scheduler);
		engine::render::RegisterAnimationPresentationSystems(scheduler);
		engine::scene::RegisterBoneControllerSystem(scheduler);

		scheduler.Add(
			"collect-instances",
			Phase::PreRender,
			[](engine::ecs::Store &store) { engine::render::CollectInstances(store); },
			SystemOrder{{}, {"resolve-materials", "aim-surface-cameras", "build-ribbons", "resolve-bones"}}
		);
	}
}
