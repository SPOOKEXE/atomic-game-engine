// A mesh's collision geometry is the same on every host that has the bytes.
//
// **The claim is that a headless server and a client agree about a hull.** A
// `scene::Collider` names its geometry with a string, resolved through
// `scene::CollisionShapes`, and until v0.17 the only thing that ever filled that
// table was the client, inline, on the frame an asset arrived. A server had mesh
// colliders it could not resolve, so every one of them fell back silently to the
// part's bound - a client and a server disagreeing about where a player stands
// while both look self-consistent.
//
// What is tested here is that the two paths in - a client's arriving asset and a
// server's content store - produce the same geometry out, that the built-ins are
// present before any content is, and that one unreadable entry in a store costs
// only that entry.
//
// The hull and the soup themselves are tested in `collision`; this suite is
// about the wiring.

#include <engine/assets/AssetKind.hpp>
#include <engine/assets/Builtin.hpp>
#include <engine/assets/ChunkStore.hpp>
#include <engine/assets/ContentHash.hpp>
#include <engine/assets/Manifest.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/assets/Signature.hpp>
#include <engine/collision/CompoundHull.hpp>
#include <engine/collision/ConvexHull.hpp>
#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CollisionContent.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.game.collisioncontent");

using engine::assets::AssetKind;
using engine::assets::ChunkEntry;
using engine::assets::ChunkStore;
using engine::assets::Hasher;
using engine::assets::Manifest;
using engine::assets::MeshData;
using engine::assets::MeshVertex;
using engine::assets::SignatureBytes;
using engine::core::Name;
using engine::game::AddBuiltinCollisionShapes;
using engine::game::AddCollisionShapes;
using engine::game::AddCollisionShapesFrom;
using engine::game::MergeCollisionShapes;
using engine::game::RecordBuiltinCollisionShapes;
using engine::scene::CollisionShapes;
using engine::scene::CollisionShapesOf;

namespace fs = std::filesystem;

namespace {
	MeshVertex At(float x, float y, float z) {
		return MeshVertex{{x, y, z}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}};
	}

	// A unit box, which is the smallest thing with a hull worth checking.
	MeshData Box() {
		MeshData mesh;
		mesh.Vertices = {
			At(-1.0f, -1.0f, -1.0f),
			At(1.0f, -1.0f, -1.0f),
			At(1.0f, 1.0f, -1.0f),
			At(-1.0f, 1.0f, -1.0f),
			At(-1.0f, -1.0f, 1.0f),
			At(1.0f, -1.0f, 1.0f),
			At(1.0f, 1.0f, 1.0f),
			At(-1.0f, 1.0f, 1.0f),
		};
		mesh.Indices = {
			0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4,
			3, 7, 6, 3, 6, 2, 0, 4, 7, 0, 7, 3, 1, 2, 6, 1, 6, 5,
		};
		mesh.ComputeBounds();
		return mesh;
	}

	std::vector<std::byte> Encoded(const MeshData &mesh) {
		engine::core::ByteWriter writer;
		REQUIRE(engine::assets::Mesh::Write(writer, mesh));
		const std::span<const std::byte> written = writer.Bytes();
		return std::vector<std::byte>(written.begin(), written.end());
	}

	std::vector<std::byte> Bytes(std::string_view text) {
		std::vector<std::byte> data(text.size());
		std::memcpy(data.data(), text.data(), text.size());
		return data;
	}

	struct Tree {
		fs::path Root;

		Tree() {
			static int serial = 0;
			Root = fs::temp_directory_path() / ("atomic-collision-content-" + std::to_string(++serial));
			std::error_code failure;
			fs::remove_all(Root, failure);
		}

		~Tree() {
			std::error_code failure;
			fs::remove_all(Root, failure);
		}
	};

	// Puts one asset in the store as a single chunk and names it in the manifest.
	void Publish(
		ChunkStore &store,
		Manifest &manifest,
		std::string name,
		AssetKind kind,
		const std::vector<std::byte> &bytes
	) {
		const engine::assets::ContentHash hash = Hasher::Of(bytes);
		REQUIRE(store.Write(hash, bytes));
		manifest.AddAsset(
			std::move(name), kind, {ChunkEntry{.Hash = hash, .Bytes = static_cast<uint32_t>(bytes.size())}}
		);
	}

	// Names it in the manifest and deliberately does not write the chunk.
	void Announce(Manifest &manifest, std::string name, AssetKind kind, const std::vector<std::byte> &bytes) {
		manifest.AddAsset(
			std::move(name),
			kind,
			{ChunkEntry{.Hash = Hasher::Of(bytes), .Bytes = static_cast<uint32_t>(bytes.size())}}
		);
	}
}

