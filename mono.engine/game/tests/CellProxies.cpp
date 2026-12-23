// What stands in for cells that are not loaded: baking it, keeping it in step
// with the cells, and showing it to a viewer who walks through.

#include "CellWorld.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/game/CellProxies.hpp>
#include <engine/game/CellStreamer.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Part.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <limits>
#include <map>

TEST_SUITE_ID("engine.game.cellproxies")
TEST_DEPENDS("engine.game.cellstreamer")
TEST_DEPENDS("engine.assets.proxymesh")

using namespace engine;
using namespace engine::game;
using celltest::CellAuthor;
using core::Name;
using core::Vector3;
using ecs::Entity;
using ecs::NULL_ENTITY;
using scene::StreamingCellDeclaration;

namespace {
	constexpr int CELLS = 8;

	// Eight cells in a row along X with a house in each, ten metres apart.
	void FillStreet(ecs::Store &store) {
		CellAuthor town(store);
		const Entity service = scene::WorldStreamingServiceOf(store);
		REQUIRE(town.Set(service, "StreamingRange", 12.0f));
		REQUIRE(town.Set(service, "LeaveRange", 16.0f));
		REQUIRE(town.Set(service, "NearRange", 2.0f));
		REQUIRE(town.Set(service, "GraceSeconds", 0.5f));
		REQUIRE(town.Set(service, "PlaceholderFade", 0.4f));
		REQUIRE(town.Set(service, "FarPlaceholderRange", 30.0f));
		for (int x = 0; x < CELLS; x++) {
			const Entity house = town.Make("Model", "House", town.Workspace);
			const Entity wall =
				town.Part("Wall", house, {float(x) * 10.0f + 5.0f, 4.0f, 5.0f}, {3.0f, 4.0f, 3.0f});
			const Entity roof = town.Part(
				"Roof", house, {float(x) * 10.0f + 5.0f, 8.5f, 5.0f}, {3.5f, 0.5f, 3.5f}, "MeshPart"
			);
			REQUIRE(town.Set(roof, "MeshId", Name("roof.amesh")));
			// A crate that can be pushed is not part of the picture.
			const Entity crate = town.Part("Crate", house, {float(x) * 10.0f + 5.0f, 4.0f, 9.0f});
			for (const Entity still : {wall, roof})
				REQUIRE(town.Set(still, "Anchored", true));
			REQUIRE(town.Set(crate, "Anchored", false));
		}
		scene::DeclareCells(store);
	}

	struct Street {
		assets::MeshData Roof = assets::MakeBuiltin(assets::BuiltinMesh::Wedge);
		uint32_t Asked = 0;
		CellProxySources Sources{
			[this](Name name) {
				Asked++;
				return name == Name("roof.amesh") ? &Roof : nullptr;
			},
			{},
			{}
		};

		CellProxyReport Bake(ecs::Store &store, const CellProxyOptions &options = {}) {
			CellProxyBaker baker(store, "Town", Sources, options);
			while (baker.Done() < baker.Total())
				baker.Advance(3);
			std::string error;
			const bool finished = baker.Finish(store, {}, error);
			INFO(error);
			REQUIRE(finished);
			return baker.Report();
		}
	};

	std::vector<StreamingCellDeclaration> CellsOf(const ecs::Store &store) {
		std::vector<StreamingCellDeclaration> out;
		scene::StreamingIndex index;
		scene::BuildStreamingIndex(store, index);
		for (const Entity row : index.Rows)
			out.push_back(*store.Get<StreamingCellDeclaration>(row));
		std::ranges::sort(out, {}, [](const auto &cell) { return cell.Coordinate.X; });
		return out;
	}

	float ShareOf(const ecs::Store &store, Entity part) {
		const auto *reveal = store.Get<scene::LocalReveal>(part);
		return reveal != nullptr ? reveal->Share : 0.0f;
	}
}

