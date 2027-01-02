// The deformable-body demos load, tick and do what their headers advertise.
// Cloth.luau's harbour yard hangs, seams, pins, drags, stresses and tears its
// cloth; SoftBodies.luau's creature lab dents, jiggles, tears and spins its
// soft bodies, swings and skins its spring chains, reaches with its IK arm,
// tracks its torus and plays its skeletal clip. Each scene is stepped by the
// deform runtime (and the bone controllers) as the client would. ClothBench
// judges its own stations and is run as a server runs it, physics and all.

#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>
#include <engine/deform/ClothSystem.hpp>
#include <engine/deform/SoftBodySystem.hpp>
#include <engine/deform/StrandSystem.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/MeshTracker.hpp>
#include <engine/scene/deform/SoftBody.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/JoiningThread.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <spdlog/logger.h>
#include <spdlog/sinks/callback_sink.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.examples.e2e.deformdemos")
TEST_TIER("e2e")
TEST_DEPENDS("engine.examples.scene")

using namespace engine;

namespace {
	struct StagedAssets {
		std::filesystem::path Previous = core::Paths::Assets();
		StagedAssets() {
			core::Paths::SetAssetsOverride(core::Paths::Base().parent_path() / "assets");
		}
		~StagedAssets() {
			core::Paths::SetAssetsOverride(Previous);
		}
	};

	// Loads `name` with cloth, soft bodies and bone controllers stepped as a
	// client would.
	void Load(ecs::Store &store, ecs::Scheduler &systems, const char *name) {
		std::string error;
		const bool loaded = examples::LoadScene(store, systems, examples::ExamplePath(name), error);
		INFO(error);
		REQUIRE(loaded);
		deform::RegisterClothSystem(systems, true);
		deform::RegisterSoftBodySystem(systems, true);
		deform::RegisterStrandSystem(systems, true);
		scene::RegisterBoneControllerSystem(systems);
	}

	void Tick(ecs::Store &store, ecs::Scheduler &systems, int ticks) {
		for (int i = 0; i < ticks; ++i)
			systems.Tick(store, 1.0f / 60.0f);
	}

	ecs::Entity Named(ecs::Store &store, std::string_view name) {
		return store.FindFirstChild(scene::WorkspaceOf(store), name);
	}

	float Distance(const core::Vector3 &a, const core::Vector3 &b) {
		return std::sqrt((a - b).MagnitudeSquared());
	}