TEST_CASE(
	"a mesh bakes into both a hull and a triangle soup, and a nameless or empty one into nothing",
	"[game][collision]"
) {
	// A mesh bakes into both a hull and a triangle soup.
	{
		// **Both, because which one a part wants is authoring.**
		// `BasePart.CollisionShape` can change after the mesh has arrived, so baking
		// only the kind in use when the bytes landed would leave the other
		// unreachable until a reload.
		CollisionShapes shapes;
		AddCollisionShapes(shapes, Name("props/crate.amesh"), Box());

		const auto *hull = shapes.FindHull(Name("props/crate.amesh"));
		const auto *soup = shapes.FindMesh(Name("props/crate.amesh"));
		REQUIRE(hull != nullptr);
		REQUIRE(soup != nullptr);

		CHECK(hull->Solid());
		CHECK(soup->TriangleCount() == 12);
	}

	// A nameless mesh puts no row in the table.
	{
		// Nothing could ever ask for it, and the row would be one more thing every
		// lookup walks past.
		CollisionShapes shapes;
		AddCollisionShapes(shapes, Name(), Box());
		CHECK(shapes.HullCount() == 0);
		CHECK(shapes.MeshCount() == 0);
	}

	// A mesh with no vertices registers nothing.
	{
		// **Rather than an empty shape.** `SupportPoint` answers the origin for a
		// hull with no points, so registering one gives a part a collider that is a
		// single point at its own position - it stops nothing and says nothing. An
		// unresolved name falls back to the part's bound, which is visible.
		CollisionShapes shapes;
		AddCollisionShapes(shapes, Name("props/empty.amesh"), MeshData{});
		CHECK(shapes.HullCount() == 0);
		CHECK(shapes.MeshCount() == 0);
	}
}

TEST_CASE("the built-in meshes have collision geometry", "[game][collision]") {
	// **The gap that made a `MeshPart` set to `Cube` collide as its bound on
	// every host including the client.** `MakeBuiltin` generates the six rather
	// than shipping files, so they never travel the content path.
	CollisionShapes shapes;
	AddBuiltinCollisionShapes(shapes);

	CHECK(shapes.HullCount() == engine::assets::BUILTIN_MESH_COUNT);
	CHECK(shapes.MeshCount() == engine::assets::BUILTIN_MESH_COUNT);

	for (uint8_t index = 0; index < engine::assets::BUILTIN_MESH_COUNT; index++) {
		const auto which = static_cast<engine::assets::BuiltinMesh>(index);
		const Name name(engine::assets::BuiltinName(which));
		const MeshData rendered = engine::assets::MakeBuiltin(which);

		INFO(name.Text());
		const auto *hull = shapes.FindHull(name);
		const auto *soup = shapes.FindMesh(name);
		REQUIRE(hull != nullptr);
		REQUIRE(soup != nullptr);
		CHECK_FALSE(hull->Points.empty());
		CHECK(hull->Points.size() <= engine::collision::MAXIMUM_HULL_POINTS);
		CHECK(soup->Indices == rendered.Indices);
		REQUIRE(soup->Vertices.size() == rendered.Vertices.size());
		for (size_t vertex = 0; vertex < rendered.Vertices.size(); vertex++) {
			const auto &position = rendered.Vertices[vertex].Position;
			const engine::core::Vector3 point{position[0], position[1], position[2]};
			CHECK(soup->Vertices[vertex] == point);
			CHECK(hull->Bounds.Contains(point));
			for (const auto &face : hull->Faces) {
				CHECK(face.Normal.Dot(point) <= face.Offset + 1.0e-6f);
			}
		}

		if (which == engine::assets::BuiltinMesh::Sphere) {
			const auto centre = (rendered.Minimum + rendered.Maximum) * 0.5f;
			float renderedRadius = 0.0f;
			for (const auto &point : soup->Vertices) {
				renderedRadius = std::max(renderedRadius, (point - centre).Magnitude());
			}
			for (const auto &point : hull->Points) {
				CHECK((point - centre).Magnitude() < renderedRadius * 1.13f);
			}
			for (const auto &face : hull->Faces) {
				CHECK(face.Offset - face.Normal.Dot(centre) >= renderedRadius - 1.0e-6f);
			}
			CHECK((hull->Bounds.Minimum - rendered.Minimum).Magnitude() < 1.0e-6f);
			CHECK((hull->Bounds.Maximum - rendered.Maximum).Magnitude() < 1.0e-6f);
		}

		// **Every one but the two flat quads, which have no volume to hull.**
		// `BuildConvexHull` says so: a degenerate input keeps its points and
		// gets no faces, so `Solid()` is false and support queries still answer.
		// A quad collides as a quad, which is what a quad should do.
		CHECK(
			hull->Solid() ==
			(which != engine::assets::BuiltinMesh::Plane && which != engine::assets::BuiltinMesh::Billboard)
		);
	}
}