TEST_CASE("a bake gives every cell a proxy and keeps it in step", "[game][streaming][proxy]") {
	parallel::Jobs::Start(3u);
	ecs::Store store("Town");
	FillStreet(store);
	Street street;
	const CellProxyReport first = street.Bake(store);
	CHECK(first.Baked.size() == CELLS + 2);
	CHECK(first.Missing.empty());
	CHECK(StaleCellProxies(store).empty());

	const Entity folder = CellProxyFolder(store);
	REQUIRE(folder != NULL_ENTITY);
	const std::vector<StreamingCellDeclaration> cells = CellsOf(store);
	REQUIRE(cells.size() == CELLS);
	for (int x = 0; x < CELLS; x++) {
		const Entity part = cells[size_t(x)].Placeholder;
		REQUIRE(store.Alive(part));
		CHECK(store.ParentOf(part) == folder);
		// It is nobody's cell, it is seen by nobody until a viewer needs it, and it
		// stands where the house stands, with no crate.
		CHECK_FALSE(store.Has<scene::CellMember>(part));
		CHECK_FALSE(store.Get<scene::Visual>(part)->Visible);
		CHECK_FALSE(store.Has<scene::Simulated>(part));
		const Vector3 at = store.Get<scene::Transform>(part)->Frame.Position;
		const Vector3 half = store.Get<scene::Bounds>(part)->HalfExtent;
		CHECK(at.X == Catch::Approx(x * 10.0f + 5.0f));
		CHECK(at.Y == Catch::Approx(4.5f));
		CHECK(half.X == Catch::Approx(3.5f));
		CHECK(half.Y == Catch::Approx(4.5f));
		CHECK(cells[size_t(x)].FarPlaceholder == cells[size_t(x / 4 * 4)].FarPlaceholder);
	}
	CHECK(cells[0].FarPlaceholder != cells[4].FarPlaceholder);

	// What it wrote reads back as a mesh that names its picture.
	const std::filesystem::path baked = std::filesystem::temp_directory_path() / "engine-cell-proxies";
	std::filesystem::remove_all(baked);
	std::string error;
	REQUIRE(WriteBakedProxies(baked, first, error));
	for (const BakedProxy &proxy : first.Baked) {
		std::ifstream file(baked / proxy.MeshContent, std::ios::binary);
		std::vector<char> bytes{std::istreambuf_iterator<char>(file), {}};
		core::ByteReader reader(std::as_bytes(std::span(bytes)));
		assets::MeshData mesh;
		REQUIRE(assets::Mesh::Read(reader, mesh));
		REQUIRE(mesh.Submeshes.size() == 1);
		CHECK(mesh.Submeshes[0].Texture == proxy.PictureContent);
		CHECK(std::filesystem::exists(baked / proxy.PictureContent));
	}

	// Nothing changed, so nothing is made and nothing is read.
	street.Asked = 0;
	const CellProxyReport same = street.Bake(store);
	CHECK(same.Baked.empty());
	CHECK(same.Unchanged == CELLS + 2);
	CHECK(same.Removed == 0);
	CHECK(street.Asked == 0);

	// One house moves: its cell and its block are made again, and nothing else.
	Entity wall = NULL_ENTITY;
	store.Each<const scene::CellMember>([&](Entity root, const scene::CellMember &member) {
		if (member.Home.X == 5)
			store.EachChild(root, [&](Entity part) {
				if (store.InstanceNameOf(part) == Name("Wall")) wall = part;
			});
	});
	store.GetMutable<scene::Transform>(wall)->Frame.Position.Y += 1.0f;
	CHECK(StaleCellProxies(store) == std::vector{world::CellCoordinate{5, 0, 0}});
	const CellProxyReport moved = street.Bake(store);
	CHECK(moved.Baked.size() == 2);
	CHECK(moved.Removed == 2);
	CHECK(StaleCellProxies(store).empty());
	CHECK(CellsOf(store)[4].Placeholder == cells[4].Placeholder);
	CHECK(CellsOf(store)[5].Placeholder != cells[5].Placeholder);

	// The files the world named before stay, because an undo names them again.
	REQUIRE(WriteBakedProxies(baked, moved, error));
	const auto there = [&](std::string_view name) { return std::filesystem::exists(baked / name); };
	for (const CellProxyReport *report : {&first, &moved})
		for (const BakedProxy &proxy : report->Baked) {
			CHECK(there(proxy.MeshContent));
			CHECK(there(proxy.PictureContent));
		}

	// A file that went missing is noticed, and the next bake that looks makes that
	// proxy again, byte for byte under the same name.
	CHECK(MissingProxyContent(store, there).empty());
	const auto lost = std::ranges::find(first.Baked, world::CellCoordinate{2, 0, 0}, &BakedProxy::Coordinate);
	REQUIRE(lost != first.Baked.end());
	for (const std::string &name : {lost->MeshContent, lost->PictureContent}) {
		std::filesystem::remove(baked / name);
		CHECK(MissingProxyContent(store, there) == std::vector{name});
		CHECK(StaleCellProxies(store).empty());
		CHECK(street.Bake(store).Baked.empty());
		street.Sources.Exists = there;
		const CellProxyReport again = street.Bake(store);
		street.Sources.Exists = {};
		REQUIRE(again.Baked.size() == 1);
		CHECK(again.Baked[0].MeshContent == lost->MeshContent);
		CHECK(again.Baked[0].PictureContent == lost->PictureContent);
		CHECK(again.Baked[0].MeshBytes == lost->MeshBytes);
		CHECK(again.Baked[0].PictureBytes == lost->PictureBytes);
		REQUIRE(WriteBakedProxies(baked, again, error));
		CHECK(MissingProxyContent(store, there).empty());
	}
	std::filesystem::remove_all(baked);

	// The name follows from the bytes: other options, or a mesh that changed under
	// its old name, give other files and never other bytes in the same one.
	std::map<std::string, std::vector<std::byte>> named;
	const auto collect = [&](const CellProxyReport &report) {
		size_t fresh = 0;
		for (const BakedProxy &proxy : report.Baked)
			for (const auto &[name, bytes] :
				 {std::pair{proxy.MeshContent, proxy.MeshBytes},
				  std::pair{proxy.PictureContent, proxy.PictureBytes}}) {
				const auto [found, made] = named.try_emplace(name, bytes);
				fresh += made;
				CHECK(found->second == bytes);
			}
		return fresh;
	};
	CellProxyOptions all;
	all.All = true;
	CHECK(collect(street.Bake(store, all)) == size_t(CELLS + 2) * 2);
	CHECK(collect(street.Bake(store, all)) == 0);
	CellProxyOptions small = all;
	small.CellTriangles = small.FarTriangles = 14;
	CHECK(StaleCellProxies(store, small).size() == CELLS);
	CHECK(collect(street.Bake(store, small)) == size_t(CELLS + 2) * 2);
	CHECK(StaleCellProxies(store, small).empty());
	CHECK(StaleCellProxies(store).size() == CELLS);
	street.Roof = assets::MakeBuiltin(assets::BuiltinMesh::Cube);
	CHECK(collect(street.Bake(store, all)) == size_t(CELLS + 2) * 2);

	// The range a cell streams in at says how sharp its picture is.
	CHECK(StaleCellProxies(store).empty());
	{
		auto *settings = store.GetMutable<scene::StreamingSettings>(scene::WorldStreamingServiceOf(store));
		REQUIRE(settings != nullptr);
		const float range = settings->StreamingRange;
		settings->StreamingRange = 400.0f;
		CHECK(StaleCellProxies(store).size() == CELLS);
		settings->StreamingRange = range;
		CHECK(StaleCellProxies(store).empty());
	}

	// A placeholder made by hand stays, and so does the cell's own say over it.
	const Entity sign = CellAuthor(store).Part("Sign", folder, {5.0f, 5.0f, 5.0f});
	REQUIRE(store.SetParent(sign, scene::WorkspaceOf(store)));
	const Name always("AlwaysLoaded");
	REQUIRE(store.SetProperty(sign, Name("StreamingMode"), &always, sizeof(always)));
	scene::StreamingIndex index;
	scene::BuildStreamingIndex(store, index);
	const auto row =
		std::ranges::find(index.Cells, world::CellCoordinate{0, 0, 0}, &world::DeclaredCell::Coordinate);
	REQUIRE(row != index.Cells.end());
	REQUIRE(store.RestoreReference(index.Rows[size_t(row - index.Cells.begin())], Name("Placeholder"), sign));
	const CellProxyReport hand = street.Bake(store);
	CHECK(hand.ByHand == 1);
	CHECK(CellsOf(store)[0].Placeholder == sign);

	// No blocks when they are not asked for.
	CellProxyOptions flat;
	flat.FarCells = 1;
	(void)street.Bake(store, flat);
	for (const StreamingCellDeclaration &cell : CellsOf(store))
		if (cell.Coordinate.X != 0) CHECK(cell.FarPlaceholder == NULL_ENTITY);
	parallel::Jobs::Stop();
}