	// Checks every `T` body has stepped to finite deformed vertices, and
	// returns how many there are.
	template <typename T> size_t FiniteBodies(ecs::Store &store) {
		size_t count = 0;
		store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
			if (store.Get<T>(e) == nullptr) return;
			++count;
			const auto vertices = deform::DeformedVertices(store, e);
			REQUIRE(vertices);
			REQUIRE_FALSE(vertices->empty());
			for (const core::Vector3 &v : *vertices)
				REQUIRE(std::isfinite(v.X + v.Y + v.Z));
		});
		return count;
	}

	// The largest displacement of any `T` body's vertex.
	template <typename T> float MostDisplaced(ecs::Store &store) {
		float most = 0.0f;
		store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
			if (store.Get<T>(e) == nullptr) return;
			if (const auto moved = deform::Displacements(store, e))
				for (const float d : *moved)
					most = std::max(most, d);
		});
		return most;
	}

	size_t Count(ecs::Store &store, auto &&has) {
		size_t count = 0;
		store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) { count += has(e) ? 1 : 0; });
		return count;
	}

	// The longest link between row neighbours, as a ratio of the rest spacing.
	float WorstRowStretch(const deform::LatticeParticles &particles, float rest) {
		float worst = 0.0f;
		for (uint32_t r = 0; r < particles.Rows; ++r)
			for (uint32_t c = 0; c + 1 < particles.Columns; ++c) {
				const core::Vector3 &a = particles.Positions[r * particles.Columns + c];
				const core::Vector3 &b = particles.Positions[r * particles.Columns + c + 1];
				REQUIRE(std::isfinite(a.X + a.Y + a.Z));
				worst = std::max(worst, Distance(a, b) / rest);
			}
		return worst;
	}

	// The same between column neighbours, for a lattice whose rest spacing is
	// `rest` both ways.
	float WorstColumnStretch(const deform::LatticeParticles &particles, float rest) {
		float worst = 0.0f;
		for (size_t i = 0; i + particles.Columns < particles.Positions.size(); ++i)
			worst = std::max(
				worst, Distance(particles.Positions[i], particles.Positions[i + particles.Columns]) / rest
			);
		return worst;
	}

	// The vertices of the MeshCloth under part `name` that sit inside one of
	// its pins, and where they are now.
	std::pair<ecs::Entity, std::vector<std::pair<size_t, core::Vector3>>>
	PinnedVertices(ecs::Store &store, std::string_view part, std::string_view cloth) {
		const ecs::Entity owner = Named(store, part);
		REQUIRE(owner != ecs::NULL_ENTITY);
		const ecs::Entity body = store.FindFirstChild(owner, cloth);
		REQUIRE(store.Get<scene::MeshCloth>(body) != nullptr);
		const auto vertices = deform::DeformedVertices(store, body);
		REQUIRE(vertices);
		const core::CFrame frame = store.Get<scene::Transform>(owner)->Frame;
		std::vector<std::pair<size_t, core::Vector3>> inside;
		store.EachChild(body, [&](ecs::Entity c) {
			const scene::ClothPin *pin = store.Get<scene::ClothPin>(c);
			if (pin == nullptr) return;
			const core::Vector3 centre = frame.PointToWorldSpace(pin->Center);
			for (size_t v = 0; v < vertices->size(); ++v)
				if (Distance((*vertices)[v], centre) <= pin->Radius) inside.push_back({v, (*vertices)[v]});
		});
		return {body, std::move(inside)};
	}
}