TEST_CASE("baking the built-ins twice is the same table", "[game][collision]") {
	// A world may be prepared again - reopened, restored from a replay - and the
	// call is on that path.
	CollisionShapes once;
	AddBuiltinCollisionShapes(once);
	CollisionShapes twice;
	AddBuiltinCollisionShapes(twice);

	CHECK(twice.HullCount() == once.HullCount());
	CHECK(twice.MeshCount() == once.MeshCount());
	for (uint8_t index = 0; index < engine::assets::BUILTIN_MESH_COUNT; index++) {
		const Name name(engine::assets::BuiltinName(static_cast<engine::assets::BuiltinMesh>(index)));
		INFO(name.Text());
		const auto *first = once.FindHull(name);
		const auto *second = twice.FindHull(name);
		REQUIRE(first != nullptr);
		REQUIRE(second != nullptr);
		CHECK(first->Points == second->Points);
		CHECK(first->Loops == second->Loops);
		CHECK(first->Bounds.Minimum == second->Bounds.Minimum);
		CHECK(first->Bounds.Maximum == second->Bounds.Maximum);
		REQUIRE(first->Faces.size() == second->Faces.size());
		for (size_t face = 0; face < first->Faces.size(); face++) {
			CHECK(first->Faces[face].FirstIndex == second->Faces[face].FirstIndex);
			CHECK(first->Faces[face].IndexCount == second->Faces[face].IndexCount);
			CHECK(first->Faces[face].Normal == second->Faces[face].Normal);
			CHECK(first->Faces[face].Offset == second->Faces[face].Offset);
		}
		const auto *firstMesh = once.FindMesh(name);
		const auto *secondMesh = twice.FindMesh(name);
		REQUIRE(firstMesh != nullptr);
		REQUIRE(secondMesh != nullptr);
		CHECK(firstMesh->Vertices == secondMesh->Vertices);
		CHECK(firstMesh->Indices == secondMesh->Indices);
	}
}

TEST_CASE("a content store bakes its meshes and nothing else", "[game][collision]") {
	Tree tree;
	auto opened = ChunkStore::Open(tree.Root, true);
	REQUIRE(opened.has_value());

	Manifest manifest;
	Publish(*opened, manifest, "props/crate.amesh", AssetKind::Mesh, Encoded(Box()));
	Publish(
		*opened, manifest, "art/skin.atex", AssetKind::Texture, Bytes("not a mesh and not claimed to be")
	);

	CollisionShapes shapes;
	CHECK(AddCollisionShapesFrom(shapes, *opened, manifest) == 1);

	CHECK(shapes.FindHull(Name("props/crate.amesh")) != nullptr);
	CHECK(shapes.FindHull(Name("art/skin.atex")) == nullptr);
	CHECK(shapes.HullCount() == 1);
}

