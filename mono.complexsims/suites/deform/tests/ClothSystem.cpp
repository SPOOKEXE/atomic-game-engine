// The cloth system over a real world: a group with an anchored lattice hangs
// from its anchor, follows a moving target part, draws as its own mesh when
// presenting and writes nothing when not, rebuilds when an authored row
// changes, and answers a script's grabs, pins, tears, mends and resets.

#include "HeavyCloth.hpp"
#include "StepCapture.hpp"
#include "StepProfile.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/deform/ClothSystem.hpp>
#include <engine/deform/SoftBodySystem.hpp>
#include <engine/deform/StepCapture.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/deform/DeviceCloth.hpp>
#include <engine/scene/deform/MeshTracker.hpp>
#include <engine/scene/deform/SoftBody.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/CountedWork.hpp>
#include <engine/testing/JoiningThread.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.deform.clothsystem")
TEST_DEPENDS("engine.deform.lattice")

// The tags of a case that takes far too long unoptimised and proves nothing on a smaller
// scene. An unoptimised build runs it only when `[sims]` is asked for.
#ifdef __OPTIMIZE__
#define SIMS_CASE "[deform][sims]"
#else
#define SIMS_CASE "[.][deform][sims]"
#endif

using namespace engine;
using Catch::Approx;

namespace {
	// Whether cases run at their whole size: every combination of solver, tick rate and
	// settings, on cloth as large as in the demos. An optimised build does, which is what
	// `just sims-test` makes. Unoptimised a step costs many times as much, so there a case
	// has less cloth and a few combinations that hold each value at least once.
#ifdef __OPTIMIZE__
	constexpr bool WHOLE = true;
#else
	constexpr bool WHOLE = false;
#endif

	// How a case steps its world.
	struct Stepping {
		scene::ClothSolver Solver = scene::ClothSolver::XPBD;
		int Rate = 60;
	};

	std::vector<Stepping> Steppings() {
		using enum scene::ClothSolver;
		if (WHOLE) return {{XPBD, 60}, {XPBD, 30}, {VBD, 60}, {VBD, 30}};
		return {{XPBD, 60}, {VBD, 30}};
	}

	struct Scene {
		ecs::Store Store{"cloth"};
		ecs::Entity Group, Lattice, Anchor, Pole;

		Scene() {
			scene::EnsureClassTree();
			Group = engine::deform::test::MakeHeavy(Store, scene::ClothGroupClass());
			Lattice = Store.CreateInstance(scene::ClothLatticeClass());
			Store.SetParent(Lattice, Group);
			auto *lattice = Store.GetMutable<scene::ClothLattice>(Lattice);
			lattice->Columns = lattice->Rows = 6;
			lattice->Width = lattice->Height = 2;
			lattice->Origin = core::CFrame(core::Vector3(0, 10, 0));
			Store.GetMutable<scene::ClothGroup>(Group)->CollideWithParts = false;
			Pole = Store.CreateInstance(scene::PartClass());
			Store.GetMutable<scene::Transform>(Pole)->Frame = core::CFrame(core::Vector3(0, 11, 0));
			Anchor = Store.CreateInstance(scene::ClothAnchorClass());
			Store.SetParent(Anchor, Lattice);
			Store.GetMutable<scene::ClothAnchor>(Anchor)->Target = Pole;
		}

		void Run(int ticks, bool present) {
			for (int i = 0; i < ticks; ++i)
				deform::StepCloth(Store, 1.0f / 60.0f, present);
		}
	};

#if ENGINE_TEST_HOOKS
	// `test.cloth-islands` armed for one scope.
	struct Watch {
		Watch() {
			deform::WatchClothIslands();
		}
		~Watch() {
			deform::UnwatchClothIslands();
		}
	};
#endif

	// The distinct pieces the particles of a group's only lattice name,
	// each checked to be the lowest particle of its own piece. A dropped
	// particle is in none.
	std::vector<uint32_t> PieceIds(std::span<const uint32_t> pieces) {
		std::vector<uint32_t> ids;
		for (uint32_t p = 0; p < pieces.size(); ++p) {
			if (pieces[p] == deform::NO_PIECE) continue;
			ids.push_back(pieces[p]);
			CHECK(pieces[p] <= p);
			CHECK(pieces[pieces[p]] == pieces[p]);
		}
		std::sort(ids.begin(), ids.end());
		ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
		return ids;
	}
}

TEST_CASE("an anchored lattice hangs from its top edge and follows its target", "[deform]") {
	Scene world;
	world.Store.GetMutable<scene::ClothGroup>(world.Group)->Solver =
		GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	world.Run(120, false);
	auto particles = deform::ParticlesOf(world.Store, world.Lattice);
	REQUIRE(particles);
	CHECK(particles->Columns == 6);
	// The top row stays on its anchor; the bottom row hangs below it.
	CHECK(particles->Positions[5 * 6 + 2].Y == Approx(11).margin(1e-3));
	CHECK(particles->Positions[2].Y < 9.5f);

	world.Store.GetMutable<scene::Transform>(world.Pole)->Frame = core::CFrame(core::Vector3(5, 11, 0));
	world.Run(1, false);
	particles = deform::ParticlesOf(world.Store, world.Lattice);
	CHECK(particles->Positions[5 * 6].X == Approx(4).margin(1e-3));
}

TEST_CASE("only a presenting step writes the lattice's mesh and bounds", "[deform]") {
	Scene world;
	world.Run(2, false);
	CHECK(world.Store.Get<scene::EditableMesh>(world.Lattice)->Positions.empty());
	world.Run(2, true);
	const auto *mesh = world.Store.Get<scene::EditableMesh>(world.Lattice);
	CHECK(mesh->Positions.size() == 72);
	CHECK(mesh->Indices.size() == 5 * 5 * 2 * 3 * 2);
	CHECK(
		world.Store.Get<scene::Visual>(world.Lattice)->Mesh ==
		scene::EditableMeshContentName(world.Store, world.Lattice)
	);
	CHECK(world.Store.Get<scene::Transform>(world.Lattice)->Frame.Position.Y < 11.0f);
}

TEST_CASE("a world overlaid between steps keeps its cloth, and one loaded starts afresh", "[deform]") {
	// Stepped as a system: the system is what follows the store's identity.
	Scene steady, overlaid, loaded, fresh;
	std::array<ecs::Scheduler, 4> systems;
	for (ecs::Scheduler &scheduler : systems)
		deform::RegisterClothSystem(scheduler, false);
	auto step = [&](Scene &scene, ecs::Scheduler &scheduler, int ticks) {
		for (int i = 0; i < ticks; ++i)
			scheduler.Tick(scene.Store, 1.0f / 60.0f);
	};
	auto particles = [](const Scene &scene) {
		const auto found = deform::ParticlesOf(scene.Store, scene.Lattice);
		REQUIRE(found);
		return std::vector<core::Vector3>(found->Positions.begin(), found->Positions.end());
	};
	step(steady, systems[0], 30);
	step(overlaid, systems[1], 30);
	step(loaded, systems[2], 1);
	core::ByteWriter saved;
	REQUIRE(loaded.Store.Save(saved));
	step(loaded, systems[2], 29);

	// The rows a replica is sent, here its own. An overlay keeps the identity and a whole
	// picture brings a new one, both with the clock kept. The cloth goes on from where it hung.
	for (const ecs::ApplyMode mode : {ecs::ApplyMode::Overlay, ecs::ApplyMode::Authoritative}) {
		core::ByteWriter rows;
		REQUIRE(overlaid.Store.Save(rows));
		const uint64_t before = overlaid.Store.Identity();
		core::ByteReader sent(rows.Bytes());
		REQUIRE(overlaid.Store.Apply(sent, mode, ecs::ApplyClock::PreserveLocal));
		REQUIRE((overlaid.Store.Identity() == before) == (mode == ecs::ApplyMode::Overlay));
		step(steady, systems[0], 1);
		step(overlaid, systems[1], 1);
		CHECK(particles(overlaid) == particles(steady));
	}

	// A load sets the clock it saved, so the cloth is built again from its
	// rows, as a world stepped once from them is.
	core::ByteReader load(saved.Bytes());
	REQUIRE(loaded.Store.Load(load));
	step(loaded, systems[2], 1);
	step(fresh, systems[3], 1);
	CHECK(particles(loaded) == particles(fresh));
	CHECK(particles(loaded) != particles(steady));
}

TEST_CASE("a lattice is drawn where it was solved as writing its particles by hand draws it", "[deform]") {
	Scene scene;
	scene.Run(1, true);
	ecs::Store byHand("cloth.hand");
	const ecs::Entity copy = byHand.CreateInstance(scene::EditableMeshClass());
	*byHand.GetMutable<scene::EditableMesh>(copy) = *scene.Store.Get<scene::EditableMesh>(scene.Lattice);
	for (int tick = 0; tick < 40; ++tick) {
		scene.Run(1, true);
		const auto particles = deform::ParticlesOf(scene.Store, scene.Lattice);
		std::vector<core::Vector3> sheets(particles->Positions.begin(), particles->Positions.end());
		sheets.insert(sheets.end(), particles->Positions.begin(), particles->Positions.end());
		REQUIRE(
			scene::SetEditableVertexStream(
				byHand, copy, scene::EditableVertexStream::Position, std::as_bytes(std::span(sheets))
			)
		);
		REQUIRE(scene::RecalculateEditableMeshNormals(byHand, copy));
		const auto &drawn = *scene.Store.Get<scene::EditableMesh>(scene.Lattice);
		const auto &wrote = *byHand.Get<scene::EditableMesh>(copy);
		REQUIRE(drawn.Positions == wrote.Positions);
		REQUIRE(drawn.Normals == wrote.Normals);
		REQUIRE(drawn.Revision == wrote.Revision);
		REQUIRE(drawn.StreamChanges.Covers(wrote.Revision - 2, wrote.Revision));
	}
}

TEST_CASE("a lattice drawn with its particles moves them as a mesh made afresh would", "[deform]") {
	Scene scene;
	scene.Store.GetMutable<scene::ClothGroup>(scene.Group)->ShowParticles = true;
	scene.Run(1, true);
	const std::vector<uint32_t> triangles = scene.Store.Get<scene::EditableMesh>(scene.Lattice)->Indices;
	scene.Run(30, true);
	// A pin recolours its particle.
	REQUIRE(deform::Pin(scene.Store, scene.Lattice, 2, 3, true));
	scene.Run(1, true);
	const scene::EditableMesh moved = *scene.Store.Get<scene::EditableMesh>(scene.Lattice);
	CHECK(moved.Indices == triangles);
	CHECK(moved.Positions.size() == 36 * 2 + 36 * 12);

	// Off and on again makes it from nothing.
	auto *group = scene.Store.GetMutable<scene::ClothGroup>(scene.Group);
	const std::vector<core::Vector3> where = [&] {
		const auto particles = deform::ParticlesOf(scene.Store, scene.Lattice);
		return std::vector<core::Vector3>(particles->Positions.begin(), particles->Positions.end());
	}();
	group->Gravity = core::Vector3();
	group->ShowParticles = false;
	for (int c = 0; c < 6; ++c)
		for (int r = 0; r < 6; ++r)
			REQUIRE(deform::Pin(scene.Store, scene.Lattice, uint32_t(c), uint32_t(r), true));
	scene.Run(1, true);
	scene.Store.GetMutable<scene::ClothGroup>(scene.Group)->ShowParticles = true;
	scene.Run(1, true);
	const auto held = deform::ParticlesOf(scene.Store, scene.Lattice);
	REQUIRE(std::equal(where.begin(), where.end(), held->Positions.begin()));
	const scene::EditableMesh made = *scene.Store.Get<scene::EditableMesh>(scene.Lattice);
	CHECK(made.Positions == moved.Positions);
	CHECK(made.Indices == moved.Indices);
	CHECK(made.Alphas == moved.Alphas);
	float furthest = 0.0f;
	for (size_t v = 0; v < made.Normals.size(); ++v)
		furthest = std::max(furthest, (made.Normals[v] - moved.Normals[v]).Magnitude());
	CHECK(furthest < 1e-2f);
	// The pinned one was red before the rest were.
	const uint32_t pinned = uint32_t(deform::ParticlesOf(scene.Store, scene.Lattice)->Columns) * 3 + 2;
	CHECK(moved.Colours[36 * 2 + pinned * 12] == made.Colours[36 * 2 + pinned * 12]);
	CHECK(moved.Colours[36 * 2 + pinned * 12] != core::Color3(1, 1, 1));
}

TEST_CASE(
	"a drawn particle that starts touching moves to its yellow sphere and keeps its colours", "[deform]"
) {
	Scene world;
	world.Store.GetMutable<scene::ClothGroup>(world.Group)->CollideWithParts = true;
	world.Store.GetMutable<scene::ClothGroup>(world.Group)->ShowParticles = true;
	world.Store.GetMutable<scene::ClothAnchor>(world.Anchor)->Enabled = false;
	// Laid flat just over a slab, so it lands on it within a few steps.
	world.Store.GetMutable<scene::ClothLattice>(world.Lattice)->Origin =
		core::CFrame(core::Vector3(0, 8.8f, 0)) * core::CFrame::Angles(-1.5707963f, 0, 0);
	const ecs::Entity slab = world.Store.CreateInstance(scene::PartClass());
	world.Store.GetMutable<scene::Transform>(slab)->Frame = core::CFrame(core::Vector3(0, 8, 0));
	world.Store.GetMutable<scene::Bounds>(slab)->HalfExtent = core::Vector3(3, 0.5f, 3);
	world.Store.GetMutable<scene::Collider>(slab)->Extent = core::Vector3(3, 0.5f, 3);
	world.Run(1, true);
	const scene::EditableMesh first = *world.Store.Get<scene::EditableMesh>(world.Lattice);
	world.Run(30, true);
	const scene::EditableMesh *mesh = world.Store.Get<scene::EditableMesh>(world.Lattice);
	CHECK(mesh->Colours == first.Colours);
	CHECK(mesh->Indices == first.Indices);
	const auto particles = deform::ParticlesOf(world.Store, world.Lattice);
	REQUIRE(particles);
	size_t touching = 0;
	for (size_t p = 0; p < 36; ++p) {
		const size_t at = 36 * 2 + p * 12;
		const core::Vector3 &centre = particles->Positions[p];
		// One sphere is drawn round the particle and the other is a point there.
		const bool yellow = mesh->Positions[at] == centre;
		touching += yellow;
		for (size_t corner = 0; corner < 6; ++corner)
			CHECK(mesh->Positions[at + (yellow ? 0 : 6) + corner] == centre);
		CHECK(mesh->Colours[at + 6] == first.Colours[36 * 2 + 6]);
		CHECK(mesh->Colours[at + 6] != mesh->Colours[at]);
	}
	CHECK(touching > 0);
}

namespace {
	// The ShowStress tint of a strain share, worked out here: white at 0,
	// ShowParticles' pinned red (1, 0.15, 0.15) at 1 and past it.
	core::Color3 Tint(float share) {
		const float t = std::clamp(share, 0.0f, 1.0f);
		return core::Color3(1.0f - t + t, 1.0f - t + 0.15f * t, 1.0f - t + 0.15f * t);
	}

	// How far a colour is from the tint of a share, channel by channel.
	float FromTint(const core::Color3 &colour, float share) {
		const core::Color3 tint = Tint(share);
		return std::max(
			{std::abs(colour.R - tint.R), std::abs(colour.G - tint.G), std::abs(colour.B - tint.B)}
		);
	}

	// Each particle's ShowStress share, worked out here from the links the
	// last step left: its whole links' largest (length / Rest - 1) /
	// (`limit` - 1), the stretch the tint reaches red at.
	std::vector<float> Strains(const ecs::Store &store, ecs::Entity lattice, float limit) {
		const auto particles = deform::ParticlesOf(store, lattice);
		REQUIRE(particles);
		std::vector<float> strains(particles->Positions.size(), 0.0f);
		for (const deform::Link &link : deform::LinksOf(store, lattice)) {
			if (link.Torn || link.Kind == deform::LinkKind::Tether || !(link.Rest > 0.0f)) continue;
			const float length = (particles->Positions[link.B] - particles->Positions[link.A]).Magnitude();
			const float strain = (length / link.Rest - 1.0f) / (limit - 1.0f);
			strains[link.A] = std::max(strains[link.A], strain);
			strains[link.B] = std::max(strains[link.B], strain);
		}
		return strains;
	}

	// Whether a presented step changed the mesh only by patching vertex
	// streams other than Colour since revision `seen`.
	bool OnlyPatched(const scene::EditableMesh &mesh, uint32_t seen) {
		return mesh.StreamChanges.Covers(seen, mesh.Revision) &&
			   (mesh.StreamChanges.Streams & scene::EditableStreamBit(scene::EditableVertexStream::Colour)) ==
				   0;
	}
}

TEST_CASE(
	"ShowStress tints both sheets by each particle's stretch and off leaves the mesh white", "[deform]"
) {
	Scene world;
	world.Store.GetMutable<scene::ClothLattice>(world.Lattice)->TearStretch = 1.5f;
	auto mesh = [&]() -> const scene::EditableMesh & {
		return *world.Store.Get<scene::EditableMesh>(world.Lattice);
	};
	auto white = [&] {
		const scene::EditableMesh &drawn = mesh();
		return std::all_of(drawn.Colours.begin(), drawn.Colours.end(), [](const core::Color3 &c) {
			return c == core::Color3(1, 1, 1);
		});
	};
	// Off: white, and a step patches positions and normals only.
	world.Run(2, true);
	CHECK(white());
	uint32_t seen = mesh().Revision;
	world.Run(1, true);
	CHECK(OnlyPatched(mesh(), seen));
	CHECK(white());

	// On: each vertex of both sheets is its particle's tint, and the
	// transparency stays opaque.
	auto *group = world.Store.GetMutable<scene::ClothGroup>(world.Group);
	group->ShowStress = true;
	auto tinted = [&](const std::vector<float> &shares) {
		const scene::EditableMesh &drawn = mesh();
		REQUIRE(drawn.Colours.size() >= shares.size() * 2);
		float worst = 0.0f;
		for (size_t p = 0; p < shares.size(); ++p) {
			worst = std::max(worst, FromTint(drawn.Colours[p], shares[p]));
			worst = std::max(worst, FromTint(drawn.Colours[p + shares.size()], shares[p]));
			CHECK(drawn.Alphas[p] == 0.0f);
		}
		return worst;
	};
	world.Run(1, true);
	std::vector<float> shares = Strains(world.Store, world.Lattice, 1.5f);
	REQUIRE(shares.size() == 36);
	CHECK(tinted(shares) < 1e-5f);
	// Hanging at rest, it reads nearly white.
	CHECK(*std::max_element(shares.begin(), shares.end()) < 0.1f);

	// A particle dragged past the tear limit with tearing off is clamped to
	// the accent; with its spheres on, they keep their own colours.
	world.Store.GetMutable<scene::ClothLattice>(world.Lattice)->TearStretch = 0.0f;
	group->ShowParticles = true;
	REQUIRE(deform::Pin(world.Store, world.Lattice, 2, 0, true));
	REQUIRE(deform::Place(world.Store, world.Lattice, 2, 0, core::Vector3(0, 0, 0)));
	world.Run(1, true);
	// Never tearing and with no MaxStretch, red is at twice the rest.
	shares = Strains(world.Store, world.Lattice, 2.0f);
	CHECK(shares[2] > 1.5f);
	CHECK(tinted(shares) < 1e-5f);
	CHECK_FALSE(white());
	CHECK(mesh().Colours[2] == core::Color3(1.0f, 0.15f, 0.15f));
	const uint32_t pinned = 36 * 2 + 2 * 12;
	CHECK(mesh().Colours[pinned] == core::Color3(1.0f, 0.15f, 0.15f));
	const scene::EditableMesh &drawn = mesh();
	CHECK(std::all_of(drawn.Colours.begin() + 36 * 2, drawn.Colours.end(), [](const core::Color3 &c) {
		return c == core::Color3(1, 1, 1) || c == core::Color3(1.0f, 0.15f, 0.15f) ||
			   c == core::Color3(1.0f, 0.85f, 0.1f);
	}));

	// Off again: the next draw puts the white back, and the draw after it
	// writes no colour.
	group->ShowStress = false;
	group->ShowParticles = false;
	world.Run(1, true);
	CHECK(white());
	world.Run(1, true);
	seen = mesh().Revision;
	world.Run(1, true);
	CHECK(OnlyPatched(mesh(), seen));
	CHECK(white());

	// On and off with nothing else changed: the tint is set and cleared on
	// the sheets alone.
	group->ShowStress = true;
	world.Run(1, true);
	CHECK(tinted(Strains(world.Store, world.Lattice, 2.0f)) < 1e-5f);
	group->ShowStress = false;
	world.Run(1, true);
	CHECK(white());
}

// cloth-pieces.md PS12's cost: a 30 x 30 lattice swung by its pole and drawn
// each tick, timed in blocks of ten ticks with ShowStress off and on in
// turn; prints each's median tick and the difference.
TEST_CASE("stress probe: a drawn 30 x 30 lattice with ShowStress off and on", "[.][stress-probe]") {
	Scene world;
	auto *lattice = world.Store.GetMutable<scene::ClothLattice>(world.Lattice);
	lattice->Columns = lattice->Rows = 30;
	lattice->Width = lattice->Height = 6;
	lattice->TearStretch = 1.5f;
	auto *group = world.Store.GetMutable<scene::ClothGroup>(world.Group);
	auto swing = [&](int tick) {
		const float angle = float(tick) * 0.05f;
		world.Store.GetMutable<scene::Transform>(world.Pole)->Frame =
			core::CFrame(core::Vector3(std::cos(angle) * 2.0f, 11.0f, std::sin(angle) * 2.0f));
	};
	int tick = 0;
	for (; tick < 60; ++tick) {
		swing(tick);
		deform::StepCloth(world.Store, 1.0f / 60.0f, true);
	}
	std::array<std::vector<double>, 2> times;
	for (int block = 0; block < 400; ++block) {
		const bool on = block % 2 == 1;
		group->ShowStress = on;
		for (int i = 0; i < 10; ++i, ++tick) {
			swing(tick);
			const auto start = std::chrono::steady_clock::now();
			deform::StepCloth(world.Store, 1.0f / 60.0f, true);
			const double us =
				std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
			// The first tick of a block writes the white back or the first tint.
			if (i > 0) times[on].push_back(us);
		}
	}
	for (auto &t : times)
		std::sort(t.begin(), t.end());
	const double off = times[0][times[0].size() / 2], on = times[1][times[1].size() / 2];
	std::printf(
		"stress probe: %zu ticks each, median off %.1f us, on %.1f us, on - off %.1f us\n",
		times[0].size(),
		off,
		on,
		on - off
	);
}

TEST_CASE("changing an authored row rebuilds the lattice", "[deform]") {
	Scene world;
	world.Run(1, false);
	world.Store.GetMutable<scene::ClothLattice>(world.Lattice)->Columns = 9;
	world.Run(1, false);
	CHECK(deform::ParticlesOf(world.Store, world.Lattice)->Columns == 9);
	CHECK(deform::Place(world.Store, world.Lattice, 0, 0, core::Vector3(1, 2, 3)));
	CHECK(deform::ParticlesOf(world.Store, world.Lattice)->Positions[0].Z == 3.0f);
	CHECK_FALSE(deform::Place(world.Store, world.Lattice, 99, 0, core::Vector3()));
}

TEST_CASE("an anchor on a tracked vertex follows the mesh", "[deform]") {
	Scene world;
	scene::RegisterSceneClasses();
	ecs::Store &store = world.Store;
	const ecs::Entity mesh = store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")));
	scene::EditableMeshGeometry geometry;
	geometry.Positions = {{0, 0, 0}, {2, 0, 0}, {0, 2, 0}};
	geometry.Normals.assign(3, core::Vector3(0, 0, 1));
	geometry.UVs.assign(3, core::Vector2());
	geometry.Colours.assign(3, core::Color3(1, 1, 1));
	geometry.Alphas.assign(3, 1.0f);
	geometry.Indices = {0, 1, 2};
	REQUIRE(scene::ReplaceEditableMesh(store, mesh, geometry) == scene::EditableMeshCommit::Applied);
	const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
	store.GetMutable<scene::Visual>(part)->Mesh = scene::EditableMeshContentName(store, mesh);
	store.GetMutable<scene::Bounds>(part)->HalfExtent = core::Vector3(1, 1, 0.5f);
	store.GetMutable<scene::Transform>(part)->Frame = core::CFrame(core::Vector3(0, 11, 0));
	const ecs::Entity tracker = store.CreateInstance(scene::MeshTrackerClass());
	store.GetMutable<scene::MeshTracker>(tracker)->Mesh = part;
	const ecs::Entity vertex = store.CreateInstance(scene::TrackedVertexClass());
	store.SetParent(vertex, tracker);
	auto *anchor = store.GetMutable<scene::ClothAnchor>(world.Anchor);
	anchor->Target = vertex;
	anchor->Region = scene::ClothAnchorRegion::Corner;
	world.Run(1, false);
	// Vertex 0 starts at (-1, 10, 0); moving the part carries the corner with it.
	store.GetMutable<scene::Transform>(part)->Frame = core::CFrame(core::Vector3(3, 11, 0));
	world.Run(1, false);
	const auto particles = deform::ParticlesOf(store, world.Lattice);
	CHECK(particles->Positions[5 * 6].X == Approx(2).margin(1e-3));
}

TEST_CASE("a pinned particle stays where it is placed, and a reset lets it go", "[deform]") {
	Scene world;
	world.Run(1, false);
	// The bottom-left corner, pinned and dragged out to the side.
	REQUIRE(deform::Pin(world.Store, world.Lattice, 0, 0, true));
	REQUIRE(deform::Place(world.Store, world.Lattice, 0, 0, core::Vector3(-3, 9, 0)));
	world.Run(60, false);
	CHECK(deform::ParticlesOf(world.Store, world.Lattice)->Positions[0].X == Approx(-3).margin(1e-4));
	const auto nearest = deform::FindNearestParticle(world.Store, world.Lattice, core::Vector3(-3.1f, 9, 0));
	REQUIRE(nearest);
	CHECK((nearest->Column == 0 && nearest->Row == 0));
	CHECK(deform::ParticleVelocity(world.Store, world.Lattice, 0, 0)->MagnitudeSquared() < 1e-6f);

	REQUIRE(deform::ResetCloth(world.Store, world.Group));
	world.Run(60, false);
	CHECK(deform::ParticlesOf(world.Store, world.Lattice)->Positions[0].X > -1.5f);
}

TEST_CASE("a lattice pulled past TearStretch tears, and Mend rejoins it", "[deform]") {
#if ENGINE_TEST_HOOKS
	// Pieces are found as the group is built, on a step that tears and
	// after a Mend, and on no other step.
	Watch watch;
	auto finds = [](const ecs::Store &store) { return deform::ClothIslandsOf(store)->PieceFinds; };
#endif
	Scene world;
	world.Store.GetMutable<scene::ClothLattice>(world.Lattice)->TearStretch = 1.5f;
	world.Run(1, true);
#if ENGINE_TEST_HOOKS
	CHECK(finds(world.Store) == 1);
#endif
	// A step that may tear but does not finds nothing.
	world.Run(1, true);
#if ENGINE_TEST_HOOKS
	CHECK(finds(world.Store) == 0);
#endif
	CHECK(deform::TornLinks(world.Store, world.Lattice) == 0);
	// Whole, it is one piece, named by its first particle.
	CHECK(PieceIds(deform::ParticlesOf(world.Store, world.Lattice)->Pieces) == std::vector<uint32_t>{0});
	const core::Vector3 home = deform::ParticlesOf(world.Store, world.Lattice)->Positions[2];
	REQUIRE(deform::Pin(world.Store, world.Lattice, 2, 0, true));
	REQUIRE(deform::Place(world.Store, world.Lattice, 2, 0, core::Vector3(0, -10, 0)));
	world.Run(2, true);
	const size_t torn = deform::TornLinks(world.Store, world.Lattice);
	CHECK(torn > 0);
	CHECK(world.Store.Get<scene::EditableMesh>(world.Lattice)->Indices.size() < 5 * 5 * 2 * 3 * 2);
	// The particle dragged off is a piece apart from the anchored corner's.
	const auto pieces = deform::ParticlesOf(world.Store, world.Lattice)->Pieces;
	CHECK(PieceIds(pieces).size() > 1);
	CHECK(pieces[2] != pieces[0]);
	REQUIRE(deform::Place(world.Store, world.Lattice, 2, 0, home));
	REQUIRE(deform::Pin(world.Store, world.Lattice, 2, 0, false));
	CHECK(deform::Mend(world.Store, world.Lattice) == torn);
	CHECK(deform::TornLinks(world.Store, world.Lattice) == 0);
	CHECK(PieceIds(deform::ParticlesOf(world.Store, world.Lattice)->Pieces) == std::vector<uint32_t>{0});
	// The neighbours it dragged are still far off, so stop tearing before
	// stepping, and the whole sheet draws again.
	world.Store.GetMutable<scene::ClothLattice>(world.Lattice)->TearStretch = 0.0f;
	world.Run(1, true);
	CHECK(world.Store.Get<scene::EditableMesh>(world.Lattice)->Indices.size() == 5 * 5 * 2 * 3 * 2);
#if ENGINE_TEST_HOOKS
	// The Mend's find, counted with the step after it.
	CHECK(finds(world.Store) == 1);
#endif
}

#if ENGINE_TEST_HOOKS
namespace {
	// The case's sheet torn by pinning the bottom row's particles `dragged`
	// and placing them `drop` studs below where they hung, in worlds
	// stepped alike at `dt` (cloth-pieces.md PS9).
	struct MendScene {
		std::vector<Scene> Worlds;
		float Delta = 0.0f;
		// Where each particle hung after the first step.
		std::vector<core::Vector3> Home;

		MendScene(size_t worlds, scene::ClothSolver solver, float dt) : Worlds(worlds), Delta(dt) {
			for (Scene &world : Worlds) {
				world.Store.GetMutable<scene::ClothGroup>(world.Group)->Solver = solver;
				world.Store.GetMutable<scene::ClothLattice>(world.Lattice)->TearStretch = 1.5f;
			}
			Run(1);
			const auto particles = deform::ParticlesOf(Worlds[0].Store, Worlds[0].Lattice);
			Home.assign(particles->Positions.begin(), particles->Positions.end());
		}

		void Run(int ticks) {
			for (int i = 0; i < ticks; ++i)
				for (Scene &world : Worlds)
					deform::StepCloth(world.Store, Delta, true);
		}

		void Drag(std::span<const uint32_t> columns, float drop) {
			for (Scene &world : Worlds)
				for (const uint32_t c : columns) {
					REQUIRE(deform::Pin(world.Store, world.Lattice, c, 0, true));
					REQUIRE(
						deform::Place(world.Store, world.Lattice, c, 0, Home[c] - core::Vector3(0, drop, 0))
					);
				}
		}

		void Let(std::span<const uint32_t> columns) {
			for (Scene &world : Worlds)
				for (const uint32_t c : columns)
					REQUIRE(deform::Pin(world.Store, world.Lattice, c, 0, false));
		}

		// Every particle of the piece `particle` is in, back where it hung.
		void PlaceBack(uint32_t particle) {
			for (Scene &world : Worlds) {
				const auto pieces = deform::ParticlesOf(world.Store, world.Lattice)->Pieces;
				const uint32_t piece = pieces[particle];
				for (uint32_t p = 0; p < 36; ++p)
					if (pieces[p] == piece)
						REQUIRE(deform::Place(world.Store, world.Lattice, p % 6, p / 6, Home[p]));
			}
		}
	};
}

TEST_CASE(
	"a torn Fixed lattice mended with its scrap close by is one piece with its tethers back", "[deform]"
) {
	// cloth-pieces.md PS9 (P9, U5): the case's sheet, its bottom row pinned
	// and dragged 1 stud down for two steps, which tears it off with the
	// rows it pulls; the scrap placed back where it hung and let go. Mend
	// rejoins every side, makes it one piece and tethers it as before the
	// tear, and the step after tears nothing.
	MendScene scene(
		1, GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD), GENERATE(1.0f / 60.0f, 1.0f / 30.0f)
	);
	ecs::Store &store = scene.Worlds[0].Store;
	const ecs::Entity lattice = scene.Worlds[0].Lattice;
	// The top row is held; the other 30 particles are tethered to it.
	const size_t tethers = deform::TethersOf(store, lattice);
	CHECK(tethers == 30);
	const std::array<uint32_t, 6> row{0, 1, 2, 3, 4, 5};
	scene.Drag(row, 1.0f);
	scene.Run(2);
	const size_t torn = deform::TornLinks(store, lattice);
	REQUIRE(torn > 0);
	CHECK(PieceIds(deform::ParticlesOf(store, lattice)->Pieces).size() > 1);
	// The tear retethered the sheet without the rows it lost.
	const size_t tornTethers = deform::TethersOf(store, lattice);
	CHECK(tornTethers < tethers);
	// Every scrap, the bottom row's and any it pulled off with it.
	for (uint32_t p = 0; p < 30; ++p) {
		const auto pieces = deform::ParticlesOf(store, lattice)->Pieces;
		if (pieces[p] != pieces[30]) scene.PlaceBack(p);
	}
	scene.Let(row);
	const size_t mended = deform::Mend(store, lattice);
	if (std::getenv("MONO_MEND_PROBE") != nullptr)
		std::printf(
			"mend near: solver %d dt %.4f tethers %zu, torn %zu with %zu tethers, mended %zu with %zu "
			"tethers\n",
			int(store.Get<scene::ClothGroup>(scene.Worlds[0].Group)->Solver),
			scene.Delta,
			tethers,
			torn,
			tornTethers,
			mended,
			deform::TethersOf(store, lattice)
		);
	CHECK(mended == torn);
	CHECK(deform::TornLinks(store, lattice) == 0);
	CHECK(PieceIds(deform::ParticlesOf(store, lattice)->Pieces) == std::vector<uint32_t>{0});
	CHECK(deform::TethersOf(store, lattice) == tethers);
	scene.Run(1);
	CHECK(deform::TornLinks(store, lattice) == 0);
	CHECK(deform::TethersOf(store, lattice) == tethers);
}

TEST_CASE("a scrap mended from far off stays torn and throws nothing", "[deform]") {
	// cloth-pieces.md PS9 (P9, U4): two worlds stepped alike, the case's
	// sheet with its bottom corners' pairs pinned and dragged 1 stud down
	// for two steps, which tears them off. The left scrap is let go and falls for 1 s; the right
	// one is placed back where it hung. One world then Mends: the right
	// scrap rejoins, the left one stays torn and its own piece, and in the
	// step after no particle goes over 50 studs/s faster or slower than in
	// the world that did not mend, and no link it rejoined tears again.
	const auto solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	const float dt = GENERATE(1.0f / 60.0f, 1.0f / 30.0f);
	MendScene scene(2, solver, dt);
	ecs::Store &store = scene.Worlds[0].Store;
	const ecs::Entity lattice = scene.Worlds[0].Lattice;
	const std::array<uint32_t, 2> left{0, 1}, right{4, 5};
	scene.Drag(left, 1.0f);
	scene.Drag(right, 1.0f);
	scene.Run(2);
	// Each pair is a scrap apart from the held top row (particles 30 to 35)
	// and from the other.
	{
		const auto pieces = deform::ParticlesOf(store, lattice)->Pieces;
		REQUIRE(pieces[0] != pieces[30]);
		REQUIRE(pieces[4] != pieces[30]);
		REQUIRE(pieces[0] != pieces[4]);
	}
	scene.Let(left);
	scene.Run(int(std::lround(1.0f / dt)));
	// Every scrap but the left one, the right pair's and any it pulled off
	// with it.
	for (uint32_t p = 0; p < 30; ++p) {
		const auto pieces = deform::ParticlesOf(store, lattice)->Pieces;
		if (pieces[p] != pieces[30] && pieces[p] != pieces[0]) scene.PlaceBack(p);
	}
	scene.Let(right);
	const float fell = scene.Home[0].Y - deform::ParticlesOf(store, lattice)->Positions[0].Y;
	CHECK(fell > 50.0f);
	const std::vector<deform::Link> before = deform::LinksOf(store, lattice);
	const size_t torn = deform::TornLinks(store, lattice);
	const size_t mended = deform::Mend(store, lattice);
	const std::vector<deform::Link> after = deform::LinksOf(store, lattice);
	REQUIRE(after.size() == before.size());
	std::vector<size_t> rejoined;
	for (size_t l = 0; l < after.size(); ++l)
		if (before[l].Torn && !after[l].Torn) rejoined.push_back(l);
	CHECK(mended > 0);
	CHECK(mended < torn);
	// The left scrap is still a piece of its own, the right one back in the
	// held piece, and every particle of the held piece but the top row
	// tethered to it.
	const auto pieces = deform::ParticlesOf(store, lattice)->Pieces;
	const uint32_t held = pieces[30];
	CHECK((pieces[0] == 0 && pieces[1] == 0 && held != 0));
	CHECK((pieces[4] == held && pieces[5] == held));
	size_t reached = 0;
	for (uint32_t p = 0; p < 30; ++p)
		reached += pieces[p] == held ? 1 : 0;
	CHECK(deform::TethersOf(store, lattice) == reached);
	scene.Run(1);
	float most = 0.0f, fastest = 0.0f;
	for (uint32_t r = 0; r < 6; ++r)
		for (uint32_t c = 0; c < 6; ++c) {
			const core::Vector3 v = *deform::ParticleVelocity(store, lattice, c, r);
			const core::Vector3 w =
				*deform::ParticleVelocity(scene.Worlds[1].Store, scene.Worlds[1].Lattice, c, r);
			most = std::max(most, (v - w).Magnitude());
			fastest = std::max(fastest, v.Magnitude());
		}
	const std::vector<deform::Link> next = deform::LinksOf(store, lattice);
	size_t again = 0;
	for (const size_t l : rejoined)
		again += next[l].Torn ? 1 : 0;
	if (std::getenv("MONO_MEND_PROBE") != nullptr)
		std::printf(
			"mend far: solver %d dt %.4f fell %.1f, torn %zu, mended %zu (%zu links), torn again %zu, "
			"speed change at most %.2f, fastest %.2f\n",
			int(solver),
			dt,
			fell,
			torn,
			mended,
			rejoined.size(),
			again,
			most,
			fastest
		);
	CHECK(most <= 50.0f);
	CHECK(again == 0);
}
#endif