TEST_CASE(
	"the harbour yard's cloth hangs, holds its pins and seams, survives its stress bench and tears",
	"[examples][deform][slow]"
) {
	const StagedAssets assets;
	ecs::Store store("cloth.demo");
	ecs::Scheduler systems;
	Load(store, systems, "Cloth.luau");
	Tick(store, systems, 1);

	// The pennant and the windsock hang from still parts, so their pinned
	// vertices must not move; the cape's pins ride a turning vane.
	const auto pennant = PinnedVertices(store, "Pennant", "PennantCloth");
	const auto sock = PinnedVertices(store, "Windsock", "WindsockCloth");
	CHECK_FALSE(pennant.second.empty());
	CHECK_FALSE(sock.second.empty());

	// Three seconds: the banners are through their stresses at full swing.
	Tick(store, systems, 179);
	size_t lattices = 0;
	store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
		if (store.Get<scene::ClothLattice>(e) == nullptr) return;
		++lattices;
		REQUIRE(deform::ParticlesOf(store, e));
		CHECK_FALSE(store.Get<scene::EditableMesh>(e)->Positions.empty());
	});
	// Flag, two stall panels, tarp, crane banner, five stress banners, bow
	// tie, bunting, six sails and the torn sail.
	CHECK(lattices == 19);

	// The stress bench's bound is "nothing blew up", not "nothing stretched":
	// every particle stays near the square its four corner pins span. The
	// banners are Fixed lattices, tethered at their rest distances to the
	// corner pin nearest each particle, which the deform ClothSystem case "a
	// Fixed lattice dragged by its corners to twice its size keeps its size"
	// holds the engine to. So the banners whose corners are drawn apart
	// (tension a tenth wider, shear's diagonal a sixth longer) put all of that
	// spread into the links where two corners' tethers meet, about 3.2 and 4.8
	// rest cells, and only the banners whose corners keep or close their
	// spacing are held to a link stretch. Bending and torsion draw their
	// corners in along paths the sheet's own sides can follow.
	const ecs::Entity bench = Named(store, "StressBanners");
	REQUIRE(bench != ecs::NULL_ENTITY);
	const ecs::Entity tension = store.FindFirstChild(bench, "tension");
	const ecs::Entity shear = store.FindFirstChild(bench, "shear");
	REQUIRE(tension != ecs::NULL_ENTITY);
	REQUIRE(shear != ecs::NULL_ENTITY);
	size_t banners = 0;
	store.EachChild(bench, [&](ecs::Entity e) {
		if (store.Get<scene::ClothLattice>(e) == nullptr) return;
		++banners;
		const auto particles = deform::ParticlesOf(store, e);
		REQUIRE(particles);
		const float stretch =
			std::max(WorstRowStretch(*particles, 4.0f / 23.0f), WorstColumnStretch(*particles, 4.0f / 23.0f));
		if (e != tension && e != shear) CHECK(stretch < 2.5f);
		const uint32_t last = particles->Columns * particles->Rows - 1;
		const core::Vector3 centre =
			(particles->Positions[0] + particles->Positions[particles->Columns - 1] +
			 particles->Positions[last - (particles->Columns - 1)] + particles->Positions[last]) *
			0.25f;
		float farthest = 0.0f;
		for (const core::Vector3 &p : particles->Positions)
			farthest = std::max(farthest, Distance(p, centre));
		// Half the square's diagonal is 2.8 studs, and shear carries its top
		// corners another 1.3 sideways.
		CHECK(farthest < 4.0f);
	});
	CHECK(banners == 5);

	// The seam is all that joins the stall's panels: the left panel's right
	// column stays on the right panel's left column.
	const ecs::Entity stall = Named(store, "Stall");
	const auto left = deform::ParticlesOf(store, store.FindFirstChild(stall, "LeftPanel"));
	const auto right = deform::ParticlesOf(store, store.FindFirstChild(stall, "RightPanel"));
	REQUIRE(left);
	REQUIRE(right);
	for (uint32_t r = 0; r < left->Rows; ++r)
		CHECK(
			Distance(
				left->Positions[r * left->Columns + left->Columns - 1], right->Positions[r * right->Columns]
			) < 0.3f
		);

	// The cape: a MeshCloth drawing the plane split four times (two triangles
	// become 512), its pinned edge still at the top of the vane.
	const ecs::Entity cape = store.FindFirstChild(Named(store, "Cape"), "CapeCloth");
	REQUIRE(store.Get<scene::MeshCloth>(cape) != nullptr);
	CHECK(store.Get<scene::EditableMesh>(cape)->Indices.size() == 2 * 256 * 3);
	const auto capeVertices = deform::DeformedVertices(store, cape);
	REQUIRE(capeVertices);
	float highest = -1e9f;
	for (const core::Vector3 &p : *capeVertices)
		highest = std::max(highest, p.Y);
	CHECK(highest > 8.9f);

	// Pennant, dome, windsock and cape; the free dome has fallen over its ball.
	CHECK(FiniteBodies<scene::MeshCloth>(store) == 4);
	CHECK(MostDisplaced<scene::MeshCloth>(store) > 0.5f);
	for (const auto &[cloth, inside] : {pennant, sock}) {
		const auto vertices = deform::DeformedVertices(store, cloth);
		REQUIRE(vertices);
		for (const auto &[v, start] : inside)
			CHECK(Distance((*vertices)[v], start) < 0.05f);
	}

	// Three and a half seconds: the hand has left its rest ten studs up to
	// drag a dome vertex up and round, and that vertex sits just under it.
	Tick(store, systems, 30);
	const ecs::Entity hand = Named(store, "Hand");
	const core::Vector3 grip = store.Get<scene::Transform>(hand)->Frame.Position - core::Vector3(0, 0.4f, 0);
	const auto dome =
		deform::DeformedVertices(store, store.FindFirstChild(Named(store, "Dome"), "DomeCloth"));
	REQUIRE(dome);
	float nearest = 1e9f;
	for (const core::Vector3 &p : *dome)
		nearest = std::min(nearest, Distance(p, grip));
	CHECK(grip.Y < 9.0f);
	CHECK(nearest < 0.1f);

	// The sail's corners finished parting at three seconds, so it has ripped
	// open, and nothing twisted, piled or torn has blown up.
	bool tornOpen = false;
	store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
		const scene::ClothLattice *lattice = store.Get<scene::ClothLattice>(e);
		if (lattice == nullptr) return;
		const auto particles = deform::ParticlesOf(store, e);
		REQUIRE(particles);
		for (const core::Vector3 &p : particles->Positions)
			REQUIRE(std::abs(p.X) + std::abs(p.Y) + std::abs(p.Z) < 200.0f);
		if (lattice->TearStretch > 0.0f) {
			CHECK(deform::TornLinks(store, e) > 0);
			tornOpen = tornOpen ||
					   WorstRowStretch(*particles, lattice->Width / float(particles->Columns - 1)) > 3.0f;
		}
	});
	CHECK(tornOpen);
}