namespace {
	// The street as a client has it: proxies in the world, houses in bundles.
	struct Visit {
		std::map<std::string, std::vector<std::byte>, std::less<>> Shelf;
		std::map<uint64_t, std::string> Open;
		uint64_t Next = 1;
		world::Universe Seen;
		world::WorldId World;
		CellStreamer Streamer;
		CellSource Source{
			[this](std::string_view name) { return Shelf.contains(name); },
			[this](std::string_view name) {
				Open.emplace(Next, std::string(name));
				return Next++;
			},
			[](uint64_t) { return CellFetch::Ready; },
			[this](uint64_t request) -> std::optional<std::vector<std::byte>> {
				return Shelf.at(Open.at(request));
			},
			[](uint64_t) {},
		};

		Visit() {
			world::Universe universe;
			const world::WorldId id = universe.Create({.Name = Name("Town")});
			std::string error;
			universe.Enter(id, [&](ecs::Store &store) {
				FillStreet(store);
				// The crates move, so take them out: a scenery cell holds none.
				std::vector<Entity> crates;
				store.Each<const scene::Simulated>([&](Entity part, const scene::Simulated &) {
					crates.push_back(part);
				});
				for (const Entity crate : crates)
					store.DestroyInstance(crate);
				std::vector<Entity> parts;
				store.Each<const scene::Collider>([&](Entity part, const scene::Collider &) {
					parts.push_back(part);
				});
				CellAuthor town(store);
				for (const Entity part : parts)
					for (const char *off : {"CanCollide", "CanQuery", "CanTouch"})
						(void)town.Set(part, off, false);
				store.Each<StreamingCellDeclaration>([](Entity, StreamingCellDeclaration &cell) {
					cell.Policy = world::CellPolicy::PresentationOnly;
				});
				Street street;
				(void)street.Bake(store);
				CellBakeReport report;
				const bool whole = BakeCells(store, "Town", nullptr, report, error);
				INFO(error);
				REQUIRE(whole);
				for (const BakedCell &cell : report.Cells)
					Shelf[cell.Content] = cell.Bytes;
			});
			const std::string document =
				WriteWorldDocument(universe, id, error, nullptr, std::numeric_limits<size_t>::max(), true);
			REQUIRE(error.empty());
			World = ReadWorldDocument(Seen, document, {}, error);
			REQUIRE(World.IsValid());
			Seen.Enter(World, [&](ecs::Store &store) {
				store.RemoveResource<CellPartition>();
				Settings(store, [](scene::StreamingSettings &settings) {
					settings.SceneryFromBundles = true;
				});
			});
		}