TEST_CASE(
	"a dropped piece stays where it was, draws and meets nothing and leaves the meter judged", "[deform]"
) {
	// cloth-pieces.md PS7 and P8. The case's sheet hangs from a pole (a
	// trigger, so it gathers nothing) beside a 4 x 4 lattice lying loose on a
	// slab 8 studs off: two pieces, the loose one free. Dropped, its
	// particles stay put, its sheet draws no triangle and its spheres shrink
	// to points, it gathers no part, it is in no piece, and the meter judges
	// every step, the first after the drop too.
	Scene world;
	ecs::Store &store = world.Store;
	auto *group = store.GetMutable<scene::ClothGroup>(world.Group);
	group->CollideWithParts = true;
	group->ShowParticles = true;
	group->Solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	store.GetMutable<scene::Collider>(world.Pole)->Trigger = true;
	const ecs::Entity loose = store.CreateInstance(scene::ClothLatticeClass());
	store.SetParent(loose, world.Group);
	auto *lattice = store.GetMutable<scene::ClothLattice>(loose);
	lattice->Columns = lattice->Rows = 4;
	lattice->Width = lattice->Height = 1.5f;
	lattice->Origin = core::CFrame(core::Vector3(8, 8.8f, 0)) * core::CFrame::Angles(-1.5707963f, 0, 0);
	const ecs::Entity slab = store.CreateInstance(scene::PartClass());
	store.GetMutable<scene::Transform>(slab)->Frame = core::CFrame(core::Vector3(8, 8, 0));
	store.GetMutable<scene::Bounds>(slab)->HalfExtent = core::Vector3(2, 0.5f, 2);
	store.GetMutable<scene::Collider>(slab)->Extent = core::Vector3(2, 0.5f, 2);
#if ENGINE_TEST_HOOKS
	Watch islands;
	deform::WatchClothEnergy();
	struct Unwatch {
		~Unwatch() {
			deform::UnwatchClothEnergy();
		}
	} unwatch;
	auto judged = [&] {
		const auto record = deform::ClothEnergyOf(store);
		REQUIRE(record);
		REQUIRE(record->Islands.size() == 1);
		return record->Islands[0].Judged();
	};
#endif
	// Each step in a frame of its own, read back by its counter.
	core::FrameGraph::SetEnabled(true);
	auto step = [&] {
		core::FrameGraph::BeginFrame();
		deform::StepCloth(store, 1.0f / 60.0f, true);
		core::FrameGraph::EndFrame();
		for (const core::FrameCount &count : core::FrameGraph::Counts())
			if (count.Name == "cloth colliders gathered") return size_t(count.Value);
		return size_t(0);
	};
	size_t gathered = 0;
	for (int i = 0; i < 20; ++i)
		gathered = step();
	// The slab, which the loose lattice lies on.
	CHECK(gathered == 1);
#if ENGINE_TEST_HOOKS
	CHECK(judged());
#endif
	std::vector<deform::ClothPiece> pieces = deform::PiecesOf(store, world.Group);
	REQUIRE(pieces.size() == 2);
	CHECK((pieces[0].Id == 0 && pieces[0].Held && pieces[0].Particles == 36));
	CHECK((pieces[1].Id == 36 && !pieces[1].Held && pieces[1].Particles == 16));

	// A held piece is refused, a pin holding it too; a name that is no piece's
	// as well.
	CHECK_FALSE(deform::DropPiece(store, world.Group, 0));
	REQUIRE(deform::Pin(store, loose, 1, 1, true));
	CHECK_FALSE(deform::DropPiece(store, world.Group, 36));
	REQUIRE(deform::Pin(store, loose, 1, 1, false));
	// A pin is a script's write the meter cannot count: the step after it
	// is not judged, and the one after that is again.
	step();
#if ENGINE_TEST_HOOKS
	CHECK_FALSE(judged());
	step();
	CHECK(judged());
#endif
	CHECK_FALSE(deform::DropPiece(store, world.Group, 37));
	CHECK_FALSE(deform::DropPiece(store, world.Group, 52));
	CHECK_FALSE(deform::DropPiece(store, loose, 36));
	const std::vector<core::Vector3> where = [&] {
		const auto particles = deform::ParticlesOf(store, loose);
		return std::vector<core::Vector3>(particles->Positions.begin(), particles->Positions.end());
	}();
	CHECK(deform::DropPiece(store, world.Group, 36));
	// Once only, and a script can no longer hold, place, push or mend it.
	CHECK_FALSE(deform::DropPiece(store, world.Group, 36));
	CHECK_FALSE(deform::Pin(store, loose, 1, 1, true));
	CHECK_FALSE(deform::Place(store, loose, 1, 1, core::Vector3()));
	CHECK_FALSE(deform::Push(store, loose, 1, 1, core::Vector3(0, 10, 0)));
	CHECK(deform::Mend(store, loose) == 0);
	CHECK(deform::TornLinks(store, loose) == 24);
	pieces = deform::PiecesOf(store, world.Group);
	REQUIRE(pieces.size() == 1);
	CHECK(pieces[0].Id == 0);
	// The slab moved into where the loose lattice was meets nothing there.
	store.GetMutable<scene::Transform>(slab)->Frame = core::CFrame(core::Vector3(8, 8.8f, 0));
	for (int i = 0; i < 10; ++i) {
		CHECK(step() == 0);
#if ENGINE_TEST_HOOKS
		CHECK(judged());
#endif
	}
	core::FrameGraph::SetEnabled(false);
	const auto particles = deform::ParticlesOf(store, loose);
	CHECK(std::vector<core::Vector3>(particles->Positions.begin(), particles->Positions.end()) == where);
	CHECK(std::all_of(particles->Pieces.begin(), particles->Pieces.end(), [](uint32_t piece) {
		return piece == deform::NO_PIECE;
	}));
	CHECK(deform::ParticleVelocity(store, loose, 2, 2)->MagnitudeSquared() == 0.0f);
	// Its mesh is its two sheets' vertices and each particle's two spheres,
	// with no sheet triangle and every sphere a point on its particle.
	const scene::EditableMesh *mesh = store.Get<scene::EditableMesh>(loose);
	CHECK(mesh->Indices.size() == 16 * 2 * 8 * 3);
	for (size_t p = 0; p < 16; ++p)
		for (size_t corner = 0; corner < 12; ++corner)
			CHECK(mesh->Positions[16 * 2 + p * 12 + corner] == particles->Positions[p]);
	// The held sheet draws whole.
	CHECK(
		store.Get<scene::EditableMesh>(world.Lattice)->Indices.size() == 5 * 5 * 2 * 3 * 2 + 36 * 2 * 8 * 3
	);
}

namespace {
	// A vertical 7 x 7 sheet two studs square at height 10, each corner held
	// by a Point anchor of `strength` (1 pins) on its own handle part, which
	// `Drag` moves out from the centre to `scale` times the sheet's rest size.
	struct Held {
		ecs::Store Store{"held"};
		ecs::Entity Group, Lattice;
		std::array<ecs::Entity, 4> Handles{};
		static constexpr uint32_t SIDE = 7;
		static constexpr float SIZE = 2.0f;
		const core::Vector3 Centre{0, 10, 0};

		explicit Held(scene::ClothStretchMode mode, float strength = 1.0f) {
			scene::EnsureClassTree();
			Group = engine::deform::test::MakeHeavy(Store, scene::ClothGroupClass());
			Store.GetMutable<scene::ClothGroup>(Group)->CollideWithParts = false;
			Lattice = Store.CreateInstance(scene::ClothLatticeClass());
			Store.SetParent(Lattice, Group);
			auto *lattice = Store.GetMutable<scene::ClothLattice>(Lattice);
			lattice->Columns = lattice->Rows = int32_t(SIDE);
			lattice->Width = lattice->Height = SIZE;
			lattice->Origin = core::CFrame(Centre);
			Store.GetMutable<scene::ClothLatticeTuning>(Lattice)->StretchMode = mode;
			for (size_t k = 0; k < 4; ++k) {
				Handles[k] = Store.CreateInstance(scene::PartClass());
				const ecs::Entity anchor = Store.CreateInstance(scene::ClothAnchorClass());
				Store.SetParent(anchor, Lattice);
				auto *row = Store.GetMutable<scene::ClothAnchor>(anchor);
				row->Target = Handles[k];
				row->Region = scene::ClothAnchorRegion::Point;
				row->Column = k % 2 == 0 ? 0 : int32_t(SIDE - 1);
				row->Row = k < 2 ? 0 : int32_t(SIDE - 1);
				row->Strength = strength;
			}
			Drag(1.0f);
			Run(1);
		}

		void Drag(float scale) {
			for (size_t k = 0; k < 4; ++k) {
				const float x = (k % 2 == 0 ? -0.5f : 0.5f) * SIZE * scale;
				const float y = (k < 2 ? -0.5f : 0.5f) * SIZE * scale;
				Store.GetMutable<scene::Transform>(Handles[k])->Frame =
					core::CFrame(Centre + core::Vector3(x, y, 0));
			}
		}

		// Grows the corners from 1 to `scale` over a second, then holds them.
		void DragOut(float scale, int settleTicks) {
			for (int i = 1; i <= 60; ++i) {
				Drag(1.0f + (scale - 1.0f) * float(i) / 60.0f);
				deform::StepCloth(Store, 1.0f / 60.0f, false);
			}
			Run(settleTicks);
		}

		void Run(int ticks) {
			for (int i = 0; i < ticks; ++i)
				deform::StepCloth(Store, 1.0f / 60.0f, false);
		}

		core::Vector3 At(uint32_t column, uint32_t row) const {
			return deform::ParticlesOf(Store, Lattice)->Positions[size_t(row) * SIDE + column];
		}

		// The middle row's length along its links, as a share of its rest.
		float MiddleRowStretch() const {
			float length = 0.0f;
			for (uint32_t c = 0; c + 1 < SIDE; ++c)
				length += std::sqrt((At(c + 1, SIDE / 2) - At(c, SIDE / 2)).MagnitudeSquared());
			return length / SIZE;
		}

		// The distance between two opposite corners, as a share of its rest.
		float DiagonalStretch() const {
			return std::sqrt((At(SIDE - 1, SIDE - 1) - At(0, 0)).MagnitudeSquared()) /
				   (SIZE * std::sqrt(2.0f));
		}
	};
}

TEST_CASE("a Fixed lattice dragged by its corners to twice its size keeps its size", "[deform]") {
	// The corners are pinned on the handles; the tethers keep every other
	// particle within its rest distance (and the slack) of the pin nearest
	// it, so the cloth between them keeps its size and only the cells at the
	// pins give.
	Held held(scene::ClothStretchMode::Fixed);
	held.DragOut(2.0f, 120);
	CHECK(held.At(0, 0).X == Approx(-2.0f).margin(1e-3));
	const float slack = deform::TetherSlack(held.Store.Get<scene::ClothLattice>(held.Lattice)->Elasticity);
	const float cell = Held::SIZE / 6.0f;
	for (uint32_t k = 1; k <= 3; ++k) {
		const float reach = std::sqrt((held.At(k, k) - held.At(0, 0)).MagnitudeSquared());
		CHECK(reach < float(k) * cell * std::sqrt(2.0f) * (1.0f + slack) + 0.02f);
	}
}

TEST_CASE("a Spring lattice dragged by its corners grows to the dragged size", "[deform]") {
	Held held(scene::ClothStretchMode::Spring);
	// Weightless, so only the corners shape it.
	held.Store.GetMutable<scene::ClothGroup>(held.Group)->Gravity = core::Vector3();
	held.DragOut(2.0f, 120);
	// Every link of the middle row and of the diagonal carries the same
	// share: the sheet is a twice-size sheet, filled to its edges.
	const float cell = Held::SIZE / 6.0f;
	for (uint32_t k = 0; k + 1 < Held::SIDE; ++k) {
		CHECK(
			std::sqrt((held.At(k + 1, 3) - held.At(k, 3)).MagnitudeSquared()) / cell ==
			Approx(2.0f).epsilon(0.03)
		);
		CHECK(
			std::sqrt((held.At(k + 1, k + 1) - held.At(k, k)).MagnitudeSquared()) /
				(cell * std::sqrt(2.0f)) ==
			Approx(2.0f).epsilon(0.03)
		);
	}
	// Dragged back in, it shrinks back.
	for (int i = 1; i <= 60; ++i) {
		held.Drag(2.0f - float(i) / 60.0f);
		held.Run(1);
	}
	held.Run(120);
	CHECK(held.MiddleRowStretch() == Approx(1.0f).epsilon(0.03));
}

TEST_CASE("changing a Spring lattice's strength live changes its stretch without a reset", "[deform]") {
	Scene world;
	auto *tuning = world.Store.GetMutable<scene::ClothLatticeTuning>(world.Lattice);
	tuning->StretchMode = scene::ClothStretchMode::Spring;
	tuning->StretchStrength = 20.0f;
	world.Store.GetMutable<scene::ClothAnchor>(world.Anchor)->Region = scene::ClothAnchorRegion::Edge;
	world.Run(240, false);
	const auto hang = [&] {
		const auto particles = deform::ParticlesOf(world.Store, world.Lattice);
		return particles->Positions[5 * 6 + 2].Y - particles->Positions[2].Y;
	};
	const float stiff = hang();
	const core::Vector3 before = deform::ParticlesOf(world.Store, world.Lattice)->Positions[2];

	world.Store.GetMutable<scene::ClothLatticeTuning>(world.Lattice)->StretchStrength = 4.0f;
	world.Run(1, false);
	// Still the running cloth: the bottom row moved a frame's worth, not back to where it was built.
	const core::Vector3 after = deform::ParticlesOf(world.Store, world.Lattice)->Positions[2];
	CHECK(std::sqrt((after - before).MagnitudeSquared()) < 0.1f);
	world.Run(240, false);
	CHECK(hang() > stiff + 0.1f);
}

TEST_CASE("a Fixed lattice's cell size changes live to the exact new size", "[deform]") {
	Scene world;
	// Seven columns hung from the middle of the top row, free to change size.
	world.Store.GetMutable<scene::ClothLattice>(world.Lattice)->Columns = 7;
	auto *anchor = world.Store.GetMutable<scene::ClothAnchor>(world.Anchor);
	anchor->Region = scene::ClothAnchorRegion::Point;
	anchor->Column = 3;
	anchor->Row = 5;
	world.Run(60, false);
	const auto corner = [&] { return deform::ParticlesOf(world.Store, world.Lattice)->Positions[0]; };
	// Grown over a second: the running cloth follows a frame at a time, never rebuilt.
	for (int i = 1; i <= 60; ++i) {
		auto *tuning = world.Store.GetMutable<scene::ClothLatticeTuning>(world.Lattice);
		tuning->CellWidth = 2.0f / 6.0f + (0.6f - 2.0f / 6.0f) * float(i) / 60.0f;
		tuning->CellHeight = 0.4f + (0.25f - 0.4f) * float(i) / 60.0f;
		const core::Vector3 before = corner();
		world.Run(1, false);
		CHECK(std::sqrt((corner() - before).MagnitudeSquared()) < 0.2f);
	}
	world.Run(240, false);
	// Along its links, every row is six cells of the new width and every
	// column five of the new height.
	const auto length = [&](uint32_t from, uint32_t step, uint32_t links) {
		const auto particles = deform::ParticlesOf(world.Store, world.Lattice);
		float total = 0.0f;
		for (uint32_t k = 0; k < links; ++k) {
			const core::Vector3 d =
				particles->Positions[from + (k + 1) * step] - particles->Positions[from + k * step];
			total += std::sqrt(d.MagnitudeSquared());
		}
		return total;
	};
	CHECK(length(0, 1, 6) == Approx(3.6f).epsilon(0.02));
	CHECK(length(3, 7, 5) == Approx(1.25f).epsilon(0.02));
	// And back to the size Width and Height give.
	auto *tuning = world.Store.GetMutable<scene::ClothLatticeTuning>(world.Lattice);
	tuning->CellWidth = tuning->CellHeight = 0.0f;
	world.Run(240, false);
	CHECK(length(0, 1, 6) == Approx(2.0f).epsilon(0.02));
	CHECK(length(3, 7, 5) == Approx(2.0f).epsilon(0.02));
}

TEST_CASE("a lattice with CollideParticles off falls through a part", "[deform]") {
	for (const bool collide : {true, false}) {
		Scene world;
		world.Store.GetMutable<scene::ClothGroup>(world.Group)->CollideWithParts = true;
		world.Store.GetMutable<scene::ClothAnchor>(world.Anchor)->Enabled = false;
		// Laid flat over a slab.
		world.Store.GetMutable<scene::ClothLattice>(world.Lattice)->Origin =
			core::CFrame(core::Vector3(0, 10, 0)) * core::CFrame::Angles(-1.5707963f, 0, 0);
		const ecs::Entity slab = world.Store.CreateInstance(scene::PartClass());
		world.Store.GetMutable<scene::Transform>(slab)->Frame = core::CFrame(core::Vector3(0, 8, 0));
		world.Store.GetMutable<scene::Bounds>(slab)->HalfExtent = core::Vector3(3, 0.5f, 3);
		world.Store.GetMutable<scene::Collider>(slab)->Extent = core::Vector3(3, 0.5f, 3);
		world.Store.GetMutable<scene::ClothLatticeTuning>(world.Lattice)->CollideParticles = collide;
		world.Run(90, false);
		const float y = deform::ParticlesOf(world.Store, world.Lattice)->Positions[14].Y;
		if (collide)
			CHECK(y > 8.4f);
		else
			CHECK(y < 7.0f);
	}
}

TEST_CASE("an Unrolled lattice draws with UVs that follow its stretch", "[deform]") {
	Held held(scene::ClothStretchMode::Spring);
	auto *tuning = held.Store.GetMutable<scene::ClothLatticeTuning>(held.Lattice);
	tuning->UVMode = scene::ClothUVMode::Unrolled;
	tuning->TextureScale = 1.0f;
	held.Run(2);
	deform::StepCloth(held.Store, 1.0f / 60.0f, true);
	held.DragOut(2.0f, 30);
	deform::StepCloth(held.Store, 1.0f / 60.0f, true);
	const auto *mesh = held.Store.Get<scene::EditableMesh>(held.Lattice);
	const auto uvs = deform::ParticleUVsOf(held.Store, held.Lattice);
	REQUIRE(uvs.size() == Held::SIDE * Held::SIDE);
	REQUIRE(mesh->UVs.size() >= uvs.size() * 2);
	for (size_t i = 0; i < uvs.size(); ++i) {
		CHECK(mesh->UVs[i].X == Approx(uvs[i].X));
		// The back sheet carries the same.
		CHECK(mesh->UVs[i + uvs.size()].Y == Approx(uvs[i].Y));
	}
	// One image per stud: the middle row spans as many images as it is studs long.
	const size_t middle = 3 * Held::SIDE;
	CHECK(uvs[middle + 6].X - uvs[middle].X == Approx(held.MiddleRowStretch() * Held::SIZE).epsilon(0.01));
	CHECK(held.MiddleRowStretch() > 1.9f);
}

TEST_CASE("spring damping settles a released spring sheet sooner", "[deform]") {
	auto motion = [](float damping) {
		Held held(scene::ClothStretchMode::Spring);
		held.Store.GetMutable<scene::ClothGroup>(held.Group)->Damping = 1.0f;
		held.Store.GetMutable<scene::ClothLatticeTuning>(held.Lattice)->SpringDamping = damping;
		held.DragOut(2.0f, 60);
		// Snapped back in: the stretched springs pull the sheet together and ring.
		held.Drag(1.0f);
		held.Run(45);
		float speed = 0.0f;
		for (uint32_t c = 0; c < Held::SIDE; ++c)
			speed += std::sqrt(deform::ParticleVelocity(held.Store, held.Lattice, c, 3)->MagnitudeSquared());
		return speed;
	};
	CHECK(motion(30.0f) < motion(0.0f) * 0.5f);
}
TEST_CASE("CollideParticles off lets a sheet through a ball and on pushes it back out", "[deform]") {
	Scene world;
	world.Store.GetMutable<scene::ClothGroup>(world.Group)->CollideWithParts = true;
	auto *lattice = world.Store.GetMutable<scene::ClothLattice>(world.Lattice);
	lattice->Columns = 10;
	lattice->Rows = 16;
	lattice->Width = 3;
	lattice->Height = 5;
	lattice->Origin = core::CFrame(core::Vector3(0, 8.5, 0));
	world.Store.GetMutable<scene::ClothAnchor>(world.Anchor)->Region = scene::ClothAnchorRegion::Edge;
	world.Store.GetMutable<scene::ClothLatticeTuning>(world.Lattice)->StretchMode =
		scene::ClothStretchMode::Spring;
	// A ball just behind the sheet's plane, standing 0.3 through it.
	const core::Vector3 centre(0, 7, -1.2f);
	const ecs::Entity ball = world.Store.CreateInstance(scene::PartClass());
	world.Store.GetMutable<scene::Transform>(ball)->Frame = core::CFrame(centre);
	world.Store.GetMutable<scene::Bounds>(ball)->HalfExtent = core::Vector3(1.5f, 1.5f, 1.5f);
	world.Store.GetMutable<scene::Collider>(ball)->Shape = scene::ShapeKind::Sphere;
	world.Store.GetMutable<scene::Collider>(ball)->Extent = core::Vector3(1.5f, 1.5f, 1.5f);
	const auto deepest = [&] {
		// Held in a local: a range-for over the optional's span would outlive it.
		const auto particles = deform::ParticlesOf(world.Store, world.Lattice);
		REQUIRE(particles);
		float depth = 0.0f;
		for (const core::Vector3 &p : particles->Positions)
			depth = std::max(depth, 1.5f - std::sqrt((p - centre).MagnitudeSquared()));
		return depth;
	};
	world.Run(60, false);
	CHECK(deepest() == 0.0f);
	world.Store.GetMutable<scene::ClothLatticeTuning>(world.Lattice)->CollideParticles = false;
	world.Run(60, false);
	CHECK(deepest() > 0.15f);
	world.Store.GetMutable<scene::ClothLatticeTuning>(world.Lattice)->CollideParticles = true;
	world.Run(30, false);
	CHECK(deepest() == 0.0f);
}

namespace {
	// ClothBench's tablecloth: a table, a cloth on it hanging a stud past its
	// edge under four cups, its right edge held by a handle: cloth and physics
	// stepped together by the scheduler, as a game runs them. Unless `WHOLE`, a strip of
	// it under two cups, pulled half as far.
	struct Tablecloth {
		ecs::Store Store{"tablecloth"};
		ecs::Scheduler Scheduler;
		ecs::Entity Group, Cloth, Puller, Top;
		static constexpr size_t CUPS = WHOLE ? 4 : 2;
		std::array<ecs::Entity, CUPS> Cups{};
		// Studs the slow pull takes the handle.
		static constexpr float PULL = WHOLE ? 2.0f : 1.0f;
		// Where it begins, so that the pull ends at 0.
		static constexpr float START = -PULL;
		static constexpr float LENGTH = WHOLE ? 9.0f : 7.0f, WIDTH = WHOLE ? 6.0f : 1.5f;
		// From the middle of the cloth's place to its held edge.
		static constexpr float HANDLE = LENGTH * 0.5f + 0.5f;
		// Seconds the cups come to rest in, stand after the pull and have after the yank.
		static constexpr float REST = WHOLE ? 1.0f : 0.5f, STAND = WHOLE ? 0.25f : 0.1f,
							   AFTER = WHOLE ? 1.0f : 0.4f;
		// Where cup `k` stands: on the middle line, or on both sides of it.
		static constexpr core::Vector3 PlaceOf(size_t k) {
			if constexpr (WHOLE)
				return {START + (k < 2 ? -2.0f : 1.0f), 0, k % 2 == 0 ? -1.2f : 1.2f};
			else
				return {START + (k < 1 ? -1.5f : 1.0f), 0, 0};
		}

		template <typename T> void Write(ecs::Entity part, const char *property, const T &value) {
			REQUIRE(Store.SetProperty(part, core::Name(property), &value, sizeof(T)));
		}

		ecs::Entity Part(const core::Vector3 &at, const core::Vector3 &size, bool anchored, float friction) {
			const ecs::Entity part = Store.CreateInstance(scene::PartClass());
			REQUIRE(Store.SetParent(part, scene::WorkspaceOf(Store)));
			Write(part, "Size", size);
			Write(part, "CFrame", core::CFrame(at));
			Write(part, "Anchored", anchored);
			scene::PhysicsProperties props;
			props.Custom = true;
			props.Friction = friction;
			Store.Set(part, props);
			return part;
		}

		// With `faces`, as ClothBench sets it: the group meets parts with its
		// faces and links too, and the cups are upright cylinders (round to the
		// cloth), met on a face between particles rather than on particles.
		// A Spring cloth (StretchStrength 100) carries the cups through its
		// substeps (cloth-remake.md S12). `bounciness` is the group's
		// (below 0 unset).
		Tablecloth(
			scene::ClothSolver solver,
			bool faces,
			int ticksPerSecond,
			scene::ClothStretchMode mode = scene::ClothStretchMode::Fixed,
			float bounciness = -1.0f
		)
			: TicksPerSecond(ticksPerSecond), Spring(mode == scene::ClothStretchMode::Spring) {
			scene::EnsureClassTree();
			physics::PreparePhysicsWorld(Store);
			physics::RegisterPhysicsSystems(Scheduler);
			deform::RegisterClothSystem(Scheduler, false);
			scene::PrepareGravity(Store);
			scene::RegisterGravitySystem(Scheduler);
			Top = Part(core::Vector3(-2, 2, 0), core::Vector3(8, 4, 5), true, 0.25f);
			Group = engine::deform::test::MakeHeavy(Store, scene::ClothGroupClass());
			REQUIRE(Store.SetParent(Group, scene::WorkspaceOf(Store)));
			auto *group = Store.GetMutable<scene::ClothGroup>(Group);
			group->PushParts = true;
			group->Friction = 0.8f;
			group->Substeps = 10;
			group->Thickness = 0.05f;
			group->Solver = solver;
			group->Bounciness = bounciness;
			if (faces) group->CollisionMode = scene::ClothCollisionMode::Edge;
			Cloth = Store.CreateInstance(scene::ClothLatticeClass());
			Store.SetParent(Cloth, Group);
			auto *lattice = Store.GetMutable<scene::ClothLattice>(Cloth);
			// As dense either way, a particle every quarter of a stud.
			lattice->Columns = int32_t(LENGTH * 4);
			lattice->Rows = int32_t(WIDTH * 4);
			lattice->Width = LENGTH;
			lattice->Height = WIDTH;
			lattice->Origin =
				core::CFrame(core::Vector3(START + 0.5f, 4.1f, 0)) * core::CFrame::Angles(-1.5707963f, 0, 0);
			if (Spring) {
				auto *tuning = Store.GetMutable<scene::ClothLatticeTuning>(Cloth);
				tuning->StretchMode = scene::ClothStretchMode::Spring;
				tuning->StretchStrength = 100.0f;
			}
			Puller =
				Part(core::Vector3(HANDLE + START, 4.1f, 0), core::Vector3(0.3f, 0.3f, 0.3f), true, 0.5f);
			Write(Puller, "CanCollide", false);
			const ecs::Entity anchor = Store.CreateInstance(scene::ClothAnchorClass());
			Store.SetParent(anchor, Cloth);
			auto *edge = Store.GetMutable<scene::ClothAnchor>(anchor);
			edge->Target = Puller;
			edge->Edge = scene::ClothEdge::Right;
			for (size_t k = 0; k < Cups.size(); ++k) {
				Cups[k] = Part(PlaceOf(k), core::Vector3(1.0f, 0.8f, 0.8f), false, 1.0f);
				if (faces) Write(Cups[k], "Shape", core::Name("Cylinder"));
				// A stud tall, set down 4.65 up over its place, standing.
				const core::CFrame at(PlaceOf(k) + core::Vector3(0, 4.65f, 0));
				Write(Cups[k], "CFrame", at * core::CFrame::Angles(0, 0, 1.5707963f));
			}
		}

		// No assertions from here to `Pull`: each table runs on its own thread,
		// and Catch2 takes results from one.
		void PullTo(float x) {
			const core::CFrame at(core::Vector3(HANDLE + x, 4.1f, 0));
			if (!Store.SetProperty(Puller, core::Name("CFrame"), &at, sizeof(at))) Wild++;
		}
		void Run(float seconds, float from, float to) {
			const int ticks = int(seconds * float(TicksPerSecond) + 0.5f);
			for (int i = 0; i < ticks; ++i) {
				PullTo(from + (to - from) * float(i + 1) / float(ticks));
				Scheduler.Tick(Store, 1.0f / float(TicksPerSecond));
				if (!Sane()) Wild++;
			}
		}
		core::Vector3 Cup(size_t k) const {
			return Store.Get<scene::Transform>(Cups[k])->Frame.Position;
		}
		std::array<core::Vector3, CUPS> Placed() const {
			std::array<core::Vector3, CUPS> places;
			for (size_t k = 0; k < CUPS; ++k)
				places[k] = Cup(k);
			return places;
		}
		// The whole pull, with the cups read where the test looks at them.
		void Pull() {
			Run(REST, START, START);
			Rested = Placed();
			const std::span<const core::Vector3> rest = deform::ParticlesOf(Store, Cloth)->Positions;
			const std::vector<core::Vector3> laid(rest.begin(), rest.end());
			Run(2.0f * PULL, START, 0);
			Ridden = Placed();
			// How far each cup ran ahead of or behind the cloth under it: the
			// particle nearest it now, against where that particle lay at rest.
			const std::span<const core::Vector3> pulled = deform::ParticlesOf(Store, Cloth)->Positions;
			for (size_t k = 0; k < Cups.size(); ++k) {
				size_t nearest = 0;
				float best = std::numeric_limits<float>::max();
				for (size_t i = 0; i < pulled.size(); ++i) {
					const float x = pulled[i].X - Ridden[k].X, z = pulled[i].Z - Ridden[k].Z;
					if (x * x + z * z < best) best = x * x + z * z, nearest = i;
				}
				Slip[k] = std::abs((Ridden[k].X - Rested[k].X) - (pulled[nearest].X - laid[nearest].X));
			}
			// Stood still a moment, so what moves next is the yank's.
			Run(STAND, 0, 0);
			Stood = Placed();
			// A yank of 9 studs in a tenth of a second: the cloth leaves the cups.
			Run(0.1f, 0, 9);
			Run(AFTER, 9, 9);
			Yanked = Placed();
		}
		// The server's tick rate. Substeps count per 1/60 s, so a 30 tick
		// server steps the cloth as finely as a 60 tick one.
		int TicksPerSecond = 60;
		// Spring cloth, which stretches as far as the handle draws it.
		bool Spring = false;
		std::array<core::Vector3, CUPS> Rested, Ridden, Stood, Yanked;
		std::array<float, CUPS> Slip{};
		// Ticks that ended with something thrown.
		int Wild = 0;
		// Nothing thrown: every cup slow and above the floor, the cloth whole.
		bool Sane() const {
			for (const ecs::Entity cup : Cups) {
				if (std::sqrt(physics::LinearVelocity(Store, cup).MagnitudeSquared()) > 25.0f) return false;
				if (Store.Get<scene::Transform>(cup)->Frame.Position.Y < 0.0f) return false;
			}
			// The cloth is held by its right edge: none of it further
			// from the handle than its diagonal and a quarter, unless it is
			// Spring cloth, which stretches to what draws it.
			constexpr float MOST = WHOLE ? 12.0f : 9.0f;
			const core::Vector3 handle = Store.Get<scene::Transform>(Puller)->Frame.Position;
			const auto particles = deform::ParticlesOf(Store, Cloth);
			for (const core::Vector3 &p : particles->Positions)
				if ((!Spring && std::sqrt((p - handle).MagnitudeSquared()) > MOST) ||
					!std::isfinite(p.X + p.Y + p.Z))
					return false;
			return true;
		}
	};
}

TEST_CASE(
	"cups on a tablecloth rest on it, ride a slow pull, stay for a yank and are never thrown", "[deform]"
) {
	struct Table {
		scene::ClothSolver Solver;
		bool Edge;
		int TicksPerSecond;
		std::unique_ptr<Tablecloth> World;
	};
	std::vector<Table> tables;
	for (const int ticksPerSecond : {60, 30})
		for (const scene::ClothSolver solver : {scene::ClothSolver::XPBD, scene::ClothSolver::VBD})
			for (const bool edge : {false, true}) {
				// Of three settings with two values each, these four hold every pair.
				const bool fewest = ((ticksPerSecond == 30) != (solver == scene::ClothSolver::VBD)) == edge;
				if (WHOLE || fewest)
					tables.push_back(
						{solver,
						 edge,
						 ticksPerSecond,
						 std::make_unique<Tablecloth>(solver, edge, ticksPerSecond)}
					);
			}
	{
		std::vector<engine::testing::JoiningThread> threads;
		for (const Table &table : tables)
			threads.emplace_back([&world = *table.World] {
				world.Store.BindToCallingThread();
				world.Pull();
			});
	}
	for (const Table &table : tables) {
		Tablecloth &world = *table.World;
		world.Store.BindToCallingThread();
		INFO(
			(table.Solver == scene::ClothSolver::VBD ? "VBD" : "XPBD")
			<< (table.Edge ? " edge" : " point") << " at " << table.TicksPerSecond << " ticks a second"
		);
		CHECK(world.Wild == 0);
		for (size_t k = 0; k < world.Cups.size(); ++k) {
			INFO(
				"cup " << k << ", rode " << world.Ridden[k].X - Tablecloth::PlaceOf(k).X << ", slipped "
					   << world.Slip[k]
			);
			// Resting on the cloth, which rests on the table: the cloth's
			// thickness twice over the table top (4) and the cup's half, less a
			// tick's fall.
			CHECK(world.Rested[k].Y > 4.57f);
			CHECK(world.Rested[k].Y < 4.65f);
			// The slow pull: the grippy cups ride the cloth along and
			// stay on it, never ahead of it, and slip on the cloth under them
			// by under 0.1 under XPBD (0.051 measured; 0.86 at 30 ticks when
			// a tick took the substeps of a 60 tick one) and 0.35 under VBD,
			// whose contacts give (0.32). How much they give hangs on where a cup
			// stands: on the strip 0.23 to 0.5 for cups a little to either side, so
			// there VBD is held to half the pull.
			const bool vbd = table.Solver == scene::ClothSolver::VBD;
			const float ride = vbd && !WHOLE ? 0.5f : 0.75f, slip = vbd ? (WHOLE ? 0.35f : 0.5f) : 0.1f;
			CHECK(world.Ridden[k].X - Tablecloth::PlaceOf(k).X > ride * Tablecloth::PULL);
			CHECK(world.Ridden[k].X - Tablecloth::PlaceOf(k).X < 1.1f * Tablecloth::PULL);
			CHECK(world.Slip[k] < slip);
			CHECK(world.Ridden[k].Y > 4.57f);
			CHECK(std::abs(world.Yanked[k].X - world.Stood[k].X) < 1.5f);
			CHECK(world.Yanked[k].Y > 4.3f);
		}
	}
}

// The slow pull on a Spring tablecloth (StretchStrength 100), which carries
// the cups through its substeps (cloth-remake.md S12): they ride the cloth
// under them and are never thrown, the yank included. What the yank does to
// them is not judged: a Spring cloth stretches before it slides, and drags
// the cups nearest the handle 0.6 to 3.2 studs under XPBD carried, 1.5 to
// 4.3 under the old coupling and up to 10.8 under VBD (S12 status). At every
// `Bounciness` a Spring sheet takes (unset, 0, 0.5, 1; S14).
TEST_CASE("cups on a Spring tablecloth ride a slow pull and are never thrown", SIMS_CASE) {
	struct Table {
		scene::ClothSolver Solver;
		bool Edge;
		int TicksPerSecond;
		float Bounciness;
		std::unique_ptr<Tablecloth> World;
	};
	std::vector<Table> tables;
	for (const float bounciness : {-1.0f, 0.0f, 0.5f, 1.0f})
		for (const int ticksPerSecond : {60, 30})
			for (const scene::ClothSolver solver : {scene::ClothSolver::XPBD, scene::ClothSolver::VBD})
				for (const bool edge : {false, true})
					tables.push_back(
						{solver,
						 edge,
						 ticksPerSecond,
						 bounciness,
						 std::make_unique<Tablecloth>(
							 solver, edge, ticksPerSecond, scene::ClothStretchMode::Spring, bounciness
						 )}
					);
	{
		std::vector<engine::testing::JoiningThread> threads;
		for (const Table &table : tables)
			threads.emplace_back([&world = *table.World] {
				world.Store.BindToCallingThread();
				world.Pull();
			});
	}
	for (const Table &table : tables) {
		Tablecloth &world = *table.World;
		world.Store.BindToCallingThread();
		const bool vbd = table.Solver == scene::ClothSolver::VBD;
		INFO(
			(vbd ? "VBD" : "XPBD") << (table.Edge ? " edge" : " point") << " at " << table.TicksPerSecond
								   << " ticks a second, Bounciness " << table.Bounciness
		);
		CHECK(world.Wild == 0);
		for (size_t k = 0; k < world.Cups.size(); ++k) {
			INFO(
				"cup " << k << ": rested at " << world.Rested[k].Y << ", rode "
					   << world.Ridden[k].X - Tablecloth::PlaceOf(k).X << " slipping " << world.Slip[k]
			);
			// As on the Fixed cloth: resting on it, riding the slow pull
			// along at its height, slipping on the cloth under them by under
			// 0.2 under XPBD (0.13 measured) and 0.6 under VBD, whose
			// contacts give more on Spring cloth (0.53).
			CHECK(world.Rested[k].Y > 4.57f);
			CHECK(world.Rested[k].Y < 4.65f);
			CHECK(world.Ridden[k].X - Tablecloth::PlaceOf(k).X > 0.75f * Tablecloth::PULL);
			CHECK(world.Ridden[k].X - Tablecloth::PlaceOf(k).X < 1.1f * Tablecloth::PULL);
			CHECK(world.Slip[k] < (vbd ? 0.6f : 0.2f));
			CHECK(world.Ridden[k].Y > 4.57f);
		}
	}
}