TEST_CASE(
	"the creature lab's soft bodies dent, jiggle and settle, and its rigs swing, skin, reach and track",
	"[examples][deform][slow]"
) {
	const StagedAssets assets;
	ecs::Store store("softbodies.demo");
	ecs::Scheduler systems;
	Load(store, systems, "SoftBodies.luau");

	// Just after the first dash stops, the tissue lumps are still swinging.
	Tick(store, systems, 54);
	CHECK(FiniteBodies<scene::SoftTissue>(store) == 3);
	const float dashing = MostDisplaced<scene::SoftTissue>(store);
	CHECK(dashing > 0.1f);

	// A second and a half: the last press is down in its cylinder.
	Tick(store, systems, 36);
	// Block, sphere, cylinder, wedge, foam, tear ball and vase.
	CHECK(FiniteBodies<scene::MeshSoftBody>(store) == 7);
	CHECK(MostDisplaced<scene::MeshSoftBody>(store) > 0.1f);
	// Every primitive draws a split copy; the vase deforms its own mesh.
	CHECK(Count(store, [&](ecs::Entity e) {
			  const scene::EditableMesh *copy = store.Get<scene::EditableMesh>(e);
			  return store.Get<scene::MeshSoftBody>(e) != nullptr && copy != nullptr &&
					 !copy->Indices.empty();
		  }) == 6);

	// Jelly, cushion, blob and the two turntable balls, one of which can tear.
	size_t bodies = 0, tearable = 0;
	store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
		const scene::SoftBody *body = store.Get<scene::SoftBody>(e);
		if (body == nullptr) return;
		++bodies;
		tearable += body->TearStretch > 0.0f ? 1 : 0;
		const auto vertices = deform::DeformedVertices(store, e);
		REQUIRE(vertices);
		CHECK(vertices->size() > 100);
	});
	CHECK(bodies == 5);
	CHECK(tearable == 1);

	// Ponytail, antenna and tail are spring chains; with the arm, each also
	// carries the hierarchy chain the controllers share.
	CHECK(Count(store, [&](ecs::Entity e) { return store.Get<scene::SpringBoneChain>(e) != nullptr; }) == 3);
	CHECK(Count(store, [&](ecs::Entity e) { return store.Get<scene::IKHierarchyChain>(e) != nullptr; }) == 4);

	// The tail's tube: at rest every vertex is 0.35 from the chain's line, so
	// a vertex well off that radius has been skinned onto a bent chain.
	size_t skins = 0;
	float bent = 0.0f;
	store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
		const scene::SpringBoneChain *spring = store.Get<scene::SpringBoneChain>(e);
		if (spring == nullptr || spring->SkinMesh == ecs::NULL_ENTITY) return;
		++skins;
		store.EachChild(spring->SkinMesh, [&](ecs::Entity c) {
			const scene::EditableMesh *mesh = store.Get<scene::EditableMesh>(c);
			if (mesh == nullptr) return;
			REQUIRE_FALSE(mesh->Positions.empty());
			for (const core::Vector3 &p : mesh->Positions) {
				REQUIRE(std::isfinite(p.X + p.Y + p.Z));
				bent = std::max(bent, std::abs(std::sqrt(p.X * p.X + p.Z * p.Z) - 0.35f));
			}
		});
	});
	CHECK(skins == 1);
	CHECK(bent > 0.1f);

	// Every point the tracker scattered over the turning torus resolves.
	size_t valid = 0;
	store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
		if (store.Get<scene::TrackedTriangle>(e)) valid += scene::EvaluateTracked(store, e) ? 1 : 0;
	});
	CHECK(valid == 24);

	// Three seconds after the dash stopped, still for the rest of the beat.
	Tick(store, systems, 144);
	CHECK(FiniteBodies<scene::SoftTissue>(store) == 3);
	CHECK(MostDisplaced<scene::SoftTissue>(store) < dashing / 4.0f);
}

