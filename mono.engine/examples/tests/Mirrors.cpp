// The mirror demos, loaded: `Mirrors-1-world.luau` (the hall of mirrors),
// `Mirrors-4-worlds.luau` and `StressMirrors.luau`.
//
// No GPU here. Each case asserts what the surface pass reads (panes, faces,
// slots, budgets, depth) and the reflection geometry the engine derives from
// them, which is where a mirror goes wrong before any pixel is drawn.

#include <engine/core/Name.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.examples.mirrors")
TEST_DEPENDS("engine.scripthost.scripting")

using Catch::Approx;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Scheduler;
using engine::ecs::Store;
using engine::examples::ExamplePath;
using engine::examples::LoadScene;
using engine::scene::SurfaceCamera;
using engine::scene::SurfacePane;
using engine::scene::Visual;

namespace {
	// The staged assets root, not the test binary's own directory.
	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	// Loads as a host that also draws, so the demo camera companion runs and
	// publishes the `Viewer` camera.
	bool LoadSceneForViewer(Store &store, Scheduler &systems, const std::string &path, std::string &error) {
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfBoth();
		return LoadScene(store, systems, path, error, nullptr, &limits);
	}

	// A workspace child by name, falling back to a root.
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

	size_t CountNamed(Store &store, const char *name) {
		size_t found = 0;
		store.Each<const Visual>([&](Entity entity, const Visual &) {
			if (store.InstanceNameOf(entity) == Name(name)) {
				found++;
			}
		});
		return found;
	}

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

	size_t CountSurfaceCameras(Store &store) {
		size_t surfaces = 0;
		store.Each<const SurfaceCamera>([&](Entity, const SurfaceCamera &) { surfaces++; });
		return surfaces;
	}

	// The gathered pane whose part is named `name`.
	const SurfacePane *PaneNamed(Store &store, const std::vector<SurfacePane> &panes, std::string_view name) {
		const Entity part = InScene(store, name);
		const auto found = std::find_if(panes.begin(), panes.end(), [&](const SurfacePane &pane) {
			return pane.Part == part;
		});
		return found == panes.end() ? nullptr : &*found;
	}

	glm::mat4 ViewProjectionOf(const engine::scene::MirrorEye &eye) {
		return engine::scene::ResolveSurfaceCamera(
				   eye.Frame, engine::scene::SurfaceProjection(eye.Lens, eye.Frame)
		)
			.ViewProjection;
	}

	// Whether a mirror's capture, rendered for `eye`, has `point` in its picture.
	bool Shows(const engine::scene::MirrorEye &eye, const Vector3 &point) {
		const glm::vec4 clip = ViewProjectionOf(eye) * glm::vec4(point.X, point.Y, point.Z, 1.0f);
		return clip.w > 0.0f && std::abs(clip.x) <= clip.w && std::abs(clip.y) <= clip.w;
	}

	// Whether `point` is inside a plain camera's view at `aspect`.
	bool
	InView(const engine::core::CFrame &frame, float fieldOfViewRadians, float aspect, const Vector3 &point) {
		const Vector3 local = frame.PointToObjectSpace(point);
		if (local.Z >= 0.0f) {
			return false;
		}
		const float slope = std::tan(fieldOfViewRadians * 0.5f);
		return std::abs(local.X / -local.Z) <= slope * aspect && std::abs(local.Y / -local.Z) <= slope;
	}

	// One triangle mirror cell of a demo: its part and its outer triangle in
	// world space.
	struct MirrorFacet {
		Entity Part = engine::ecs::NULL_ENTITY;
		std::array<Vector3, 3> Corners;
	};