namespace {
	// ClothBench's net: held along both sides by the posts and by the bar over
	// it (a trigger), met with its faces and links, with a ball 4 studs before
	// it. Its held corners lie on the posts' faces, so contact there falls on
	// faces with one free corner far from it, and the faces a tear frees swing
	// over points a long way off.
	struct TearWall {
		ecs::Store Store{"net"};
		ecs::Entity Group, Net, Ball;
		static constexpr float TEAR = 1.35f;

		explicit TearWall(scene::ClothSolver solver) {
			scene::EnsureClassTree();
			Group = engine::deform::test::MakeHeavy(Store, scene::ClothGroupClass());
			auto *settings = Store.GetMutable<scene::ClothGroup>(Group);
			settings->CollisionMode = scene::ClothCollisionMode::Edge;
			settings->Substeps = 12;
			settings->Iterations = 4;
			settings->Thickness = 0.05f;
			settings->Solver = solver;
			Net = Store.CreateInstance(scene::ClothLatticeClass());
			Store.SetParent(Net, Group);
			auto *lattice = Store.GetMutable<scene::ClothLattice>(Net);
			lattice->Columns = 32;
			lattice->Rows = 24;
			lattice->Width = 8;
			lattice->Height = 6;
			lattice->TearStretch = TEAR;
			lattice->Elasticity = 0.15f;
			lattice->Rigidity = 0.02f;
			const std::array holders{
				std::pair(scene::ClothEdge::Left, Part({-4.25f, -0.25f, 0}, {0.25f, 3.75f, 0.25f}, true)),
				std::pair(scene::ClothEdge::Right, Part({4.25f, -0.25f, 0}, {0.25f, 3.75f, 0.25f}, true)),
				std::pair(scene::ClothEdge::Top, Part({0, 3.25f, 0}, {4.5f, 0.15f, 0.15f}, false)),
			};
			for (const auto &[edge, holder] : holders) {
				const ecs::Entity anchor = Store.CreateInstance(scene::ClothAnchorClass());
				Store.SetParent(anchor, Net);
				Store.GetMutable<scene::ClothAnchor>(anchor)->Edge = edge;
				Store.GetMutable<scene::ClothAnchor>(anchor)->Target = holder;
			}
			Ball = Part({0, 0, 4}, {0.8f, 0.8f, 0.8f}, true);
			Store.GetMutable<scene::Collider>(Ball)->Shape = scene::ShapeKind::Sphere;
		}

		// An anchored box part, so the ball is swept however far it is moved
		// in a tick.
		ecs::Entity Part(const core::Vector3 &at, const core::Vector3 &half, bool collide) {
			const ecs::Entity entity = Store.CreateInstance(scene::PartClass());
			Store.GetMutable<scene::Transform>(entity)->Frame = core::CFrame(at);
			Store.GetMutable<scene::Bounds>(entity)->HalfExtent = half;
			Store.GetMutable<scene::Collider>(entity)->Extent = half;
			Store.GetMutable<scene::Collider>(entity)->Trigger = !collide;
			Store.Remove<scene::Simulated>(entity);
			return entity;
		}
	};
}

TEST_CASE("a ball shot through a net tears it without throwing its particles", SIMS_CASE) {
	const scene::ClothSolver solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	const float speed = GENERATE(15.0f, 80.0f);
	INFO((solver == scene::ClothSolver::VBD ? "VBD" : "XPBD") << " at " << speed);
	TearWall wall(solver);
	ecs::Store &store = wall.Store;
	const ecs::Entity net = wall.Net, ball = wall.Ball;

	// Hanging alone, the net holds together.
	for (int i = 0; i < 10; ++i)
		deform::StepCloth(store, 1.0f / 60.0f, false);
	CHECK(deform::TornLinks(store, net) == 0);
	// After every step, the longest link still holding as a share of the
	// length it tears at.
	float overlong = 0.0f;
	auto measure = [&] {
		const auto particles = deform::ParticlesOf(store, net);
		for (const deform::Link &link : deform::LinksOf(store, net))
			if (!link.Torn)
				overlong = std::max(
					overlong,
					std::sqrt(
						(particles->Positions[link.B] - particles->Positions[link.A]).MagnitudeSquared()
					) / (link.Rest * TearWall::TEAR)
				);
	};
	// The ball ends 6 studs past the net. Whatever it tears off goes at most
	// as far as the ball carries it, with the net's own size round that.
	float farthest = 0.0f;
	core::Vector3 last;
	int ticks = 0, tore = -1;
	for (float z = 4.0f; z > -6.0f; z -= speed / 60.0f) {
		last = core::Vector3(0, 0, z);
		store.GetMutable<scene::Transform>(ball)->Frame = core::CFrame(last);
		deform::StepCloth(store, 1.0f / 60.0f, false);
		++ticks;
		if (tore < 0 && deform::TornLinks(store, net) > 0) tore = ticks;
		const auto particles = deform::ParticlesOf(store, net);
		for (const core::Vector3 &p : particles->Positions)
			farthest = std::max(farthest, std::sqrt(p.MagnitudeSquared()));
		measure();
	}
	CHECK(farthest < 10.0f);
	const size_t torn = deform::TornLinks(store, net);
	CHECK(torn > 0);
	CHECK(torn < 200);

	// The ball stops where it ended. A second after the first tear, what it
	// tore off has left it and fallen below the posts' feet: a scrap is cut
	// off from the posts and the bar by torn cell sides, and nothing else may
	// hold it on the ball.
	for (; ticks < tore + 60; ++ticks) {
		deform::StepCloth(store, 1.0f / 60.0f, false);
		measure();
	}
	CHECK(overlong <= 1.05f);
	const auto particles = deform::ParticlesOf(store, net);
	const uint32_t columns = particles->Columns, rows = particles->Rows;
	std::vector<uint32_t> piece(particles->Positions.size());
	std::iota(piece.begin(), piece.end(), 0u);
	auto root = [&](uint32_t p) {
		while (piece[p] != p)
			p = piece[p] = piece[piece[p]];
		return p;
	};
	// Every held particle is one piece with a particle that stands for them all.
	const uint32_t held = rows * columns - 1;
	for (uint32_t r = 0; r < rows; ++r)
		for (const uint32_t c : {0u, columns - 1})
			piece[root(r * columns + c)] = root(held);
	for (uint32_t c = 0; c < columns; ++c)
		piece[root((rows - 1) * columns + c)] = root(held);
	for (const deform::Link &link : deform::LinksOf(store, net))
		if (!link.Torn && link.Kind == deform::LinkKind::Stretch) {
			const uint32_t a = root(link.A), b = root(link.B);
			if (a != b) piece[std::max(a, b)] = std::min(a, b);
		}
	size_t scrap = 0, dropped = 0;
	float nearest = std::numeric_limits<float>::max(), highest = -std::numeric_limits<float>::max();
	// A particle left alone was dropped where it tore (D7), and is no scrap.
	for (uint32_t p = 0; p < particles->Positions.size(); ++p) {
		if (root(p) == root(held)) continue;
		if (particles->Pieces[p] == deform::NO_PIECE) {
			++dropped;
			continue;
		}
		++scrap;
		nearest = std::min(nearest, std::sqrt((particles->Positions[p] - last).MagnitudeSquared()) - 0.8f);
		highest = std::max(highest, particles->Positions[p].Y);
	}
	INFO(
		scrap << " torn off and " << dropped << " dropped, nearest " << nearest
			  << " from the ball, highest at " << highest
	);
	// At 15 studs a second the ball may only slit the net; at 80 it tears
	// particles loose, each alone, which the tear drops where they are.
	if (speed > 50.0f) CHECK(dropped > 0);
	CHECK(nearest > 0.5f);
	CHECK(highest < -4.0f);

	// The engine's pieces: each particle's is the lowest particle it reaches
	// over whole cell sides (a lattice alone has no seams), walked here from
	// each particle in turn. A dropped particle is in none.
	const uint32_t count = uint32_t(particles->Positions.size());
	std::vector<std::vector<uint32_t>> sides(count);
	for (const deform::Link &link : deform::LinksOf(store, net))
		if (!link.Torn && link.Kind == deform::LinkKind::Stretch) {
			sides[link.A].push_back(link.B);
			sides[link.B].push_back(link.A);
		}
	std::vector<uint32_t> lowest(count, UINT32_MAX);
	for (uint32_t start = 0; start < count; ++start) {
		if (lowest[start] != UINT32_MAX) continue;
		lowest[start] = start;
		std::vector<uint32_t> open{start};
		while (!open.empty()) {
			const uint32_t p = open.back();
			open.pop_back();
			for (const uint32_t q : sides[p])
				if (lowest[q] == UINT32_MAX) {
					lowest[q] = start;
					open.push_back(q);
				}
		}
	}
	// A dropped particle is in no piece: one no whole side holds.
	for (uint32_t p = 0; p < count; ++p)
		if (particles->Pieces[p] == deform::NO_PIECE) {
			CHECK(sides[p].empty());
			lowest[p] = deform::NO_PIECE;
		}
	CHECK(std::vector<uint32_t>(particles->Pieces.begin(), particles->Pieces.end()) == lowest);
	CHECK_FALSE(PieceIds(particles->Pieces).empty());
}

// cloth-pieces.md P10. The tint's share is a link's strain past rest over
// the strain its tear allows, so a net at rest is white. A side the ball
// tears in one step reads 0.79 to 0.85 of the tear limit the tick before
// (cloth-pieces.md PS12), so it is never drawn red then; the case holds the
// ends of the sides that tear among the reddest tenth of the net instead.
TEST_CASE("ShowStress draws a net white at rest and its torn edge among its reddest", "[deform]") {
	const scene::ClothSolver solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	const float speed = GENERATE(15.0f, 80.0f);
	if (!WHOLE && (solver == scene::ClothSolver::VBD) != (speed > 50.0f)) return;
	INFO((solver == scene::ClothSolver::VBD ? "VBD" : "XPBD") << " at " << speed);
	// Never tearing, at rest, it reads white too: red is at twice the rest.
	if (speed > 50.0f) {
		TearWall still(scene::ClothSolver::XPBD);
		still.Store.GetMutable<scene::ClothLattice>(still.Net)->TearStretch = 0.0f;
		still.Store.GetMutable<scene::ClothGroup>(still.Group)->ShowStress = true;
		for (int i = 0; i < 10; ++i)
			deform::StepCloth(still.Store, 1.0f / 60.0f, true);
		const std::vector<float> strains = Strains(still.Store, still.Net, 2.0f);
		CHECK(*std::max_element(strains.begin(), strains.end()) < 0.1f);
	}
	TearWall wall(solver);
	ecs::Store &store = wall.Store;
	const ecs::Entity net = wall.Net;
	store.GetMutable<scene::ClothGroup>(wall.Group)->ShowStress = true;
	for (int i = 0; i < 10; ++i)
		deform::StepCloth(store, 1.0f / 60.0f, true);
	REQUIRE(deform::TornLinks(store, net) == 0);

	// Each tick's links, tint shares, tear shares and drawn colours, kept
	// for the next: a cell side that tears in a step is judged by the tick
	// before.
	std::vector<deform::Link> links = deform::LinksOf(store, net);
	std::vector<float> strains = Strains(store, net, TearWall::TEAR);
	std::vector<float> shares = deform::StretchOf(store, net);
	std::vector<core::Color3> colours = store.Get<scene::EditableMesh>(net)->Colours;
	const size_t count = strains.size();
	const float resting = *std::max_element(strains.begin(), strains.end());
	CHECK(resting < 0.1f);
	// Over the ends of every cell side that tore, the tick before: the
	// lowest tint share and tear share, and the largest share of the net's
	// vertices that read redder.
	float lowest = INFINITY, lowestShare = INFINITY, rank = 0.0f, tintError = 0.0f;
	size_t ends = 0, reddest = 0;
	int ticks = 0;
	for (float z = 4.0f; z > -6.0f && ticks < 120; z -= speed / 60.0f, ++ticks) {
		store.GetMutable<scene::Transform>(wall.Ball)->Frame = core::CFrame(core::Vector3(0, 0, z));
		deform::StepCloth(store, 1.0f / 60.0f, true);
		const std::vector<deform::Link> now = deform::LinksOf(store, net);
		REQUIRE(now.size() == links.size());
		for (size_t l = 0; l < now.size(); ++l) {
			if (!now[l].Torn || links[l].Torn || now[l].Kind != deform::LinkKind::Stretch) continue;
			for (const uint32_t p : {now[l].A, now[l].B}) {
				++ends;
				lowest = std::min(lowest, strains[p]);
				lowestShare = std::min(lowestShare, shares[p]);
				const size_t redder = size_t(std::count_if(strains.begin(), strains.end(), [&](float s) {
					return s > strains[p];
				}));
				rank = std::max(rank, float(redder) / float(count));
				if (float(redder) < 0.1f * float(count)) ++reddest;
			}
		}
		links = now;
		strains = Strains(store, net, TearWall::TEAR);
		shares = deform::StretchOf(store, net);
		colours = store.Get<scene::EditableMesh>(net)->Colours;
		REQUIRE(colours.size() >= count * 2);
		for (size_t p = 0; p < count; ++p)
			tintError = std::max(
				{tintError, FromTint(colours[p], strains[p]), FromTint(colours[p + count], strains[p])}
			);
	}
	INFO(
		"at rest " << resting << "; " << ends << " ends of torn sides, " << reddest
				   << " in the reddest tenth, lowest tint share " << lowest << " (tear share " << lowestShare
				   << "), at most " << rank << " of the net redder"
	);
	CHECK(ends > 0);
	CHECK(tintError < 1e-5f);
	// A slow ball's tears all start among the reddest tenth. A fast one's
	// second tearing step comes after its first has stretched the whole
	// net, so some ends there rank lower: 80 of 90 and 62 of 74 ends were in
	// the reddest tenth, the worst under 0.52 of the net.
	if (speed < 50.0f)
		CHECK(rank < 0.1f);
	else
		CHECK(float(reddest) >= 0.8f * float(ends));
}

TEST_CASE("a piece falling from a torn net gathers only the parts near it", SIMS_CASE) {
	// cloth-pieces.md P5: each piece of a torn group gathers the parts round
	// itself, so a scrap falling away does not stretch the rim's reach down
	// to everything it passes. What the ball tears off is particles alone,
	// which the tear drops (D7) and which gather nothing, so the scrap here
	// is a loose 4 x 4 lattice of the net's group, a piece of its own,
	// falling from behind the net as the ball goes through.
	const scene::ClothSolver solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	const int rate = GENERATE(60, 30);
	INFO((solver == scene::ClothSolver::VBD ? "VBD" : "XPBD") << " at " << rate << " ticks");
	const float dt = 1.0f / float(rate);
	TearWall wall(solver);
	ecs::Store &store = wall.Store;
	const ecs::Entity scrap = store.CreateInstance(scene::ClothLatticeClass());
	store.SetParent(scrap, wall.Group);
	auto *lattice = store.GetMutable<scene::ClothLattice>(scrap);
	lattice->Columns = lattice->Rows = 4;
	lattice->Width = lattice->Height = 1.0f;
	lattice->Origin = core::CFrame(core::Vector3(0, -5, -3));
	// Shelves under the net 5 studs either side of the ball's path and 3 behind
	// the net: inside one box round the rim and a scrap fallen past them, and
	// over the group's reach from the rim.
	std::vector<ecs::Entity> shelves;
	for (float y = -8.0f; y >= -60.0f; y -= 4.0f)
		for (const float x : {-5.0f, 5.0f})
			shelves.push_back(wall.Part({x, y, -3.0f}, {0.25f, 0.25f, 0.25f}, true));
	// Each step in a frame of its own, read back by its counter.
	core::FrameGraph::SetEnabled(true);
	auto step = [&] {
		core::FrameGraph::BeginFrame();
		deform::StepCloth(store, dt, false);
		core::FrameGraph::EndFrame();
		for (const core::FrameCount &count : core::FrameGraph::Counts())
			if (count.Name == "cloth colliders gathered") return size_t(count.Value);
		return size_t(0);
	};
	size_t untorn = 0;
	for (int i = 0; i < rate / 6; ++i)
		untorn = step();
	// The posts. The bar over the net is a trigger.
	CHECK(untorn == 2);
	int ticks = 0, tore = -1;
	for (float z = 4.0f; z > -6.0f; z -= 80.0f * dt) {
		store.GetMutable<scene::Transform>(wall.Ball)->Frame = core::CFrame(core::Vector3(0, 0, z));
		step();
		++ticks;
		if (tore < 0 && deform::TornLinks(store, wall.Net) > 0) tore = ticks;
	}
	REQUIRE(tore > 0);
	// The shelves within the group's reach (2 studs and its thickness) of the
	// box round a piece apart from the rim, as the step left them: one torn
	// from the net, or the loose lattice.
	auto nearScrap = [&] {
		const auto particles = deform::ParticlesOf(store, wall.Net);
		const uint32_t held = particles->Pieces[particles->Positions.size() - 1];
		std::map<uint32_t, std::pair<core::Vector3, core::Vector3>> boxes;
		auto add = [&](uint32_t piece, const core::Vector3 &at) {
			auto [box, made] = boxes.try_emplace(piece, at, at);
			box->second.first = core::Vector3(
				std::min(box->second.first.X, at.X),
				std::min(box->second.first.Y, at.Y),
				std::min(box->second.first.Z, at.Z)
			);
			box->second.second = core::Vector3(
				std::max(box->second.second.X, at.X),
				std::max(box->second.second.Y, at.Y),
				std::max(box->second.second.Z, at.Z)
			);
		};
		for (size_t p = 0; p < particles->Positions.size(); ++p)
			if (particles->Pieces[p] != held && particles->Pieces[p] != deform::NO_PIECE)
				add(particles->Pieces[p], particles->Positions[p]);
		// The span is copied out first: a range-for over a member of the
		// temporary optional would read it after the optional is gone.
		const std::span<const core::Vector3> loose = deform::ParticlesOf(store, scrap)->Positions;
		for (const core::Vector3 &at : loose)
			add(deform::NO_PIECE, at);
		size_t near = 0;
		for (const ecs::Entity shelf : shelves) {
			const core::Vector3 c = store.Get<scene::Transform>(shelf)->Frame.Position;
			const float r = 0.25f * std::sqrt(3.0f) + 2.05f;
			near += std::any_of(boxes.begin(), boxes.end(), [&](const auto &box) {
				const auto &[low, high] = box.second;
				return c.X + r >= low.X && c.X - r <= high.X && c.Y + r >= low.Y && c.Y - r <= high.Y &&
					   c.Z + r >= low.Z && c.Z - r <= high.Z;
			});
		}
		return near;
	};
	// For 2 s after the tear, each step gathers the posts, the ball, and the
	// shelves near a scrap where the step before left it, however far the
	// scrap has fallen.
	size_t most = 0, over = 0, mostNear = 0;
	float lowest = 0.0f;
	for (size_t near = nearScrap(); ticks < tore + 2 * rate; ++ticks) {
		const size_t gathered = step();
		most = std::max(most, gathered);
		if (gathered > untorn + 1 + near) ++over;
		near = nearScrap();
		mostNear = std::max(mostNear, near);
		for (const ecs::Entity sheet : {wall.Net, scrap}) {
			const std::span<const core::Vector3> positions = deform::ParticlesOf(store, sheet)->Positions;
			for (const core::Vector3 &at : positions)
				lowest = std::min(lowest, at.Y);
		}
	}
	core::FrameGraph::SetEnabled(false);
	INFO(
		"at most " << most << " gathered and " << mostNear << " shelves near a scrap; it fell to " << lowest
	);
	CHECK(over == 0);
	// The scrap fell past every shelf.
	CHECK(lowest < -60.0f);
}

TEST_CASE("a particle a tear leaves alone is dropped where it is, not flung", SIMS_CASE) {
	// cloth-pieces.md D7: a tear that leaves a free particle no whole cell
	// side or seam drops it as the step ends, frozen where it was, so no speck
	// flies off; a scrap of more than one is a script's to drop.
	const scene::ClothSolver solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	const int rate = GENERATE(60, 30);
	INFO((solver == scene::ClothSolver::VBD ? "VBD" : "XPBD") << " at " << rate << " ticks");
	const float dt = 1.0f / float(rate);
	TearWall wall(solver);
	ecs::Store &store = wall.Store;
	for (int i = 0; i < rate / 6; ++i)
		deform::StepCloth(store, dt, false);
	// Over every step from the ball's shot to a second after the first tear:
	// the most lone free particles a step left, the fastest of them, the
	// furthest any lone or dropped particle got from the net's centre, and
	// the most particles in no piece (dropped). A dropped one must stay
	// where it was dropped.
	size_t singles = 0, dropped = 0;
	float fastest = 0.0f, furthest = 0.0f;
	bool still = true;
	std::map<uint32_t, core::Vector3> frozen;
	auto read = [&] {
		const auto particles = deform::ParticlesOf(store, wall.Net);
		REQUIRE(particles);
		const uint32_t columns = particles->Columns;
		size_t lone = 0, held = 0;
		for (const deform::ClothPiece &piece : deform::PiecesOf(store, wall.Group)) {
			held += piece.Particles;
			if (piece.Particles != 1 || piece.Held) continue;
			++lone;
			const auto velocity =
				deform::ParticleVelocity(store, wall.Net, piece.Id % columns, piece.Id / columns);
			fastest = std::max(fastest, velocity->Magnitude());
			furthest = std::max(furthest, particles->Positions[piece.Id].Magnitude());
		}
		singles = std::max(singles, lone);
		dropped = std::max(dropped, particles->Positions.size() - held);
		for (uint32_t p = 0; p < particles->Pieces.size(); ++p) {
			if (particles->Pieces[p] != deform::NO_PIECE) continue;
			furthest = std::max(furthest, particles->Positions[p].Magnitude());
			const auto [at, first] = frozen.try_emplace(p, particles->Positions[p]);
			still = still && at->second == particles->Positions[p];
		}
	};
	int ticks = 0, tore = -1;
	for (float z = 4.0f; z > -6.0f; z -= 80.0f * dt) {
		store.GetMutable<scene::Transform>(wall.Ball)->Frame = core::CFrame(core::Vector3(0, 0, z));
		deform::StepCloth(store, dt, false);
		++ticks;
		if (tore < 0 && deform::TornLinks(store, wall.Net) > 0) tore = ticks;
		read();
	}
	REQUIRE(tore > 0);
	for (; ticks < tore + rate; ++ticks) {
		deform::StepCloth(store, dt, false);
		read();
	}
	INFO(
		"at most " << singles << " lone particles, the fastest at " << fastest << " studs/s; " << dropped
				   << " dropped; furthest " << furthest << " from the centre"
	);
	CHECK(singles == 0);
	CHECK(dropped > 0);
	CHECK(fastest == 0.0f);
	CHECK(still);
	CHECK(furthest < 10.0f);
}

namespace {
	// The weight ladder (cloth-pieces.md P7, the lab's PS2 in the engine):
	// a Spring sheet 10 studs square of 30 by 30 particles held on its four
	// edges 15 studs over a floor it meets too, pushing back on what it meets
	// (all Spring, so carried), and a 1.6 stud ball let go at rest 20 studs
	// over its middle after a second's settling. The user's video drops balls
	// of 1 to 32 kg; the ladder takes half of each.
	constexpr float LADDER_HEIGHT = 15.0f, LADDER_DROP = 20.0f, LADDER_SIZE = 10.0f;
	// Seconds a rung is watched after the drop: the fall (2.0 s), a bounce
	// and a second hit, which may stretch the sheet more than the first
	// (XPBD's 4 kg ball: 0.561 of the tear limit over the lab's two bounces
	// where its first hit reached 0.522). ClothBench's station watches as
	// long.
	constexpr float LADDER_WINDOW = 8.0f;
	constexpr uint32_t LADDER_SIDE = 30;
	constexpr std::array<float, 6> LADDER_MASSES{0.5f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f};

	// How a rung's sheet is made. StretchStrength 20 and TearStretch 3.55
	// are the lab's (PS2's U2): the one gap between masses 8 and 16 under
	// both solvers at both tick rates.
	struct LadderSheet {
		scene::ClothSolver Solver = scene::ClothSolver::XPBD;
		int Rate = 60;
		float StretchStrength = 20.0f;
		float TearStretch = 3.55f;
		// The group's, below 0 unset.
		float Bounciness = -1.0f;
		// Anything else (a fabric's settings), written after the above.
		std::function<void(ecs::Store &, ecs::Entity group, ecs::Entity sheet)> Dress;
		// Called after each tick from the drop, with the tick and the first
		// tear's tick (below 0 before it), for a probe that watches the rung.
		std::function<void(ecs::Store &, ecs::Entity group, int tick, int tore)> Each;
	};

	// What one rung did, read after every tick from the ball's drop for
	// `LADDER_WINDOW` seconds, or until 2 s after the first tear.
	struct LadderRung {
		float Mass = 0.0f;
		// Set when the scene could not be made; nothing else is then.
		std::string Error;
		// The most `StretchOf` read on any particle: a share of the tear limit,
		// or of Rest when the sheet never tears.
		float Peak = 0.0f;
		// Each top of the ball's rise after a bounce, as a share of the height
		// over the sheet's plane it was let go from. A turn inside the sheet's
		// dip is the sheet, not a bounce.
		std::vector<float> Apexes;
		size_t Torn = 0;
		// Seconds from the drop to the first tear, below 0 if none.
		float TearAfter = -1.0f;
		// Seconds from the drop to the ball's centre being over the sheet's
		// square and 5 studs under every particle of every held piece
		// (through the sheet and past the flaps on the rim), and from the
		// first tear to it; below 0 if never. The sheet's plane alone is
		// crossed inside an untorn dip, and a ball thrown off over the rim
		// lands beside the sheet, not through it.
		float ThroughAt = -1.0f, ThroughAfter = -1.0f;
		// The ball centre's lowest under the sheet's plane.
		float Depth = 0.0f;
		// On every tick, every anchored particle was in one piece, and it held.
		bool RimWhole = true;
		// The most free pieces of one particle any tick left (D7 drops them).
		size_t Lone = 0;
		// Particles a drop took out by the end, and whether each stayed where
		// it was dropped.
		size_t Dropped = 0;
		bool DroppedStill = true;
		// The pieces at the end, by ascending Id.
		std::vector<deform::ClothPiece> Pieces;
		int Ticks = 0;

		float FirstBounce() const {
			return Apexes.empty() ? 0.0f : Apexes.front();
		}
	};

	// Runs one rung of the ladder with a ball of `mass` kg on a sheet made as
	// `how` says. Asserts nothing, so rungs may run on threads of their own.
	LadderRung DropOnLadder(float mass, const LadderSheet &how = {}) {
		LadderRung rung;
		rung.Mass = mass;
		ecs::Store store{"ladder"};
		ecs::Scheduler scheduler;
		scene::EnsureClassTree();
		physics::PreparePhysicsWorld(store);
		physics::RegisterPhysicsSystems(scheduler);
		deform::RegisterClothSystem(scheduler, false);
		scene::PrepareGravity(store);
		scene::RegisterGravitySystem(scheduler);
		auto write = [&](ecs::Entity part, const char *property, const auto &value) {
			if (!store.SetProperty(part, core::Name(property), &value, sizeof(value)))
				rung.Error = std::string("a part refused ") + property;
		};
		auto part = [&] {
			const ecs::Entity made = store.CreateInstance(scene::PartClass());
			if (!store.SetParent(made, scene::WorkspaceOf(store))) rung.Error = "Workspace refused a part";
			return made;
		};
		const ecs::Entity floor = part();
		write(floor, "Size", core::Vector3(40, 1, 40));
		write(floor, "CFrame", core::CFrame(core::Vector3(0, -0.5f, 0)));
		write(floor, "Anchored", true);
		const ecs::Entity group = engine::deform::test::MakeHeavy(store, scene::ClothGroupClass());
		if (!store.SetParent(group, scene::WorkspaceOf(store))) rung.Error = "Workspace refused the group";
		auto *settings = store.GetMutable<scene::ClothGroup>(group);
		settings->CollisionMode = scene::ClothCollisionMode::Edge;
		settings->PushParts = true;
		settings->Substeps = 12;
		settings->Iterations = 3;
		settings->Thickness = 0.08f;
		settings->Solver = how.Solver;
		settings->Bounciness = how.Bounciness;
		const ecs::Entity sheet = store.CreateInstance(scene::ClothLatticeClass());
		store.SetParent(sheet, group);
		auto *lattice = store.GetMutable<scene::ClothLattice>(sheet);
		lattice->Columns = lattice->Rows = int32_t(LADDER_SIDE);
		lattice->Width = lattice->Height = LADDER_SIZE;
		lattice->TearStretch = how.TearStretch;
		lattice->Origin =
			core::CFrame(core::Vector3(0, LADDER_HEIGHT, 0)) * core::CFrame::Angles(-1.5707963f, 0, 0);
		auto *tuning = store.GetMutable<scene::ClothLatticeTuning>(sheet);
		tuning->StretchMode = scene::ClothStretchMode::Spring;
		tuning->StretchStrength = how.StretchStrength;
		for (const scene::ClothEdge edge :
			 {scene::ClothEdge::Top,
			  scene::ClothEdge::Bottom,
			  scene::ClothEdge::Left,
			  scene::ClothEdge::Right}) {
			const ecs::Entity anchor = store.CreateInstance(scene::ClothAnchorClass());
			store.SetParent(anchor, sheet);
			store.GetMutable<scene::ClothAnchor>(anchor)->Edge = edge;
		}
		if (how.Dress) how.Dress(store, group, sheet);

		const float dt = 1.0f / float(how.Rate);
		for (int tick = 0; tick < how.Rate; ++tick)
			scheduler.Tick(store, dt);
		const ecs::Entity ball = part();
		write(ball, "Shape", core::Name("Ball"));
		write(ball, "Size", core::Vector3(1.6f, 1.6f, 1.6f));
		write(ball, "CFrame", core::CFrame(core::Vector3(0, LADDER_HEIGHT + LADDER_DROP, 0)));
		write(ball, "Anchored", false);
		if (auto *body = store.GetMutable<scene::RigidBody>(ball))
			body->Mass = mass;
		else
			rung.Error = "the ball has no rigid body";
		if (!rung.Error.empty()) return rung;

		const int ticks = int(std::lround(LADDER_WINDOW * float(how.Rate)));
		float dropFrom = 0.0f, top = 0.0f;
		bool rising = false;
		int tore = -1;
		std::map<uint32_t, core::Vector3> frozen;
		for (int tick = 1; tick <= ticks; ++tick) {
			scheduler.Tick(store, dt);
			rung.Ticks = tick;
			const core::Vector3 at = store.Get<scene::Transform>(ball)->Frame.Position;
			const float height = at.Y - LADDER_HEIGHT, up = physics::LinearVelocity(store, ball).Y;
			if (tick == 1) dropFrom = height;
			rung.Depth = std::max(rung.Depth, -height);
			if (!rising && up > 0.0f) {
				rising = true;
				top = height;
			}
			if (rising) {
				top = std::max(top, height);
				if (up <= 0.0f) {
					if (top > 0.0f) rung.Apexes.push_back(top / dropFrom);
					rising = false;
				}
			}

			const auto particles = deform::ParticlesOf(store, sheet);
			if (!particles) {
				rung.Error = "the sheet has no particles";
				return rung;
			}
			for (const float share : deform::StretchOf(store, sheet))
				rung.Peak = std::max(rung.Peak, share);
			if (tore < 0 && deform::TornLinks(store, sheet) > 0) {
				tore = tick;
				rung.TearAfter = float(tick) * dt;
			}
			std::map<uint32_t, bool> held;
			size_t lone = 0;
			for (const deform::ClothPiece &piece : deform::PiecesOf(store, group)) {
				held[piece.Id] = piece.Held;
				lone += piece.Particles == 1 && !piece.Held;
			}
			rung.Lone = std::max(rung.Lone, lone);
			const std::span<const uint32_t> labels = particles->Pieces;
			const uint32_t rim = labels[0];
			for (uint32_t r = 0; r < LADDER_SIDE; ++r)
				for (uint32_t c = 0; c < LADDER_SIDE; ++c)
					if (r == 0 || c == 0 || r + 1 == LADDER_SIDE || c + 1 == LADDER_SIDE)
						rung.RimWhole = rung.RimWhole && labels[r * LADDER_SIDE + c] == rim;
			rung.RimWhole = rung.RimWhole && rim != deform::NO_PIECE && held[rim];
			float lowest = std::numeric_limits<float>::max();
			for (uint32_t p = 0; p < labels.size(); ++p) {
				if (labels[p] == deform::NO_PIECE) {
					const auto [was, first] = frozen.try_emplace(p, particles->Positions[p]);
					rung.DroppedStill = rung.DroppedStill && was->second == particles->Positions[p];
				} else if (held[labels[p]])
					lowest = std::min(lowest, particles->Positions[p].Y);
			}
			const bool over = std::abs(at.X) < LADDER_SIZE / 2 && std::abs(at.Z) < LADDER_SIZE / 2;
			if (rung.ThroughAt < 0.0f && over && at.Y <= lowest - 5.0f) {
				rung.ThroughAt = float(tick) * dt;
				if (tore >= 0) rung.ThroughAfter = float(tick - tore) * dt;
			}
			if (how.Each) how.Each(store, group, tick, tore);
			if (tore >= 0 && tick >= tore + 2 * how.Rate) break;
		}
		rung.Torn = deform::TornLinks(store, sheet);
		rung.Dropped = frozen.size();
		rung.Pieces = deform::PiecesOf(store, group);
		return rung;
	}

	// Every rung of the ladder on each sheet of `sheets`, the rungs shared
	// out over up to eight threads. The first rung runs alone first, so the
	// classes and services every store shares are made before the others
	// make theirs.
	std::vector<std::vector<LadderRung>> ClimbLadders(const std::vector<LadderSheet> &sheets) {
		std::vector<std::vector<LadderRung>> rungs(
			sheets.size(), std::vector<LadderRung>(LADDER_MASSES.size())
		);
		if (sheets.empty()) return rungs;
		rungs[0][0] = DropOnLadder(LADDER_MASSES[0], sheets[0]);
		const size_t jobs = sheets.size() * LADDER_MASSES.size();
		std::atomic<size_t> next = 1;
		{
			std::vector<engine::testing::JoiningThread> threads;
			for (size_t t = 0; t < std::min<size_t>(8, jobs - 1); ++t)
				threads.emplace_back([&] {
					for (size_t job = next++; job < jobs; job = next++) {
						const size_t k = job / LADDER_MASSES.size(), m = job % LADDER_MASSES.size();
						rungs[k][m] = DropOnLadder(LADDER_MASSES[m], sheets[k]);
					}
				});
		}
		return rungs;
	}

	// The sizes of `pieces`, largest first, held ones marked "h".
	std::string PieceSizes(const std::vector<deform::ClothPiece> &pieces) {
		std::vector<std::pair<size_t, bool>> sizes;
		for (const deform::ClothPiece &piece : pieces)
			sizes.emplace_back(piece.Particles, piece.Held);
		std::sort(sizes.begin(), sizes.end(), std::greater<>());
		std::ostringstream text;
		for (const auto &[particles, held] : sizes)
			text << (text.tellp() > 0 ? " " : "") << particles << (held ? "h" : "");
		return text.str();
	}

	// One line for a rung.
	std::string Describe(const LadderSheet &how, const LadderRung &rung) {
		std::ostringstream text;
		text << (how.Solver == scene::ClothSolver::VBD ? "VBD" : "XPBD") << " at " << how.Rate << " ticks, "
			 << rung.Mass << " kg: peak " << rung.Peak << " of the tear limit ("
			 << rung.Peak * how.TearStretch << " x rest), bounces";
		for (const float apex : rung.Apexes)
			text << " " << apex;
		text << ", depth " << rung.Depth << ", " << rung.Torn << " torn " << rung.TearAfter
			 << " s after the drop, through " << rung.ThroughAt << " s after it (" << rung.ThroughAfter
			 << " after the tear), rim whole " << rung.RimWhole << ", lone " << rung.Lone << ", dropped "
			 << rung.Dropped << " (still " << rung.DroppedStill << "), pieces " << PieceSizes(rung.Pieces)
			 << ", " << rung.Ticks << " ticks";
		if (!rung.Error.empty()) text << ", error: " << rung.Error;
		return text.str();
	}