TEST_CASE("the creature lab's swing rigs share one procedural clip", "[examples][deform][animation]") {
	const StagedAssets assets;
	ecs::Store store("softbodies.animation");
	ecs::Scheduler systems;
	std::string error;
	REQUIRE(examples::LoadScene(store, systems, examples::ExamplePath("SoftBodies.luau"), error));

	const ecs::Entity rig = Named(store, "AnimatedRig");
	REQUIRE(rig != ecs::NULL_ENTITY);
	const auto *skeleton = store.Get<scene::Skeleton>(rig);
	REQUIRE(skeleton != nullptr);
	CHECK(skeleton->Rig == core::Name("examples.SwingRig"));
	CHECK(skeleton->JointCount == 1);

	const ecs::Entity root = store.FindFirstChild(rig, "Root");
	REQUIRE(root != ecs::NULL_ENTITY);
	CHECK(store.Get<scene::Bone>(root) != nullptr);
	CHECK(store.CountMatching<scene::Animator>() == 3);
	CHECK(store.CountMatching<scene::AnimationTrack>() == 3);
	CHECK(store.CountMatching<scene::AnimationBuffer>() == 1);
	const ecs::Entity clipBuffer = Named(store, "ProceduralSwing");
	const auto *baked = store.Get<scene::AnimationBuffer>(clipBuffer);
	REQUIRE(baked != nullptr);
	CHECK_FALSE(baked->Data.empty());
	store.Each<const scene::AnimationClip>([&](ecs::Entity, const scene::AnimationClip &clip) {
		CHECK(clip.Buffer == clipBuffer);
		CHECK_FALSE(clip.Asset.IsValid());
	});
}

namespace {
	// Collects what scripts print while attached, which the Luau runtime logs
	// at Info in the `scriptluau` category as `[scriptluau] [script] <text>`.
	struct ScriptPrints {
		std::mutex Lock;
		std::vector<std::string> Lines;
		spdlog::sink_ptr Sink;
		core::LogLevel Was = core::Log::LevelOf("scriptluau");

		ScriptPrints() {
			core::Log::SetLevel("scriptluau", core::LogLevel::Info);
			Sink = std::make_shared<spdlog::sinks::callback_sink_mt>(
				[this](const spdlog::details::log_msg &entry) {
					const std::string_view text(entry.payload.data(), entry.payload.size());
					constexpr std::string_view PREFIX = "[script] ";
					const size_t at = text.find(PREFIX);
					if (at == std::string_view::npos) return;
					const std::lock_guard guard(Lock);
					Lines.emplace_back(text.substr(at + PREFIX.size()));
				}
			);
			core::Log::Logger().sinks().push_back(Sink);
		}