		template <class Change> static void Settings(ecs::Store &store, const Change &change) {
			const Entity service = scene::WorldStreamingServiceOf(store);
			auto settings = *store.Get<scene::StreamingSettings>(service);
			change(settings);
			store.Set(service, settings);
		}

		// One tenth of a second with the camera here.
		void Tick(ecs::Store &store, float x) {
			store.AdvanceTick(0.1f);
			world::InterestSource eye;
			eye.Name = Name("camera");
			eye.Position = {x, 5.0f, 5.0f};
			eye.EnterRange = 12.0f;
			eye.LeaveRange = 16.0f;
			Streamer.Tick(store, &Source, {&eye, 1});
		}
	};

	size_t HousesIn(ecs::Store &store, const world::CellCoordinate &cell) {
		size_t houses = 0;
		store.Each<const scene::CellMember>([&](Entity, const scene::CellMember &member) {
			houses += member.Home == cell;
		});
		return houses;
	}
}

TEST_CASE("a viewer sees every cell once, loaded or not", "[game][streaming][proxy]") {
	parallel::Jobs::Start(0u);
	Visit visit;
	visit.Seen.Enter(visit.World, [&](ecs::Store &store) {
		store.SetAdoptOnly(true);

		// What a pixel sees of one cell: its house, its proxy and its block's.
		const auto check = [&](bool settled) {
			for (const StreamingCellDeclaration &cell : CellsOf(store)) {
				const size_t houses = HousesIn(store, cell.Coordinate);
				const float near = ShareOf(store, cell.Placeholder),
							far = ShareOf(store, cell.FarPlaceholder);
				INFO(
					"cell " << cell.Coordinate.X << " houses " << houses << " near " << near << " far " << far
				);
				// Something covers every pixel, whichever way it falls in the pattern.
				for (const float pixel : {0.02f, 0.35f, 0.65f, 0.98f}) {
					const auto drawn = [pixel](float share) {
						return share > 0.0f ? pixel < share : share < 0.0f && pixel >= 1.0f + share;
					};
					CHECK((houses != 0 || drawn(near) || drawn(far)));
				}
				if (settled) CHECK(int(houses != 0) + int(near != 0.0f) + int(far != 0.0f) == 1);
			}
		};
		const auto look = [&](float x, int ticks) {
			for (int tick = 0; tick < ticks; tick++) {
				visit.Tick(store, x);
				check(false);
			}
		};
		// The world opens with everything standing, and no fade.
		look(5.0f, 1);
		CHECK(ShareOf(store, CellsOf(store)[7].FarPlaceholder) == 1.0f);
		look(5.0f, 20);
		check(true);
		// The two houses here are real, their neighbours are proxies, the end of the
		// street is one block.
		CHECK(ShareOf(store, CellsOf(store)[0].Placeholder) == 0.0f);
		CHECK(ShareOf(store, CellsOf(store)[3].Placeholder) == 1.0f);
		CHECK(ShareOf(store, CellsOf(store)[7].FarPlaceholder) == 1.0f);

		// Down the street and back again, never without a house in sight.
		bool faded = false;
		for (float x = 5.0f; x < 75.0f; x += 2.5f) {
			look(x, 1);
			for (const StreamingCellDeclaration &cell : CellsOf(store)) {
				const float share = std::abs(ShareOf(store, cell.Placeholder));
				faded |= share > 0.0f && share < 1.0f;
			}
		}
		CHECK(faded);
		look(75.0f, 20);
		check(true);
		CHECK(ShareOf(store, CellsOf(store)[0].FarPlaceholder) == 1.0f);
		look(-200.0f, 20);
		check(true);

		// Streaming that stops shows nothing of its own.
		visit.Streamer.Clear(store, &visit.Source);
		CHECK(store.CountMatching<scene::LocalReveal>() == 0);
	});
	parallel::Jobs::Stop();
}