	// XPBD, then VBD, each at 60 and 30 ticks.
	std::vector<LadderSheet> LadderSheets() {
		std::vector<LadderSheet> sheets;
		for (const scene::ClothSolver solver : {scene::ClothSolver::XPBD, scene::ClothSolver::VBD})
			for (const int rate : {60, 30}) {
				LadderSheet how;
				how.Solver = solver;
				how.Rate = rate;
				sheets.push_back(how);
			}
		return sheets;
	}
}

// cloth-pieces.md P7, the user's video: balls of doubling mass let go from
// one height onto a trampoline. Every one but the heaviest bounces, each
// stretching the sheet more than the last, and only the heaviest tears it and
// falls through, the rim keeping every anchored particle in one held piece
// and no torn-off speck flying.
TEST_CASE("a trampoline takes heavier balls until one tears through", SIMS_CASE) {
	const std::vector<LadderSheet> sheets = LadderSheets();
	const auto rungs = ClimbLadders(sheets);
	for (size_t k = 0; k < sheets.size(); ++k) {
		const LadderSheet &how = sheets[k];
		REQUIRE(rungs[k].size() == LADDER_MASSES.size());
		float last = 0.0f;
		for (const LadderRung &rung : rungs[k]) {
			INFO(Describe(how, rung));
			CHECK(rung.Error.empty());
			CHECK(rung.RimWhole);
			CHECK(rung.Lone == 0);
			CHECK(rung.DroppedStill);
			if (rung.Mass < LADDER_MASSES.back()) {
				CHECK(rung.Torn == 0);
				CHECK(rung.ThroughAt < 0.0f);
				CHECK(rung.Peak > last);
				CHECK(rung.Peak < 1.0f);
				last = rung.Peak;
				// XPBD gives a light ball back most of its drop (0.66 to 0.88
				// measured). VBD gives back 0.30 to 0.36, under P7's "most"
				// (cloth-pieces.md PS2 and PS8), and is held to that band.
				CHECK(rung.FirstBounce() >= (how.Solver == scene::ClothSolver::XPBD ? 0.5f : 0.25f));
			} else {
				CHECK(rung.Torn > 0);
				CHECK(rung.ThroughAfter >= 0.0f);
				CHECK(rung.ThroughAfter <= 2.0f);
			}
		}
	}
}

TEST_CASE("ladder probe: every rung by solver and rate", "[.][ladder-probe]") {
	const std::vector<LadderSheet> sheets = LadderSheets();
	const auto rungs = ClimbLadders(sheets);
	for (size_t k = 0; k < sheets.size(); ++k)
		for (const LadderRung &rung : rungs[k])
			std::printf("ladder %s\n", Describe(sheets[k], rung).c_str());
}

namespace {
	// What a ball thrown into ClothBench's net did over 2 seconds.
	struct NetCatch {
		// The furthest any pinned particle was from where its post holds it.
		float AnchorError = 0.0f;
		// The ball centre's furthest z past the net's plane (z = 0).
		float Depth = 0.0f;
		// The fastest the ball came back out (+z), in studs a second.
		float Rebound = 0.0f;
		// With the energy meter on: the ball's kinetic energy at the start of
		// the step it first met the net, and over that step and a second's
		// more (the hit) the remainders and counted terms summed, and the
		// ball's kinetic energy and the net's kinetic and stored energy at
		// the hit's end. Every step of the hit judged.
		double Entry = 0.0, Remainder = 0.0, Damping = 0.0, Air = 0.0, Place = 0.0;
		double Ball = 0.0, Net = 0.0;
		bool Judged = true;
		// Over every step, the meter's own time and the solves' it was in.
		uint64_t MeterNanoseconds = 0, SolveNanoseconds = 0;
		// Over the hit: the remainders of the steps the ball was told or
		// placed in (contact) and of the others, and the ball's change of
		// energy between cloth steps (the rigid step's, gravity and floor).
		double ContactRemainder = 0.0, FreeRemainder = 0.0, Between = 0.0, Springs = 0.0;
		// The remainders summed over the steps before the hit with the ball
		// in the net's island: what a step that met the ball and told it
		// nothing made.
		double Before = 0.0;
		// The longest a row or column link got against its rest, and whether
		// the ball's centre ever went past the net's furthest particle.
		float Stretch = 1.0f;
		bool Through = false;
	};

	// How `ThrowIntoNet` throws: the net's solver and the tick rate, and
	// whether its group is closed (no Damping, WindDrag or Friction) and
	// metered.
	struct NetThrow {
		scene::ClothSolver Solver = scene::ClothSolver::XPBD;
		int Rate = 60;
		bool Closed = false;
		bool Metered = false;
		// The group's Damping, WindDrag and Bounciness, when set, over
		// Closed's.
		std::optional<float> Damping, WindDrag, Bounciness;
		// The net's material and solve, when set, over the case's: a Spring
		// lattice's strengths, the Fixed one's Elasticity, a tear stretch
		// (which turns the stretch limit off), the net's mass, Friction,
		// Substeps and Iterations.
		std::optional<scene::ClothStretchMode> Mode;
		std::optional<float> StretchStrength, ShearStrength, BendStrength, SpringDamping, MaxStretch;
		std::optional<float> Elasticity, TearStretch, NetMass, Friction;
		std::optional<int> Substeps, Iterations;
		// No weight for cloth or ball, and no floor under the net.
		bool Weightless = false;
		bool Floor = true;
		// Hold the bottom edge too, on a bar that collides with nothing.
		bool HeldBelow = false;
		// Print a row a step over the hit.
		bool Trace = false;
		// How far in front of the net's plane the ball's centre starts.
		float From = 1.6f;
	};

	// ClothBench's net station (`ClothBench.luau`, the Net group) with its
	// centre at the origin: 8 by 6 studs of 32 by 24 particles, held by its
	// left and right edges on two posts and its top on a bar, over a floor at
	// the posts' feet, pushing the parts it meets. A free ball of 1.6 studs is
	// thrown at it along -z from `NetThrow::From` in front of its middle at `speed`,
	// and the world is stepped with physics and cloth for 2 seconds.
	NetCatch ThrowIntoNet(float speed, const NetThrow &how = {}) {
		ecs::Store store{"catch"};
		ecs::Scheduler scheduler;
		scene::EnsureClassTree();
		physics::PreparePhysicsWorld(store);
		physics::RegisterPhysicsSystems(scheduler);
		deform::RegisterClothSystem(scheduler, false);
		scene::PrepareGravity(store);
		scene::RegisterGravitySystem(scheduler);
		auto write = [&](ecs::Entity part, const char *property, const auto &value) {
			REQUIRE(store.SetProperty(part, core::Name(property), &value, sizeof(value)));
		};
		auto block = [&](const core::Vector3 &at, const core::Vector3 &size, bool collide) {
			const ecs::Entity part = store.CreateInstance(scene::PartClass());
			REQUIRE(store.SetParent(part, scene::WorkspaceOf(store)));
			write(part, "Size", size);
			write(part, "CFrame", core::CFrame(at));
			write(part, "Anchored", true);
			write(part, "CanCollide", collide);
			return part;
		};
		if (how.Weightless) store.SetResource(scene::Gravity{core::Vector3()});
		if (how.Floor) block({0, -4.5f, 0}, {40, 1, 40}, true);
		const ecs::Entity left = block({-4.25f, -0.25f, 0}, {0.5f, 7.5f, 0.5f}, true);
		const ecs::Entity right = block({4.25f, -0.25f, 0}, {0.5f, 7.5f, 0.5f}, true);
		const ecs::Entity bar = block({0, 3.25f, 0}, {9, 0.3f, 0.3f}, false);

		const ecs::Entity group = engine::deform::test::MakeHeavy(store, scene::ClothGroupClass());
		REQUIRE(store.SetParent(group, scene::WorkspaceOf(store)));
		auto *settings = store.GetMutable<scene::ClothGroup>(group);
		settings->CollisionMode = scene::ClothCollisionMode::Edge;
		settings->PushParts = true;
		settings->Substeps = 12;
		settings->Iterations = 4;
		settings->Thickness = 0.05f;
		settings->Solver = how.Solver;
		if (how.Closed) {
			settings->Damping = 1.0f;
			settings->WindDrag = 0.0f;
			settings->Friction = 0.0f;
		}
		if (how.Damping) settings->Damping = *how.Damping;
		if (how.WindDrag) settings->WindDrag = *how.WindDrag;
		if (how.Bounciness) settings->Bounciness = *how.Bounciness;
		if (how.Friction) settings->Friction = *how.Friction;
		if (how.Substeps) settings->Substeps = *how.Substeps;
		if (how.Iterations) settings->Iterations = *how.Iterations;
		if (how.Weightless) settings->Gravity = core::Vector3();
		const ecs::Entity net = store.CreateInstance(scene::ClothLatticeClass());
		store.SetParent(net, group);
		auto *lattice = store.GetMutable<scene::ClothLattice>(net);
		lattice->Columns = 32;
		lattice->Rows = 24;
		lattice->Width = 8;
		lattice->Height = 6;
		lattice->Elasticity = how.Elasticity.value_or(0.15f);
		lattice->Rigidity = 0.02f;
		if (how.TearStretch) lattice->TearStretch = *how.TearStretch;
		if (how.NetMass) lattice->Mass = *how.NetMass;
		if (how.Mode) {
			auto *tuning = store.GetMutable<scene::ClothLatticeTuning>(net);
			tuning->StretchMode = *how.Mode;
			if (how.StretchStrength) tuning->StretchStrength = *how.StretchStrength;
			if (how.ShearStrength) tuning->ShearStrength = *how.ShearStrength;
			if (how.BendStrength) tuning->BendStrength = *how.BendStrength;
			if (how.SpringDamping) tuning->SpringDamping = *how.SpringDamping;
			if (how.MaxStretch) tuning->MaxStretch = *how.MaxStretch;
		}
		for (const auto &[edge, holder] :
			 {std::pair(scene::ClothEdge::Left, left),
			  std::pair(scene::ClothEdge::Right, right),
			  std::pair(scene::ClothEdge::Top, bar)}) {
			const ecs::Entity anchor = store.CreateInstance(scene::ClothAnchorClass());
			store.SetParent(anchor, net);
			store.GetMutable<scene::ClothAnchor>(anchor)->Edge = edge;
			store.GetMutable<scene::ClothAnchor>(anchor)->Target = holder;
		}
		if (how.HeldBelow) {
			const ecs::Entity under = block({0, -3.25f, 0}, {9, 0.3f, 0.3f}, false);
			const ecs::Entity anchor = store.CreateInstance(scene::ClothAnchorClass());
			store.SetParent(anchor, net);
			store.GetMutable<scene::ClothAnchor>(anchor)->Edge = scene::ClothEdge::Bottom;
			store.GetMutable<scene::ClothAnchor>(anchor)->Target = under;
		}
		// Where the posts and bars hold each edge particle: where it was built.
		std::vector<std::pair<size_t, core::Vector3>> held;
		for (int r = 0; r < 24; ++r)
			for (int c = 0; c < 32; ++c)
				if (c == 0 || c == 31 || r == 23 || (how.HeldBelow && r == 0))
					held.emplace_back(
						size_t(r * 32 + c),
						core::Vector3((float(c) - 15.5f) * 8.0f / 31.0f, (float(r) - 11.5f) * 6.0f / 23.0f, 0)
					);

		NetCatch result;
#if ENGINE_TEST_HOOKS
		if (how.Metered) {
			deform::WatchClothEnergy();
			deform::WatchClothIslands();
		}
		// The step the ball first met the net, and how many of the hit's are
		// left.
		int hitLeft = -1;
		double lastBodyEnd = 0.0;
#endif
		auto tick = [&] {
			scheduler.Tick(store, 1.0f / float(how.Rate));
#if ENGINE_TEST_HOOKS
			if (const auto record = how.Metered ? deform::ClothEnergyOf(store) : std::nullopt;
				record && !record->Islands.empty()) {
				result.MeterNanoseconds += record->MeterNanoseconds;
				const std::optional<deform::ClothIslandRecord> islands = deform::ClothIslandsOf(store);
				REQUIRE(islands);
				for (const deform::ClothIsland &island : islands->Islands)
					result.SolveNanoseconds += island.SolveNanoseconds;
			}
			if (const auto record = how.Metered ? deform::ClothEnergyOf(store) : std::nullopt;
				record && !record->Islands.empty() && !record->Islands[0].Bodies.empty() && hitLeft != 0) {
				const deform::ClothEnergyIsland &island = record->Islands[0];
				if (hitLeft < 0 &&
					(island.End.BodyKinetic != island.Start.BodyKinetic || island.Place != 0.0)) {
					hitLeft = how.Rate + 1;
					result.Entry = island.Start.BodyKinetic;
				}
				const double bodyStart = island.Start.BodyKinetic + island.Start.BodyPotential,
							 bodyEnd = island.End.BodyKinetic + island.End.BodyPotential;
				const bool told = island.End.BodyKinetic != island.Start.BodyKinetic || island.Place != 0.0;
				if (hitLeft < 0) result.Before += island.Remainder();
				if (hitLeft > 0) {
					if (hitLeft <= how.Rate) result.Between += bodyStart - lastBodyEnd;
					(told ? result.ContactRemainder : result.FreeRemainder) += island.Remainder();
					if (how.Trace)
						std::printf(
							"fling step %d told %d ball %.4f net kinetic %.4f elastic %.4f R %+.4f between "
							"%+.4f\n",
							how.Rate + 1 - hitLeft,
							int(told),
							island.End.BodyKinetic / result.Entry,
							island.End.ParticleKinetic / result.Entry,
							island.End.ElasticTotal() / result.Entry,
							island.Remainder() / result.Entry,
							hitLeft <= how.Rate ? (bodyStart - lastBodyEnd) / result.Entry : 0.0
						);
					result.Remainder += island.Remainder();
					result.Damping += island.Damping;
					result.Springs += island.Springs;
					result.Air += island.Air;
					result.Place += island.Place;
					result.Ball = island.End.BodyKinetic;
					result.Net = island.End.ParticleKinetic + island.End.ElasticTotal();
					result.Judged = result.Judged && island.Judged();
					--hitLeft;
				}
				lastBodyEnd = bodyEnd;
			}
#endif
			const auto particles = deform::ParticlesOf(store, net);
			REQUIRE(particles);
			for (const auto &[index, target] : held)
				result.AnchorError = std::max(
					result.AnchorError, std::sqrt((particles->Positions[index] - target).MagnitudeSquared())
				);
		};
		// The net hangs still first, as it does in the bench before a shot.
		for (int k = 0; k < how.Rate / 2; ++k)
			tick();
		const ecs::Entity ball = store.CreateInstance(scene::PartClass());
		REQUIRE(store.SetParent(ball, scene::WorkspaceOf(store)));
		write(ball, "Shape", core::Name("Ball"));
		write(ball, "Size", core::Vector3(1.6f, 1.6f, 1.6f));
		write(ball, "CFrame", core::CFrame(core::Vector3(0, 0, how.From)));
		write(ball, "Anchored", false);
		REQUIRE(physics::SetLinearVelocity(store, ball, core::Vector3(0, 0, -speed)));
		for (int k = 0; k < 2 * how.Rate; ++k) {
			tick();
			result.Depth = std::max(result.Depth, -store.Get<scene::Transform>(ball)->Frame.Position.Z);
			result.Rebound = std::max(result.Rebound, physics::LinearVelocity(store, ball).Z);
			const auto particles = deform::ParticlesOf(store, net);
			float furthest = 0.0f;
			for (const core::Vector3 &p : particles->Positions)
				furthest = std::min(furthest, p.Z);
			result.Through = result.Through || store.Get<scene::Transform>(ball)->Frame.Position.Z < furthest;
			for (const deform::Link &link : deform::LinksOf(store, net))
				if (!link.Torn && link.Kind == deform::LinkKind::Stretch && link.Rest > 0.0f)
					result.Stretch = std::max(
						result.Stretch,
						std::sqrt(
							(particles->Positions[link.B] - particles->Positions[link.A]).MagnitudeSquared()
						) / link.Rest
					);
		}
#if ENGINE_TEST_HOOKS
		if (how.Metered) {
			deform::UnwatchClothEnergy();
			deform::UnwatchClothIslands();
		}
#endif
		return result;
	}
}

// Judged at Bounciness 0, the band's bottom, which is how a catch net is set
// (cloth-remake.md D13). At the group defaults (Damping 0.98) it comes back
// at 15.6% from 15 studs/s under XPBD and 26.7% under VBD at 60 ticks (S9),
// the net's links giving back what the ball stretched them by.
TEST_CASE("ball thrown into an anchored net is caught", SIMS_CASE) {
	// The posts hold the edges, the middle takes the ball's speed, and the
	// ball comes back out slowly if at all (P1 to P3).
	const scene::ClothSolver solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	const int rate = GENERATE(60, 30);
	const float speed = GENERATE(15.0f, 40.0f);
	NetThrow how;
	how.Solver = solver;
	how.Rate = rate;
	how.Bounciness = 0.0f;
	const NetCatch caught = ThrowIntoNet(speed, how);
	INFO(
		"solver " << int(solver) << " at " << rate << " ticks, " << speed << " studs/s: anchor error "
				  << caught.AnchorError << ", depth " << caught.Depth << ", rebound " << caught.Rebound
	);
	CHECK(caught.AnchorError < 0.001f);
	// Past the net's plane, the ball centre goes no further than 2.5 studs:
	// caught, not through.
	CHECK(caught.Depth <= 2.5f);
	CHECK(caught.Rebound <= 0.15f * speed);
}

namespace {
	// Where a brick lies 4 seconds after it was dropped tipped and spinning on a 4 stud
	// sheet held on all four sides, and how fast it still goes. Unless `WHOLE`, it is read
	// as soon as the brick was still for a quarter of a second.
	struct Dropped {
		core::CFrame At;
		float Turning = 0.0f, Moving = 0.0f;
	};
	// Slower than these, in radians and studs a second, a brick lies still.
	constexpr float STILL_TURNING = 0.5f, STILL_MOVING = 0.3f;

	// A Spring sheet is a taut one, StretchStrength 100. `bounciness` is the
	// group's (below 0 unset).
	Dropped DropTippedBrick(
		scene::ClothSolver solver, scene::ClothStretchMode mode, int rate, float bounciness = -1.0f
	) {
		ecs::Store store{"turning"};
		ecs::Scheduler scheduler;
		scene::EnsureClassTree();
		physics::PreparePhysicsWorld(store);
		physics::RegisterPhysicsSystems(scheduler);
		deform::RegisterClothSystem(scheduler, false);
		scene::PrepareGravity(store);
		scene::RegisterGravitySystem(scheduler);
		const ecs::Entity group = engine::deform::test::MakeHeavy(store, scene::ClothGroupClass());
		REQUIRE(store.SetParent(group, scene::WorkspaceOf(store)));
		auto *settings = store.GetMutable<scene::ClothGroup>(group);
		settings->CollisionMode = scene::ClothCollisionMode::Edge;
		settings->PushParts = true;
		settings->Substeps = 12;
		settings->Iterations = 3;
		settings->Thickness = 0.08f;
		settings->Solver = solver;
		settings->Bounciness = bounciness;
		const ecs::Entity sheet = store.CreateInstance(scene::ClothLatticeClass());
		store.SetParent(sheet, group);
		auto *lattice = store.GetMutable<scene::ClothLattice>(sheet);
		lattice->Columns = lattice->Rows = 12;
		lattice->Width = lattice->Height = 4;
		lattice->Origin = core::CFrame(core::Vector3(0, 5, 0)) * core::CFrame::Angles(-1.5707963f, 0, 0);
		if (mode == scene::ClothStretchMode::Spring) {
			auto *tuning = store.GetMutable<scene::ClothLatticeTuning>(sheet);
			tuning->StretchMode = mode;
			tuning->StretchStrength = 100.0f;
		}
		for (const scene::ClothEdge edge :
			 {scene::ClothEdge::Top,
			  scene::ClothEdge::Bottom,
			  scene::ClothEdge::Left,
			  scene::ClothEdge::Right}) {
			const ecs::Entity anchor = store.CreateInstance(scene::ClothAnchorClass());
			store.SetParent(anchor, sheet);
			store.GetMutable<scene::ClothAnchor>(anchor)->Edge = edge;
		}
		const ecs::Entity brick = store.CreateInstance(scene::PartClass());
		REQUIRE(store.SetParent(brick, scene::WorkspaceOf(store)));
		const core::Vector3 size(0.6f, 0.3f, 0.4f);
		const core::CFrame placed =
			core::CFrame(core::Vector3(0, 5.7f, 0)) * core::CFrame::Angles(0.5f, 0.3f, 0.35f);
		REQUIRE(store.SetProperty(brick, core::Name("Size"), &size, sizeof(size)));
		REQUIRE(store.SetProperty(brick, core::Name("CFrame"), &placed, sizeof(placed)));
		const bool anchored = false;
		REQUIRE(store.SetProperty(brick, core::Name("Anchored"), &anchored, sizeof(anchored)));
		REQUIRE(physics::SetAngularVelocity(store, brick, core::Vector3(0, 12, 0)));
		Dropped dropped;
		for (int tick = 0, still = 0; tick < rate * 4 && (WHOLE || still < rate / 4); ++tick) {
			scheduler.Tick(store, 1.0f / float(rate));
			dropped = {
				store.Get<scene::Transform>(brick)->Frame,
				physics::AngularVelocity(store, brick).Magnitude(),
				physics::LinearVelocity(store, brick).Magnitude()
			};
			still = dropped.Turning < STILL_TURNING && dropped.Moving < STILL_MOVING ? still + 1 : 0;
		}
		return dropped;
	}

	// Still, on the sheet near where it fell, and lying on a face within
	// about ten degrees (the sheet under it sags): its broad one, or with
	// `anyFace` whichever it came to rest on.
	void CheckLiesStill(const Dropped &dropped, bool anyFace) {
		const core::CFrame &at = dropped.At;
		const float right = std::abs(at.VectorToWorldSpace(core::Vector3(1, 0, 0)).Y),
					up = std::abs(at.VectorToWorldSpace(core::Vector3(0, 1, 0)).Y),
					back = std::abs(at.VectorToWorldSpace(core::Vector3(0, 0, 1)).Y);
		INFO(
			"upright " << right << " " << up << " " << back << ", turning " << dropped.Turning << ", moving "
					   << dropped.Moving << ", at " << at.Position.X << " " << at.Position.Y << " "
					   << at.Position.Z
		);
		CHECK((anyFace ? std::max({right, up, back}) : up) > 0.98f);
		CHECK(dropped.Turning < STILL_TURNING);
		CHECK(dropped.Moving < STILL_MOVING);
		CHECK(std::abs(at.Position.X) < 1.5f);
		CHECK(std::abs(at.Position.Z) < 1.5f);
		CHECK(at.Position.Y > 4.0f);
		CHECK(at.Position.Y < 5.5f);
	}
}

TEST_CASE("a brick dropped tipped and spinning on a sheet comes to lie flat and still", "[deform]") {
	const scene::ClothSolver solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	INFO((solver == scene::ClothSolver::VBD ? "VBD" : "XPBD"));
	CheckLiesStill(DropTippedBrick(solver, scene::ClothStretchMode::Fixed, 60), false);
}

// The same on a taut Spring sheet, which carries the brick through its
// substeps (cloth-remake.md S12), at 60 ticks and a server's 30. Carried, it
// lands tumbling (its spin grows from 12 to 13.3 at 60 ticks and 14.0 at 30
// as it meets the sheet on a corner) and bounces, so it may come to rest on
// any face: at 30 ticks under XPBD, its 0.6 by 0.3 one. At every
// `Bounciness` a Spring sheet takes (unset, 0, 0.5, 1; S14); unless `WHOLE`, unset under
// XPBD and 1 under VBD.
TEST_CASE("a brick dropped tipped and spinning on a Spring sheet comes to rest still on a face", "[deform]") {
	const std::vector<float> each{-1.0f, 0.0f, 0.5f, 1.0f};
	const auto [solver, rate] = GENERATE(from_range(Steppings()));
	const std::vector<float> one{solver == scene::ClothSolver::VBD ? 1.0f : -1.0f};
	const float bounciness = GENERATE_COPY(from_range(WHOLE ? each : one));
	INFO(
		(solver == scene::ClothSolver::VBD ? "VBD" : "XPBD")
		<< " at " << rate << " ticks, Bounciness " << bounciness
	);
	CheckLiesStill(DropTippedBrick(solver, scene::ClothStretchMode::Spring, rate, bounciness), true);
}

TEST_CASE("sheets that push bricks of their own come out together as each does alone", "[deform]") {
	// Where each sheet's particles and its brick are after the sheets of
	// `places` have stood in one world.
	auto run = [](const std::vector<float> &places) {
		ecs::Store store{"apart"};
		ecs::Scheduler scheduler;
		scene::EnsureClassTree();
		physics::PreparePhysicsWorld(store);
		physics::RegisterPhysicsSystems(scheduler);
		deform::RegisterClothSystem(scheduler, false);
		scene::PrepareGravity(store);
		scene::RegisterGravitySystem(scheduler);
		std::vector<ecs::Entity> sheets, bricks;
		for (const float x : places) {
			const ecs::Entity group = engine::deform::test::MakeHeavy(store, scene::ClothGroupClass());
			REQUIRE(store.SetParent(group, scene::WorkspaceOf(store)));
			store.GetMutable<scene::ClothGroup>(group)->PushParts = true;
			const ecs::Entity sheet = store.CreateInstance(scene::ClothLatticeClass());
			store.SetParent(sheet, group);
			auto *lattice = store.GetMutable<scene::ClothLattice>(sheet);
			lattice->Columns = lattice->Rows = 10;
			lattice->Width = lattice->Height = 4;
			lattice->Origin = core::CFrame(core::Vector3(x, 5, 0)) * core::CFrame::Angles(-1.5707963f, 0, 0);
			for (const scene::ClothEdge edge : {scene::ClothEdge::Left, scene::ClothEdge::Right}) {
				const ecs::Entity anchor = store.CreateInstance(scene::ClothAnchorClass());
				store.SetParent(anchor, sheet);
				store.GetMutable<scene::ClothAnchor>(anchor)->Edge = edge;
			}
			const ecs::Entity brick = store.CreateInstance(scene::PartClass());
			REQUIRE(store.SetParent(brick, scene::WorkspaceOf(store)));
			const core::Vector3 size(0.6f, 0.4f, 0.5f);
			const core::CFrame placed(core::Vector3(x + 0.2f, 5.6f, 0));
			const bool anchored = false;
			REQUIRE(store.SetProperty(brick, core::Name("Size"), &size, sizeof(size)));
			REQUIRE(store.SetProperty(brick, core::Name("CFrame"), &placed, sizeof(placed)));
			REQUIRE(store.SetProperty(brick, core::Name("Anchored"), &anchored, sizeof(anchored)));
			sheets.push_back(sheet);
			bricks.push_back(brick);
		}
		for (int tick = 0; tick < 60; ++tick)
			scheduler.Tick(store, 1.0f / 60.0f);
		std::vector<std::vector<core::Vector3>> ends;
		for (size_t i = 0; i < places.size(); ++i) {
			const auto particles = deform::ParticlesOf(store, sheets[i]);
			std::vector<core::Vector3> &end =
				ends.emplace_back(particles->Positions.begin(), particles->Positions.end());
			end.push_back(store.Get<scene::Transform>(bricks[i])->Frame.Position);
		}
		return ends;
	};
	// The first two within a sweep of one another, the third far off.
	const std::vector<float> places{0.0f, 16.0f, 80.0f};
	const auto together = run(places);
	for (size_t i = 0; i < places.size(); ++i) {
		INFO(i);
		const std::vector<core::Vector3> alone = run({places[i]})[0];
		CHECK(together[i] == alone);
		// The sheet holds its brick up.
		CHECK(alone.back().Y > 2.0f);
	}
}

TEST_CASE("cloth and soft bodies stepped as systems come out as stepped one after the other", "[deform]") {
	// A sheet holding a brick it pushes, and soft balls at `places` along x,
	// stepped by the scheduler or, with `direct`, by hand after it. The cloth's
	// last solve then runs beside the balls only while none can meet the brick,
	// and with `present` the balls are drawn beside it too.
	auto run = [](const std::vector<float> &places, bool direct, bool present) {
		ecs::Store store{"beside"};
		ecs::Scheduler scheduler;
		scene::EnsureClassTree();
		scene::RegisterSceneClasses();
		physics::PreparePhysicsWorld(store);
		physics::RegisterPhysicsSystems(scheduler);
		if (!direct) {
			deform::RegisterClothSystem(scheduler, present);
			deform::RegisterSoftBodySystem(scheduler, present);
		}
		scene::PrepareGravity(store);
		scene::RegisterGravitySystem(scheduler);
		const ecs::Entity group = engine::deform::test::MakeHeavy(store, scene::ClothGroupClass());
		REQUIRE(store.SetParent(group, scene::WorkspaceOf(store)));
		store.GetMutable<scene::ClothGroup>(group)->PushParts = true;
		const ecs::Entity sheet = store.CreateInstance(scene::ClothLatticeClass());
		store.SetParent(sheet, group);
		auto *lattice = store.GetMutable<scene::ClothLattice>(sheet);
		lattice->Columns = lattice->Rows = 10;
		lattice->Width = lattice->Height = 4;
		lattice->Origin = core::CFrame(core::Vector3(0, 5, 0)) * core::CFrame::Angles(-1.5707963f, 0, 0);
		for (const scene::ClothEdge edge : {scene::ClothEdge::Left, scene::ClothEdge::Right}) {
			const ecs::Entity anchor = store.CreateInstance(scene::ClothAnchorClass());
			store.SetParent(anchor, sheet);
			store.GetMutable<scene::ClothAnchor>(anchor)->Edge = edge;
		}
		const ecs::Entity brick = store.CreateInstance(scene::PartClass());
		REQUIRE(store.SetParent(brick, scene::WorkspaceOf(store)));
		const core::Vector3 size(0.6f, 0.4f, 0.5f);
		const core::CFrame placed(core::Vector3(0.2f, 5.6f, 0));
		const bool anchored = false;
		REQUIRE(store.SetProperty(brick, core::Name("Size"), &size, sizeof(size)));
		REQUIRE(store.SetProperty(brick, core::Name("CFrame"), &placed, sizeof(placed)));
		REQUIRE(store.SetProperty(brick, core::Name("Anchored"), &anchored, sizeof(anchored)));
		std::vector<ecs::Entity> balls;
		for (const float x : places) {
			const ecs::Entity part = store.CreateInstance(scene::PartClass());
			REQUIRE(store.SetParent(part, scene::WorkspaceOf(store)));
			store.GetMutable<scene::Transform>(part)->Frame = core::CFrame(core::Vector3(x, 5, 0));
			store.GetMutable<scene::Bounds>(part)->HalfExtent = core::Vector3(1, 1, 1);
			store.GetMutable<scene::Collider>(part)->Trigger = true;
			const ecs::Entity ball = store.CreateInstance(scene::MeshSoftBodyClass());
			REQUIRE(store.SetParent(ball, part));
			store.GetMutable<scene::MeshSoftBody>(ball)->Gravity = core::Vector3(0, -20, 0);
			balls.push_back(ball);
		}
		for (int tick = 0; tick < 60; ++tick) {
			scheduler.Tick(store, 1.0f / 60.0f);
			if (direct) {
				(void)deform::StepCloth(store, 1.0f / 60.0f, present);
				(void)deform::StepSoftBodies(store, 1.0f / 60.0f, present);
			}
		}
		std::vector<core::Vector3> end;
		const auto particles = deform::ParticlesOf(store, sheet);
		REQUIRE(particles);
		end.assign(particles->Positions.begin(), particles->Positions.end());
		end.push_back(store.Get<scene::Transform>(brick)->Frame.Position);
		for (const ecs::Entity ball : balls) {
			const auto vertices = deform::DeformedVertices(store, ball);
			REQUIRE(vertices);
			end.insert(end.end(), vertices->begin(), vertices->end());
			// What it drew: its mesh and the box round it.
			if (!present) continue;
			const auto *mesh = store.Get<scene::EditableMesh>(ball);
			REQUIRE(mesh != nullptr);
			REQUIRE(!mesh->Positions.empty());
			end.insert(end.end(), mesh->Positions.begin(), mesh->Positions.end());
			end.insert(end.end(), mesh->Normals.begin(), mesh->Normals.end());
			end.push_back(store.Get<scene::Transform>(ball)->Frame.Position);
			end.push_back(store.Get<scene::Bounds>(ball)->HalfExtent);
		}
		return end;
	};
	// Balls that remember the brick but cannot reach it, one far off, and
	// one within reach, which has the cloth finished first.
	for (const std::vector<float> &places :
		 {std::vector<float>{9.0f, 60.0f}, std::vector<float>{3.0f, 9.0f}}) {
		for (const bool present : {false, true}) {
			INFO(places.front() << (present ? " drawn" : ""));
			const auto systems = run(places, false, present);
			const auto direct = run(places, true, present);
			CHECK(systems == direct);
			// The sheet holds its brick up.
			CHECK(systems[100].Y > 2.0f);
		}
	}
}

namespace {
	// Where each of a heap's six bricks lay 5 seconds after it was set down,
	// and where it lies 5 seconds later.
	struct Heap {
		std::array<core::Vector3, 6> Lay, At;
		// The fastest brick 5 seconds after the heap was set down.
		float Settled = 0.0f;
	};

	// Six bricks set down on a 6.5 stud sheet held on all four sides. A
	// Spring sheet is a taut one, StretchStrength 100: at the default 10 the
	// heap sags below 3 under VBD and both solvers still bounce it 5 seconds
	// on (S12 status).
	// `bounciness` is the group's (below 0 unset).
	Heap HeapOnTrampoline(
		scene::ClothSolver solver,
		scene::ClothStretchMode mode,
		int rate,
		float bounciness = -1.0f,
		float strength = 100.0f
	) {
		ecs::Store store{"heap"};
		ecs::Scheduler scheduler;
		scene::EnsureClassTree();
		physics::PreparePhysicsWorld(store);
		physics::RegisterPhysicsSystems(scheduler);
		deform::RegisterClothSystem(scheduler, false);
		scene::PrepareGravity(store);
		scene::RegisterGravitySystem(scheduler);
		const ecs::Entity group = engine::deform::test::MakeHeavy(store, scene::ClothGroupClass());
		REQUIRE(store.SetParent(group, scene::WorkspaceOf(store)));
		auto *settings = store.GetMutable<scene::ClothGroup>(group);
		settings->CollisionMode = scene::ClothCollisionMode::Edge;
		settings->PushParts = true;
		settings->Substeps = 12;
		settings->Iterations = 3;
		settings->Thickness = 0.08f;
		settings->Solver = solver;
		settings->Bounciness = bounciness;
		const ecs::Entity sheet = store.CreateInstance(scene::ClothLatticeClass());
		store.SetParent(sheet, group);
		auto *lattice = store.GetMutable<scene::ClothLattice>(sheet);
		lattice->Columns = lattice->Rows = 20;
		lattice->Width = lattice->Height = 6.55f;
		lattice->Elasticity = 0.35f;
		lattice->Origin = core::CFrame(core::Vector3(0, 5, 0)) * core::CFrame::Angles(-1.5707963f, 0, 0);
		if (mode == scene::ClothStretchMode::Spring) {
			auto *tuning = store.GetMutable<scene::ClothLatticeTuning>(sheet);
			tuning->StretchMode = mode;
			tuning->StretchStrength = strength;
		}
		for (const scene::ClothEdge edge :
			 {scene::ClothEdge::Top,
			  scene::ClothEdge::Bottom,
			  scene::ClothEdge::Left,
			  scene::ClothEdge::Right}) {
			const ecs::Entity anchor = store.CreateInstance(scene::ClothAnchorClass());
			store.SetParent(anchor, sheet);
			store.GetMutable<scene::ClothAnchor>(anchor)->Edge = edge;
		}
		std::array<ecs::Entity, 6> bricks;
		for (int tick = 0; tick < rate; ++tick)
			scheduler.Tick(store, 1.0f / float(rate));
		for (int k = 0; k < 6; ++k) {
			const ecs::Entity brick = bricks[size_t(k)] = store.CreateInstance(scene::PartClass());
			REQUIRE(store.SetParent(brick, scene::WorkspaceOf(store)));
			const core::Vector3 size(0.6f, 0.3f, 0.4f);
			const core::CFrame at(core::Vector3(float(k % 3 - 1) * 0.7f, 6.0f, float(k / 3) * 0.6f - 0.3f));
			const bool anchored = false;
			REQUIRE(store.SetProperty(brick, core::Name("Size"), &size, sizeof(size)));
			REQUIRE(store.SetProperty(brick, core::Name("CFrame"), &at, sizeof(at)));
			REQUIRE(store.SetProperty(brick, core::Name("Anchored"), &anchored, sizeof(anchored)));
		}
		for (int tick = 0; tick < rate * 5; ++tick)
			scheduler.Tick(store, 1.0f / float(rate));
		Heap heap;
		for (size_t k = 0; k < 6; ++k) {
			heap.Lay[k] = store.Get<scene::Transform>(bricks[k])->Frame.Position;
			heap.Settled = std::max(
				heap.Settled, std::sqrt(physics::LinearVelocity(store, bricks[k]).MagnitudeSquared())
			);
		}
		for (int tick = 0; tick < rate * 5; ++tick)
			scheduler.Tick(store, 1.0f / float(rate));
		for (size_t k = 0; k < 6; ++k)
			heap.At[k] = store.Get<scene::Transform>(bricks[k])->Frame.Position;
		return heap;
	}