	// The triangle mirror cells whose names start with `prefix`. Each cell is a
	// `MeshPart` whose editable mesh is centred on its own box, with the
	// reflecting triangle on the box's front (-Z) face; this checks both and
	// returns that triangle's corners in world space.
	std::vector<MirrorFacet> MirrorFacetsOf(Store &store, std::string_view prefix, float epsilon) {
		std::vector<std::pair<Name, const engine::scene::EditableMesh *>> meshes;
		store.Each<const engine::scene::EditableMesh>([&](Entity entity,
														  const engine::scene::EditableMesh &mesh) {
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

				// Centred on its own box, and the part is that box, so the
				// renderer draws it at scale one.
				Vector3 least = positions.front();
				Vector3 most = positions.front();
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

	// The ray a mirror's capture rendered at the picture coordinate a world
	// point on its pane samples, for a viewer at `eye`. A planar mirror must
	// render the viewer's ray to the point reflected through the pane's plane.
	Vector3 CapturedRay(const SurfacePane &pane, const Vector3 &eye, const Vector3 &point) {
		const auto reflected = engine::scene::ReflectCamera(pane, engine::core::CFrame(eye), {});
		REQUIRE(reflected.Renders);
		const glm::mat4 viewProjection = ViewProjectionOf(reflected);
		const glm::vec4 clip = viewProjection * glm::vec4(point.X, point.Y, point.Z, 1.0f);
		REQUIRE(clip.w > 0.0f);
		glm::vec4 far =
			glm::inverse(viewProjection) * glm::vec4(clip.x / clip.w, clip.y / clip.w, 1.0f, 1.0f);
		far /= far.w;
		return (Vector3{far.x, far.y, far.z} - point).Unit();
	}

	// The hall of mirrors, loaded with its viewer.
	struct Hall {
		StagedAssets Assets;
		Store World{"mirrors"};
		Scheduler Systems;
		std::string Error;

		bool Load() {
			return LoadSceneForViewer(World, Systems, ExamplePath("Mirrors-1-world.luau"), Error);
		}
	};

	// Every mirror in the hall: four walls, two corridor panes, three chain
	// panes and the twenty facets of one unsubdivided ico-sphere.
	constexpr size_t HALL_MIRRORS = 4 + 2 + 3 + 20;
}

// The four graded walls each own a surface slot, the casters cast inside them,
// and the world states the budget and depth every other case relies on.
TEST_CASE("the hall of mirrors builds what the render passes need", "[examples][scene][mirrors]") {
	Hall hall;
	INFO(hall.Error);
	REQUIRE(hall.Load());
	Store &store = hall.World;

	// Unrotated walls, so each face is the inward normal directly: a swapped
	// `Left` and `Right` would still load and reflect the outside of the room.
	struct Wall {
		const char *Name;
		engine::scene::NormalId Face;
		engine::scene::SurfaceEffect Effect;
	};
	const Wall walls[] = {
		{"MirrorNorth", engine::scene::NormalId::Back, engine::scene::SurfaceEffect::NightVision},
		{"MirrorEast", engine::scene::NormalId::Left, engine::scene::SurfaceEffect::Thermal},
		{"MirrorWest", engine::scene::NormalId::Right, engine::scene::SurfaceEffect::Cctv},
		{"MirrorSouth", engine::scene::NormalId::Front, engine::scene::SurfaceEffect::Swirl},
	};

	Entity north = engine::ecs::NULL_ENTITY;
	Entity lowest = engine::ecs::NULL_ENTITY;
	for (const Wall &wall : walls) {
		INFO(wall.Name);
		const Entity pane = InScene(store, wall.Name);
		REQUIRE(pane != engine::ecs::NULL_ENTITY);

		// Parented to the pane it reflects, which is what places it.
		const Entity reflection = store.FindFirstChild(pane, "Reflection");
		REQUIRE(reflection != engine::ecs::NULL_ENTITY);
		const auto *surface = store.Get<SurfaceCamera>(reflection);
		REQUIRE(surface != nullptr);
		CHECK(surface->Face == wall.Face);
		CHECK(surface->Effect == wall.Effect);
		CHECK(surface->Width == 2048);
		CHECK(surface->Height == 512);

		// The aiming pass, not the script, tells the pane what it shows.
		CHECK(store.Get<Visual>(pane)->Surface == -1);

		if (lowest == engine::ecs::NULL_ENTITY || reflection.Id < lowest.Id) {
			lowest = reflection;
		}
		if (std::string_view(wall.Name) == "MirrorNorth") {
			north = reflection;
		}
	}
	CHECK(lowest == north);

	REQUIRE(CountSurfaceCameras(store) == HALL_MIRRORS);
	REQUIRE(engine::scene::AimSurfaceCameras(store) == HALL_MIRRORS);

	// Every mirror on a slot of its own.
	std::vector<bool> seen(engine::scene::MAX_SURFACES, false);
	store.Each<const SurfaceCamera>([&](Entity, const SurfaceCamera &surface) {
		REQUIRE(surface.Surface >= 0);
		REQUIRE(static_cast<size_t>(surface.Surface) < engine::scene::MAX_SURFACES);
		CHECK_FALSE(seen[surface.Surface]);
		seen[surface.Surface] = true;
	});
	for (const Wall &wall : walls) {
		const Entity pane = InScene(store, wall.Name);
		const Entity reflection = store.FindFirstChild(pane, "Reflection");
		CHECK(store.Get<Visual>(pane)->Surface == store.Get<SurfaceCamera>(reflection)->Surface);
	}

	// Every pane drawn, three levels deep: the chain's length.
	CHECK(engine::scene::SurfaceLimitOf(store) == static_cast<int32_t>(HALL_MIRRORS));
	CHECK(engine::scene::SurfaceBouncesOf(store) == 3);

	const auto *active = store.Resource<engine::scene::ActiveCamera>();
	REQUIRE(active != nullptr);
	CHECK(active->Entity == InScene(store, "Viewer"));
	CHECK(active->Entity != north);

	// An open sky over the room and a lamp ring for the mirrors to show.
	CHECK(CountOfClass(store, "SkyboxCompute") == 1);
	CHECK(CountOfClass(store, "AtmosphereProcedural") == 1);
	CHECK(CountNamed(store, "Lamp") == 48);
	CHECK(InScene(store, "Baseplate") != engine::ecs::NULL_ENTITY);

	// The casters stay inside every pane, and turn and bob once the Heartbeat
	// runs.
	std::vector<std::pair<Entity, engine::core::CFrame>> casters;
	store.Each<const engine::scene::Transform, const Visual>(
		[&](Entity entity, const engine::scene::Transform &placement, const Visual &) {
			if (store.InstanceNameOf(entity) != Name("Caster")) {
				return;
			}
			CHECK(std::abs(placement.Frame.Position.X) <= 13.0f);
			CHECK(std::abs(placement.Frame.Position.Z) <= 13.0f);
			casters.emplace_back(entity, placement.Frame);
		}
	);
	REQUIRE(casters.size() == 24);
	hall.Systems.Tick(store, 0.25f);
	size_t turned = 0;
	size_t bobbed = 0;
	for (const auto &[caster, before] : casters) {
		const engine::core::CFrame &after = store.Get<engine::scene::Transform>(caster)->Frame;
		turned += (after.LookVector() - before.LookVector()).Magnitude() > 0.01f;
		bobbed += std::abs(after.Position.Y - before.Position.Y) > 0.001f;
	}
	CHECK(turned == casters.size());
	CHECK(bobbed > casters.size() / 2);
}

TEST_CASE("the reflected camera is the eye mirrored through the plane", "[examples][scene][mirrors]") {
	Hall hall;
	REQUIRE(hall.Load());
	Store &store = hall.World;

	REQUIRE(engine::scene::AimSurfaceCameras(store) == HALL_MIRRORS);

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

// Two panes facing each other with the viewer between them and within their
// width, so each one's fitted frustum covers the other and the far pane's
// picture nests the near one, which nests the far one again. The cube moving
// between them refreshes every level at 60 FPS.
TEST_CASE("the corridor nests its panes around a moving cube", "[examples][scene][mirrors]") {
	Hall hall;
	REQUIRE(hall.Load());
	Store &store = hall.World;

	static thread_local std::vector<SurfacePane> panes;
	REQUIRE(engine::scene::GatherSurfacePanes(store, panes) == HALL_MIRRORS);
	const SurfacePane *far = PaneNamed(store, panes, "CorridorFar");
	const SurfacePane *near = PaneNamed(store, panes, "CorridorNear");
	REQUIRE(far != nullptr);
	REQUIRE(near != nullptr);

	CHECK(far->Normal.Dot(near->Normal) == Approx(-1.0f));
	CHECK((near->Centre - far->Centre).Dot(far->Normal) > 0.0f);
	CHECK((far->Centre - near->Centre).Dot(near->Normal) > 0.0f);

	const auto *viewer = store.Get<engine::scene::Transform>(InScene(store, "Viewer"));
	REQUIRE(viewer != nullptr);
	const Vector3 eye = viewer->Frame.Position;
	for (const SurfacePane *pane : {far, near}) {
		CHECK((eye - pane->Centre).Dot(pane->Normal) > 0.0f);
		CHECK(std::abs((eye - pane->Centre).Dot(pane->First.Unit())) < pane->First.Magnitude());
		CHECK(std::abs((eye - pane->Centre).Dot(pane->Second.Unit())) < pane->Second.Magnitude());
		CHECK(store.Get<SurfaceCamera>(pane->Camera)->FPS == Approx(60.0f));
	}

	// Two levels of the corridor: the far pane shows the near one, and the
	// near one, seen in that picture, shows the far one again.
	const auto inFar = engine::scene::ReflectCamera(*far, viewer->Frame, {});
	REQUIRE(inFar.Renders);
	CHECK(Shows(inFar, near->Centre));
	const auto inNear = engine::scene::ReflectCamera(*near, inFar.Frame, {});
	REQUIRE(inNear.Renders);
	CHECK(Shows(inNear, far->Centre));

	// The cube moves, and stays between the panes and inside their width.
	const Entity cube = InScene(store, "RecursiveCube");
	REQUIRE(cube != engine::ecs::NULL_ENTITY);
	for (int step = 0; step < 8; step++) {
		const Vector3 before = store.Get<engine::scene::Transform>(cube)->Frame.Position;
		hall.Systems.Tick(store, 0.25f);
		const Vector3 after = store.Get<engine::scene::Transform>(cube)->Frame.Position;
		CHECK((after - before).Magnitude() > 0.1f);
		CHECK((after - far->Centre).Dot(far->Normal) > 1.5f);
		CHECK((after - near->Centre).Dot(near->Normal) > 1.5f);
		CHECK(std::abs((after - far->Centre).Dot(far->First.Unit())) < far->First.Magnitude());
	}
}

// The chain the surface-visibility rule is measured on: ChainA is outside the
// viewer's frustum, so it is reachable only as the third level, through ChainB
// on screen and then ChainC. A sweep that followed one level of visibility
// would cull it.
TEST_CASE("the mirror chain reaches an off-screen pane three levels deep", "[examples][scene][mirrors]") {
	Hall hall;
	REQUIRE(hall.Load());
	Store &store = hall.World;

	static thread_local std::vector<SurfacePane> panes;
	REQUIRE(engine::scene::GatherSurfacePanes(store, panes) == HALL_MIRRORS);
	const SurfacePane *a = PaneNamed(store, panes, "ChainA");
	const SurfacePane *b = PaneNamed(store, panes, "ChainB");
	const SurfacePane *c = PaneNamed(store, panes, "ChainC");
	REQUIRE(a != nullptr);
	REQUIRE(b != nullptr);
	REQUIRE(c != nullptr);

	const Entity viewerEntity = InScene(store, "Viewer");
	const auto *viewer = store.Get<engine::scene::Transform>(viewerEntity);
	const auto *lens = store.Get<engine::scene::Camera>(viewerEntity);
	REQUIRE(viewer != nullptr);
	REQUIRE(lens != nullptr);

	// Off screen even on a wide window, and on screen even on a narrow one.
	CHECK_FALSE(InView(viewer->Frame, lens->FieldOfViewRadians, 21.0f / 9.0f, a->Centre));
	CHECK(InView(viewer->Frame, lens->FieldOfViewRadians, 4.0f / 3.0f, b->Centre));

	const auto inB = engine::scene::ReflectCamera(*b, viewer->Frame, {});
	REQUIRE(inB.Renders);
	CHECK(Shows(inB, c->Centre));
	const auto inC = engine::scene::ReflectCamera(*c, inB.Frame, {});
	REQUIRE(inC.Renders);
	CHECK(Shows(inC, a->Centre));

	CHECK(engine::scene::SurfaceBouncesOf(store) >= 3);
}

// The mirror ball's facets laid flat on one plane reflect exactly like one
// large mirror: each cell's capture renders, at every point of its triangle,
// the same ray a single pane over the whole net renders there. The cells come
// from the module the ball itself is built with, so a construction the mirror
// path mishandled (a facet's turn in its plane, its winding or its shared mesh)
// shows up as a cell rendering a different ray.
TEST_CASE("the hall's facet net reflects like one mirror", "[examples][scene][mirrors]") {
	Hall hall;
	REQUIRE(hall.Load());
	Store &store = hall.World;

	constexpr float EPSILON = 1.0e-4f;
	const Vector3 eye = store.Get<engine::scene::Transform>(InScene(store, "Viewer"))->Frame.Position;

	const std::vector<MirrorFacet> facets = MirrorFacetsOf(store, "Facet_", EPSILON);
	REQUIRE(facets.size() == 20);

	static thread_local std::vector<SurfacePane> panes;
	REQUIRE(engine::scene::GatherSurfacePanes(store, panes) == HALL_MIRRORS);
	std::vector<const SurfacePane *> cells;
	for (const SurfacePane &pane : panes) {
		if (std::any_of(facets.begin(), facets.end(), [&](const MirrorFacet &facet) {
				return facet.Part == pane.Part;
			})) {
			cells.push_back(&pane);
		}
	}
	REQUIRE(cells.size() == facets.size());

	// Every corner on one plane, facing the viewer, and one pane over all of
	// them spanned by that plane's horizontal and its in-plane upright.
	const Vector3 normal = cells.front()->Normal;
	const Vector3 origin = facets.front().Corners[0];
	CHECK((eye - origin).Dot(normal) > 0.0f);
	const Vector3 across = Vector3{0.0f, 1.0f, 0.0f}.Cross(normal).Unit();
	const Vector3 upright = normal.Cross(across);
	float leastAcross = 1.0e9f, mostAcross = -1.0e9f, leastUp = 1.0e9f, mostUp = -1.0e9f;
	for (const MirrorFacet &facet : facets) {
		for (const auto &corner : facet.Corners) {
			CHECK(std::abs((corner - origin).Dot(normal)) < EPSILON);
			leastAcross = std::min(leastAcross, (corner - origin).Dot(across));
			mostAcross = std::max(mostAcross, (corner - origin).Dot(across));
			leastUp = std::min(leastUp, (corner - origin).Dot(upright));
			mostUp = std::max(mostUp, (corner - origin).Dot(upright));
		}
	}
	SurfacePane whole;
	whole.Centre =
		origin + across * ((leastAcross + mostAcross) * 0.5f) + upright * ((leastUp + mostUp) * 0.5f);
	whole.Normal = normal;
	whole.First = across * ((mostAcross - leastAcross) * 0.5f);
	whole.Second = upright * ((mostUp - leastUp) * 0.5f);

	size_t different = 0;
	for (const SurfacePane *pane : cells) {
		CHECK((pane->Normal - normal).Magnitude() < EPSILON);
		const auto facet = std::find_if(facets.begin(), facets.end(), [&](const MirrorFacet &candidate) {
			return candidate.Part == pane->Part;
		});
		REQUIRE(facet != facets.end());
		const auto centre = (facet->Corners[0] + facet->Corners[1] + facet->Corners[2]) * (1.0f / 3.0f);
		for (const auto &point :
			 {centre,
			  centre + (facet->Corners[0] - centre) * 0.95f,
			  centre + (facet->Corners[1] - centre) * 0.95f,
			  centre + (facet->Corners[2] - centre) * 0.95f}) {
			different +=
				(CapturedRay(*pane, eye, point) - CapturedRay(whole, eye, point)).Magnitude() < 1.0e-3f ? 0
																										: 1;
		}
	}
	CHECK(different == 0);
}

TEST_CASE("the four-world mirrors scene varies by world", "[examples][scene][worlds]") {
	const StagedAssets assets;
	using engine::scene::AtmosphereProceduralShader;
	using engine::scene::SkyboxComputeShader;

	// Each world's casters, and its own sky and air: the palette decides both.
	const auto casterCount =
		[&](const char *worldName, SkyboxComputeShader sky, AtmosphereProceduralShader air, bool stars) {
			INFO(worldName);
			Store store(worldName);
			Scheduler systems;
			engine::script::RuntimeLimits limits;
			limits.Role = engine::script::HostRole::OfBoth();

			std::string error;
			const bool loaded =
				LoadScene(store, systems, ExamplePath("Mirrors-4-worlds.luau"), error, nullptr, &limits);
			INFO(error);
			REQUIRE(loaded);

			CHECK(CountNamed(store, "Baseplate") == 1);
			CHECK(CountNamed(store, "Field") == 1);
			CHECK(CountNamed(store, "Mirror") == 1);
			CHECK(CountSurfaceCameras(store) == 1);

			const engine::scene::WorldLighting lighting = engine::scene::LightingOf(store);
			CHECK(lighting.EnvironmentState.Skybox == engine::scene::SkyboxSource::Compute);
			CHECK(lighting.EnvironmentState.SkyCompute.Shader == sky);
			CHECK(lighting.EnvironmentState.HasAtmosphereCompute);
			CHECK(lighting.EnvironmentState.AirCompute.Shader == air);
			CHECK(lighting.EnvironmentState.HasClouds != stars);
			CHECK(lighting.Stars.Enabled == stars);

			// The viewer stands in front of the room, tipped down at its middle.
			const auto *active = store.Resource<engine::scene::ActiveCamera>();
			REQUIRE(active != nullptr);
			CHECK(store.InstanceNameOf(active->Entity) == Name("Viewer"));
			const auto *eye = store.Get<engine::scene::Transform>(active->Entity);
			REQUIRE(eye != nullptr);
			CHECK(eye->Frame.LookVector().Y < 0.0f);
			CHECK(eye->Frame.LookVector().Z < -0.9f);

			return CountNamed(store, "Caster");
		};

	CHECK(
		casterCount(
			"client.world", SkyboxComputeShader::Sunset, AtmosphereProceduralShader::Earth, false
		) == 6
	);
	CHECK(
		casterCount(
			"client.world.1", SkyboxComputeShader::Gradient, AtmosphereProceduralShader::Mars, false
		) == 9
	);
	CHECK(
		casterCount(
			"client.world.2", SkyboxComputeShader::Gradient, AtmosphereProceduralShader::Earth, false
		) == 12
	);
	CHECK(
		casterCount("client.world.3", SkyboxComputeShader::Night, AtmosphereProceduralShader::Thin, true) ==
		15
	);

	CHECK(
		casterCount(
			"client.world.4", SkyboxComputeShader::Sunset, AtmosphereProceduralShader::Earth, false
		) == 6
	);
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
TEST_CASE("the mirror ball is a closed sphere of outward triangle mirrors", "[examples][scene][mirrors]") {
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
	Vector3 centre;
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
	std::vector<Vector3> distinct;
	const auto vertexOf = [&](const Vector3 &corner) {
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
	static thread_local std::vector<SurfacePane> panes;
	REQUIRE(engine::scene::GatherSurfacePanes(store, panes) == facets.size());
	CHECK(engine::scene::SurfaceLimitOf(store) == static_cast<int32_t>(facets.size()));
	std::vector<engine::scene::SurfaceSlot> slots;
	REQUIRE(engine::scene::GatherSurfaceSlots(store, slots) == facets.size());
	for (const auto &slot : slots)
		CHECK(slot.Index >= 0);
	for (const SurfacePane &pane : panes) {
		REQUIRE(store.Get<SurfaceCamera>(pane.Camera) != nullptr);
		CHECK(store.Get<SurfaceCamera>(pane.Camera)->FPS == Approx(60.0f));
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
	const Vector3 camera = centre + Vector3{0.0f, -3.0f, 44.0f};
	size_t misdirected = 0;
	for (const SurfacePane &pane : panes) {
		const auto facet = std::find_if(facets.begin(), facets.end(), [&](const Facet &candidate) {
			return candidate.Part == pane.Part;
		});
		if (facet == facets.end() || (camera - pane.Centre).Dot(pane.Normal) <= 0.5f) {
			continue;
		}
		const auto middle = (facet->Corners[0] + facet->Corners[1] + facet->Corners[2]) * (1.0f / 3.0f);
		for (const auto &point :
			 {middle,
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