TEST_CASE("a store and an arriving asset bake the same hull", "[game][collision]") {
	// **The claim the whole file exists for.** The server reads its store, the
	// client is handed the bytes, and physics on either side has to reach the
	// same answer or the two disagree about where a body stops.
	Tree tree;
	auto opened = ChunkStore::Open(tree.Root, true);
	REQUIRE(opened.has_value());

	Manifest manifest;
	Publish(*opened, manifest, "props/crate.amesh", AssetKind::Mesh, Encoded(Box()));

	CollisionShapes served;
	REQUIRE(AddCollisionShapesFrom(served, *opened, manifest) == 1);

	// What the client does with the same bytes, which is what it does with the
	// mesh it decoded to draw.
	CollisionShapes delivered;
	AddCollisionShapes(delivered, Name("props/crate.amesh"), Box());

	const auto *left = served.FindHull(Name("props/crate.amesh"));
	const auto *right = delivered.FindHull(Name("props/crate.amesh"));
	REQUIRE(left != nullptr);
	REQUIRE(right != nullptr);

	REQUIRE(left->Points.size() == right->Points.size());
	for (size_t index = 0; index < left->Points.size(); index++) {
		INFO("point " << index);
		CHECK(left->Points[index].X == right->Points[index].X);
		CHECK(left->Points[index].Y == right->Points[index].Y);
		CHECK(left->Points[index].Z == right->Points[index].Z);
	}
	CHECK(left->Faces.size() == right->Faces.size());
	CHECK(
		served.FindMesh(Name("props/crate.amesh"))->TriangleCount() ==
		delivered.FindMesh(Name("props/crate.amesh"))->TriangleCount()
	);
}

TEST_CASE("one unusable entry in a store costs only that entry", "[game][collision]") {
	// **Not fatal**, for the reason a server runs every script even when one
	// fails: refusing the whole world over one model nobody is standing on is
	// worse than hosting the rest of it. A store published without baking its
	// models holds entries `Mesh::Read` cannot use, and one missing chunk is a
	// store somebody has pruned.
	Tree tree;
	auto opened = ChunkStore::Open(tree.Root, true);
	REQUIRE(opened.has_value());

	// **Different bytes for the absent one, because the store is content
	// addressed.** Announcing a second copy of the crate's bytes would name a
	// chunk the crate had already written, and the entry would read perfectly.
	MeshData wider = Box();
	for (MeshVertex &vertex : wider.Vertices) {
		vertex.Position[0] *= 3.0f;
	}
	wider.ComputeBounds();

	Manifest manifest;
	Publish(*opened, manifest, "props/broken.amesh", AssetKind::Mesh, Bytes("not a mesh"));
	Announce(manifest, "props/absent.amesh", AssetKind::Mesh, Encoded(wider));
	Publish(*opened, manifest, "props/crate.amesh", AssetKind::Mesh, Encoded(Box()));

	CollisionShapes shapes;
	CHECK(AddCollisionShapesFrom(shapes, *opened, manifest) == 1);
	CHECK(shapes.FindHull(Name("props/crate.amesh")) != nullptr);
	CHECK(shapes.FindHull(Name("props/broken.amesh")) == nullptr);
	CHECK(shapes.FindHull(Name("props/absent.amesh")) == nullptr);
}