		~ScriptPrints() {
			std::erase(core::Log::Logger().sinks(), Sink);
			core::Log::SetLevel("scriptluau", Was);
		}
	};

	// Three pool workers for the length of a case, as a client has, unless a
	// pool is already running.
	struct ScopedJobs {
		bool Started = parallel::Jobs::WorkerCount() == 0;
		ScopedJobs() {
			if (Started) parallel::Jobs::Start(3);
		}
		~ScopedJobs() {
			if (Started) parallel::Jobs::Stop();
		}
	};

	// The names in "<prefix>a, b, c".
	std::vector<std::string> Listed(std::string_view line, std::string_view prefix) {
		std::vector<std::string> names;
		line.remove_prefix(prefix.size());
		while (!line.empty()) {
			const size_t comma = line.find(", ");
			names.emplace_back(line.substr(0, comma));
			line.remove_prefix(comma == std::string_view::npos ? line.size() : comma + 2);
		}
		return names;
	}
}

TEST_CASE("ClothBench stations pass", "[examples][deform][slow]") {
	// Each station prints `PASS <station>: <numbers>` or `FAIL ...` for the
	// promise it checks, and the script names its stations as it loads. Run
	// with physics and gravity at the client's 60 ticks a second, the rate
	// the deform cases its thresholds come from were measured at, and cloth
	// not presented, so nothing is on a device. Each station steps in a world
	// of its own (the script's ClothBenchStations attribute), the worlds side
	// by side, and a world stops at its station's first verdict, which must
	// come within 30 seconds: none may fail, and each must pass. The
	// tablecloth has two worlds, one stopping at its slow pull (8 s) and one
	// started at the cycle's put-back (ClothBenchTableclothYank) stopping at
	// its yank (2 s), so neither waits 10 s for the other's verdict.
	const StagedAssets assets;
	const ScopedJobs jobs;
	ScriptPrints printed;
	const std::vector<std::string> STATIONS{
		"lengths",
		"glide",
		"rubbing",
		"catch net",
		"tear wall",
		"shared ball",
		"metal",
		"soft ball",
		"trampoline",
		"tablecloth",
		"layers",
		"pinch",
		"spinner",
		"wring",
		"flag storm",
		"turntable",
		"fringe",
		"stretchy",
		"flag field"
	};
	struct World {
		std::string Station;
		// The start of the verdict line that stops it: "<station>:" but for
		// the tablecloth's two. Every world's lines are read, which holds as
		// the yank world stops before any slow pull and the other before any
		// yank.
		std::string Awaits;
		bool YankFirst = false;
		ecs::Store Store{"clothbench.demo"};
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;
		std::string Error;
		bool Loaded = false;
		int Ticks = 0;
		// Wall seconds its ticks took: the slowest world is the case's time.
		double Seconds = 0.0;
	};
	// Whether `world` has printed the verdict it waits for yet.
	auto heard = [&](const World &world) {
		const std::lock_guard guard(printed.Lock);
		return std::ranges::any_of(printed.Lines, [&](const std::string &line) {
			return (line.starts_with("PASS ") || line.starts_with("FAIL ")) &&
				   line.compare(5, world.Awaits.size(), world.Awaits) == 0;
		});
	};
	// Builds the bench in `world` with only its station's cloth stepping;
	// the world has physics before the script runs, which sets the cups'
	// speeds as it builds them.
	auto load = [&](World &world) {
		physics::PreparePhysicsWorld(world.Store);
		physics::SetPhysicsTickRate(world.Store, 60.0);
		scene::PrepareGravity(world.Store);
		ecs::AttributeValue only;
		only.Type = ecs::PropertyType::String;
		only.String = world.Station;
		if (!ecs::SetAttribute(
				world.Store, scene::InstallServices(world.Store), core::Name("ClothBenchStations"), only
			)) {
			world.Error = "Workspace refused the ClothBenchStations attribute";
			return;
		}
		ecs::AttributeValue yank;
		yank.Type = ecs::PropertyType::Bool;
		yank.Bool = world.YankFirst;
		if (!ecs::SetAttribute(
				world.Store, scene::InstallServices(world.Store), core::Name("ClothBenchTableclothYank"), yank
			)) {
			world.Error = "Workspace refused the ClothBenchTableclothYank attribute";
			return;
		}
		world.Loaded = examples::LoadScene(
			world.Store, world.Systems, examples::ExamplePath("ClothBench.luau"), world.Error, &world.Runtime
		);
		if (!world.Loaded) return;
		physics::RegisterPhysicsSystems(world.Systems);
		scene::RegisterGravitySystem(world.Systems);
		deform::RegisterClothSystem(world.Systems, false);
		deform::RegisterSoftBodySystem(world.Systems, false);
		deform::RegisterStrandSystem(world.Systems, false);
	};
	// No assertions inside a world's thread: Catch2 takes results from one.
	auto run = [&](World &world) {
		const auto started = std::chrono::steady_clock::now();
		for (; world.Ticks < 30 * 60 && !heard(world); ++world.Ticks) {
			world.Systems.Tick(world.Store, 1.0f / 60.0f);
			world.Store.FlushSignals();
			if (!world.Runtime->LastError().empty()) {
				world.Error = "tick " + std::to_string(world.Ticks) + ": " + world.Runtime->LastError();
				break;
			}
		}
		world.Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
	};
	std::vector<std::unique_ptr<World>> worlds;
	for (const std::string &station : STATIONS) {
		worlds.push_back(std::make_unique<World>());
		worlds.back()->Station = station;
		worlds.back()->Awaits = station == "tablecloth" ? "tablecloth: slow" : station + ":";
	}
	worlds.push_back(std::make_unique<World>());
	worlds.back()->Station = "tablecloth";
	worlds.back()->Awaits = "tablecloth: yank";
	worlds.back()->YankFirst = true;
	// The first loads alone, so the class trees and services every world
	// shares are registered before the others load side by side.
	load(*worlds.front());
	{
		std::vector<engine::testing::JoiningThread> threads;
		for (size_t k = 0; k < worlds.size(); ++k)
			threads.emplace_back([&, k] {
				World &world = *worlds[k];
				world.Store.BindToCallingThread();
				if (k > 0) load(world);
				if (world.Loaded && world.Error.empty()) run(world);
			});
	}

	std::vector<std::string> listed;
	std::vector<std::string> passes;
	{
		constexpr std::string_view LISTED = "ClothBench stations: ";
		const std::lock_guard guard(printed.Lock);
		for (const std::string &line : printed.Lines) {
			if (line.starts_with(LISTED))
				for (std::string &name : Listed(line, LISTED))
					listed.push_back(std::move(name));
			if (line.starts_with("FAIL ")) FAIL_CHECK(line);
			if (line.starts_with("PASS ")) passes.push_back(line.substr(5));
		}
	}
	for (const auto &world : worlds) {
		world->Store.BindToCallingThread();
		INFO(
			world->Awaits << " stopped at " << world->Ticks / 60.0f << " seconds (" << world->Seconds
						  << " s of wall time): " << world->Error
		);
		CHECK(world->Loaded);
		CHECK(world->Error.empty());
		CHECK(std::ranges::any_of(passes, [&](const std::string &line) {
			return line.starts_with(world->Awaits);
		}));
	}
	// Each world names only its own station, and every one is named: the
	// catch net, tear wall, shared ball and flag field, and the fifteen
	// stations the bench kept, the tablecloth by both its worlds.
	std::ranges::sort(listed);
	std::vector<std::string> expected = STATIONS;
	expected.emplace_back("tablecloth");
	std::ranges::sort(expected);
	CHECK(listed == expected);
}