TEST_CASE("a proxy waits for the last moment of a cell that is kept", "[game][streaming][proxy]") {
	parallel::Jobs::Start(0u);
	Visit visit;
	visit.Seen.Enter(visit.World, [&](ecs::Store &store) {
		Visit::Settings(store, [](scene::StreamingSettings &settings) { settings.GraceSeconds = 3.0f; });
		// Kept for thirty ticks, of which the fade is the last four. Once a short walk
		// away, where the cell's own proxy takes over, and once far off, where the
		// block's does.
		for (const float away : {30.0f, -200.0f}) {
			for (int tick = 0; tick < 60; tick++)
				visit.Tick(store, 5.0f);
			const StreamingCellDeclaration cell = CellsOf(store)[0];
			REQUIRE(HousesIn(store, cell.Coordinate) == 1);
			int kept = 0, both = 0;
			float last = 0.0f;
			while (kept < 100) {
				visit.Tick(store, away);
				const float near = ShareOf(store, cell.Placeholder),
							far = ShareOf(store, cell.FarPlaceholder);
				if (HousesIn(store, cell.Coordinate) == 0) {
					CHECK(std::max(near, far) == 1.0f);
					break;
				}
				kept++;
				both += near != 0.0f || far != 0.0f;
				// Only one of them is over the house, and it only grows.
				CHECK(std::min(std::abs(near), std::abs(far)) == 0.0f);
				CHECK(near + far >= last);
				last = near + far;
			}
			INFO("away " << away);
			CHECK(kept == 30);
			CHECK(both >= 3);
			CHECK(both <= 4);
		}
	});
	parallel::Jobs::Stop();
}