	// Once settled the bricks are held by the sheet's grip: it works a little
	// under them every step, and must not walk them along by it.
	void CheckHeapStays(const Heap &heap) {
		for (size_t k = 0; k < 6; ++k) {
			const core::Vector3 at = heap.At[k];
			const float moved = std::sqrt((at - heap.Lay[k]).MagnitudeSquared());
			INFO("brick " << k + 1 << " at height " << at.Y << ", moved " << moved);
			CHECK(at.Y > 3.0f);
			CHECK(moved < 0.08f);
		}
	}
}

TEST_CASE("a heap at rest on a trampoline stays where it lies", SIMS_CASE) {
	const scene::ClothSolver solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	INFO((solver == scene::ClothSolver::VBD ? "VBD" : "XPBD"));
	CheckHeapStays(HeapOnTrampoline(solver, scene::ClothStretchMode::Fixed, 60));
}

// The same on a taut Spring sheet, which carries the bricks through its
// substeps (cloth-remake.md S12), at 60 ticks and a server's 30, at every
// `Bounciness` a Spring sheet takes (unset, 0, 0.5, 1; S14). At 0 the heap is
// still 5 seconds after it is set down (S19): under XPBD by the contact loss,
// under VBD by its dashpot. Unset, the sheet bounces it at its own rebound
// for longer.
TEST_CASE("a heap at rest on a Spring trampoline stays where it lies", SIMS_CASE) {
	const scene::ClothSolver solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	const int rate = GENERATE(60, 30);
	const float bounciness = GENERATE(-1.0f, 0.0f, 0.5f, 1.0f);
	INFO(
		(solver == scene::ClothSolver::VBD ? "VBD" : "XPBD")
		<< " at " << rate << " ticks, Bounciness " << bounciness
	);
	const Heap heap = HeapOnTrampoline(solver, scene::ClothStretchMode::Spring, rate, bounciness);
	CheckHeapStays(heap);
	INFO("fastest brick 5 seconds on " << heap.Settled);
	if (bounciness == 0.0f) CHECK(heap.Settled < 0.3f);
}

namespace {
	// What `FireAtTrampoline` saw beyond what it checks itself.
	struct Fired {
		// How fast the sheet's fastest particle went, left to itself, before
		// the firing; its links' largest stretch past rest over the run; the
		// heap's fastest brick in its last second.
		float Stirring = 0.0f, Worst = 0.0f, Restless = 0.0f;
		// Bricks that met the sheet falling at 5 studs/s or more, and those it
		// threw back up at a fifth of that or more; bricks that went through.
		int Judged = 0, ThrownBack = 0, Through = 0;
		// Seconds of the firing's ticks, for a probe's step cost.
		double Firing = 0.0;
		// Metered (`test.cloth-energy`), over the firing: the sheet's steps,
		// those the meter could not judge and those of them for a new
		// substep alone. Of the judged steps that took a new substep with
		// the particles scaled to it (`ClothEnergyIsland::Rescaled`), their
		// count, their remainders and the kinetic energy each began with
		// (the sheet's and its bricks') summed, and the most one step's
		// remainder was of its own.
		int Steps = 0, Unjudged = 0, NewSubsteps = 0, Rescaled = 0;
		double RescaledMade = 0.0, RescaledMoving = 0.0, RescaledMost = -INFINITY;
	};

	// ClothBench's trampoline: a 10 stud sheet of 30 by 30 particles held on
	// all four sides, meeting parts with its faces and links, fired at with
	// small bricks from above and around at 10 to 120 studs a second, aimed
	// across the middle 6 studs. Every brick over the sheet stays above it
	// (as the bench counts, 0.3 below the sheet particle nearest across), no
	// link draws out, and a heap set down at the end comes to rest on it. At
	// 60 ticks a second, and at a server's 30, where a brick falls twice as
	// far into the sheet in a tick and the bench once read Brick28 1.07 under
	// it before cloth had met it that tick.
	// A Spring sheet is a taut, strong one, StretchStrength 1000, which under
	// XPBD takes more substeps while a brick moves fast (cloth-remake.md S19).
	// `bounciness` is the group's (below 0 unset).
	Fired FireAtTrampoline(
		scene::ClothSolver solver,
		scene::ClothStretchMode mode,
		int hz,
		float bounciness = -1.0f,
		bool metered = false
	) {
		const bool spring = mode == scene::ClothStretchMode::Spring;
		const int fastest = 120;
		const float dt = 1.0f / float(hz);
		INFO(
			(solver == scene::ClothSolver::VBD ? "VBD" : "XPBD")
			<< " at " << hz << " ticks a second, Bounciness " << bounciness
		);
		ecs::Store store{"trampoline"};
		ecs::Scheduler scheduler;
		scene::EnsureClassTree();
		physics::PreparePhysicsWorld(store);
		physics::RegisterPhysicsSystems(scheduler);
		deform::RegisterClothSystem(scheduler, false);
		scene::PrepareGravity(store);
		scene::RegisterGravitySystem(scheduler);
		auto write = [&](ecs::Entity part, const char *property, const auto &value) {
			REQUIRE(store.SetProperty(part, core::Name(property), &value, sizeof(value)));
		};
		const ecs::Entity floor = store.CreateInstance(scene::PartClass());
		REQUIRE(store.SetParent(floor, scene::WorkspaceOf(store)));
		write(floor, "Size", core::Vector3(40, 1, 40));
		write(floor, "CFrame", core::CFrame(core::Vector3(0, -0.5f, 0)));
		write(floor, "Anchored", true);
		const ecs::Entity group = engine::deform::test::MakeHeavy(store, scene::ClothGroupClass());
		REQUIRE(store.SetParent(group, scene::WorkspaceOf(store)));
		auto *settings = store.GetMutable<scene::ClothGroup>(group);
		settings->CollisionMode = scene::ClothCollisionMode::Edge;
		settings->PushParts = true;
		settings->Substeps = 12;
		settings->Iterations = 3;
		settings->Thickness = 0.08f;
		settings->Solver = solver;
		settings->Bounciness = bounciness;
		const ecs::Entity sheet = store.CreateInstance(scene::ClothLatticeClass());
		store.SetParent(sheet, group);
		auto *lattice = store.GetMutable<scene::ClothLattice>(sheet);
		lattice->Columns = lattice->Rows = 30;
		lattice->Width = lattice->Height = 10;
		lattice->Elasticity = 0.35f;
		lattice->Origin = core::CFrame(core::Vector3(0, 5, 0)) * core::CFrame::Angles(-1.5707963f, 0, 0);
		if (spring) {
			auto *tuning = store.GetMutable<scene::ClothLatticeTuning>(sheet);
			tuning->StretchMode = mode;
			tuning->StretchStrength = 1000.0f;
		}
		for (const scene::ClothEdge edge :
			 {scene::ClothEdge::Top,
			  scene::ClothEdge::Bottom,
			  scene::ClothEdge::Left,
			  scene::ClothEdge::Right}) {
			const ecs::Entity anchor = store.CreateInstance(scene::ClothAnchorClass());
			store.SetParent(anchor, sheet);
			store.GetMutable<scene::ClothAnchor>(anchor)->Edge = edge;
		}
		struct Brick {
			ecs::Entity Part;
			int Number = 0;
			// Whether it has been over the sheet: one that then goes over the rim
			// is out of play, and may roll back under the sheet along the floor.
			bool Over = false;
			// Its downward speed the tick before it first came within 0.6 of the
			// sheet, and the fastest it went up after.
			float Falling = 0.0f, Down = 0.0f, Up = 0.0f;
			bool Caught = false;
			// Ticks running it has been under the sheet.
			int Under = 0;
		};
		std::vector<Brick> bricks;
		int made = 0;
		auto place = [&](const core::Vector3 &at, const core::Vector3 &velocity) {
			const ecs::Entity brick = store.CreateInstance(scene::PartClass());
			REQUIRE(store.SetParent(brick, scene::WorkspaceOf(store)));
			write(brick, "Size", core::Vector3(0.6f, 0.3f, 0.4f));
			write(brick, "CFrame", core::CFrame(at));
			write(brick, "Anchored", false);
			physics::SetLinearVelocity(store, brick, velocity);
			bricks.push_back({brick, ++made});
		};
		auto fire = [&](int k) {
			const float angle = std::fmod(float(k) * 2.39996f, 6.2831853f);
			const float lift = 0.4f + 0.5f * std::fmod(float(k) * 0.618f, 1.0f);
			const core::Vector3 from(
				std::cos(angle) * 12 * (1 - lift), 5 + 12 * lift, std::sin(angle) * 12 * (1 - lift)
			);
			const core::Vector3 aim(
				(std::fmod(float(k) * 0.37f, 1.0f) - 0.5f) * 6,
				5,
				(std::fmod(float(k) * 0.71f, 1.0f) - 0.5f) * 6
			);
			const core::Vector3 d = aim - from;
			const float speed = float(10 + (k * 53) % (fastest - 9));
			place(from, d * (speed / std::sqrt(d.MagnitudeSquared())));
		};
		// Left to itself the sheet hangs at its stretch limit, still.
		for (int tick = 0; tick < hz * 5; ++tick)
			scheduler.Tick(store, dt);
		const std::span<const core::Vector3> before = deform::ParticlesOf(store, sheet)->Positions;
		const std::vector<core::Vector3> hung(before.begin(), before.end());
		scheduler.Tick(store, dt);
		const std::span<const core::Vector3> after = deform::ParticlesOf(store, sheet)->Positions;
		float stirring = 0.0f;
		for (size_t i = 0; i < hung.size(); ++i)
			stirring = std::max(stirring, std::sqrt((after[i] - hung[i]).MagnitudeSquared()) * float(hz));

		// A Spring sheet bounces a heap set down on it at its own rebound,
		// which a lower Bounciness takes out (S19); it is judged after 20
		// seconds.
		const int FIRING = hz * 8, SETTLING = hz * (spring ? 20 : 5), HEAP = 12;
		// The fastest any part of the heap went in the last second.
		float restless = 0.0f;
		int through = 0;
		float worst = 0.0f;
		Fired fired;
		fired.Stirring = stirring;
		// A brick that met the sheet falling at 5 studs/s or more, and whether it
		// was thrown back up at a fifth of that or more.
		auto tally = [&](const Brick &brick) {
			if (!brick.Caught || brick.Down < 5.0f) return;
			++fired.Judged;
			if (brick.Up >= 0.2f * brick.Down) ++fired.ThrownBack;
		};
		const float rest = 10.0f / 29.0f;
#if ENGINE_TEST_HOOKS
		struct Meter {
			bool On;
			explicit Meter(bool on) : On(on) {
				if (On) deform::WatchClothEnergy();
			}
			~Meter() {
				if (On) deform::UnwatchClothEnergy();
			}
		} meter(metered);
#endif
		for (int tick = 0; tick < FIRING + SETTLING; ++tick) {
			// A brick every quarter second, as the bench's heartbeat fires them.
			if (tick < FIRING && float(tick) / float(hz) >= float(made) * 0.25f) fire(made + 1);
			if (tick == FIRING)
				for (int k = 0; k < HEAP; ++k)
					place(
						core::Vector3(
							float(k % 3 - 1) * 0.7f,
							6.0f + float(k / 6) * 0.6f,
							float(k / 3 % 2) * 0.6f - 0.3f
						),
						core::Vector3()
					);
			const auto began = std::chrono::steady_clock::now();
			scheduler.Tick(store, dt);
			if (tick < FIRING)
				fired.Firing +=
					std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
#if ENGINE_TEST_HOOKS
			if (const auto record = metered ? deform::ClothEnergyOf(store) : std::nullopt;
				record && tick < FIRING)
				for (const deform::ClothEnergyIsland &island : record->Islands) {
					++fired.Steps;
					if (!island.Judged()) {
						++fired.Unjudged;
						fired.NewSubsteps += island.Has(deform::ClothEnergyInput::NewSubstep);
						continue;
					}
					if (island.Rescaled == 0) continue;
					const double moving = island.Start.ParticleKinetic + island.Start.BodyKinetic;
					++fired.Rescaled;
					fired.RescaledMade += island.Remainder();
					fired.RescaledMoving += moving;
					if (moving > 0.0)
						fired.RescaledMost = std::max(fired.RescaledMost, island.Remainder() / moving);
				}
#endif
			const auto particles = deform::ParticlesOf(store, sheet);
			if (!particles) continue;
			const std::vector<core::Vector3> p(particles->Positions.begin(), particles->Positions.end());
			std::erase_if(bricks, [&](Brick &brick) {
				const core::Vector3 at = store.Get<scene::Transform>(brick.Part)->Frame.Position;
				if (std::abs(at.X) >= 5 || std::abs(at.Z) >= 5) {
					// A brick leaving over the rim goes out above it; one further
					// down went through the sheet on its way.
					if (brick.Over && at.Y < 4.0f) ++through;
					if (brick.Over) tally(brick);
					return brick.Over;
				}
				float nearest = 1e9f, height = 0.0f;
				for (const core::Vector3 &q : p) {
					const float d = (q.X - at.X) * (q.X - at.X) + (q.Z - at.Z) * (q.Z - at.Z);
					if (d < nearest) nearest = d, height = q.Y;
				}
				brick.Over = true;
				const float vy = physics::LinearVelocity(store, brick.Part).Y;
				if (!brick.Caught && at.Y < height + 0.6f) brick.Caught = true, brick.Down = brick.Falling;
				if (brick.Caught)
					brick.Up = std::max(brick.Up, vy);
				else
					brick.Falling = std::max(0.0f, -vy);
				if (at.Y >= height - 0.3f) {
					brick.Under = 0;
					return false;
				}
				// On the steep wall of a deep dip by the rim the nearest
				// particle may be one up the wall, over a brick lying on it, for
				// a tick (S22); one through the sheet stays under it.
				if (++brick.Under < 2) return false;
				UNSCOPED_INFO("brick " << brick.Number << " under the sheet at tick " << tick);
				++through;
				return true;
			});
			for (int r = 0; r < 30; ++r)
				for (int c = 0; c + 1 < 30; ++c) {
					const auto length = [&](size_t a, size_t b) {
						return std::sqrt((p[a] - p[b]).MagnitudeSquared());
					};
					worst = std::max(worst, length(size_t(r * 30 + c), size_t(r * 30 + c + 1)) / rest - 1.0f);
					worst =
						std::max(worst, length(size_t(c * 30 + r), size_t((c + 1) * 30 + r)) / rest - 1.0f);
				}
			if (tick < FIRING + SETTLING - hz) continue;
			for (const Brick &brick : bricks)
				if (brick.Number > made - HEAP)
					restless = std::max(
						restless, std::sqrt(physics::LinearVelocity(store, brick.Part).MagnitudeSquared())
					);
		}
		for (const Brick &brick : bricks)
			if (brick.Number <= made - HEAP) tally(brick);
		fired.Worst = worst;
		fired.Restless = restless;
		fired.Through = through;
		INFO(
			"largest stretch " << worst << ", heap's fastest " << restless << ", " << fired.ThrownBack
							   << " of " << fired.Judged << " thrown back"
		);
		CHECK(through == 0);
		// The heap lies where it was set down, on the sheet (which sags to it),
		// still.
		CHECK(restless < 0.4f);
		int resting = 0;
		for (const Brick &brick : bricks) {
			if (brick.Number <= made - HEAP) continue;
			const core::Vector3 at = store.Get<scene::Transform>(brick.Part)->Frame.Position;
			INFO("brick " << brick.Number << " at height " << at.Y);
			CHECK(std::abs(at.X) < 4.0f);
			CHECK(std::abs(at.Z) < 4.0f);
			CHECK(at.Y > 3.0f);
			CHECK(at.Y < 6.0f);
			++resting;
		}
		CHECK(resting == HEAP);
		return fired;
	}

	// On a Spring sheet: still before the firing, and every brick that met it
	// falling caught and thrown back by its springs. A `bounciness` under 0.5
	// (unset is under 0) is a deader catch, which may keep a brick, so there
	// only the catching is judged.
	void CheckThrownBack(const Fired &fired, float bounciness = -1.0f) {
		INFO(
			"stirring " << fired.Stirring << ", largest stretch " << fired.Worst << ", heap's fastest "
						<< fired.Restless << ", " << fired.ThrownBack << " of " << fired.Judged
						<< " thrown back"
		);
		CHECK(fired.Stirring < 0.05f);
		CHECK(fired.Judged > 0);
		if (bounciness < 0.0f || bounciness >= 0.5f) CHECK(fired.ThrownBack == fired.Judged);
	}
}

TEST_CASE("bricks fired at a trampoline from all sides never pass through it", SIMS_CASE) {
	const scene::ClothSolver solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	const int hz = GENERATE(60, 30);
	const Fired fired = FireAtTrampoline(solver, scene::ClothStretchMode::Fixed, hz);
	// Left to itself the sheet hangs at its stretch limit, still, and the
	// firing draws out no link.
	CHECK(fired.Stirring < 0.05f);
	CHECK(fired.Worst < 0.05f);
}

// The same on a taut Spring sheet, which carries the bricks through its
// substeps (cloth-remake.md S12): never through, the heap at rest at last,
// and every brick that meets it falling thrown back, at every `Bounciness` a
// Spring sheet takes (unset, 0, 0.5, 1; S14), 0 judged on catching only.
TEST_CASE(
	"bricks fired into a Spring trampoline from all sides never pass through and are thrown back", SIMS_CASE
) {
	const int hz = GENERATE(60, 30);
	const float bounciness = GENERATE(-1.0f, 0.0f, 0.5f, 1.0f);
	const Fired fired =
		FireAtTrampoline(scene::ClothSolver::XPBD, scene::ClothStretchMode::Spring, hz, bounciness, true);
	CheckThrownBack(fired, bounciness);
#if ENGINE_TEST_HOOKS
	// The steps that take more substeps for a fast brick are judged at
	// their own substep (cloth-remake.md S22; 98 to 107 of 480 firing steps
	// at 60 ticks, 67 to 76 of 240 at 30), and P13 holds over them: they
	// make no energy, summed. Unjudged are only the few whose substep
	// changed with no brick in reach to scale it for (2 to 5; before S22,
	// 102 to 112 at 60 ticks and 69 to 81 at 30).
	INFO(
		fired.Unjudged << " of " << fired.Steps << " firing steps unjudged, " << fired.NewSubsteps
					   << " for a new substep; " << fired.Rescaled << " rescaled, made " << fired.RescaledMade
					   << " of " << fired.RescaledMoving << ", one step at most " << fired.RescaledMost
	);
	CHECK(fired.Rescaled > 0);
	CHECK(fired.Unjudged == fired.NewSubsteps);
	CHECK(fired.Unjudged * 20 < fired.Steps);
	CHECK(fired.RescaledMade <= 0.01 * fired.RescaledMoving);
#endif
}

// Expected to fail (cloth-remake.md S13, S19): VBD never lets a brick through
// the Spring sheet at 10 to 120 studs/s, but throws back 28 to 31 of the 31
// or 32 that meet it falling, and 20 seconds after the heap is set down its
// fastest brick goes 0.42 studs/s at 60 ticks unset and 2.0 to 2.7 at
// Bounciness 1.
TEST_CASE(
	"bricks fired into a Spring trampoline under VBD from all sides never pass through and are thrown back",
	SIMS_CASE "[!mayfail]"
) {
	const int hz = GENERATE(60, 30);
	const float bounciness = GENERATE(-1.0f, 0.0f, 0.5f, 1.0f);
	CheckThrownBack(
		FireAtTrampoline(scene::ClothSolver::VBD, scene::ClothStretchMode::Spring, hz, bounciness), bounciness
	);
}

// S19's probe (cloth-remake.md): the Spring trampoline under one solver
// (`MONO_TRAMPOLINE_SOLVER` XPBD or VBD, XPBD by default) at one rate
// (`MONO_TRAMPOLINE_RATE`, 60 by default) and `MONO_TRAMPOLINE_BOUNCINESS`
// when set, then the Spring heap at StretchStrength 10 and 100. Hidden: it
// prints readings; its checks are the kept cases'.
TEST_CASE("trampoline probe: Spring bricks and heaps by solver and rate", "[.][trampoline-probe]") {
	const char *named = std::getenv("MONO_TRAMPOLINE_SOLVER");
	const scene::ClothSolver solver =
		named != nullptr && std::string(named) == "VBD" ? scene::ClothSolver::VBD : scene::ClothSolver::XPBD;
	const char *rated = std::getenv("MONO_TRAMPOLINE_RATE");
	const int hz = rated != nullptr ? std::atoi(rated) : 60;
	const char *bouncy = std::getenv("MONO_TRAMPOLINE_BOUNCINESS");
	const float bounciness = bouncy != nullptr ? float(std::atof(bouncy)) : -1.0f;
	if (std::getenv("MONO_TRAMPOLINE_HEAP_ONLY") == nullptr) {
		const Fired fired = FireAtTrampoline(solver, scene::ClothStretchMode::Spring, hz, bounciness);
		std::printf(
			"| fired | %s | %d | %g | through %d | stretch %.3f | heap %.3f | back %d of %d | step %.0f us "
			"|\n",
			named != nullptr ? named : "XPBD",
			hz,
			double(bounciness),
			fired.Through,
			double(fired.Worst),
			double(fired.Restless),
			fired.ThrownBack,
			fired.Judged,
			fired.Firing / double(hz * 8) * 1e6
		);
		std::fflush(stdout);
	}
	for (const float strength : {10.0f, 100.0f}) {
		const Heap heap = HeapOnTrampoline(solver, scene::ClothStretchMode::Spring, hz, bounciness, strength);
		float moved = 0.0f, lowest = INFINITY;
		for (size_t k = 0; k < 6; ++k) {
			moved = std::max(moved, std::sqrt((heap.At[k] - heap.Lay[k]).MagnitudeSquared()));
			lowest = std::min(lowest, heap.At[k].Y);
		}
		std::printf(
			"| heap | %s | %d | %g | strength %g | fastest at 5 s %.3f | moved %.4f | lowest %.2f |\n",
			named != nullptr ? named : "XPBD",
			hz,
			double(bounciness),
			double(strength),
			double(heap.Settled),
			double(moved),
			double(lowest)
		);
		std::fflush(stdout);
	}
}

TEST_CASE("a device is given cloth only while it offers, and only cloth nothing else needs", "[deform]") {
	Scene world;
	auto *lattice = world.Store.GetMutable<scene::ClothLattice>(world.Lattice);
	lattice->Columns = lattice->Rows = 32;
	const auto given = [&] {
		scene::OfferDeviceCloth(world.Store);
		world.Run(2, true);
		return scene::DeviceClothOf(world.Store).size() == 1;
	};
	world.Run(2, true);
	CHECK(scene::DeviceClothOf(world.Store).empty());
	// A server presents nothing and so hands nothing over.
	scene::OfferDeviceCloth(world.Store);
	world.Run(2, false);
	CHECK(scene::DeviceClothOf(world.Store).empty());
	REQUIRE(given());

	SECTION("a sheet too small to be worth it stays") {
		world.Store.GetMutable<scene::ClothLattice>(world.Lattice)->Rows = 8;
		CHECK_FALSE(given());
	}
	SECTION("cloth that tears stays") {
		world.Store.GetMutable<scene::ClothLattice>(world.Lattice)->TearStretch = 2.0f;
		CHECK_FALSE(given());
	}
	SECTION("cloth that pushes parts stays") {
		world.Store.GetMutable<scene::ClothGroup>(world.Group)->PushParts = true;
		CHECK_FALSE(given());
	}
	SECTION("cloth a script has asked about stays") {
		REQUIRE(deform::ParticlesOf(world.Store, world.Lattice));
		CHECK_FALSE(given());
	}
	SECTION("springs, shown particles and edge contact go, and retuned springs keep their place") {
		scene::ClothLatticeTuning tuning;
		tuning.StretchMode = scene::ClothStretchMode::Spring;
		world.Store.Set(world.Lattice, tuning);
		auto *group = world.Store.GetMutable<scene::ClothGroup>(world.Group);
		group->ShowParticles = true;
		group->CollisionMode = scene::ClothCollisionMode::Edge;
		REQUIRE(given());
		const scene::DeviceClothPart part = scene::DeviceClothOf(world.Store).at(world.Lattice.Id);
		CHECK(part.ParticleRadius == Approx(scene::ClothGroup{}.Thickness));
		// A 32 x 32 lattice has 2 x 31 x 32 stretch links, all tested against shapes.
		CHECK(part.Sheet->Shape->Edges.size() == 2 * 31 * 32);
		const auto &links = part.Sheet->Shape->Links;
		CHECK(std::all_of(links.begin(), links.end(), [&](const scene::DeviceClothLink &link) {
			return link.Damping == tuning.SpringDamping;
		}));
		// A tick that sized nothing sends the same shape.
		REQUIRE(given());
		CHECK(scene::DeviceClothOf(world.Store).at(world.Lattice.Id).Sheet->Shape == part.Sheet->Shape);
		tuning.StretchStrength = 5.0f;
		world.Store.Set(world.Lattice, tuning);
		REQUIRE(given());
		const scene::DeviceClothPart retuned = scene::DeviceClothOf(world.Store).at(world.Lattice.Id);
		CHECK(retuned.Sheet->Build == part.Sheet->Build);
		CHECK(retuned.Sheet->Shape != part.Sheet->Shape);
	}
	SECTION("edge contact with a part that can pass between its particles stays") {
		// Cells 0.65 studs wide: a ball 0.2 across can pass one's middle, and a
		// rod 0.4 across between two particles, which only the CPU's face test
		// holds; a rod 1 across meets them.
		auto *lattice = world.Store.GetMutable<scene::ClothLattice>(world.Lattice);
		lattice->Width = lattice->Height = 20.0f;
		auto *group = world.Store.GetMutable<scene::ClothGroup>(world.Group);
		group->CollideWithParts = true;
		group->CollisionMode = scene::ClothCollisionMode::Edge;
		const ecs::Entity ball = world.Store.CreateInstance(scene::PartClass());
		world.Store.GetMutable<scene::Transform>(ball)->Frame = core::CFrame(core::Vector3(3, 6, 0.3f));
		const auto size = [&](scene::ShapeKind shape, float radius) {
			scene::Collider collider = *world.Store.Get<scene::Collider>(ball);
			collider.Shape = shape;
			collider.Extent = core::Vector3(radius, 4.0f, radius);
			world.Store.Set(ball, collider);
			world.Store.GetMutable<scene::Bounds>(ball)->HalfExtent = collider.Extent;
		};
		size(scene::ShapeKind::Sphere, 0.1f);
		CHECK_FALSE(given());
		size(scene::ShapeKind::Cylinder, 0.2f);
		CHECK_FALSE(given());
		size(scene::ShapeKind::Cylinder, 0.5f);
		CHECK(given());
	}
	SECTION("a lapsed offer leaves the CPU to carry on from what the device said last") {
		const auto sheet = scene::DeviceClothOf(world.Store).at(world.Lattice.Id).Sheet;
		scene::DeviceClothReturn moved{
			.Group = sheet->Group,
			.Build = sheet->Build,
			.Sequence = sheet->Steps.back()->Sequence,
			.Shift = {},
			.Positions = sheet->Shape->Positions,
			.Previous = sheet->Shape->Positions
		};
		for (core::Vector3 &p : moved.Positions)
			p.Z += 0.5f;
		moved.Previous = moved.Positions;
		scene::ReturnDeviceCloth(world.Store, std::move(moved));
		int steps = 0;
		for (; steps < 120 && !scene::DeviceClothOf(world.Store).empty(); ++steps)
			world.Run(1, true);
		CHECK(steps > 10);
		CHECK(steps < 60);
		const auto particles = deform::ParticlesOf(world.Store, world.Lattice);
		REQUIRE(particles);
		// The free lower edge is still out where the device had it.
		CHECK(particles->Positions[16].Z > 0.3f);
	}
}

TEST_CASE("a part a script moves, frees or makes in the heartbeat is met by cloth that tick", "[deform]") {
	// Three flat sheets held on all sides. On one tick the heartbeat, after
	// physics has indexed its colliders, puts an anchored part into the first,
	// a falling one into the second and a new one into the third. Cloth runs
	// after the heartbeat and must push each sheet out of its part that tick.
	ecs::Store store{"heartbeat"};
	ecs::Scheduler scheduler;
	scene::EnsureClassTree();
	physics::PreparePhysicsWorld(store);
	physics::RegisterPhysicsSystems(scheduler);
	deform::RegisterClothSystem(scheduler, false);
	scene::PrepareGravity(store);
	scene::RegisterGravitySystem(scheduler);
	auto write = [&](ecs::Entity part, const char *property, const auto &value) {
		REQUIRE(store.SetProperty(part, core::Name(property), &value, sizeof(value)));
	};
	const core::Vector3 size(1.2f, 0.6f, 1.2f);
	auto part = [&](const core::Vector3 &at, bool anchored) {
		const ecs::Entity made = store.CreateInstance(scene::PartClass());
		REQUIRE(store.SetParent(made, scene::WorkspaceOf(store)));
		write(made, "Size", size);
		write(made, "CFrame", core::CFrame(at));
		write(made, "Anchored", anchored);
		return made;
	};
	std::array<ecs::Entity, 3> sheets{};
	for (size_t k = 0; k < sheets.size(); ++k) {
		const ecs::Entity group = engine::deform::test::MakeHeavy(store, scene::ClothGroupClass());
		REQUIRE(store.SetParent(group, scene::WorkspaceOf(store)));
		store.GetMutable<scene::ClothGroup>(group)->Gravity = core::Vector3();
		sheets[k] = store.CreateInstance(scene::ClothLatticeClass());
		store.SetParent(sheets[k], group);
		auto *lattice = store.GetMutable<scene::ClothLattice>(sheets[k]);
		lattice->Columns = lattice->Rows = 12;
		lattice->Width = lattice->Height = 4;
		lattice->Origin =
			core::CFrame(core::Vector3(20.0f * float(k), 5, 0)) * core::CFrame::Angles(-1.5707963f, 0, 0);
		for (const scene::ClothEdge edge :
			 {scene::ClothEdge::Top,
			  scene::ClothEdge::Bottom,
			  scene::ClothEdge::Left,
			  scene::ClothEdge::Right}) {
			const ecs::Entity anchor = store.CreateInstance(scene::ClothAnchorClass());
			store.SetParent(anchor, sheets[k]);
			store.GetMutable<scene::ClothAnchor>(anchor)->Edge = edge;
		}
	}
	// Far from every sheet until the heartbeat moves them.
	const ecs::Entity still = part(core::Vector3(0, 5, 200), true);
	const ecs::Entity falling = part(core::Vector3(20, 5, 200), false);
	const core::Vector3 middle(0, 5, 0);
	std::array<core::CFrame, 3> placed{};
	std::array<ecs::Entity, 3> parts{still, falling, ecs::NULL_ENTITY};
	constexpr int MOVE = 30;
	int tick = 0;
	scheduler.Add(
		"script-heartbeat",
		ecs::Phase::Simulation,
		[&](ecs::Store &) {
			if (tick != MOVE) return;
			placed = {
				core::CFrame(middle),
				core::CFrame(middle + core::Vector3(20, 0, 0)),
				core::CFrame(middle + core::Vector3(40, 0, 0))
			};
			write(still, "CFrame", placed[0]);
			write(falling, "CFrame", placed[1]);
			parts[2] = part(placed[2].Position, true);
		},
		ecs::SystemOrder{{}, {"physics.simulation"}}
	);
	// How many of a sheet's particles lie inside the box at `frame`.
	auto inside = [&](ecs::Entity sheet, const core::CFrame &frame) {
		const auto particles = deform::ParticlesOf(store, sheet);
		REQUIRE(particles);
		int count = 0;
		for (const core::Vector3 &p : particles->Positions) {
			const core::Vector3 local = frame.PointToObjectSpace(p);
			count += std::abs(local.X) < size.X * 0.5f && std::abs(local.Y) < size.Y * 0.5f &&
					 std::abs(local.Z) < size.Z * 0.5f;
		}
		return count;
	};
	for (; tick <= MOVE; ++tick)
		scheduler.Tick(store, 1.0f / 60.0f);
	for (size_t k = 0; k < sheets.size(); ++k) {
		INFO(k);
		CHECK(inside(sheets[k], placed[k]) == 0);
	}
	// And they stayed met: the parts are not let through on later ticks.
	for (int more = 0; more < 10; ++more)
		scheduler.Tick(store, 1.0f / 60.0f);
	CHECK(inside(sheets[0], store.Get<scene::Transform>(parts[0])->Frame) == 0);
	CHECK(inside(sheets[2], store.Get<scene::Transform>(parts[2])->Frame) == 0);
}

#if ENGINE_TEST_HOOKS
namespace {
	// ClothBench's shared ball (two nets half a stud apart, held on three
	// sides, a free ball dropped on the gap), a net far off with a sheet
	// anchored to it, two sheets reading one DeformColliderGroup, and two
	// sheets an anchored part lies across, stepped at a server's 30 ticks.
	struct IslandWorld {
		ecs::Store Store{"islands"};
		ecs::Scheduler Scheduler;
		ecs::Entity Ball, Still;
		std::array<ecs::Entity, 2> Nets, Read, Crossed;
		ecs::Entity Far, Follower;
		std::array<ecs::Entity, 2> NetSheets;

		IslandWorld() {
			scene::EnsureClassTree();
			physics::PreparePhysicsWorld(Store);
			physics::RegisterPhysicsSystems(Scheduler);
			deform::RegisterClothSystem(Scheduler, false);
			scene::PrepareGravity(Store);
			scene::RegisterGravitySystem(Scheduler);
			for (size_t k = 0; k < 2; ++k) {
				const float side = k == 0 ? -1.0f : 1.0f;
				ecs::Entity sheet;
				Nets[k] = Group(core::Vector3(side * 2.25f, 4, 0), 4, 12, true, sheet);
				NetSheets[k] = sheet;
				for (const scene::ClothEdge edge :
					 {scene::ClothEdge::Top,
					  scene::ClothEdge::Bottom,
					  k == 0 ? scene::ClothEdge::Left : scene::ClothEdge::Right})
					Hold(sheet, edge, ecs::NULL_ENTITY);
			}
			Ball = Part(core::Vector3(0, 6.5f, 0), 1.6f, false);
			Write(Ball, "Shape", core::Name("Ball"));

			ecs::Entity farSheet, followerSheet;
			Far = Group(core::Vector3(60, 4, 0), 4, 8, false, farSheet);
			for (const scene::ClothEdge edge : {scene::ClothEdge::Left, scene::ClothEdge::Right})
				Hold(farSheet, edge, ecs::NULL_ENTITY);
			Follower = Group(core::Vector3(60, 2, 0), 2, 6, false, followerSheet);
			Hold(followerSheet, scene::ClothEdge::Top, farSheet);

			const ecs::Entity holder = Part(core::Vector3(-60, 10, 0), 1, true);
			const ecs::Entity post = Store.CreateInstance(scene::DeformColliderClass());
			Store.GetMutable<scene::DeformCollider>(post)->Group = core::Name("Posts");
			Store.SetParent(post, holder);
			for (size_t k = 0; k < 2; ++k) {
				ecs::Entity sheet;
				Read[k] = Group(core::Vector3(-60.0f - 30.0f * float(k), 4, 0), 4, 6, false, sheet);
				Hold(sheet, scene::ClothEdge::Left, ecs::NULL_ENTITY);
				Store.GetMutable<scene::DeformColliderGroup>(Read[k])->Group = core::Name("Posts");
			}

			for (size_t k = 0; k < 2; ++k) {
				ecs::Entity sheet;
				Crossed[k] = Group(core::Vector3(float(k) * 4.5f, 4, 60), 4, 6, true, sheet);
				Hold(sheet, scene::ClothEdge::Left, ecs::NULL_ENTITY);
				Hold(sheet, scene::ClothEdge::Right, ecs::NULL_ENTITY);
			}
			Still = Part(core::Vector3(2.25f, 4.5f, 60), 1.6f, true);
		}

		template <class T> void Write(ecs::Entity entity, const char *name, const T &value) {
			REQUIRE(Store.SetProperty(entity, core::Name(name), &value, sizeof(value)));
		}

		ecs::Entity Part(const core::Vector3 &at, float size, bool anchored) {
			const ecs::Entity part = Store.CreateInstance(scene::PartClass());
			REQUIRE(Store.SetParent(part, scene::WorkspaceOf(Store)));
			Write(part, "Size", core::Vector3(size, size, size));
			Write(part, "CFrame", core::CFrame(at));
			Write(part, "Anchored", anchored);
			return part;
		}

		// A group of one flat sheet `size` studs square, centred at `at`.
		ecs::Entity Group(const core::Vector3 &at, float size, int cells, bool push, ecs::Entity &sheet) {
			const ecs::Entity group = engine::deform::test::MakeHeavy(Store, scene::ClothGroupClass());
			REQUIRE(Store.SetParent(group, scene::WorkspaceOf(Store)));
			auto *row = Store.GetMutable<scene::ClothGroup>(group);
			row->PushParts = push;
			row->Thickness = 0.05f;
			sheet = Store.CreateInstance(scene::ClothLatticeClass());
			Store.SetParent(sheet, group);
			auto *lattice = Store.GetMutable<scene::ClothLattice>(sheet);
			lattice->Columns = lattice->Rows = cells;
			lattice->Width = lattice->Height = size;
			lattice->Origin = core::CFrame(at) * core::CFrame::Angles(-1.5707963f, 0, 0);
			return group;
		}

		void Hold(ecs::Entity sheet, scene::ClothEdge edge, ecs::Entity target) {
			const ecs::Entity anchor = Store.CreateInstance(scene::ClothAnchorClass());
			Store.SetParent(anchor, sheet);
			auto *row = Store.GetMutable<scene::ClothAnchor>(anchor);
			row->Edge = edge;
			row->Target = target;
		}