TEST_CASE("merging keeps what a world or table already had, and the newer name wins", "[game][collision]") {
	// Merging into a world keeps what the world already had.
	{
		engine::scene::RegisterSceneComponents();
		// **Read-modify-write, because `SetResource` replaces.** A world that lost
		// its terrain the moment a crate streamed in would read as the terrain
		// having no collision at all.
		engine::ecs::Store store("collision.merge");

		CollisionShapes terrain;
		AddCollisionShapes(terrain, Name("world/terrain.amesh"), Box());
		MergeCollisionShapes(store, terrain);

		CollisionShapes crate;
		AddCollisionShapes(crate, Name("props/crate.amesh"), Box());
		MergeCollisionShapes(store, crate);

		const CollisionShapes *held = CollisionShapesOf(store);
		REQUIRE(held != nullptr);
		CHECK(held->FindHull(Name("world/terrain.amesh")) != nullptr);
		CHECK(held->FindHull(Name("props/crate.amesh")) != nullptr);
	}

	// A world takes its meshes one at a time, as a client's content arrives, and keeps every one of them.
	{
		engine::scene::RegisterSceneComponents();
		engine::ecs::Store store("collision.arrivals");
		CHECK(CollisionShapesOf(store) == nullptr);

		// A box as wide as its number, so each shape can be told from the others.
		const auto box = [](size_t width) {
			MeshData mesh = Box();
			for (MeshVertex &vertex : mesh.Vertices)
				vertex.Position[0] *= static_cast<float>(width);
			mesh.ComputeBounds();
			return mesh;
		};
		const auto arrive = [&](Name name, size_t width, bool split) {
			CollisionShapes arrived;
			AddCollisionShapes(arrived, name, box(width));
			if (split) {
				const auto *mesh = arrived.FindMesh(name);
				REQUIRE(mesh != nullptr);
				arrived.SetCompound(
					name, engine::collision::BuildCompoundHull(mesh->Vertices, mesh->Indices)
				);
			}
			MergeCollisionShapes(store, arrived);
		};

		constexpr size_t COUNT = 40;
		std::vector<Name> names;
		for (size_t index = 0; index < COUNT; ++index) {
			names.emplace_back("arrivals/" + std::to_string(index) + ".amesh");
			arrive(names.back(), index + 1, index % 2 == 0);
		}

		const CollisionShapes *held = CollisionShapesOf(store);
		REQUIRE(held != nullptr);
		CHECK(held->HullCount() == COUNT);
		CHECK(held->MeshCount() == COUNT);
		CHECK(held->CompoundCount() == COUNT / 2);
		for (size_t index = 0; index < COUNT; ++index) {
			CAPTURE(index);
			const auto *hull = held->FindHull(names[index]);
			const auto *mesh = held->FindMesh(names[index]);
			REQUIRE(hull != nullptr);
			REQUIRE(mesh != nullptr);
			CHECK(hull->Bounds.Maximum.X == static_cast<float>(index + 1));
			CHECK(mesh->Bounds.Maximum.X == static_cast<float>(index + 1));
			CHECK(mesh->TriangleCount() == 12);
			CHECK((held->FindCompound(names[index]) != nullptr) == (index % 2 == 0));
		}

		// The newer mesh of a name replaces the older, and one that comes without a compound drops the old
		// one.
		const uint64_t before = held->Edition();
		arrive(names[4], 100, false);
		held = CollisionShapesOf(store);
		REQUIRE(held != nullptr);
		CHECK(held->HullCount() == COUNT);
		CHECK(held->MeshCount() == COUNT);
		CHECK(held->CompoundCount() == COUNT / 2 - 1);
		REQUIRE(held->FindHull(names[4]) != nullptr);
		REQUIRE(held->FindMesh(names[4]) != nullptr);
		CHECK(held->FindHull(names[4])->Bounds.Maximum.X == 100.0f);
		CHECK(held->FindMesh(names[4])->Bounds.Maximum.X == 100.0f);
		CHECK(held->FindCompound(names[4]) == nullptr);
		CHECK(held->FindCompound(names[6]) != nullptr);

		// Whoever read the table before that learns which name changed, and no other.
		std::vector<Name> changed;
		REQUIRE(held->ChangedSince(before, changed));
		REQUIRE_FALSE(changed.empty());
		CHECK(std::all_of(changed.begin(), changed.end(), [&](Name name) { return name == names[4]; }));
	}

	// Merging two tables keeps both, and the newer name wins.
	{
		CollisionShapes session;
		AddCollisionShapes(session, Name("props/crate.amesh"), Box());

		MeshData wider = Box();
		for (MeshVertex &vertex : wider.Vertices) {
			vertex.Position[0] *= 4.0f;
		}
		wider.ComputeBounds();

		// A republish of the same name: the store's answer replaces, it does not
		// accumulate a second row.
		CollisionShapes republished;
		AddCollisionShapes(republished, Name("props/crate.amesh"), wider);
		AddCollisionShapes(republished, Name("props/barrel.amesh"), Box());

		MergeCollisionShapes(session, republished);

		CHECK(session.HullCount() == 2);
		const auto *hull = session.FindHull(Name("props/crate.amesh"));
		REQUIRE(hull != nullptr);
		CHECK(hull->Bounds.Maximum.X > 3.0f);

		// The compound split of a mesh goes along with the mesh, and a mesh
		// that arrives without one drops what its name had.
		const Name crate("props/crate.amesh");
		const auto *mesh = republished.FindMesh(crate);
		REQUIRE(mesh != nullptr);
		republished.SetCompound(crate, engine::collision::BuildCompoundHull(mesh->Vertices, mesh->Indices));
		MergeCollisionShapes(session, republished);
		REQUIRE(session.FindCompound(crate) != nullptr);
		CHECK(session.FindCompound(crate)->Hulls.size() == 1);
		CollisionShapes plain;
		AddCollisionShapes(plain, crate, Box());
		MergeCollisionShapes(session, plain);
		CHECK(session.FindCompound(crate) == nullptr);
	}
}