TEST_CASE("a cell shows the stand-in it names now", "[game][streaming][proxy]") {
	parallel::Jobs::Start(0u);
	Visit visit;
	visit.Seen.Enter(visit.World, [&](ecs::Store &store) {
		const auto look = [&](float x, int ticks) {
			for (int tick = 0; tick < ticks; tick++)
				visit.Tick(store, x);
		};
		const auto rowOf = [&](int x) {
			Entity found = NULL_ENTITY;
			store.Each<const StreamingCellDeclaration>([&](Entity row, const StreamingCellDeclaration &cell) {
				if (cell.Coordinate == world::CellCoordinate{x, 0, 0}) found = row;
			});
			REQUIRE(found != NULL_ENTITY);
			return found;
		};
		const auto refer = [&](int x, const char *property, Entity to) {
			REQUIRE(store.RestoreReference(rowOf(x), Name(property), to));
		};
		const auto part = [&](const char *name) {
			CellAuthor town(store);
			const Entity made = town.Part(name, CellProxyFolder(store), {35.0f, 5.0f, 5.0f});
			REQUIRE(town.Set(made, "Visible", false));
			return made;
		};
		look(5.0f, 20);
		const std::vector<StreamingCellDeclaration> cells = CellsOf(store);
		REQUIRE(ShareOf(store, cells[2].Placeholder) == 1.0f);
		REQUIRE(ShareOf(store, cells[3].Placeholder) == 1.0f);
		REQUIRE(ShareOf(store, cells[1].Placeholder) == 0.0f);

		// Another part in place of the one that is shown.
		const Entity other = part("Other");
		refer(3, "Placeholder", other);
		look(5.0f, 1);
		CHECK(ShareOf(store, other) == 1.0f);
		CHECK(ShareOf(store, cells[3].Placeholder) == 0.0f);
		// A loaded cell and one that is not trade theirs, whichever is looked at
		// first.
		for (const auto &[loaded, shown] : {std::pair{0, 1}, std::pair{1, 0}}) {
			refer(1, "Placeholder", cells[loaded + 1].Placeholder);
			refer(2, "Placeholder", cells[shown + 1].Placeholder);
			look(5.0f, 1);
			CHECK(ShareOf(store, cells[loaded + 1].Placeholder) == 0.0f);
			CHECK(ShareOf(store, cells[shown + 1].Placeholder) == 1.0f);
		}
		refer(1, "Placeholder", cells[1].Placeholder);
		refer(2, "Placeholder", cells[2].Placeholder);
		look(5.0f, 1);
		// None, and then a row that is gone.
		refer(3, "Placeholder", NULL_ENTITY);
		look(5.0f, 1);
		CHECK(ShareOf(store, other) == 0.0f);
		refer(3, "Placeholder", other);
		look(5.0f, 1);
		CHECK(ShareOf(store, other) == 1.0f);
		store.DestroyInstance(rowOf(3));
		look(5.0f, 1);
		CHECK(ShareOf(store, other) == 0.0f);

		// The same for a block's.
		const Entity block = cells[7].FarPlaceholder;
		REQUIRE(ShareOf(store, block) == 1.0f);
		const Entity wide = part("Wide");
		for (int x = 4; x < CELLS; x++)
			refer(x, "FarPlaceholder", wide);
		look(5.0f, 1);
		CHECK(ShareOf(store, block) == 0.0f);
		const auto covered = [&] {
			const float far = store.Alive(wide) ? ShareOf(store, wide) : 0.0f;
			for (int x = 4; x < CELLS; x++) {
				const float near = ShareOf(store, cells[size_t(x)].Placeholder);
				INFO("cell " << x << " near " << near << " far " << far);
				CHECK((far == 1.0f || (far == 0.0f && near == 1.0f) || near == far - 1.0f));
			}
		};
		for (int tick = 0; tick < 6; tick++) {
			covered();
			look(5.0f, 1);
		}
		CHECK(ShareOf(store, wide) == 1.0f);
		// One that is destroyed leaves no hole.
		store.DestroyInstance(wide);
		look(5.0f, 1);
		for (int x = 4; x < CELLS; x++)
			CHECK(ShareOf(store, cells[size_t(x)].Placeholder) == 1.0f);

		// Streaming that is switched off shows nothing of its own.
		Visit::Settings(store, [](scene::StreamingSettings &settings) { settings.Enabled = false; });
		look(5.0f, 1);
		CHECK(store.CountMatching<scene::LocalReveal>() == 0);
	});
	parallel::Jobs::Stop();
}