		deform::ClothIslandRecord Tick() {
			Scheduler.Tick(Store, 1.0f / 30.0f);
			const std::optional<deform::ClothIslandRecord> record = deform::ClothIslandsOf(Store);
			REQUIRE(record);
			return *record;
		}

		// The island holding `group`.
		static const deform::ClothIsland *
		IslandOf(const deform::ClothIslandRecord &record, ecs::Entity group) {
			for (const deform::ClothIsland &island : record.Islands)
				if (std::ranges::find(island.Groups, group) != island.Groups.end()) return &island;
			return nullptr;
		}
	};

	// The pool at `workers` for one scope (none: the caller alone), and back
	// to what it was after.
	struct PoolOf {
		unsigned Before = parallel::Jobs::WorkerCount();
		explicit PoolOf(std::optional<unsigned> workers) {
			parallel::Jobs::Stop();
			if (workers) parallel::Jobs::Start(*workers);
		}
		~PoolOf() {
			parallel::Jobs::Stop();
			if (Before > 0) parallel::Jobs::Start(Before);
		}
	};

}

TEST_CASE("cloths that may reach one moving part are one island, solved alike on any pool", "[deform]") {
	Watch watch;
	IslandWorld world;
	using Groups = std::vector<ecs::Entity>;
	deform::ClothIslandRecord record = world.Tick();
	// The ball over the gap ties the two nets; the follower steps after the
	// net it hangs from; a shared collider group ties its readers; the
	// anchored part across two sheets ties nothing.
	REQUIRE(record.Islands.size() == 5);
	CHECK(record.Islands[0].Groups == Groups{world.Nets[0], world.Nets[1]});
	CHECK(record.Islands[0].Bodies == Groups{world.Ball});
	CHECK(record.Islands[0].Particles == 2 * 12 * 12);
	CHECK(record.Islands[1].Groups == Groups{world.Far, world.Follower});
	CHECK(record.Islands[1].Bodies.empty());
	CHECK(record.Islands[2].Groups == Groups{world.Read[0], world.Read[1]});
	CHECK(record.Islands[3].Groups == Groups{world.Crossed[0]});
	CHECK(record.Islands[4].Groups == Groups{world.Crossed[1]});

	// Resting on both nets.
	for (int tick = 0; tick < 45; ++tick)
		record = world.Tick();
	const float y = world.Store.Get<scene::Transform>(world.Ball)->Frame.Position.Y;
	CHECK(y > 3.0f);
	CHECK(y < 5.5f);
	CHECK(IslandWorld::IslandOf(record, world.Nets[0]) == IslandWorld::IslandOf(record, world.Nets[1]));

	// Anchored where it lies, the ball ties nothing, and freed it ties them
	// again.
	world.Write(world.Ball, "Anchored", true);
	record = world.Tick();
	CHECK(IslandWorld::IslandOf(record, world.Nets[0])->Groups == Groups{world.Nets[0]});
	CHECK(IslandWorld::IslandOf(record, world.Nets[1])->Bodies.empty());
	world.Write(world.Ball, "Anchored", false);
	record = world.Tick();
	CHECK(IslandWorld::IslandOf(record, world.Nets[0])->Groups == Groups{world.Nets[0], world.Nets[1]});

	// Taken far off, it is still swept from where it was the tick it went,
	// and the nets part the tick after.
	world.Write(world.Ball, "CFrame", core::CFrame(core::Vector3(0, 6.5f, 200)));
	record = world.Tick();
	CHECK(IslandWorld::IslandOf(record, world.Nets[0])->Groups.size() == 2);
	record = world.Tick();
	CHECK(IslandWorld::IslandOf(record, world.Nets[0])->Groups == Groups{world.Nets[0]});
	CHECK(IslandWorld::IslandOf(record, world.Nets[1])->Groups == Groups{world.Nets[1]});
	CHECK(record.Islands.size() == 6);

	// The same world after 60 ticks, whatever the pool: the caller alone,
	// one worker, three, and every core but the caller's.
	auto hash = [](std::optional<unsigned> workers) {
		PoolOf pool(workers);
		IslandWorld again;
		deform::ClothIslandRecord last;
		for (int tick = 0; tick < 60; ++tick)
			last = again.Tick();
		// The ball came to rest in the nets, so they stayed one island.
		CHECK(IslandWorld::IslandOf(last, again.Nets[0])->Bodies == std::vector<ecs::Entity>{again.Ball});
		return last.Hash;
	};
	const uint64_t alone = hash(std::nullopt);
	CHECK(hash(3u) == alone);
	if (WHOLE) {
		CHECK(hash(1u) == alone);
		CHECK(hash(0u) == alone);
	}

	// With the nets tearing under the ball, which slits them, and a particle
	// of the first dragged far off its middle, which frees a scrap: the same
	// pieces and the same state whatever the pool.
	auto torn = [](std::optional<unsigned> workers) {
		PoolOf pool(workers);
		IslandWorld again;
		for (const ecs::Entity sheet : again.NetSheets)
			again.Store.GetMutable<scene::ClothLattice>(sheet)->TearStretch = 1.1f;
		deform::ClothIslandRecord last;
		size_t finds = 0;
		for (int tick = 0; tick < 60; ++tick) {
			if (tick == 30) {
				REQUIRE(deform::Pin(again.Store, again.NetSheets[0], 3, 6, true));
				REQUIRE(deform::Place(again.Store, again.NetSheets[0], 3, 6, core::Vector3(-2, -10, 0)));
			}
			last = again.Tick();
			finds += last.PieceFinds;
		}
		const deform::ClothIsland *nets = IslandWorld::IslandOf(last, again.Nets[0]);
		INFO(finds << " finds, " << (nets ? nets->Pieces : 0) << " pieces in the first net's island");
		CHECK(deform::TornLinks(again.Store, again.NetSheets[0]) > 0);
		CHECK(deform::TornLinks(again.Store, again.NetSheets[1]) > 0);
		REQUIRE(nets != nullptr);
		CHECK(nets->Pieces > nets->Groups.size());
		return std::pair(last.Hash, last.PieceHash);
	};
	const std::pair<uint64_t, uint64_t> tornAlone = torn(std::nullopt);
	CHECK(torn(0u) == tornAlone);
	if (WHOLE) {
		CHECK(torn(1u) == tornAlone);
		CHECK(torn(3u) == tornAlone);
	}
}
namespace {
	// The most the steps of a closed island may make, summed from its start,
	// as a share of the scene's energy above rest: four times the largest
	// remainder of a step on the held sheet left closed at rest (4.6e-5
	// under VBD, 1.5e-8 under XPBD; cloth-remake.md S9).
	constexpr double CLOSED_GROWTH = 2e-4;
	// The same for the dropped ball's case, against the ball's drop: four
	// times the most the settled catch net's steps summed to closed with no
	// ball in it (0.0039 under XPBD, 3.6e-4 under VBD), where the ball's
	// case peaks too, before the ball arrives.
	constexpr double NET_GROWTH = 0.016;

	struct EnergyWatch {
		EnergyWatch() {
			deform::WatchClothEnergy();
		}
		~EnergyWatch() {
			deform::UnwatchClothEnergy();
		}
	};

	// What a run's judged steps made of the energy, each as a share of the
	// energy the scene started with above rest.
	struct EnergyTally {
		size_t Steps = 0, Judged = 0;
		// Their remainders summed so far, the most that sum reached, and the
		// largest one step's.
		double Made = 0.0, MostMade = -INFINITY, MostStep = -INFINITY;
		uint32_t Uncounted = 0;

		void Add(const deform::ClothEnergyIsland &island, double scale) {
			++Steps;
			Uncounted |= island.Uncounted;
			if (!island.Judged()) return;
			++Judged;
			const double made = island.Remainder() / scale;
			Made += made;
			MostMade = std::max(MostMade, Made);
			MostStep = std::max(MostStep, made);
		}
	};

	// A sheet of 16 by 16 particles, 4 studs square, laid flat 10 studs up
	// and held by its top edge where it was built, stepped with physics and
	// gravity: closed once `Damping` is 1 and `WindDrag` 0. With `ball`, a
	// free ball of 0.8 studs is let go just over its middle and the sheet
	// pushes it.
	struct HeldSheet {
		ecs::Store Store{"energy"};
		ecs::Scheduler Scheduler;
		ecs::Entity Group, Sheet, Ball;

		HeldSheet(scene::ClothSolver solver, float elasticity, bool ball = false) {
			scene::EnsureClassTree();
			physics::PreparePhysicsWorld(Store);
			physics::RegisterPhysicsSystems(Scheduler);
			deform::RegisterClothSystem(Scheduler, false);
			scene::PrepareGravity(Store);
			scene::RegisterGravitySystem(Scheduler);
			Group = engine::deform::test::MakeHeavy(Store, scene::ClothGroupClass());
			REQUIRE(Store.SetParent(Group, scene::WorkspaceOf(Store)));
			auto *row = Store.GetMutable<scene::ClothGroup>(Group);
			row->Damping = 1.0f;
			row->WindDrag = 0.0f;
			row->CollideWithParts = ball;
			row->PushParts = ball;
			row->Solver = solver;
			Sheet = Store.CreateInstance(scene::ClothLatticeClass());
			Store.SetParent(Sheet, Group);
			auto *lattice = Store.GetMutable<scene::ClothLattice>(Sheet);
			lattice->Columns = lattice->Rows = 16;
			lattice->Width = lattice->Height = 4;
			lattice->Elasticity = elasticity;
			lattice->Origin = core::CFrame(core::Vector3(0, 10, 0)) * core::CFrame::Angles(-1.5707963f, 0, 0);
			const ecs::Entity anchor = Store.CreateInstance(scene::ClothAnchorClass());
			Store.SetParent(anchor, Sheet);
			Store.GetMutable<scene::ClothAnchor>(anchor)->Edge = scene::ClothEdge::Top;
			if (!ball) return;
			Ball = Store.CreateInstance(scene::PartClass());
			REQUIRE(Store.SetParent(Ball, scene::WorkspaceOf(Store)));
			auto write = [&](const char *property, const auto &value) {
				REQUIRE(Store.SetProperty(Ball, core::Name(property), &value, sizeof(value)));
			};
			write("Shape", core::Name("Ball"));
			write("Size", core::Vector3(0.8f, 0.8f, 0.8f));
			write("CFrame", core::CFrame(core::Vector3(0, 10.6f, 0)));
			write("Anchored", false);
		}

		void Tick(int rate) {
			Scheduler.Tick(Store, 1.0f / float(rate));
		}

		// Makes the sheet ClothBench's catch net (`ThrowIntoNet`'s) laid flat
		// at y = 0 and held where it was built by its left, right and top
		// edges, pushing the parts it meets; lets it settle for a second, as
		// released flat its sag is energy above rest; then closes it again.
		void MakeNet(int rate) {
			auto *row = Store.GetMutable<scene::ClothGroup>(Group);
			row->CollisionMode = scene::ClothCollisionMode::Edge;
			row->CollideWithParts = row->PushParts = true;
			row->Substeps = 12;
			row->Iterations = 4;
			row->Damping = 0.01f;
			auto *lattice = Store.GetMutable<scene::ClothLattice>(Sheet);
			lattice->Columns = 32;
			lattice->Rows = 24;
			lattice->Width = 8;
			lattice->Height = 6;
			lattice->Rigidity = 0.02f;
			lattice->Origin = core::CFrame::Angles(-1.5707963f, 0, 0);
			for (const scene::ClothEdge edge : {scene::ClothEdge::Left, scene::ClothEdge::Right}) {
				const ecs::Entity anchor = Store.CreateInstance(scene::ClothAnchorClass());
				Store.SetParent(anchor, Sheet);
				Store.GetMutable<scene::ClothAnchor>(anchor)->Edge = edge;
			}
			for (int tick = 0; tick < rate; ++tick)
				Tick(rate);
			Store.GetMutable<scene::ClothGroup>(Group)->Damping = 1.0f;
		}

		// A free ball of 1.6 studs at `at`.
		ecs::Entity NetBall(const core::Vector3 &at) {
			const ecs::Entity ball = Store.CreateInstance(scene::PartClass());
			REQUIRE(Store.SetParent(ball, scene::WorkspaceOf(Store)));
			auto write = [&](const char *property, const auto &value) {
				REQUIRE(Store.SetProperty(ball, core::Name(property), &value, sizeof(value)));
			};
			write("Shape", core::Name("Ball"));
			write("Size", core::Vector3(1.6f, 1.6f, 1.6f));
			write("CFrame", core::CFrame(at));
			write("Anchored", false);
			return ball;
		}

		double MassOf(ecs::Entity part) const {
			return double(scene::MassOf(
				*Store.Get<scene::Collider>(part),
				*Store.Get<scene::RigidBody>(part),
				Store.Get<scene::PhysicsProperties>(part),
				scene::ColliderShapes(Store),
				part
			));
		}

		// Its potential above where it hangs: its centre falls half its 4
		// studs at 196.2 with a mass of 1.
		static constexpr double SCALE = 1.0 * 196.2 * 2.0;
	};
}

TEST_CASE("the cloth energy meter changes no bit", "[deform]") {
	// A sheet that catches a ball, metered or not, leaves the same bits
	// every step: its particles, the ball's frame and speeds.
	const auto stepping = GENERATE(from_range(Steppings()));
	const scene::ClothSolver solver = stepping.Solver;
	const int rate = stepping.Rate;
	INFO("solver " << int(solver) << " at " << rate << " ticks");
	auto hashes = [&](bool metered) {
		Watch islands;
		std::optional<EnergyWatch> energy;
		if (metered) energy.emplace();
		HeldSheet sheet(solver, 0.1f, true);
		std::vector<uint64_t> each;
		bool met = false;
		for (int tick = 0; tick < rate; ++tick) {
			sheet.Tick(rate);
			const std::optional<deform::ClothIslandRecord> record = deform::ClothIslandsOf(sheet.Store);
			REQUIRE(record);
			each.push_back(record->Hash);
			if (!metered) continue;
			const std::optional<deform::ClothEnergyRecord> reading = deform::ClothEnergyOf(sheet.Store);
			REQUIRE(reading);
			REQUIRE(reading->Islands.size() == 1);
			const deform::ClothEnergyIsland &island = reading->Islands[0];
			CHECK(island.Bodies == std::vector<ecs::Entity>{sheet.Ball});
			CHECK(island.Measured(deform::ClothEnergyTerm::Bodies));
			CHECK(island.Measured(deform::ClothEnergyTerm::BodyHeights));
			met = met || island.End.BodyKinetic != island.Start.BodyKinetic;
		}
		// The sheet pushed the ball, which the meter saw.
		if (metered) CHECK(met);
		return each;
	};
	CHECK(hashes(true) == hashes(false));
}

TEST_CASE("a ClothGroup's Bounciness below 0 leaves its Damping as typed", "[deform]") {
	const scene::ClothSolver solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	INFO("solver " << int(solver));
	// A held sheet catching a ball for half a second at `rate` ticks (a third of one unless
	// `WHOLE`), its group's Damping typed or Bounciness written as a script would: the hash
	// every tick.
	auto hashes = [&](float damping, std::optional<float> bounciness, int rate = 60) {
		Watch islands;
		HeldSheet sheet(solver, 0.1f, true);
		sheet.Store.GetMutable<scene::ClothGroup>(sheet.Group)->Damping = damping;
		if (bounciness)
			REQUIRE(
				sheet.Store.SetProperty(sheet.Group, core::Name("Bounciness"), &*bounciness, sizeof(float))
			);
		std::vector<uint64_t> each;
		for (int tick = 0; tick < rate / (WHOLE ? 2 : 3); ++tick) {
			sheet.Tick(rate);
			each.push_back(deform::ClothIslandsOf(sheet.Store)->Hash);
		}
		return each;
	};
	// Unset, by default or by any value below 0, steps the bits of Damping.
	const std::vector<uint64_t> typed = hashes(0.5f, std::nullopt);
	CHECK(hashes(0.5f, -1.0f) == typed);
	CHECK(hashes(0.5f, -0.25f) == typed);
	CHECK(hashes(0.5f, 0.2f) != typed);
	CHECK(hashes(0.5f, -1.0f, 30) == hashes(0.5f, std::nullopt, 30));
	// A sweep cell's own rebound steps as its Damping typed, at the step's
	// rate: 0.01 came back at 0.136 under XPBD and 0.235 under VBD at 60
	// ticks, 0.111 and 0.200 at 30.
	const bool vbd = solver == scene::ClothSolver::VBD;
	CHECK(hashes(0.5f, vbd ? 0.235f : 0.136f) == hashes(0.01f, std::nullopt));
	CHECK(hashes(0.5f, vbd ? 0.200f : 0.111f, 30) == hashes(0.01f, std::nullopt, 30));

	// Script writes are held to -1 to 1, and a NaN is refused.
	HeldSheet sheet(solver, 0.1f);
	auto write = [&](float value) {
		return sheet.Store.SetProperty(sheet.Group, core::Name("Bounciness"), &value, sizeof(value));
	};
	auto read = [&] { return sheet.Store.Get<scene::ClothGroup>(sheet.Group)->Bounciness; };
	CHECK(read() == -1.0f);
	REQUIRE(write(5.0f));
	CHECK(read() == 1.0f);
	REQUIRE(write(-7.0f));
	CHECK(read() == -1.0f);
	CHECK_FALSE(write(std::numeric_limits<float>::quiet_NaN()));
	CHECK(read() == -1.0f);
}

TEST_CASE("a ClothGroup's Bounciness is how fast a ball thrown into its net comes back", SIMS_CASE) {
	// cloth-remake.md P11 at 60 and 30 ticks: at 15 studs/s the ball comes
	// back within 0.03 of Bounciness held to the band Damping reaches at that
	// rate, the sweep's ends (S10, S15); a higher Bounciness never brings it
	// back slower at 15 or 40; and it is caught, not through (P2). Under
	// XPBD 0.15 is where one table for both rates was furthest off (0.116 at
	// 30 ticks). The rebound from 40 wobbles by up to 0.008 between nearby
	// Damping cells, so the settings judged stay apart: under VBD at 30 ticks
	// the middle is 0.1475, which came back from 40 at 0.0677 and 0.15 at
	// 0.0667 (S15).
	const scene::ClothSolver solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	const int rate = GENERATE(60, 30);
	const bool vbd = solver == scene::ClothSolver::VBD;
	const float low = rate == 30 ? (vbd ? 0.075f : 0.026f) : (vbd ? 0.083f : 0.033f),
				high = rate == 30 ? (vbd ? 0.220f : 0.149f) : (vbd ? 0.269f : 0.172f);
	std::vector<float> settings{0.0f, (low + high) / 2.0f, 1.0f};
	if (!vbd) settings.push_back(0.15f);
	std::sort(settings.begin(), settings.end());
	float last = 0.0f, lastFast = 0.0f;
	for (const float bounciness : settings) {
		NetThrow how;
		how.Solver = solver;
		how.Rate = rate;
		how.Bounciness = bounciness;
		const NetCatch slow = ThrowIntoNet(15.0f, how), fast = ThrowIntoNet(40.0f, how);
		const float rebound = slow.Rebound / 15.0f, reboundFast = fast.Rebound / 40.0f;
		INFO(
			"solver " << int(solver) << " at " << rate << " ticks, Bounciness " << bounciness << ": back at "
					  << rebound << " from 15, " << reboundFast << " from 40, depth " << slow.Depth << " and "
					  << fast.Depth
		);
		CHECK(std::abs(rebound - std::clamp(bounciness, low, high)) <= 0.03f);
		CHECK(rebound >= last);
		CHECK(reboundFast >= lastFast);
		CHECK(slow.Depth <= 2.5f);
		CHECK(fast.Depth <= 2.5f);
		last = rebound;
		lastFast = reboundFast;
	}
}

TEST_CASE("a closed cloth step makes no energy", SIMS_CASE) {
	const scene::ClothSolver solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	const int rate = GENERATE(60, 30);
	INFO("solver " << int(solver) << " at " << rate << " ticks");

	// Released from flat, the held sheet swings for 600 ticks with nothing
	// to slow it.
	EnergyWatch watch;
	HeldSheet sheet(solver, 0.1f);
	EnergyTally tally;
	for (int tick = 0; tick < 600; ++tick) {
		sheet.Tick(rate);
		const std::optional<deform::ClothEnergyRecord> record = deform::ClothEnergyOf(sheet.Store);
		REQUIRE(record);
		REQUIRE(record->Islands.size() == 1);
		const deform::ClothEnergyIsland &island = record->Islands[0];
		CHECK(island.Groups == std::vector<ecs::Entity>{sheet.Group});
		if (tick == 0) CHECK(island.Has(deform::ClothEnergyInput::Rebuilt));
		tally.Add(island, HeldSheet::SCALE);
	}
	INFO(
		"made at most " << tally.MostMade << " summed, " << tally.MostStep << " a step; uncounted "
						<< tally.Uncounted
	);
	// Only the step that built it is not judged, and what its steps make
	// never sums to more than float noise.
	CHECK(tally.Judged == 599);
	CHECK(tally.MostMade <= CLOSED_GROWTH);
}

TEST_CASE("a ball dropped into a closed net makes no energy", SIMS_CASE) {
	// A free ball of 1.6 studs let go 2.4 studs over the middle of the
	// settled, closed catch net.
	const scene::ClothSolver solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	const int rate = GENERATE(60, 30);
	INFO("solver " << int(solver) << " at " << rate << " ticks");
	EnergyWatch watch;
	HeldSheet world(solver, 0.15f);
	world.MakeNet(rate);
	const ecs::Entity ball = world.NetBall(core::Vector3(0, 2.4f, 0));
	// Its fall onto the net's plane, which is what the scene has above rest.
	const double scale = world.MassOf(ball) * 9.81 * 2.4;
	// Five seconds.
	const int ticks = 5 * rate;
	EnergyTally tally;
	int peak = 0;
	for (int tick = 0; tick < ticks; ++tick) {
		world.Tick(rate);
		const std::optional<deform::ClothEnergyRecord> record = deform::ClothEnergyOf(world.Store);
		REQUIRE(record);
		REQUIRE(record->Islands.size() == 1);
		CHECK(record->Islands[0].Bodies == std::vector<ecs::Entity>{ball});
		const double before = tally.MostMade;
		tally.Add(record->Islands[0], scale);
		if (tally.MostMade > before) peak = tick;
	}
	INFO(
		"made at most " << tally.MostMade << " summed, " << tally.MostStep << " a step; uncounted "
						<< tally.Uncounted << ", the most at tick " << peak << "; ball at "
						<< world.Store.Get<scene::Transform>(ball)->Frame.Position.Y
	);
	// The ball lies in the net.
	CHECK(world.Store.Get<scene::Transform>(ball)->Frame.Position.Y > -3.0f);
	CHECK(tally.Judged == size_t(ticks));
	CHECK(tally.MostMade <= NET_GROWTH);
}

namespace {
	// cloth-remake.md P14's sheet: a Spring lattice of `ThrowIntoNet`'s size
	// held on all four sides, StretchStrength 1, as heavy as the ball, nothing
	// to slow it, no weight and no floor, metered.
	NetThrow FlingSheet(scene::ClothSolver solver, int rate) {
		NetThrow how;
		how.Solver = solver;
		how.Rate = rate;
		how.Closed = true;
		how.Metered = true;
		how.Weightless = true;
		how.Floor = false;
		how.HeldBelow = true;
		how.Mode = scene::ClothStretchMode::Spring;
		how.StretchStrength = 1.0f;
		how.SpringDamping = 0.0f;
		how.NetMass = 1.0f;
		// Far enough that its first tick, before the cloth sweeps it, ends
		// clear of the sheet at 40 studs/s and 30 ticks: a ball made inside
		// the cloth is placed out of it and the cloth pushed away for nothing.
		how.From = 3.2f;
		return how;
	}

	// P14 and P13 on one solver at 60 and 30 ticks. P13 (`energy`): no hit
	// makes energy, on P14's sheet or on the catch net at its default
	// material, and the ball never gets past the sheet's furthest particle
	// while its edges hold within 0.001. P14 (`rebound`): a ball thrown at the
	// sheet at 15 and 40 studs/s comes back at 0.7 of its speed or more,
	// stretching it to twice its rest or more at 15.
	void CheckFling(scene::ClothSolver solver, bool energy, bool rebound) {
		for (const int rate : {60, 30})
			for (const float speed : {15.0f, 40.0f}) {
				const NetCatch flung = ThrowIntoNet(speed, FlingSheet(solver, rate));
				INFO(
					"solver " << int(solver) << " at " << rate << " ticks, " << speed << " studs/s: back at "
							  << flung.Rebound / speed << ", stretch " << flung.Stretch << ", depth "
							  << flung.Depth << (flung.Through ? ", through" : "") << ", anchors "
							  << flung.AnchorError << ", made " << flung.Remainder / flung.Entry
							  << " (before the hit " << flung.Before / flung.Entry << ") of the entry"
				);
				if (rebound) {
					CHECK(flung.Rebound >= 0.7f * speed);
					if (speed < 20.0f) CHECK(flung.Stretch >= 2.0f);
				}
				if (!energy) continue;
				CHECK_FALSE(flung.Through);
				CHECK(flung.AnchorError < 0.001f);
				CHECK(flung.Judged);
				CHECK(flung.Remainder + flung.Before <= 0.01 * flung.Entry);
				NetThrow net;
				net.Solver = solver;
				net.Rate = rate;
				net.Metered = true;
				net.From = 3.2f;
				const NetCatch caught = ThrowIntoNet(speed, net);
				INFO(
					"the catch net made " << caught.Remainder / caught.Entry << " ("
										  << caught.Before / caught.Entry << ")"
				);
				CHECK(caught.Judged);
				CHECK(caught.Remainder + caught.Before <= 0.01 * caught.Entry);
			}
	}
}

TEST_CASE("a ball thrown into an elastic sheet comes back as its material says", SIMS_CASE) {
	CheckFling(scene::ClothSolver::XPBD, true, true);
}

TEST_CASE("a ball thrown into an elastic sheet makes no energy under VBD", SIMS_CASE) {
	CheckFling(scene::ClothSolver::VBD, true, false);
}

// P14 and what P15 is on one solver (cloth-remake.md S14, S19): P14's sheet
// at Bounciness 0, 0.25, 0.5, 0.75 and 1, at 60 and 30 ticks, a ball thrown
// at 15 and 40 studs/s. Bounciness 1 brings it back at 0.7 of its speed or
// more, stretching the sheet to twice its rest or more at 15; a higher
// Bounciness never slower; and at 15 within 0.03 of Bounciness held to what
// the sheet takes: under XPBD its contact loss, from 0 (P15, 0.05 or less at
// both speeds) to its own rebound; under VBD its dashpot, `SPRING_FLOOR`
// (0.5) to its own rebound. Every throw is held with its edges within 0.001
// and makes no energy (P13).
namespace {
	void CheckSpringBounciness(scene::ClothSolver solver) {
		const bool vbd = solver == scene::ClothSolver::VBD;
		const float low = vbd ? 0.5f : 0.0f, high = vbd ? 0.708f : 0.843f;
		for (const int rate : {60, 30})
			for (const float speed : {15.0f, 40.0f}) {
				float last = 0.0f;
				for (const float bounciness : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
					NetThrow how = FlingSheet(solver, rate);
					how.Bounciness = bounciness;
					const NetCatch flung = ThrowIntoNet(speed, how);
					const float rebound = flung.Rebound / speed;
					INFO(
						"solver " << int(solver) << " at " << rate << " ticks, " << speed
								  << " studs/s, Bounciness " << bounciness << ": back at " << rebound
								  << ", stretch " << flung.Stretch << ", depth " << flung.Depth
								  << (flung.Through ? ", through" : "") << ", anchors " << flung.AnchorError
								  << ", made " << (flung.Remainder + flung.Before) / flung.Entry
								  << " of the entry"
					);
					if (bounciness == 1.0f) {
						CHECK(rebound >= 0.7f);
						if (speed < 20.0f) CHECK(flung.Stretch >= 2.0f);
					}
					if (bounciness == 0.0f && !vbd) CHECK(rebound <= 0.05f);
					if (speed < 20.0f) CHECK(std::abs(rebound - std::clamp(bounciness, low, high)) <= 0.03f);
					CHECK(rebound >= last);
					CHECK_FALSE(flung.Through);
					CHECK(flung.AnchorError < 0.001f);
					CHECK(flung.Judged);
					CHECK(flung.Remainder + flung.Before <= 0.01 * flung.Entry);
					last = rebound;
				}
			}
	}
}

TEST_CASE("a Spring sheet's Bounciness is how fast a ball thrown into it comes back under XPBD", SIMS_CASE) {
	CheckSpringBounciness(scene::ClothSolver::XPBD);
}

// Unset, VBD brings the ball back at 0.66 of its speed (S13); its P14 is
// kept at Bounciness 1, which steps an elastic VBD sheet at 1.5 times its
// substeps (S14).
TEST_CASE("a Spring sheet's Bounciness is how fast a ball thrown into it comes back under VBD", SIMS_CASE) {
	CheckSpringBounciness(scene::ClothSolver::VBD);
}

// S13's probe (cloth-remake.md): the fling case's P14 sheet under one solver
// (`MONO_FLING_SOLVER` XPBD or VBD, VBD by default), at `MONO_FLING_SUBSTEPS`
// substeps and `MONO_FLING_BOUNCINESS` when set, a row a tick rate and speed.
// Hidden: it prints and judges nothing.
TEST_CASE("fling probe: P14's sheet by tick rate and speed", "[.][fling-probe]") {
	const char *named = std::getenv("MONO_FLING_SOLVER");
	const scene::ClothSolver solver =
		named != nullptr && std::string(named) == "XPBD" ? scene::ClothSolver::XPBD : scene::ClothSolver::VBD;
	const char *substeps = std::getenv("MONO_FLING_SUBSTEPS");
	for (const int rate : {60, 30})
		for (const float speed : {15.0f, 40.0f}) {
			NetThrow how = FlingSheet(solver, rate);
			if (substeps != nullptr) how.Substeps = std::atoi(substeps);
			if (const char *bounciness = std::getenv("MONO_FLING_BOUNCINESS"))
				how.Bounciness = float(std::atof(bounciness));
			const NetCatch flung = ThrowIntoNet(speed, how);
			std::printf(
				"| %d | %g | back %.3f | stretch %.2f | depth %.2f | %s | anchors %.1e | R %+.3f (before "
				"%+.3f) |%s\n",
				rate,
				double(speed),
				double(flung.Rebound / speed),
				double(flung.Stretch),
				double(flung.Depth),
				flung.Through ? "through" : "held",
				double(flung.AnchorError),
				(flung.Remainder + flung.Before) / flung.Entry,
				flung.Before / flung.Entry,
				flung.Judged ? "" : " not judged |"
			);
			std::fflush(stdout);
		}
}

// U11's probe (docs/system-plans/cloth-remake.md): the held sheet released
// from flat at Elasticity 0 and 0.1, each kind's stored energy and its largest
// change in a step against the kinetic energy's, and the remainder with the
// soft links' energy and without it, as shares of the sheet's energy above
// rest. Hidden: it prints readings and judges nothing.
TEST_CASE("energy probe: a released sheet's link energy against its motion", "[.][energy-probe]") {
	const scene::ClothSolver solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	const float elasticity = GENERATE(0.0f, 0.1f);
	const int rate = GENERATE(60, 30);
	EnergyWatch watch;
	HeldSheet sheet(solver, elasticity);
	std::array<double, 5> most{}, jump{};
	double kineticMost = 0.0, kineticJump = 0.0, made = -INFINITY, madeRigid = -INFINITY, hardError = 0.0;
	// The most the total ever stood above where it began, and the most it
	// ever rose from its lowest so far.
	double first = NAN, above = -INFINITY, rise = -INFINITY, lowest = INFINITY;
	std::optional<deform::ClothEnergySums> last;
	for (int tick = 0; tick < 600; ++tick) {
		sheet.Tick(rate);
		const deform::ClothEnergyIsland island = deform::ClothEnergyOf(sheet.Store)->Islands[0];
		const deform::ClothEnergySums &end = island.End;
		for (size_t kind = 0; kind < 5; ++kind) {
			most[kind] = std::max(most[kind], end.Elastic[kind]);
			if (last) jump[kind] = std::max(jump[kind], std::abs(end.Elastic[kind] - last->Elastic[kind]));
		}
		kineticMost = std::max(kineticMost, end.ParticleKinetic);
		if (last) kineticJump = std::max(kineticJump, std::abs(end.ParticleKinetic - last->ParticleKinetic));
		last = end;
		if (!island.Judged()) continue;
		if (std::isnan(first)) first = island.Start.Total();
		lowest = std::min(lowest, island.Start.Total());
		above = std::max(above, (island.End.Total() - first) / HeldSheet::SCALE);
		rise = std::max(rise, (island.End.Total() - lowest) / HeldSheet::SCALE);
		if (std::getenv("ENERGY_TRACE") != nullptr && tick < 60)
			std::printf(
				"%d %d %.3f tick %d R %.5f dK %.5f dP %.5f dE %.5f hard %.4f\n",
				int(solver),
				rate,
				double(elasticity),
				tick,
				island.Remainder() / HeldSheet::SCALE,
				(island.End.ParticleKinetic - island.Start.ParticleKinetic) / HeldSheet::SCALE,
				(island.End.ParticlePotential - island.Start.ParticlePotential) / HeldSheet::SCALE,
				(island.End.ElasticTotal() - island.Start.ElasticTotal()) / HeldSheet::SCALE,
				island.HardError
			);
		hardError = std::max(hardError, island.HardError);
		made = std::max(made, island.Remainder() / HeldSheet::SCALE);
		madeRigid = std::max(
			madeRigid,
			(island.Remainder() - (island.End.ElasticTotal() - island.Start.ElasticTotal())) /
				HeldSheet::SCALE
		);
	}
	const double scale = HeldSheet::SCALE;
	WARN(
		"solver " << int(solver) << " elasticity " << elasticity << " at " << rate << ": kinetic most "
				  << kineticMost / scale << " jump " << kineticJump / scale << "; stretch most "
				  << most[0] / scale << " jump " << jump[0] / scale << "; shear most " << most[1] / scale
				  << " jump " << jump[1] / scale << "; bend most " << most[2] / scale << " jump "
				  << jump[2] / scale << "; most made a step " << made << ", without link energy " << madeRigid
				  << "; hard error " << hardError << "; most above the start " << above
				  << ", most risen from the lowest " << rise
	);
}
// The meter's floor: the held sheet settled, then left closed for 600 ticks,
// the largest remainder of a step either way as a share of its energy above
// rest. Hidden: it prints readings and judges nothing.
TEST_CASE("energy probe: cloth at rest", "[.][energy-probe]") {
	// The held sheet settled for 20 s, then closed for 600 ticks, against its
	// energy above rest; and the settled catch net closed for 5 s, as the
	// dropped ball's case begins, against the ball's drop. Each step's
	// largest remainder either way, and the most they summed to.
	const scene::ClothSolver solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	const int rate = GENERATE(60, 30);
	const bool net = GENERATE(false, true);
	EnergyWatch watch;
	HeldSheet world(solver, net ? 0.15f : 0.1f);
	double scale = HeldSheet::SCALE;
	int ticks = 600;
	if (net) {
		world.MakeNet(rate);
		scale = world.MassOf(world.NetBall(core::Vector3(0, 1000, 0))) * 9.81 * 2.4;
		ticks = 5 * rate;
	} else {
		world.Store.GetMutable<scene::ClothGroup>(world.Group)->Damping = 0.01f;
		for (int tick = 0; tick < 1200; ++tick)
			world.Tick(rate);
		world.Store.GetMutable<scene::ClothGroup>(world.Group)->Damping = 1.0f;
	}
	double most = 0.0, kinetic = 0.0, summed = 0.0, mostSummed = -INFINITY;
	for (int tick = 0; tick < ticks; ++tick) {
		world.Tick(rate);
		const deform::ClothEnergyIsland island = deform::ClothEnergyOf(world.Store)->Islands[0];
		REQUIRE(island.Judged());
		REQUIRE(island.Bodies.empty());
		most = std::max(most, std::abs(island.Remainder()) / scale);
		summed += island.Remainder() / scale;
		mostSummed = std::max(mostSummed, summed);
		kinetic = std::max(kinetic, island.End.ParticleKinetic / scale);
	}
	WARN(
		"rest " << (net ? "net" : "sheet") << " solver " << int(solver) << " at " << rate
				<< ": most remainder " << most << ", most summed " << mostSummed << ", most kinetic "
				<< kinetic
	);
}

// The catch case's energy (cloth-remake.md S9, U12 and S11's gate): from the
// step the ball first meets the net to a second after, the ball's entry
// energy, the steps' remainders and counted losses summed, and where the
// energy is at the end, at the default material and closed. Hidden: it prints
// readings and judges nothing.
TEST_CASE("energy probe: where a caught ball's energy goes", "[.][energy-probe]") {
	NetThrow how;
	how.Metered = true;
	how.Solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	how.Closed = GENERATE(false, true);
	how.Rate = GENERATE(60, 30);
	const float speed = GENERATE(15.0f, 40.0f);
	const NetCatch caught = ThrowIntoNet(speed, how);
	const double entry = caught.Entry;
	WARN(
		"catch solver " << int(how.Solver) << (how.Closed ? " closed" : " default") << " at " << how.Rate
						<< " ticks, " << speed << " studs/s: entry " << entry << "; over the hit remainder "
						<< caught.Remainder / entry << ", damping " << caught.Damping / entry << ", air "
						<< caught.Air / entry << ", place " << caught.Place / entry << "; at its end ball "
						<< caught.Ball / entry << ", net " << caught.Net / entry << "; rebound "
						<< caught.Rebound / speed << ", depth " << caught.Depth << "; meter "
						<< double(caught.MeterNanoseconds) / double(caught.SolveNanoseconds)
						<< " of the solves" << (caught.Judged ? "" : " (not judged)")
	);
}