TEST_CASE("nothing falls through a floor whose shape is still being baked", "[game][collision]") {
	using namespace engine;
	// A floor stretched from its mesh collides through a copy fitted to it, one at the
	// mesh's own size through the row of the table.
	const bool stretched = GENERATE(true, false);
	INFO((stretched ? "stretched" : "at the mesh's own size"));
	// Half the floor's height, and half the crate's size.
	const float half = stretched ? 2.0f : 1.0f, small = stretched ? 0.5f : 0.25f;
	scene::RegisterSceneClasses();
	ecs::Store store("collision.arriving");
	ecs::Scheduler systems;
	const ecs::Entity workspace = scene::InstallServices(store);
	physics::PreparePhysicsWorld(store, 4.0f);
	physics::RegisterPhysicsSystems(systems);

	// A square dish: its rim is one above its middle plane and its floor `depth` below.
	const auto dish = [](float depth) {
		MeshData mesh;
		mesh.Vertices = {
			At(-1.0f, 1.0f, -1.0f),
			At(1.0f, 1.0f, -1.0f),
			At(1.0f, 1.0f, 1.0f),
			At(-1.0f, 1.0f, 1.0f),
			At(-0.5f, -depth, -0.5f),
			At(0.5f, -depth, -0.5f),
			At(0.5f, -depth, 0.5f),
			At(-0.5f, -depth, 0.5f),
			// Keeps the box of every dish the same.
			At(-1.0f, -1.0f, -1.0f),
			At(-1.0f, -1.0f, 1.0f),
		};
		mesh.Indices = {4, 6, 5, 4, 7, 6, 0, 5, 1, 0, 4, 5, 1, 6, 2, 1, 5, 6,
						2, 7, 3, 2, 6, 7, 3, 4, 0, 3, 7, 4, 0, 8, 9, 0, 9, 3};
		mesh.ComputeBounds();
		return mesh;
	};
	const Name name("rooms/dish.amesh");

	const auto box = [&](const core::Vector3 &at, const core::Vector3 &extent) {
		const ecs::Entity part = store.CreateInstance(scene::PartClass(), "Part");
		store.SetParent(part, workspace);
		store.Set(part, scene::Transform{core::CFrame(at)});
		store.Set(part, scene::Bounds{extent});
		scene::Collider collider = *store.Get<scene::Collider>(part);
		collider.Extent = extent;
		store.Set(part, collider);
		return part;
	};
	// About the origin.
	const float wide = stretched ? 20.0f : 1.0f;
	const ecs::Entity floor = box({}, {wide, half, wide});
	scene::Visual visual = *store.Get<scene::Visual>(floor);
	visual.Mesh = name;
	store.Set(floor, visual);
	scene::Collider collider = *store.Get<scene::Collider>(floor);
	collider.Shape = scene::ShapeKind::Mesh;
	collider.Geometry = name;
	store.Set(floor, collider);

	const ecs::Entity crate = box({0.0f, 4.0f, 0.0f}, {small, small, small});
	store.Set(crate, *store.Get<scene::RigidBody>(crate));
	store.Set(crate, scene::Simulated{});
	store.Set(crate, scene::Motion{});

	// Where the crate's underside ends up, and the lowest it was.
	const auto settle = [&](float &lowest) {
		float under = 0.0f;
		lowest = 100.0f;
		for (int tick = 0; tick < 240; ++tick) {
			// None while it sleeps.
			if (auto *motion = store.GetMutable<scene::Motion>(crate)) motion->Linear.Y -= 9.81f / 60.0f;
			systems.Tick(store, 1.0f / 60.0f);
			under = store.Get<scene::Transform>(crate)->Frame.Position.Y - small;
			lowest = std::min(lowest, under);
		}
		return under;
	};
	const auto deliver = [&](game::ArrivingCollision &arriving) {
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		size_t given = 0;
		while (arriving.Waiting() != 0 && std::chrono::steady_clock::now() < until) {
			given +=
				arriving.Collect([&](const CollisionShapes &baked) { MergeCollisionShapes(store, baked); });
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return given;
	};

	// The crate lands on the part's box while nothing is known of the mesh.
	game::ArrivingCollision arriving;
	arriving.Bake(name, std::make_shared<const MeshData>(dish(1.0f)));
	CHECK(arriving.Waiting() == 1);
	float lowest = 0.0f;
	CHECK(settle(lowest) == Catch::Approx(half).margin(0.05));
	CHECK(lowest > half - 0.1f);

	// Then on the floor of the dish.
	CHECK(deliver(arriving) == 1);
	CHECK(settle(lowest) == Catch::Approx(-half).margin(0.05));
	CHECK(lowest > -half - 0.1f);

	// Other meshes arrive, and a ray before the next step still reads the dish's own row.
	const collision::TriangleMesh *const row = CollisionShapesOf(store)->FindMesh(name);
	for (int other = 0; other < 40; ++other)
		arriving.Bake(
			Name("rooms/other." + std::to_string(other)), std::make_shared<const MeshData>(dish(0.5f))
		);
	CHECK(deliver(arriving) == 40);
	CHECK(CollisionShapesOf(store)->FindMesh(name) == row);
	// Beside the crate.
	const auto hit =
		physics::Raycast(store, core::Ray{{1.5f * small, 5.0f, 0.0f}, {0.0f, -1.0f, 0.0f}}, 20.0f);
	REQUIRE(hit.has_value());
	CHECK(hit->Owner == floor);
	CHECK(hit->Position.Y == Catch::Approx(-half).margin(0.05));

	// A mesh sent again: the old floor holds until the last of them is ready.
	arriving.Bake(name, std::make_shared<const MeshData>(dish(0.75f)));
	arriving.Bake(name, std::make_shared<const MeshData>(dish(0.5f)));
	arriving.Bake(Name(), std::make_shared<const MeshData>(dish(0.5f)));
	arriving.Bake(Name("rooms/nothing.amesh"), std::make_shared<const MeshData>());
	CHECK(arriving.Waiting() == 2);
	CHECK(settle(lowest) == Catch::Approx(-half).margin(0.05));
	REQUIRE(physics::Teleport(store, crate, core::CFrame({0.0f, 1.5f * half, 0.0f})));
	CHECK(deliver(arriving) == 2);
	CHECK(settle(lowest) == Catch::Approx(-0.5f * half).margin(0.05));
	CHECK(lowest > -0.5f * half - 0.1f);

	// The same bake as the one made at once.
	CollisionShapes atOnce;
	AddCollisionShapes(atOnce, name, dish(0.5f));
	const CollisionShapes *held = CollisionShapesOf(store);
	REQUIRE(held->FindHull(name) != nullptr);
	CHECK(std::ranges::equal(held->FindHull(name)->Points, atOnce.FindHull(name)->Points));
	CHECK(std::ranges::equal(held->FindMesh(name)->Vertices, atOnce.FindMesh(name)->Vertices));
	CHECK(std::ranges::equal(held->FindMesh(name)->Indices, atOnce.FindMesh(name)->Indices));
}

TEST_CASE("the worlds of a process share the shapes of one mesh", "[game][collision]") {
	engine::scene::RegisterSceneClasses();
	const Name name("rooms/box.amesh"), again("rooms/same-box.amesh");
	MeshData taller = Box();
	for (MeshVertex &vertex : taller.Vertices)
		vertex.Position[1] *= 2.0f;
	taller.ComputeBounds();

	CollisionShapes first;
	AddCollisionShapes(first, name, Box());
	AddCollisionShapes(first, again, Box());
	CollisionShapes other;
	AddCollisionShapes(other, name, taller);
	// One bake for one content, whatever it is called and whichever table asks.
	CHECK(first.FindHull(name) == first.FindHull(again));
	CHECK(first.FindMesh(name) == first.FindMesh(again));
	CHECK(other.FindHull(name) != first.FindHull(name));

	engine::ecs::Store server("collision.shared.server"), client("collision.shared.client");
	engine::scene::InstallServices(client);
	engine::physics::PreparePhysicsWorld(client, 4.0f);
	engine::ecs::Scheduler systems;
	engine::physics::RegisterPhysicsSystems(systems);
	MergeCollisionShapes(server, first);
	MergeCollisionShapes(client, first);
	CHECK(CollisionShapesOf(server)->FindMesh(name) == first.FindMesh(name));
	CHECK(CollisionShapesOf(client)->FindMesh(name) == first.FindMesh(name));

	// A world that has them already is left alone.
	const uint64_t edition = CollisionShapesOf(client)->Edition();
	MergeCollisionShapes(client, first);
	CHECK(CollisionShapesOf(client)->Edition() == edition);

	// A replaced shape lives until physics has built its index without it, because a
	// ray asked before that reads the old one.
	systems.Tick(client, 1.0f / 60.0f);
	const std::weak_ptr<const engine::collision::TriangleMesh> old =
		CollisionShapesOf(client)->MeshRowOf(name)->Shape;
	first = {};
	MergeCollisionShapes(server, other);
	MergeCollisionShapes(client, other);
	CHECK(CollisionShapesOf(client)->FindMesh(name) == other.FindMesh(name));
	CHECK(CollisionShapesOf(client)->HoldsReplaced());
	CHECK_FALSE(CollisionShapesOf(server)->HoldsReplaced());
	for (int tick = 0; tick < 3; tick++)
		systems.Tick(client, 1.0f / 60.0f);
	CHECK_FALSE(CollisionShapesOf(client)->HoldsReplaced());

	// The other name still has it, and the last one to let go frees it.
	CHECK_FALSE(old.expired());
	server.ResourceMutable<CollisionShapes>()->Forget(again);
	client.ResourceMutable<CollisionShapes>()->Forget(again);
	// A forgotten shape is kept for the index as a replaced one is.
	CHECK_FALSE(old.expired());
	server.ResourceMutable<CollisionShapes>()->ReleaseReplaced();
	for (int tick = 0; tick < 3; tick++)
		systems.Tick(client, 1.0f / 60.0f);
	CHECK(old.expired());

	// A bake that somebody has overtaken is never handed over.
	engine::game::ArrivingCollision arriving;
	arriving.Bake(name, std::make_shared<const MeshData>(Box()));
	arriving.Bake(again, std::make_shared<const MeshData>(Box()));
	arriving.Forget(name);
	std::vector<Name> given;
	const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
	while (arriving.Waiting() != 0 && std::chrono::steady_clock::now() < until) {
		arriving.Collect([&](const CollisionShapes &baked) {
			for (const auto &row : baked.Hulls)
				given.push_back(row.Name);
		});
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	CHECK(given == std::vector<Name>{again});
}

TEST_CASE("a world gets the built-ins before any content and can still be snapshotted", "[game][collision]") {
	// A world gets the built-ins before any content exists.
	{
		engine::scene::RegisterSceneComponents();
		// The one call every host makes, whatever else it has.
		engine::ecs::Store store("collision.builtins");
		RecordBuiltinCollisionShapes(store);

		const CollisionShapes *held = CollisionShapesOf(store);
		REQUIRE(held != nullptr);
		CHECK(
			held->FindHull(Name(engine::assets::BuiltinName(engine::assets::BuiltinMesh::Cube))) != nullptr
		);
	}

	// A world holding baked shapes can still be snapshotted.
	{
		// **The `engine::render::DrawList` trap, one resource along.** `Store::Save` refuses
		// a resource with no serialisation rather than writing bytes that cannot be
		// read back, and the studio snapshots a universe every time Play is pressed
		// - so the moment every world got collision shapes, every snapshot failed.
		// `scene::RegisterSceneComponents` gives the table an empty writer.
		//
		// **And what comes back is empty**, because a restored world is handed its
		// shapes again by whichever host restored it.
		engine::scene::RegisterSceneComponents();

		engine::ecs::Store store("collision.snapshot");
		RecordBuiltinCollisionShapes(store);
		REQUIRE(CollisionShapesOf(store) != nullptr);
		REQUIRE(CollisionShapesOf(store)->HullCount() != 0);

		engine::core::ByteWriter writer;
		REQUIRE(store.Save(writer));

		engine::ecs::Store restored("collision.snapshot.back");
		engine::core::ByteReader reader(writer.Bytes());
		REQUIRE(restored.Load(reader));

		const CollisionShapes *held = CollisionShapesOf(restored);
		if (held != nullptr) {
			CHECK(held->HullCount() == 0);
			CHECK(held->MeshCount() == 0);
		}

		// The host puts them back, which is what every restore path does.
		RecordBuiltinCollisionShapes(restored);
		CHECK(CollisionShapesOf(restored)->HullCount() == engine::assets::BUILTIN_MESH_COUNT);
	}
}