// The bounce sweep (cloth-remake.md S10, U10), run by `just
// cloth-bounce-sweep`: the catch rebound as a share of the throw's speed, and
// S9's split of the entry energy over the hit, at 15 and 40 studs/s, the net's
// other settings its defaults. Rows `| ` sweep Damping by WindDrag, the
// plan's cells and, at WindDrag 1, the small ones `Bounciness.hpp`'s tables
// read between 0 and 0.01; rows `|b ` set Bounciness instead.
// `MONO_BOUNCE_SWEEP` names one solver and tick rate ("XPBD 60") so the job
// runs the four side by side. Hidden: prints a row a throw and judges nothing.
TEST_CASE("bounce sweep: a ball thrown into the net under each Damping and WindDrag", "[.][bounce-sweep]") {
	const char *only = std::getenv("MONO_BOUNCE_SWEEP");
	auto row = [](const char *kind, const char *name, const NetThrow &how, float knob, float speed) {
		const NetCatch caught = ThrowIntoNet(speed, how);
		const double entry = caught.Entry;
		std::printf(
			"|%s %s | %d | %g | %g | %g | %.3f | %.3f | %.3f | %.3f | %.4f | %.3f | %.3f | %.2f |%s\n",
			kind,
			name,
			how.Rate,
			double(how.WindDrag.value_or(1.0f)),
			double(knob),
			double(speed),
			double(caught.Rebound / speed),
			caught.Remainder / entry,
			caught.Damping / entry,
			caught.Air / entry,
			caught.Place / entry,
			caught.Ball / entry,
			caught.Net / entry,
			double(caught.Depth),
			caught.Judged ? "" : " not judged |"
		);
		std::fflush(stdout);
	};
	for (const scene::ClothSolver solver : {scene::ClothSolver::XPBD, scene::ClothSolver::VBD})
		for (const int rate : {60, 30}) {
			const char *name = solver == scene::ClothSolver::VBD ? "VBD" : "XPBD";
			if (only != nullptr && std::string(name) + " " + std::to_string(rate) != only) continue;
			NetThrow how;
			how.Solver = solver;
			how.Rate = rate;
			how.Metered = true;
			for (const float windDrag : {0.0f, 1.0f})
				for (const float damping :
					 {0.0f, 1.2e-38f, 1e-30f, 1e-20f, 1e-10f, 1e-4f, 0.01f, 0.1f, 0.5f, 0.9f, 0.98f, 1.0f}) {
					const bool small = damping > 0.0f && damping < 0.01f;
					if (small && windDrag == 0.0f) continue;
					how.Damping = damping;
					how.WindDrag = windDrag;
					for (const float speed : {15.0f, 40.0f})
						row("", name, how, damping, speed);
				}
			how.Damping.reset();
			how.WindDrag.reset();
			for (const float bounciness : {0.0f, 0.05f, 0.1f, 0.15f, 0.2f, 0.25f, 1.0f}) {
				how.Bounciness = bounciness;
				for (const float speed : {15.0f, 40.0f})
					row("b", name, how, bounciness, speed);
			}
		}
}
#endif

#if ENGINE_TEST_HOOKS
// The fling probe (cloth-remake.md, the S12 diagnosis): a ball thrown at 15
// and 40 studs/s into the catch net and into elastic sheets, with S9's split
// of its entry energy over the hit. Each sheet runs as the tick steps it and
// again as one substep a tick at 720 ticks, where the ball is moved between
// substeps by physics: what a coupling that carries the ball's speed through
// the substeps would give. `MONO_FLING` names one solver and rate ("XPBD
// 60"; the 720 tick runs go with 60) so four can run side by side, and
// `MONO_FLING_TRACE` prints every step of the hit. Hidden: prints a row a
// throw and judges nothing.
TEST_CASE("fling probe: a ball thrown into the catch net and into elastic sheets", "[.][fling-probe]") {
	const char *only = std::getenv("MONO_FLING");
	struct Probe {
		std::string Name;
		NetThrow How;
	};
	std::vector<Probe> probes;
	NetThrow catchNet;
	catchNet.Closed = true;
	probes.push_back({"catch", catchNet});
	catchNet.TearStretch = 50.0f;
	probes.push_back({"catch, no stretch limit", catchNet});
	// A Spring sheet held on all four sides, nothing to slow it, no weight
	// and no floor, at two strengths and two masses (the ball's is 1).
	for (const float strength : {10.0f, 1.0f})
		for (const float mass : {1.0f, 0.1f}) {
			NetThrow sheet;
			sheet.Closed = true;
			sheet.Weightless = true;
			sheet.Floor = false;
			sheet.HeldBelow = true;
			sheet.Mode = scene::ClothStretchMode::Spring;
			sheet.StretchStrength = strength;
			sheet.SpringDamping = 0.0f;
			sheet.NetMass = mass;
			std::ostringstream name;
			name << "sheet " << strength << ", mass " << mass;
			probes.push_back({name.str(), sheet});
			if (strength == 10.0f && mass == 1.0f) {
				sheet.Damping = 0.0f;
				probes.push_back({name.str() + ", Damping 0", sheet});
				sheet.Damping.reset();
				sheet.SpringDamping = 1000.0f;
				probes.push_back({name.str() + ", SpringDamping 1000", sheet});
			}
		}
	for (const scene::ClothSolver solver : {scene::ClothSolver::XPBD, scene::ClothSolver::VBD})
		for (const int rate : {60, 30}) {
			const char *solverName = solver == scene::ClothSolver::VBD ? "VBD" : "XPBD";
			if (only != nullptr && std::string(solverName) + " " + std::to_string(rate) != only) continue;
			for (const Probe &probe : probes)
				for (const bool exact : {false, true}) {
					if (exact && rate != 60) continue;
					NetThrow how = probe.How;
					how.Solver = solver;
					how.Rate = exact ? 720 : rate;
					if (exact) how.Substeps = 1;
					how.Metered = true;
					how.Trace = std::getenv("MONO_FLING_TRACE") != nullptr;
					for (const float speed : {15.0f, 40.0f}) {
						const NetCatch caught = ThrowIntoNet(speed, how);
						const double entry = caught.Entry;
						std::printf(
							"| %s | %s | %d%s | %g | %.3f | %.2f | %.2f | %s | %.3f | %.3f | %.3f | %.3f | "
							"%.3f | %.3f "
							"| %.3f | %.3f |%s\n",
							probe.Name.c_str(),
							solverName,
							how.Rate,
							exact ? ", 1 substep" : "",
							double(speed),
							double(caught.Rebound / speed),
							double(caught.Stretch),
							double(caught.Depth),
							caught.Through ? "through" : "held",
							caught.Remainder / entry,
							caught.ContactRemainder / entry,
							caught.Between / entry,
							caught.Damping / entry,
							caught.Springs / entry,
							caught.Air / entry,
							caught.Ball / entry,
							caught.Net / entry,
							caught.Judged ? "" : " not judged |"
						);
						std::fflush(stdout);
					}
				}
		}
}
#endif

// cloth-remake.md S20: fabrics on the weight ladder.
namespace {
	// The ladder's sheet as `fabric`, every other setting the ladder's.
	LadderSheet FabricLadder(scene::ClothFabric fabric, scene::ClothSolver solver, int rate) {
		LadderSheet how;
		how.Solver = solver;
		how.Rate = rate;
		how.Dress = [fabric](ecs::Store &store, ecs::Entity, ecs::Entity sheet) {
			store.GetMutable<scene::ClothLatticeTuning>(sheet)->Fabric = fabric;
		};
		// The lattice's own TearStretch is not read under a fabric; set to
		// the fabric's, or 1 when it never tears, so `Describe`'s "x rest"
		// reads true.
		scene::ClothLatticeTuning named;
		named.Fabric = fabric;
		const float tear = scene::ClothMaterialOf(scene::ClothLattice{}, named).TearStretch;
		how.TearStretch = tear > 0.0f ? tear : 1.0f;
		return how;
	}

	// The ladder's four sheets (XPBD and VBD, 60 and 30 ticks) as `fabric`.
	std::vector<LadderSheet> FabricLadders(scene::ClothFabric fabric) {
		std::vector<LadderSheet> sheets;
		for (const scene::ClothSolver solver : {scene::ClothSolver::XPBD, scene::ClothSolver::VBD})
			for (const int rate : {60, 30})
				sheets.push_back(FabricLadder(fabric, solver, rate));
		return sheets;
	}
}

// cloth-remake.md S20, the user's "some fabrics won't tear": the weight
// ladder on each fabric. A RubberMat takes every ball, none through, its
// links short of MaxStretch 3, and gives the heaviest back at least half its
// drop (XPBD 0.91 to 0.92 measured, VBD 0.52 to 0.53); a Net and Silk take
// every ball and keep it; a Canvas tears under the heaviest alone.
TEST_CASE("a never-tearing fabric takes every ball of the ladder and a Canvas only the heaviest", SIMS_CASE) {
	for (const scene::ClothFabric fabric :
		 {scene::ClothFabric::RubberMat,
		  scene::ClothFabric::Net,
		  scene::ClothFabric::Silk,
		  scene::ClothFabric::Canvas}) {
		const std::vector<LadderSheet> sheets = FabricLadders(fabric);
		const auto rungs = ClimbLadders(sheets);
		for (size_t k = 0; k < sheets.size(); ++k) {
			const LadderSheet &how = sheets[k];
			REQUIRE(rungs[k].size() == LADDER_MASSES.size());
			for (const LadderRung &rung : rungs[k]) {
				INFO("fabric " << int(fabric) << ", " << Describe(how, rung));
				CHECK(rung.Error.empty());
				CHECK(rung.RimWhole);
				CHECK(rung.Lone == 0);
				CHECK(rung.DroppedStill);
				const bool heaviest = rung.Mass == LADDER_MASSES.back();
				if (fabric == scene::ClothFabric::Canvas && heaviest) {
					CHECK(rung.Torn > 0);
					CHECK(rung.ThroughAfter >= 0.0f);
					CHECK(rung.ThroughAfter <= 2.0f);
					continue;
				}
				CHECK(rung.Torn == 0);
				CHECK(rung.ThroughAt < 0.0f);
				if (fabric == scene::ClothFabric::Canvas) CHECK(rung.Peak < 1.0f);
				if (fabric == scene::ClothFabric::RubberMat) {
					CHECK(rung.Peak < 3.0f);
					if (heaviest) CHECK(rung.FirstBounce() >= 0.5f);
				}
				// A Net or Silk keeps the ball: it rises under 0.1 of its drop.
				if (fabric == scene::ClothFabric::Net || fabric == scene::ClothFabric::Silk) {
					CHECK(rung.Peak < 1.1f);
					CHECK(rung.FirstBounce() < 0.1f);
				}
			}
		}
	}
}

TEST_CASE("fabric probe: every fabric on the weight ladder", "[.][fabric-probe]") {
	const char *only = std::getenv("MONO_FABRIC");
	const std::pair<scene::ClothFabric, const char *> fabrics[] = {
		{scene::ClothFabric::RubberMat, "RubberMat"},
		{scene::ClothFabric::Net, "Net"},
		{scene::ClothFabric::Canvas, "Canvas"},
		{scene::ClothFabric::Silk, "Silk"},
	};
	for (const auto &[fabric, name] : fabrics) {
		if (only != nullptr && std::string_view(only) != name) continue;
		for (const scene::ClothSolver solver : {scene::ClothSolver::XPBD, scene::ClothSolver::VBD})
			for (const int rate : {60, 30})
				for (const float mass : LADDER_MASSES) {
					const LadderRung rung = DropOnLadder(mass, FabricLadder(fabric, solver, rate));
					std::string apexes;
					for (const float apex : rung.Apexes)
						apexes += (apexes.empty() ? "" : " ") + std::to_string(apex).substr(0, 5);
					std::printf(
						"fabric %s %s %d mass %5.2f peak %.3f apexes [%s] depth %.2f torn %zu through %.2f "
						"rim %d pieces %s\n",
						name,
						solver == scene::ClothSolver::VBD ? "VBD " : "XPBD",
						rate,
						mass,
						rung.Peak,
						apexes.c_str(),
						rung.Depth,
						rung.Torn,
						rung.ThroughAfter,
						int(rung.RimWhole),
						PieceSizes(rung.Pieces).c_str()
					);
					std::fflush(stdout);
				}
	}
}

// cloth-remake.md S20's elastic cap on P14's sheet, which stretches to 9.68
// times its rest (XPBD) and 9.30 (VBD) under a ball at 40 studs/s with none:
// with MaxStretch 3, a ball at 15 and 40 studs/s, at 60 and 30 ticks, stops
// short of 3, never passes, the edges hold within 0.001, no hit makes energy
// (P13), and the sheet gives the ball back at 0.7 of its speed or more under
// XPBD (0.757 to 0.848 measured) and 0.6 under VBD (0.629 to 0.665).
TEST_CASE("a MaxStretch stops a thrown ball short of it and gives it back", SIMS_CASE) {
	for (const scene::ClothSolver solver : {scene::ClothSolver::XPBD, scene::ClothSolver::VBD})
		for (const int rate : {60, 30})
			for (const float speed : {15.0f, 40.0f}) {
				NetThrow how = FlingSheet(solver, rate);
				how.MaxStretch = 3.0f;
				const NetCatch flung = ThrowIntoNet(speed, how);
				INFO(
					"solver " << int(solver) << " at " << rate << " ticks, " << speed << " studs/s: back at "
							  << flung.Rebound / speed << ", stretch " << flung.Stretch << ", depth "
							  << flung.Depth << (flung.Through ? ", through" : "") << ", anchors "
							  << flung.AnchorError << ", made "
							  << (flung.Remainder + flung.Before) / flung.Entry << " of the entry"
				);
				CHECK(flung.Stretch < 3.0f);
				CHECK_FALSE(flung.Through);
				CHECK(flung.AnchorError < 0.001f);
				CHECK(flung.Judged);
				CHECK(flung.Remainder + flung.Before <= 0.01 * flung.Entry);
				CHECK(flung.Rebound >= (solver == scene::ClothSolver::XPBD ? 0.7f : 0.6f) * speed);
			}
}

TEST_CASE("cap probe: P14's sheet with a MaxStretch", "[.][cap-probe]") {
	const char *most = std::getenv("MONO_CAP");
	const char *bouncy = std::getenv("MONO_CAP_BOUNCINESS");
	for (const scene::ClothSolver solver : {scene::ClothSolver::XPBD, scene::ClothSolver::VBD})
		for (const int rate : {60, 30})
			for (const float speed : {15.0f, 40.0f}) {
				NetThrow how = FlingSheet(solver, rate);
				how.MaxStretch = most != nullptr ? float(std::atof(most)) : 3.0f;
				if (bouncy != nullptr) how.Bounciness = float(std::atof(bouncy));
				const NetCatch flung = ThrowIntoNet(speed, how);
				std::printf(
					"cap %s %d %.0f: back %.3f stretch %.3f depth %.2f through %d anchors %.1e made %+.4f "
					"solve %.0f us a tick\n",
					solver == scene::ClothSolver::VBD ? "VBD " : "XPBD",
					rate,
					speed,
					flung.Rebound / speed,
					flung.Stretch,
					flung.Depth,
					int(flung.Through),
					flung.AnchorError,
					(flung.Remainder + flung.Before) / flung.Entry,
					double(flung.SolveNanoseconds) / 1000.0 / double(2 * rate)
				);
				std::fflush(stdout);
			}
}

namespace {
	// A 12 x 12 sheet hung by its top edge and stepped 30 ticks (15 unless `WHOLE`) at 60
	// a second, its lattice and group set by `dress`: where its particles end.
	std::vector<core::Vector3> HangDressed(
		scene::ClothSolver solver,
		const std::function<void(scene::ClothGroup &, scene::ClothLattice &, scene::ClothLatticeTuning &)>
			&dress
	) {
		ecs::Store store{"fabric"};
		ecs::Scheduler scheduler;
		scene::EnsureClassTree();
		physics::PreparePhysicsWorld(store);
		physics::RegisterPhysicsSystems(scheduler);
		deform::RegisterClothSystem(scheduler, false);
		const ecs::Entity group = engine::deform::test::MakeHeavy(store, scene::ClothGroupClass());
		REQUIRE(store.SetParent(group, scene::WorkspaceOf(store)));
		const ecs::Entity sheet = store.CreateInstance(scene::ClothLatticeClass());
		store.SetParent(sheet, group);
		auto *lattice = store.GetMutable<scene::ClothLattice>(sheet);
		lattice->Columns = lattice->Rows = 12;
		auto *settings = store.GetMutable<scene::ClothGroup>(group);
		settings->Solver = solver;
		const ecs::Entity anchor = store.CreateInstance(scene::ClothAnchorClass());
		store.SetParent(anchor, sheet);
		dress(*settings, *lattice, *store.GetMutable<scene::ClothLatticeTuning>(sheet));
		for (int tick = 0; tick < (WHOLE ? 30 : 15); ++tick)
			scheduler.Tick(store, 1.0f / 60.0f);
		const auto particles = deform::ParticlesOf(store, sheet);
		REQUIRE(particles);
		return std::vector<core::Vector3>(particles->Positions.begin(), particles->Positions.end());
	}
}

// A Fabric is read through, as a part's Material is unless its physical
// properties are Custom (cloth-remake.md S20): a lattice of a fabric steps to
// the bits of a Custom one with the fabric's settings typed, its own typed
// settings are kept as they were and never read, a group's own Bounciness
// wins over its fabric's, and a MaxStretch on a Fixed lattice changes no bit.
TEST_CASE("a lattice's Fabric steps it as its preset's settings typed, writing none of them", "[deform]") {
	using Group = scene::ClothGroup;
	using Lattice = scene::ClothLattice;
	using Tuning = scene::ClothLatticeTuning;
	for (const scene::ClothSolver solver : {scene::ClothSolver::XPBD, scene::ClothSolver::VBD}) {
		INFO((solver == scene::ClothSolver::VBD ? "VBD" : "XPBD"));
		const auto plain = HangDressed(solver, [](Group &, Lattice &, Tuning &) {});
		for (const scene::ClothFabric fabric :
			 {scene::ClothFabric::RubberMat,
			  scene::ClothFabric::Net,
			  scene::ClothFabric::Canvas,
			  scene::ClothFabric::Silk}) {
			INFO("fabric " << int(fabric));
			Tuning named;
			named.Fabric = fabric;
			const scene::ClothMaterial preset = scene::ClothMaterialOf(Lattice{}, named);
			const auto byFabric =
				HangDressed(solver, [&](Group &, Lattice &, Tuning &tuning) { tuning.Fabric = fabric; });
			const auto typed = HangDressed(solver, [&](Group &group, Lattice &lattice, Tuning &tuning) {
				tuning.StretchMode = preset.StretchMode;
				lattice.Elasticity = preset.Elasticity;
				lattice.Rigidity = preset.Rigidity;
				tuning.StretchStrength = preset.StretchStrength;
				lattice.TearStretch = preset.TearStretch;
				tuning.MaxStretch = preset.MaxStretch;
				group.Bounciness = preset.Bounciness;
			});
			CHECK(byFabric == typed);
			CHECK(byFabric != plain);
			// The group's own Bounciness, set, is used over the fabric's.
			const auto own = HangDressed(solver, [&](Group &group, Lattice &, Tuning &tuning) {
				tuning.Fabric = fabric;
				group.Bounciness = 0.1f;
			});
			const auto ownTyped = HangDressed(solver, [&](Group &group, Lattice &lattice, Tuning &tuning) {
				tuning.StretchMode = preset.StretchMode;
				lattice.Elasticity = preset.Elasticity;
				lattice.Rigidity = preset.Rigidity;
				tuning.StretchStrength = preset.StretchStrength;
				lattice.TearStretch = preset.TearStretch;
				tuning.MaxStretch = preset.MaxStretch;
				group.Bounciness = 0.1f;
			});
			CHECK(own == ownTyped);
		}
		// MaxStretch is a Spring lattice's: on a Fixed one it changes nothing.
		const auto fixedCapped =
			HangDressed(solver, [](Group &, Lattice &, Tuning &tuning) { tuning.MaxStretch = 1.5f; });
		CHECK(fixedCapped == plain);
	}
	// Setting a Fabric writes none of the lattice's own settings.
	ecs::Store store{"fabric"};
	scene::EnsureClassTree();
	const ecs::Entity sheet = store.CreateInstance(scene::ClothLatticeClass());
	const float elasticity = 0.37f;
	REQUIRE(store.SetProperty(sheet, core::Name("Elasticity"), &elasticity, sizeof(elasticity)));
	const core::Name rubber("RubberMat");
	REQUIRE(store.SetProperty(sheet, core::Name("Fabric"), &rubber, sizeof(rubber)));
	CHECK(store.Get<Tuning>(sheet)->Fabric == scene::ClothFabric::RubberMat);
	CHECK(store.Get<Lattice>(sheet)->Elasticity == elasticity);
	CHECK(store.Get<Tuning>(sheet)->StretchMode == scene::ClothStretchMode::Fixed);
	CHECK(store.Get<Tuning>(sheet)->MaxStretch == 0.0f);
}

// cloth-remake.md S22: a Canvas under XPBD at 60 ticks gave a ball back a
// quarter of its speed at its own Bounciness 0.25 (about 0.06 of its drop) at
// 0.9 to 0.99 kg and 1.0001 to 1.1, but 0.75 of its drop at 0.999 to 1.0: the
// turn at the dip's bottom started it a hair back in just after the contacts
// sent it out, the contact loss took that hair for its way in, and the loss
// then acted sideways. At the group's Bounciness 0.5 as well, every mass
// comes back at its share.
TEST_CASE("a Canvas gives a ball back its Bounciness at any mass near 1 kg", SIMS_CASE) {
	const float bounciness = GENERATE(-1.0f, 0.5f);
	const float mass = GENERATE(0.9f, 0.99f, 0.999f, 1.0f, 1.001f, 1.01f, 1.1f);
	LadderSheet how = FabricLadder(scene::ClothFabric::Canvas, scene::ClothSolver::XPBD, 60);
	how.Bounciness = bounciness;
	const LadderRung rung = DropOnLadder(mass, how);
	INFO("Bounciness " << bounciness << ": " << Describe(how, rung));
	REQUIRE(rung.Error.empty());
	REQUIRE_FALSE(rung.Apexes.empty());
	// Back at its share of the speed (the Canvas's 0.25 when the group's is
	// unset) is that share squared of the drop; a tenth more of the speed
	// is allowed.
	const float keep = (bounciness < 0.0f ? 0.25f : bounciness) + 0.1f;
	CHECK(rung.FirstBounce() <= keep * keep);
}

#if ENGINE_TEST_HOOKS
// cloth-remake.md S22: a carried ball let go over a Spring sheet's held rim.
namespace {
	// What one drop on the rim did over its hit, from the step the cloth
	// first changed the ball's speed to a second after or until the ball
	// left the cloth's island (rolled off the rim): the island's remainders
	// summed as a share of the ball's drop (m g h), the steps, whether every
	// one was judged, and the fastest the ball went across in them.
	struct RimDrop {
		double Made = 0.0;
		bool Judged = true;
		int HitSteps = 0;
		float Sideways = 0.0f;
	};

	// The ladder's sheet (`DropOnLadder`: 10 studs, 30 by 30, held on four
	// edges 15 studs up, StretchStrength 20, never tearing) with a 16 kg ball
	// let go 20 studs over the held edge at z 5 (`along` 0) or `along`
	// studs in from it, metered, at `maxStretch` (0 for none).
	RimDrop DropOnRim(scene::ClothSolver solver, int rate, float along, float maxStretch) {
		ecs::Store store{"rim"};
		ecs::Scheduler scheduler;
		scene::EnsureClassTree();
		physics::PreparePhysicsWorld(store);
		physics::RegisterPhysicsSystems(scheduler);
		deform::RegisterClothSystem(scheduler, false);
		scene::PrepareGravity(store);
		scene::RegisterGravitySystem(scheduler);
		auto write = [&](ecs::Entity part, const char *property, const auto &value) {
			REQUIRE(store.SetProperty(part, core::Name(property), &value, sizeof(value)));
		};
		auto part = [&] {
			const ecs::Entity made = store.CreateInstance(scene::PartClass());
			REQUIRE(store.SetParent(made, scene::WorkspaceOf(store)));
			return made;
		};
		const ecs::Entity floor = part();
		write(floor, "Size", core::Vector3(40, 1, 40));
		write(floor, "CFrame", core::CFrame(core::Vector3(0, -0.5f, 0)));
		write(floor, "Anchored", true);
		const ecs::Entity group = engine::deform::test::MakeHeavy(store, scene::ClothGroupClass());
		REQUIRE(store.SetParent(group, scene::WorkspaceOf(store)));
		auto *settings = store.GetMutable<scene::ClothGroup>(group);
		settings->CollisionMode = scene::ClothCollisionMode::Edge;
		settings->PushParts = true;
		settings->Substeps = 12;
		settings->Iterations = 3;
		settings->Thickness = 0.08f;
		settings->Solver = solver;
		const ecs::Entity sheet = store.CreateInstance(scene::ClothLatticeClass());
		store.SetParent(sheet, group);
		auto *lattice = store.GetMutable<scene::ClothLattice>(sheet);
		lattice->Columns = lattice->Rows = int32_t(LADDER_SIDE);
		lattice->Width = lattice->Height = LADDER_SIZE;
		lattice->TearStretch = 0.0f;
		lattice->Origin =
			core::CFrame(core::Vector3(0, LADDER_HEIGHT, 0)) * core::CFrame::Angles(-1.5707963f, 0, 0);
		auto *tuning = store.GetMutable<scene::ClothLatticeTuning>(sheet);
		tuning->StretchMode = scene::ClothStretchMode::Spring;
		tuning->StretchStrength = 20.0f;
		tuning->MaxStretch = maxStretch;
		for (const scene::ClothEdge edge :
			 {scene::ClothEdge::Top,
			  scene::ClothEdge::Bottom,
			  scene::ClothEdge::Left,
			  scene::ClothEdge::Right}) {
			const ecs::Entity anchor = store.CreateInstance(scene::ClothAnchorClass());
			store.SetParent(anchor, sheet);
			store.GetMutable<scene::ClothAnchor>(anchor)->Edge = edge;
		}
		const float dt = 1.0f / float(rate);
		for (int tick = 0; tick < rate; ++tick)
			scheduler.Tick(store, dt);
		const ecs::Entity ball = part();
		const float mass = 16.0f;
		write(ball, "Shape", core::Name("Ball"));
		write(ball, "Size", core::Vector3(1.6f, 1.6f, 1.6f));
		write(
			ball,
			"CFrame",
			core::CFrame(core::Vector3(0, LADDER_HEIGHT + LADDER_DROP, LADDER_SIZE / 2 - along))
		);
		write(ball, "Anchored", false);
		store.GetMutable<scene::RigidBody>(ball)->Mass = mass;
		EnergyWatch watch;
		const double scale = double(mass) * 9.81 * double(LADDER_DROP);
		RimDrop drop;
		int left = -1;
		// The fall (2.0 s) and the hit.
		for (int tick = 0; tick < rate * 7 / 2 && left != 0; ++tick) {
			scheduler.Tick(store, dt);
			const std::optional<deform::ClothEnergyRecord> record = deform::ClothEnergyOf(store);
			REQUIRE(record);
			bool met = false;
			for (const deform::ClothEnergyIsland &island : record->Islands) {
				if (island.Bodies.empty()) continue;
				met = true;
				if (left < 0 && island.End.BodyKinetic != island.Start.BodyKinetic) left = rate + 1;
				if (left <= 0) continue;
				--left;
				++drop.HitSteps;
				drop.Judged = drop.Judged && island.Judged();
				drop.Made += island.Remainder() / scale;
				const core::Vector3 v = physics::LinearVelocity(store, ball);
				drop.Sideways = std::max(drop.Sideways, std::sqrt(v.X * v.X + v.Z * v.Z));
			}
			if (!met && left > 0) left = 0;
		}
		return drop;
	}
}

// cloth-remake.md S22: a heavy carried ball dropped on a Spring sheet's held
// rim, or a tenth of a stud in from it, under XPBD sank into the held
// particles, which pushed nothing, until a link beside them threw it out
// across the sheet at 125 studs/s, making 37 times its drop at 60 and 30
// ticks (11.6 at a tenth in), capped or not. Held particles push a carried
// part as an edge of the world would, so it stands on the rim or rolls off
// it: over the hit the island makes no energy (P13; measured -0.90 to -0.96
// of the drop under XPBD, -0.05 to -0.89 under VBD) and the ball goes
// across at most half as fast as it fell (0.4 to 6.9 studs/s measured, for
// 19.8).
TEST_CASE("a ball dropped on a Spring sheet's held rim stands on it and makes no energy", SIMS_CASE) {
	const float fell = std::sqrt(2.0f * 9.81f * LADDER_DROP);
	for (const scene::ClothSolver solver : {scene::ClothSolver::XPBD, scene::ClothSolver::VBD})
		for (const int rate : {60, 30})
			for (const float along : {0.0f, 0.1f})
				for (const float maxStretch : {0.0f, 3.0f}) {
					const RimDrop drop = DropOnRim(solver, rate, along, maxStretch);
					INFO(
						(solver == scene::ClothSolver::VBD ? "VBD" : "XPBD")
						<< " at " << rate << " ticks, " << along << " in from the rim, MaxStretch "
						<< maxStretch << ": made " << drop.Made << " of the drop over " << drop.HitSteps
						<< " steps, across at most " << drop.Sideways
					);
					CHECK(drop.HitSteps > 0);
					CHECK(drop.Judged);
					CHECK(drop.Made <= 0.01);
					CHECK(drop.Sideways <= 0.5f * fell);
				}
}
#endif

#if ENGINE_TEST_HOOKS
namespace {
	// cloth-pieces.md PS10: what free pieces cost the group that keeps them,
	// to decide D3 (a free piece split into a ParticleSystem of its own, an
	// island apart, solved beside the rest and able to sleep). Each scene's
	// last `SPLIT_WINDOW` steps are captured (`deform::CaptureSteps`) and run
	// again as `just bench suite.engine.deform.bench.cloth-replay` runs them: the least of
	// `SPLIT_REPEATS`, this thread's CPU time, no pool. Each step is run
	// whole, without its free still pieces (what sleep would save), as its
	// held pieces alone, and as each free piece alone (what a split would
	// solve).
	constexpr int SPLIT_WINDOW = 7, SPLIT_REPEATS = 15;
	// A free piece is still while its fastest particle moved slower than
	// this over the tick before the step.
	constexpr float SPLIT_STILL = 0.5f;

	double ThreadMicroseconds() {
#if defined(CLOCK_THREAD_CPUTIME_ID)
		timespec now{};
		clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now);
		return double(now.tv_sec) * 1e6 + double(now.tv_nsec) * 1e-3;
#else
		return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch())
			.count();
#endif
	}

	// The particles of `from` that `keep` marks, with every link, tether,
	// face and anchor whose particles are all kept. Counts in `cut` the whole
	// links (not tethers) dropped for joining a kept particle to one left out.
	deform::ParticleSystem
	Subset(const deform::ParticleSystem &from, const std::vector<uint8_t> &keep, size_t &cut) {
		REQUIRE(from.Volumes.empty());
		REQUIRE(from.VolumeGroups.empty());
		REQUIRE(from.Clusters.empty());
		const size_t n = from.Positions.size();
		std::vector<uint32_t> to(n, deform::NO_PIECE);
		uint32_t next = 0;
		for (size_t p = 0; p < n; ++p)
			if (keep[p]) to[p] = next++;
		deform::ParticleSystem out;
		auto particles = [&](const auto &source, auto &target) {
			if (source.empty()) return;
			for (size_t p = 0; p < n; ++p)
				if (keep[p]) target.push_back(source[p]);
		};
		particles(from.Positions, out.Positions);
		particles(from.Previous, out.Previous);
		particles(from.InverseMasses, out.InverseMasses);
		particles(from.RestPositions, out.RestPositions);
		particles(from.Accelerations, out.Accelerations);
		particles(from.Collides, out.Collides);
		particles(from.Dropped, out.Dropped);
		for (size_t l = 0; l < from.Links.size(); ++l) {
			deform::Link link = from.Links[l];
			if (!keep[link.A] || !keep[link.B]) {
				cut += !link.Torn && (keep[link.A] || keep[link.B]);
				continue;
			}
			link.A = to[link.A];
			link.B = to[link.B];
			out.Links.push_back(link);
			if (!from.LinkDampings.empty()) out.LinkDampings.push_back(from.LinkDampings[l]);
			if (!from.LinkCaps.empty()) out.LinkCaps.push_back(from.LinkCaps[l]);
		}
		for (deform::Link tether : from.Tethers) {
			if (!keep[tether.A] || !keep[tether.B]) continue;
			tether.A = to[tether.A];
			tether.B = to[tether.B];
			out.Tethers.push_back(tether);
		}
		for (const std::array<uint32_t, 3> &face : from.Faces)
			if (keep[face[0]] && keep[face[1]] && keep[face[2]])
				out.Faces.push_back({to[face[0]], to[face[1]], to[face[2]]});
		for (deform::Anchor anchor : from.Anchors) {
			if (!keep[anchor.Particle]) continue;
			anchor.Particle = to[anchor.Particle];
			out.Anchors.push_back(anchor);
		}
		if (!from.Pieces.empty()) out.FindPieces();
		return out;
	}

	// One step of `system` as `input` asks, the least of the repeats.
	double SolveTime(const deform::StepInput &input, const deform::ParticleSystem &system) {
		deform::ParticleSystem run;
		double least = INFINITY;
		for (int repeat = 0; repeat < SPLIT_REPEATS; ++repeat) {
			// VBD keeps multipliers from step to step, so it starts afresh.
			if (input.Solve.Solver == deform::SolverKind::VBD) run = deform::ParticleSystem();
			deform::CopyInputs(system, run);
			const double began = ThreadMicroseconds();
			(void)run.Step(input.Delta, input.Solve, input.Colliders);
			least = std::min(least, ThreadMicroseconds() - began);
		}
		return least;
	}

	// A scene's captured window, and the free pieces `PiecesOf` listed after
	// each tick, by the store's tick. The shredder also keeps, by tick, its
	// sleeping particles and whether every free piece was still over it,
	// and the tick it was cut on.
	struct SplitRun {
		std::vector<deform::StepInput> Steps;
		std::map<uint64_t, size_t> Free;
		std::map<uint64_t, size_t> Sleeping;
		std::map<uint64_t, size_t> FreeParticles;
		std::map<uint64_t, bool> Still;
		uint64_t Cut = 0;
	};

	// Captures every step from now on into a fresh directory.
	std::filesystem::path StartCapture(const std::string &name) {
		const std::filesystem::path directory =
			std::filesystem::temp_directory_path() / ("split-probe-" + name);
		std::filesystem::remove_all(directory);
		deform::CaptureSteps(directory, 1);
		return directory;
	}

	std::vector<deform::StepInput> EndCapture(const std::filesystem::path &directory) {
		deform::detail::CaptureHook.Disarm();
		std::vector<deform::StepInput> steps = deform::ReadSteps(directory);
		std::filesystem::remove_all(directory);
		return steps;
	}

	size_t FreePieces(const ecs::Store &store, ecs::Entity group) {
		size_t free = 0;
		for (const deform::ClothPiece &piece : deform::PiecesOf(store, group))
			free += !piece.Held;
		return free;
	}

	// Drops every free piece of `group`.
	void DropFree(ecs::Store &store, ecs::Entity group) {
		for (const deform::ClothPiece &piece : deform::PiecesOf(store, group))
			if (!piece.Held) CHECK(deform::DropPiece(store, group, piece.Id));
	}

	// The weight ladder's 16 kg rung, the window ending 2 s after the tear as
	// the case's does. With `drop`, every free piece is dropped before the
	// window's last step.
	SplitRun LadderSplit(scene::ClothSolver solver, int rate, bool drop) {
		SplitRun run;
		LadderSheet how;
		how.Solver = solver;
		how.Rate = rate;
		std::filesystem::path directory;
		how.Each = [&](ecs::Store &store, ecs::Entity group, int tick, int tore) {
			run.Free[store.Time().Tick] = FreePieces(store, group);
			if (tore < 0) return;
			const int end = tore + 2 * rate;
			if (tick == end - SPLIT_WINDOW) directory = StartCapture("ladder");
			if (drop && tick == end - 1) DropFree(store, group);
			if (tick == end) run.Steps = EndCapture(directory);
		};
		const LadderRung rung = DropOnLadder(LADDER_MASSES.back(), how);
		REQUIRE(rung.Error.empty());
		REQUIRE(rung.TearAfter > 0.0f);
		return run;
	}

	// ClothBench's tear wall shot at `speed`, the window ending 2 s after the
	// first tear.
	SplitRun WallSplit(scene::ClothSolver solver, int rate, float speed, bool drop) {
		SplitRun run;
		TearWall wall(solver);
		ecs::Store &store = wall.Store;
		const float dt = 1.0f / float(rate);
		auto step = [&] {
			store.AdvanceTick(dt);
			deform::StepCloth(store, dt, false);
			run.Free[store.Time().Tick] = FreePieces(store, wall.Group);
		};
		for (int i = 0; i < rate / 6; ++i)
			step();
		int ticks = 0, tore = -1;
		for (float z = 4.0f; z > -6.0f; z -= speed * dt) {
			store.GetMutable<scene::Transform>(wall.Ball)->Frame = core::CFrame(core::Vector3(0, 0, z));
			step();
			++ticks;
			if (tore < 0 && deform::TornLinks(store, wall.Net) > 0) tore = ticks;
		}
		REQUIRE(tore > 0);
		const int end = std::max(tore + 2 * rate, ticks + SPLIT_WINDOW);
		std::filesystem::path directory;
		for (; ticks < end; ++ticks) {
			if (ticks == end - SPLIT_WINDOW) directory = StartCapture("wall");
			if (drop && ticks == end - 1) DropFree(store, wall.Group);
			step();
		}
		run.Steps = EndCapture(directory);
		return run;
	}

	// The shredder: a 64 x 64 sheet 16 studs square hanging from its top
	// edge over a floor, cut after a second into 4 x 4 squares of 16 x 16 by
	// pinning each of the lower twelve a stud and a half from its
	// neighbours for two steps (TearStretch 1.5 tears every link between
	// two squares and none inside one), then let go. The top four are not
	// cut apart and stay one held strip of 64 x 16; the twelve scraps fall
	// and lie on the floor. The window ends 4 s after the cut.
	SplitRun ShredderSplit(scene::ClothSolver solver, int rate, bool drop) {
		SplitRun run;
		ecs::Store store{"shredder"};
		ecs::Scheduler scheduler;
		scene::EnsureClassTree();
		physics::PreparePhysicsWorld(store);
		physics::RegisterPhysicsSystems(scheduler);
		deform::RegisterClothSystem(scheduler, false);
		scene::PrepareGravity(store);
		scene::RegisterGravitySystem(scheduler);
		const ecs::Entity floor = store.CreateInstance(scene::PartClass());
		REQUIRE(store.SetParent(floor, scene::WorkspaceOf(store)));
		auto write = [&](const char *property, const auto &value) {
			REQUIRE(store.SetProperty(floor, core::Name(property), &value, sizeof(value)));
		};
		write("Size", core::Vector3(60, 1, 60));
		write("CFrame", core::CFrame(core::Vector3(0, -0.5f, 0)));
		write("Anchored", true);
		const ecs::Entity group = engine::deform::test::MakeHeavy(store, scene::ClothGroupClass());
		REQUIRE(store.SetParent(group, scene::WorkspaceOf(store)));
		auto *settings = store.GetMutable<scene::ClothGroup>(group);
		settings->CollisionMode = scene::ClothCollisionMode::Edge;
		settings->Substeps = 12;
		settings->Iterations = 3;
		settings->Thickness = 0.08f;
		settings->Solver = solver;
		constexpr uint32_t SIDE = 64, SCRAP = 16;
		const ecs::Entity sheet = store.CreateInstance(scene::ClothLatticeClass());
		store.SetParent(sheet, group);
		auto *lattice = store.GetMutable<scene::ClothLattice>(sheet);
		lattice->Columns = lattice->Rows = int32_t(SIDE);
		lattice->Width = lattice->Height = 16.0f;
		lattice->TearStretch = 1.5f;
		lattice->Origin = core::CFrame(core::Vector3(0, 10, 0));
		const ecs::Entity anchor = store.CreateInstance(scene::ClothAnchorClass());
		store.SetParent(anchor, sheet);
		store.GetMutable<scene::ClothAnchor>(anchor)->Edge = scene::ClothEdge::Top;

		const float dt = 1.0f / float(rate);
		std::vector<core::Vector3> before;
		auto step = [&] {
			scheduler.Tick(store, dt);
			const uint64_t tick = store.Time().Tick;
			run.Free[tick] = FreePieces(store, group);
			run.Sleeping[tick] = deform::SleepingOf(store, group);
			// Still as PS10 reads it: each free piece's fastest particle
			// under SPLIT_STILL over the tick.
			const auto now = deform::ParticlesOf(store, sheet);
			std::map<uint32_t, bool> held;
			for (const deform::ClothPiece &piece : deform::PiecesOf(store, group))
				held[piece.Id] = piece.Held;
			bool still = true;
			size_t free = 0;
			for (size_t p = 0; now && p < now->Positions.size(); ++p) {
				const uint32_t piece = now->Pieces[p];
				if (piece == deform::NO_PIECE || held[piece]) continue;
				++free;
				if (before.size() == now->Positions.size())
					still = still && (now->Positions[p] - before[p]).Magnitude() / dt < SPLIT_STILL;
			}
			run.Still[tick] = still && free > 0;
			run.FreeParticles[tick] = free;
			if (now) before.assign(now->Positions.begin(), now->Positions.end());
		};
		for (int tick = 0; tick < rate; ++tick)
			step();
		const auto particles = deform::ParticlesOf(store, sheet);
		REQUIRE(particles);
		// Which end of the rows is held.
		const bool topFirst = particles->Positions[0].Y > particles->Positions[(SIDE - 1) * SIDE].Y;
		std::vector<std::pair<uint32_t, uint32_t>> pinned;
		for (uint32_t r = 0; r < SIDE; ++r)
			for (uint32_t c = 0; c < SIDE; ++c) {
				const uint32_t down = (topFirst ? r : SIDE - 1 - r) / SCRAP, across = c / SCRAP;
				if (down == 0) continue;
				const core::Vector3 at =
					particles->Positions[r * SIDE + c] +
					core::Vector3((float(across) - 1.5f) * 1.5f, 0.0f, float(down) * 1.5f);
				REQUIRE(deform::Place(store, sheet, c, r, at));
				REQUIRE(deform::Pin(store, sheet, c, r, true));
				pinned.emplace_back(c, r);
			}
		step();
		step();
		for (const auto &[c, r] : pinned)
			REQUIRE(deform::Pin(store, sheet, c, r, false));
		REQUIRE(deform::TornLinks(store, sheet) > 0);
		run.Cut = store.Time().Tick;
		const int end = 4 * rate;
		std::filesystem::path directory;
		for (int tick = 0; tick < end; ++tick) {
			if (tick == end - SPLIT_WINDOW) directory = StartCapture("shredder");
			if (drop && tick == end - 1) DropFree(store, group);
			step();
		}
		run.Steps = EndCapture(directory);
		// XPBD leaves the strip and 12 scraps; VBD has left two scraps on
		// the strip.
		CHECK(deform::PiecesOf(store, group).size() > (drop ? 0u : 1u));
		return run;
	}

	// What a window's steps say about splitting their free pieces off.
	struct SplitShares {
		size_t Steps = 0, Particles = 0, Pieces = 0, Free = 0, FreeStill = 0;
		size_t FreeParticles = 0, StillParticles = 0, Cut = 0;
		float FastestFree = 0.0f;
		// Mean us a step: whole, less its free still pieces, its held pieces
		// alone, its largest free piece alone, and the split's largest island
		// (the held pieces or a free piece, whichever is longer).
		double Whole = 0.0, Unstill = 0.0, Held = 0.0, LargestFree = 0.0, Split = 0.0;
		// The colliders of the window's last step, and of the same step
		// with every free piece dropped first (`DropPiece`), and that step's
		// us either way.
		size_t Colliders = 0, HeldColliders = 0;
		double LastKept = 0.0, LastDropped = 0.0;
	};

	uint64_t TickOf(const std::string &name) {
		return std::stoull(name.substr(name.rfind('.') + 1));
	}

	SplitShares Shares(const SplitRun &kept, const SplitRun &dropped) {
		SplitShares out;
		REQUIRE(kept.Steps.size() == size_t(SPLIT_WINDOW));
		REQUIRE(dropped.Steps.size() == size_t(SPLIT_WINDOW));
		out.Colliders = kept.Steps.back().Colliders.size();
		out.HeldColliders = dropped.Steps.back().Colliders.size();
		const PoolOf single(std::nullopt);
		out.LastKept = SolveTime(kept.Steps.back(), kept.Steps.back().System);
		out.LastDropped = SolveTime(dropped.Steps.back(), dropped.Steps.back().System);
		for (size_t k = 1; k < kept.Steps.size(); ++k) {
			const deform::StepInput &input = kept.Steps[k];
			REQUIRE(TickOf(input.Name) == TickOf(kept.Steps[k - 1].Name) + 1);
			deform::ParticleSystem system;
			deform::CopyInputs(input.System, system);
			if (system.Pieces.empty()) system.FindPieces();
			const size_t n = system.Positions.size();
			std::vector<uint8_t> anchored(n, 0);
			for (const deform::Anchor &anchor : system.Anchors)
				anchored[anchor.Particle] = 1;
			std::map<uint32_t, std::vector<uint32_t>> members;
			std::map<uint32_t, bool> held;
			std::map<uint32_t, float> fastest;
			for (uint32_t p = 0; p < n; ++p) {
				const uint32_t piece = system.Pieces[p];
				if (piece == deform::NO_PIECE) continue;
				members[piece].push_back(p);
				held[piece] = held[piece] || anchored[p] || system.InverseMasses[p] == 0.0f;
				const float speed =
					(system.Positions[p] - kept.Steps[k - 1].System.Positions[p]).Magnitude() / input.Delta;
				fastest[piece] = std::max(fastest[piece], speed);
			}
			// The same free pieces as `PiecesOf` listed after the tick before.
			size_t free = 0, still = 0, freeParticles = 0, stillParticles = 0;
			std::vector<uint8_t> unstill(n, 1), heldOnly(n, 1);
			std::vector<std::vector<uint8_t>> each;
			for (const auto &[piece, list] : members) {
				if (held[piece]) continue;
				++free;
				freeParticles += list.size();
				out.FastestFree = std::max(out.FastestFree, fastest[piece]);
				std::vector<uint8_t> &alone = each.emplace_back(n, 0);
				for (const uint32_t p : list) {
					alone[p] = 1;
					heldOnly[p] = 0;
				}
				if (fastest[piece] < SPLIT_STILL) {
					++still;
					stillParticles += list.size();
					for (const uint32_t p : list)
						unstill[p] = 0;
				}
			}
			CHECK(free == kept.Free.at(TickOf(input.Name) - 1));
			size_t cut = 0;
			const double whole = SolveTime(input, system);
			const double unstillTime = still ? SolveTime(input, Subset(system, unstill, cut)) : whole;
			const double heldTime = free ? SolveTime(input, Subset(system, heldOnly, cut)) : whole;
			double largest = 0.0;
			for (const std::vector<uint8_t> &alone : each)
				largest = std::max(largest, SolveTime(input, Subset(system, alone, cut)));
			++out.Steps;
			out.Particles = n;
			out.Pieces = std::max(out.Pieces, members.size());
			out.Free = std::max(out.Free, free);
			out.FreeStill = std::max(out.FreeStill, still);
			out.FreeParticles = std::max(out.FreeParticles, freeParticles);
			out.StillParticles = std::max(out.StillParticles, stillParticles);
			out.Cut += cut;
			out.Whole += whole;
			out.Unstill += unstillTime;
			out.Held += heldTime;
			out.LargestFree += largest;
			out.Split += std::max(heldTime, largest);
		}
		const double steps = double(out.Steps);
		out.Whole /= steps;
		out.Unstill /= steps;
		out.Held /= steps;
		out.LargestFree /= steps;
		out.Split /= steps;
		return out;
	}

	void PrintShares(const char *scene, scene::ClothSolver solver, int rate, const SplitShares &s) {
		auto share = [](double part, double whole) { return whole > 0.0 ? 100.0 * part / whole : 0.0; };
		std::printf(
			"split probe: %s %s %d ticks: %zu particles, %zu pieces, "
			"%zu free (%zu particles), %zu free still (%zu particles), "
			"fastest free %.2f studs/s | us a step: whole %.1f, "
			"less free still %.1f (still share %.1f%%), "
			"held alone %.1f (free share %.1f%%), largest free piece %.1f, "
			"split's largest island %.1f (cut %.1f%%) | "
			"colliders %zu, free dropped %zu (free share %.1f%%) | "
			"last step %.1f, free dropped %.1f (saves %.1f%%) | "
			"whole links cut %zu over %zu steps\n",
			scene,
			solver == scene::ClothSolver::VBD ? "VBD" : "XPBD",
			rate,
			s.Particles,
			s.Pieces,
			s.Free,
			s.FreeParticles,
			s.FreeStill,
			s.StillParticles,
			s.FastestFree,
			s.Whole,
			s.Unstill,
			share(s.Whole - s.Unstill, s.Whole),
			s.Held,
			share(s.Whole - s.Held, s.Whole),
			s.LargestFree,
			s.Split,
			share(s.Whole - s.Split, s.Whole),
			s.Colliders,
			s.HeldColliders,
			share(double(s.Colliders - std::min(s.Colliders, s.HeldColliders)), double(s.Colliders)),
			s.LastKept,
			s.LastDropped,
			share(s.LastKept - s.LastDropped, s.LastKept),
			s.Cut,
			s.Steps
		);
	}

	// A window's steps with sleep off and on (cloth-pieces.md PS13), each
	// pair timed in turn so load falls on both alike: the mean us a step,
	// the share of the slept steps' time the sleep phase took, and the
	// particles asleep on the last.
	struct SleepShares {
		double Off = 0.0, On = 0.0, SleepPhase = 0.0;
		size_t Sleeping = 0;
	};

	SleepShares SleepTimes(const SplitRun &off, const SplitRun &on) {
		SleepShares out;
		REQUIRE(off.Steps.size() == on.Steps.size());
		const PoolOf single(std::nullopt);
		double sleep = 0.0, total = 0.0;
		for (size_t k = 1; k < on.Steps.size(); ++k) {
			out.Off += SolveTime(off.Steps[k], off.Steps[k].System);
			out.On += SolveTime(on.Steps[k], on.Steps[k].System);
			deform::ParticleSystem run;
			deform::CopyInputs(on.Steps[k].System, run);
			deform::detail::StepProfile profile;
			run.Profile = &profile;
			(void)run.Step(on.Steps[k].Delta, on.Steps[k].Solve, on.Steps[k].Colliders);
			sleep += double(profile.Nanoseconds[size_t(deform::detail::StepPhase::Sleep)]);
			total += double(profile.Total());
		}
		out.Off /= double(on.Steps.size() - 1);
		out.On /= double(on.Steps.size() - 1);
		out.SleepPhase = total > 0.0 ? 100.0 * sleep / total : 0.0;
		out.Sleeping = on.Steps.back().System.SleepingCount();
		return out;
	}

	void PrintSleep(
		const char *scene,
		scene::ClothSolver solver,
		int rate,
		const SplitShares &shares,
		const SleepShares &s,
		const SplitRun &on
	) {
		// The first tick from which every free piece stays still, and the
		// first from which every free particle sleeps, to the window's end.
		uint64_t rest = 0, slept = 0;
		for (auto at = on.Still.rbegin(); at != on.Still.rend() && at->second; ++at)
			rest = at->first;
		for (auto at = on.Sleeping.rbegin();
			 at != on.Sleeping.rend() && at->second > 0 && at->second == on.FreeParticles.at(at->first);
			 ++at)
			slept = at->first;
		auto seconds = [&](uint64_t tick) {
			return tick > 0 && on.Cut > 0 ? double(tick) / rate - double(on.Cut) / rate : -1.0;
		};
		std::printf(
			"sleep probe: %s %s %d ticks: us a step off %.1f, on %.1f (cut %.1f%%, still share %.1f%%), "
			"DropPiece saves %.1f%% | %zu asleep | sleep phase %.2f%% of the step | "
			"still from %.2f s after the cut, all asleep from %.2f s\n",
			scene,
			solver == scene::ClothSolver::VBD ? "VBD" : "XPBD",
			rate,
			s.Off,
			s.On,
			s.Off > 0.0 ? 100.0 * (s.Off - s.On) / s.Off : 0.0,
			shares.Whole > 0.0 ? 100.0 * (shares.Whole - shares.Unstill) / shares.Whole : 0.0,
			shares.LastKept > 0.0 ? 100.0 * (shares.LastKept - shares.LastDropped) / shares.LastKept : 0.0,
			s.Sleeping,
			s.SleepPhase,
			seconds(rest),
			seconds(slept)
		);
	}
}

TEST_CASE("split probe: free pieces' share of a torn group's solve and gather", "[.][split-probe]") {
	// cloth-pieces.md PS10. `MONO_SPLIT_PROBE` picks one scene (ladder, wall
	// or shredder); unset, all three.
	// PS13: the PS10 readings with sleep off, then each window again with
	// sleep on, timed against them.
	const char *only = std::getenv("MONO_SPLIT_PROBE");
	auto wants = [&](const char *scene) { return only == nullptr || std::string_view(only) == scene; };
	struct SleepOn {
		~SleepOn() {
			deform::SetClothSleep(true);
		}
	} restore;
	auto measure = [&](const char *name, scene::ClothSolver solver, int rate, auto &&run) {
		deform::SetClothSleep(false);
		const SplitRun kept = run(false), dropped = run(true);
		deform::SetClothSleep(true);
		const SplitRun on = run(false);
		const SplitShares shares = Shares(kept, dropped);
		PrintShares(name, solver, rate, shares);
		PrintSleep(name, solver, rate, shares, SleepTimes(kept, on), on);
		std::fflush(stdout);
	};
	for (const scene::ClothSolver solver : {scene::ClothSolver::XPBD, scene::ClothSolver::VBD})
		for (const int rate : {60, 30}) {
			if (wants("ladder"))
				measure("ladder 16 kg", solver, rate, [&](bool drop) {
					return LadderSplit(solver, rate, drop);
				});
			if (wants("wall"))
				for (const float speed : {15.0f, 80.0f}) {
					const std::string name = "tear wall " + std::to_string(int(speed)) + " studs/s";
					measure(name.c_str(), solver, rate, [&](bool drop) {
						return WallSplit(solver, rate, speed, drop);
					});
				}
			if (wants("shredder"))
				measure("shredder", solver, rate, [&](bool drop) {
					return ShredderSplit(solver, rate, drop);
				});
		}
}

namespace {
	// cloth-pieces.md PS13: a 12 x 12 sheet (10 x 10 unless `WHOLE`) 4 studs square
	// hanging from its top edge over a floor, its bottom half cut off (pinned 1.5 studs off
	// for two steps, as the shredder cuts) to fall a stud and lie on the
	// floor as a free scrap. With `second`, a free 6 x 6 sheet 2 studs
	// square lies flat on a shelf 2 studs over where the scrap lies, until
	// the shelf is moved out from under it (`Pull`) and it falls on the
	// scrap. Self contact is on, so the two meet.
	struct SleepWorld {
		ecs::Store Store{"sleep"};
		ecs::Scheduler Scheduler;
		ecs::Entity Group, Sheet, Second, Shelf, Ball;
		int Rate = 60;
		static constexpr uint32_t SIDE = WHOLE ? 12 : 10;
		static constexpr core::Vector3 SHELF{0, 4.0f, 1.8f};
		// The scrap's particles in the sheet, by column and row.
		std::vector<std::pair<uint32_t, uint32_t>> Scrap;

		SleepWorld(scene::ClothSolver solver, int rate, bool second) : Rate(rate) {
			scene::EnsureClassTree();
			physics::PreparePhysicsWorld(Store);
			physics::RegisterPhysicsSystems(Scheduler);
			deform::RegisterClothSystem(Scheduler, false);
			scene::PrepareGravity(Store);
			scene::RegisterGravitySystem(Scheduler);
			Part(core::Vector3(30, 1, 30), core::Vector3(0, -0.5f, 0), true);
			Group = engine::deform::test::MakeHeavy(Store, scene::ClothGroupClass());
			REQUIRE(Store.SetParent(Group, scene::WorkspaceOf(Store)));
			auto *settings = Store.GetMutable<scene::ClothGroup>(Group);
			settings->CollisionMode = scene::ClothCollisionMode::Edge;
			settings->Substeps = 12;
			settings->Iterations = 3;
			settings->Thickness = 0.08f;
			settings->SelfCollision = true;
			settings->Solver = solver;
			Sheet = Lattice(SIDE, 4.0f, core::CFrame(core::Vector3(0, 3.2f, 0)));
			Anchor(Sheet, ecs::NULL_ENTITY);
			if (!second) return;
			Shelf = Part(core::Vector3(2.4f, 0.2f, 2.4f), SHELF, true);
			Second = Lattice(
				6,
				2.0f,
				core::CFrame(SHELF + core::Vector3(0, 0.25f, 0)) * core::CFrame::Angles(-1.5707963f, 0, 0)
			);
		}

		ecs::Entity Part(const core::Vector3 &size, const core::Vector3 &at, bool collide) {
			const ecs::Entity part = Store.CreateInstance(scene::PartClass());
			REQUIRE(Store.SetParent(part, scene::WorkspaceOf(Store)));
			REQUIRE(Store.SetProperty(part, core::Name("Size"), &size, sizeof(size)));
			Move(part, at);
			const bool anchored = true;
			REQUIRE(Store.SetProperty(part, core::Name("Anchored"), &anchored, sizeof(anchored)));
			REQUIRE(Store.SetProperty(part, core::Name("CanCollide"), &collide, sizeof(collide)));
			return part;
		}

		void Move(ecs::Entity part, const core::Vector3 &at) {
			const core::CFrame frame(at);
			REQUIRE(Store.SetProperty(part, core::Name("CFrame"), &frame, sizeof(frame)));
		}

		ecs::Entity Lattice(uint32_t side, float size, const core::CFrame &origin) {
			const ecs::Entity lattice = Store.CreateInstance(scene::ClothLatticeClass());
			REQUIRE(Store.SetParent(lattice, Group));
			auto *row = Store.GetMutable<scene::ClothLattice>(lattice);
			row->Columns = row->Rows = int32_t(side);
			row->Width = row->Height = size;
			row->TearStretch = 1.5f;
			row->Origin = origin;
			return lattice;
		}

		void Anchor(ecs::Entity lattice, ecs::Entity target) {
			const ecs::Entity anchor = Store.CreateInstance(scene::ClothAnchorClass());
			REQUIRE(Store.SetParent(anchor, lattice));
			Store.GetMutable<scene::ClothAnchor>(anchor)->Edge = scene::ClothEdge::Top;
			Store.GetMutable<scene::ClothAnchor>(anchor)->Target = target;
		}

		void Tick() {
			Scheduler.Tick(Store, 1.0f / float(Rate));
		}

		// Half a second, then the cut: the scrap's rows pinned 1.5 studs
		// toward +z for two steps and let go.
		void Cut() {
			for (int tick = 0; tick < Rate / 2; ++tick)
				Tick();
			const auto particles = deform::ParticlesOf(Store, Sheet);
			REQUIRE(particles);
			const bool topFirst = particles->Positions[0].Y > particles->Positions[(SIDE - 1) * SIDE].Y;
			for (uint32_t r = 0; r < SIDE; ++r)
				for (uint32_t c = 0; c < SIDE; ++c) {
					if ((topFirst ? r : SIDE - 1 - r) < SIDE / 2) continue;
					const core::Vector3 at = particles->Positions[r * SIDE + c] + core::Vector3(0, 0, 1.5f);
					REQUIRE(deform::Place(Store, Sheet, c, r, at));
					REQUIRE(deform::Pin(Store, Sheet, c, r, true));
					Scrap.emplace_back(c, r);
				}
			Tick();
			Tick();
			for (const auto &[c, r] : Scrap)
				REQUIRE(deform::Pin(Store, Sheet, c, r, false));
		}

		std::vector<core::Vector3> ScrapPlaces() const {
			const auto particles = deform::ParticlesOf(Store, Sheet);
			REQUIRE(particles);
			std::vector<core::Vector3> places;
			for (const auto &[c, r] : Scrap)
				places.push_back(particles->Positions[r * SIDE + c]);
			return places;
		}

		// Moves the shelf 40 studs aside in one tick, far over the scrap.
		void Pull() {
			Move(Shelf, SHELF + core::Vector3(40, 0, 0));
		}

		// The scrap's middle as it lies.
		core::Vector3 Middle() const {
			core::Vector3 middle;
			const std::vector<core::Vector3> places = ScrapPlaces();
			for (const core::Vector3 &p : places)
				middle = middle + p / float(places.size());
			return middle;
		}

		// A free ball 1 stud across, dropped from `from`.
		void Drop(const core::Vector3 &from) {
			Ball = Store.CreateInstance(scene::PartClass());
			REQUIRE(Store.SetParent(Ball, scene::WorkspaceOf(Store)));
			auto write = [&](const char *property, const auto &value) {
				REQUIRE(Store.SetProperty(Ball, core::Name(property), &value, sizeof(value)));
			};
			write("Shape", core::Name("Ball"));
			write("Size", core::Vector3(1, 1, 1));
			write("CFrame", core::CFrame(from));
			write("Anchored", false);
		}

		uint64_t Hash() const {
			uint64_t hash = 1469598103934665603ull;
			for (const ecs::Entity lattice : {Sheet, Second}) {
				if (lattice == ecs::NULL_ENTITY) continue;
				const auto particles = deform::ParticlesOf(Store, lattice);
				REQUIRE(particles);
				for (const core::Vector3 &p : particles->Positions)
					for (const float v : {p.X, p.Y, p.Z})
						hash = (hash ^ std::bit_cast<uint32_t>(v)) * 1099511628211ull;
			}
			return hash;
		}
	};

	// One run of `SleepWorld`: the scrap cut, then at tick `at` after the
	// cut the ball dropped 2.5 studs over the scrap's middle (`ball`) or the
	// shelf pulled, then a second and a half more. Unless `WHOLE`, 1 s after the ball, which
	// falls for 0.4 s, and 0.8 s after the shelf. With `base`, the ball drops where it did there, so a scrap
	// that crept a hair does not move it. With `twin` too (and sleep off), the twin of that run: on each tick
	// the scrap or the second sheet woke there, it is placed, at rest, where it slept, so from then on the
	// two start from the same places and speeds, or with the scrap `nudge` off them.
	struct SleepRun {
		// Per tick after the cut: the scrap's and the second sheet's sleeping
		// particles and their places.
		std::vector<size_t> Sleeping, SecondSleeping;
		std::vector<std::vector<core::Vector3>> Places, SecondPlaces;
		// Per tick while the meter watches: whether the group's island was
		// judged, and what its step made (`Remainder`).
		std::vector<uint8_t> Judged;
		std::vector<double> Made;
		core::Vector3 DroppedFrom;
		uint64_t Hash = 0;
	};

	SleepRun RunSleep(
		scene::ClothSolver solver,
		int rate,
		bool ball,
		int at,
		const SleepRun *base = nullptr,
		bool twin = false,
		const core::Vector3 &nudge = core::Vector3()
	) {
		SleepWorld world(solver, rate, !ball);
		world.Cut();
		SleepRun run;
		const uint32_t side = ball ? 0 : 6;
		auto secondPlaces = [&] {
			std::vector<core::Vector3> places;
			if (side == 0) return places;
			const auto particles = deform::ParticlesOf(world.Store, world.Second);
			REQUIRE(particles);
			places.assign(particles->Positions.begin(), particles->Positions.end());
			return places;
		};
		auto woke = [&](const std::vector<size_t> &sleeping, int tick) {
			return tick > 0 && sleeping[size_t(tick) - 1] > 0 && sleeping[size_t(tick)] == 0;
		};
		const int end = at + (WHOLE ? 3 * rate / 2 : ball ? rate : rate * 4 / 5);
		for (int tick = 0; tick < end; ++tick) {
			if (tick == at && ball) {
				run.DroppedFrom =
					base != nullptr ? base->DroppedFrom : world.Middle() + core::Vector3(0, 2.5f, 0);
				world.Drop(run.DroppedFrom);
			}
			if (tick == at && !ball) world.Pull();
			const SleepRun *woken = twin ? base : nullptr;
			if (woken != nullptr && woke(woken->Sleeping, tick))
				for (size_t k = 0; k < world.Scrap.size(); ++k) {
					const auto &[c, r] = world.Scrap[k];
					REQUIRE(
						deform::Place(
							world.Store, world.Sheet, c, r, woken->Places[size_t(tick) - 1][k] + nudge
						)
					);
				}
			if (woken != nullptr && side > 0 && woke(woken->SecondSleeping, tick))
				for (uint32_t k = 0; k < side * side; ++k)
					REQUIRE(
						deform::Place(
							world.Store,
							world.Second,
							k % side,
							k / side,
							woken->SecondPlaces[size_t(tick) - 1][k]
						)
					);
			world.Tick();
			run.Sleeping.push_back(deform::SleepingOf(world.Store, world.Sheet));
			run.SecondSleeping.push_back(side > 0 ? deform::SleepingOf(world.Store, world.Second) : 0);
			run.Places.push_back(world.ScrapPlaces());
			run.SecondPlaces.push_back(secondPlaces());
			if (const auto record = deform::ClothEnergyOf(world.Store)) {
				REQUIRE(record->Islands.size() == 1);
				run.Judged.push_back(record->Islands[0].Judged() ? 1 : 0);
				run.Made.push_back(record->Islands[0].Remainder());
			}
		}
		run.Hash = world.Hash();
		return run;
	}

	// The most any scrap particle of `a` is from its place in `b` over
	// ticks [from, to).
	float Apart(const SleepRun &a, const SleepRun &b, size_t from, size_t to) {
		float most = 0.0f;
		for (size_t t = from; t < to && t < a.Places.size(); ++t)
			for (size_t k = 0; k < a.Places[t].size(); ++k)
				most = std::max(most, (a.Places[t][k] - b.Places[t][k]).Magnitude());
		return most;
	}
}

namespace {
	// cloth-pieces.md PS13: the scrap of `SleepWorld` falls asleep, the ball
	// or the second sheet comes, and the woken scrap is held to its twin.
	void CheckSleepWake(scene::ClothSolver solver, int rate, bool ball) {
		INFO(
			(solver == scene::ClothSolver::VBD ? "VBD" : "XPBD")
			<< " at " << rate << (ball ? ", ball" : ", piece")
		);
		struct SleepOn {
			~SleepOn() {
				deform::SetClothSleep(true);
			}
		} restore;
		// The ball or the falling sheet comes 1.2 s after the cut (1 s unless `WHOLE`), by
		// when the still scrap has slept for a while.
		deform::SetClothSleep(true);
		const int at = WHOLE ? rate * 6 / 5 : rate;
		deform::WatchClothEnergy();
		const SleepRun on = RunSleep(solver, rate, ball, at);
		deform::SetClothSleep(false);
		const SleepRun off = RunSleep(solver, rate, ball, at, &on);
		deform::UnwatchClothEnergy();
		const SleepRun twin = RunSleep(solver, rate, ball, at, &on, true);
		deform::SetClothSleep(true);
		const size_t scrap = on.Places[0].size();
		size_t slept = 0;
		while (slept < size_t(at) && on.Sleeping[slept] != scrap)
			++slept;
		REQUIRE(slept + size_t(rate) / (WHOLE ? 4 : 6) < size_t(at));
		for (size_t t = slept; t < size_t(at); ++t)
			CHECK(on.Sleeping[t] == scrap);
		// Where one is captured below, it stands for a pool of three.
		std::vector<std::optional<unsigned>> pools;
		if (WHOLE) pools = {std::nullopt, 1u};
		if (solver != scene::ClothSolver::XPBD) pools.emplace_back(3u);
		for (const std::optional<unsigned> workers : pools) {
			const PoolOf pool(workers);
			CHECK(RunSleep(solver, rate, ball, at).Hash == on.Hash);
		}
		// It wakes no later than the tick the never slept scrap first moves
		// faster than STILL_SPEED, which is when it is met.
		size_t woke = size_t(at), moved = size_t(at);
		while (woke < on.Sleeping.size() && on.Sleeping[woke] == scrap)
			++woke;
		auto fastest = [&](const SleepRun &run, size_t t) {
			float most = 0.0f;
			for (size_t k = 0; k < scrap; ++k)
				most = std::max(most, (run.Places[t][k] - run.Places[t - 1][k]).Magnitude() * float(rate));
			return most;
		};
		while (moved < off.Places.size() && fastest(off, moved) < deform::STILL_SPEED)
			++moved;
		REQUIRE(moved < off.Places.size());
		CHECK(woke <= moved);
		CHECK(on.Sleeping[moved] == 0);
		// From the wake on, for a second (half of one unless `WHOLE`), the woken scrap
		// moves as its twin that never slept but started from the same places and speeds.
		const size_t to = woke + size_t(rate) / (WHOLE ? 1 : 2);
		REQUIRE(to <= on.Places.size());
		// XPBD keeps nothing from step to step but places and speeds, which the
		// twin is given, so the two run the same sums: not a bit apart.
		// VBD also keeps what its links and contacts learned (warm start),
		// which no script can give the twin: the woken scrap starts within
		// 1e-4 studs of it, an eight hundredth of its thickness. Contact then
		// grows any such gap, so for the rest of that time it is held to what
		// three twins nudged that far grow to.
		const size_t met = std::max(moved, woke) + 1;
		const float sameStart = Apart(on, twin, woke, to), untilMet = Apart(on, twin, woke, met);
		float nudged = 0.0f;
		if (solver == scene::ClothSolver::VBD) {
			CHECK(untilMet <= 1e-4f);
			deform::SetClothSleep(false);
			for (const core::Vector3 nudge :
				 {core::Vector3(1e-4f, 0, 0), core::Vector3(0, 1e-4f, 0), core::Vector3(0, 0, 1e-4f)})
				nudged = std::max(
					nudged, Apart(RunSleep(solver, rate, ball, at, &on, true, nudge), twin, woke, to)
				);
			deform::SetClothSleep(true);
			CHECK(sameStart <= nudged);
		} else {
			CHECK(sameStart == 0.0f);
		}
		float went = 0.0f;
		for (size_t t = woke; t < to; ++t)
			for (size_t k = 0; k < scrap; ++k)
				went = std::max(went, (on.Places[t][k] - on.Places[woke - 1][k]).Magnitude());
		std::printf(
			"sleep wake: %s %d ticks %s: asleep %.3f s after the cut, woke %d ticks before it moved, moved "
			"%.3f studs "
			"in the time after; from its twin %.7f studs until met and %.7f over it all (nudged twins "
			"%.5f); "
			"%.5f from the scrap never slept\n",
			solver == scene::ClothSolver::VBD ? "VBD" : "XPBD",
			rate,
			ball ? "ball" : "piece",
			double(slept + 1) / rate,
			int(moved) - int(woke),
			double(went),
			double(untilMet),
			double(sameStart),
			double(nudged),
			double(Apart(on, off, woke, to))
		);
		CHECK(went > 0.1f);
		// The meter judges every step the scrap never slept had judged, the
		// sleeper counted as held, and no step while it sleeps makes energy.
		CHECK(on.Judged == off.Judged);
		for (size_t t = slept; t < size_t(at); ++t)
			CHECK(on.Made[t] <= 0.0);
		// Captured, each XPBD step after the cut runs again from its file to
		// the next one's bits, falling asleep and waking among them. VBD's
		// multipliers are not captured, so its steps do not replay so.
		if (solver != scene::ClothSolver::XPBD) return;
		const std::filesystem::path directory = StartCapture("sleep-wake");
		const SleepRun captured = [&] {
			const PoolOf pool(3u);
			return RunSleep(solver, rate, ball, at);
		}();
		const std::vector<deform::StepInput> steps = EndCapture(directory);
		CHECK(captured.Hash == on.Hash);
		const size_t first = steps.size() - on.Places.size();
		size_t sleeping = 0, same = 0;
		for (size_t k = first; k + 1 < steps.size(); ++k) {
			deform::ParticleSystem run;
			deform::CopyInputs(steps[k].System, run);
			(void)run.Step(steps[k].Delta, steps[k].Solve, steps[k].Colliders);
			const deform::ParticleSystem &next = steps[k + 1].System;
			sleeping += run.Asleep.empty() ? 0 : 1;
			same +=
				run.Positions == next.Positions && run.Previous == next.Previous && run.Asleep == next.Asleep;
		}
		CHECK(sleeping >= size_t(at) - slept);
		CHECK(same + first + 1 == steps.size());
	}
}

TEST_CASE("a still scrap of torn cloth sleeps, and a ball wakes it as one that never slept", "[deform]") {
	CheckSleepWake(scene::ClothSolver::XPBD, 60, true);
	if (WHOLE) CheckSleepWake(scene::ClothSolver::XPBD, 30, true);
}

TEST_CASE(
	"a still scrap of torn cloth sleeps, and a piece that falls on it wakes it as one that never slept",
	"[deform]"
) {
	CheckSleepWake(scene::ClothSolver::XPBD, 30, false);
	if (WHOLE) CheckSleepWake(scene::ClothSolver::XPBD, 60, false);
}

TEST_CASE(
	"a still scrap of VBD cloth sleeps, wakes the step a ball or a falling piece reaches it and moves as "
	"one never slept",
	SIMS_CASE
) {
	CheckSleepWake(scene::ClothSolver::VBD, GENERATE(60, 30), GENERATE(true, false));
}
#endif

TEST_CASE("a world with no cloth in it costs the cloth step nothing", "[deform][idle]") {
	Scene scene;
	const auto step = [&] { scene.Run(1, true); };
	const auto first = testing::CountWork(step);
	CHECK(first["deform.cloth.groups.step"].Changed == 1);
	CHECK(first["deform.cloth.groups.build"].Hits == 1);
	CHECK(testing::CountWork(step)["deform.cloth.groups.build"].Hits == 0);
	scene.Store.DestroyInstance(scene.Group);
	CHECK(testing::CountWork(step)["deform.cloth.groups.step"].Hits == 1);
	CHECK(testing::CountWork(step)["deform.cloth.groups.step"].Hits == 0);
}
