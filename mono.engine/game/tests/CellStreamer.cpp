// Putting cells back: the staged load against the whole document, and a viewer
// building and letting go of scenery as it moves.

#include "CellWorld.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Schema.hpp>
#include <engine/game/CellStreamer.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <limits>
#include <map>
#include <set>

TEST_SUITE_ID("engine.game.cellstreamer")
TEST_DEPENDS("engine.game.cellbake")

using namespace engine;
using namespace engine::game;
using celltest::CellAuthor;
using core::Name;
using core::Vector3;
using ecs::Entity;
using ecs::NULL_ENTITY;
using world::CellFailure;
using world::CellState;

namespace {
	// A content source whose answers arrive in an order the test picks.
	struct Shelf {
		std::map<std::string, std::vector<std::byte>, std::less<>> Content;
		std::map<uint64_t, std::string> Open;
		std::set<uint64_t> Arrived;
		std::set<std::string, std::less<>> Broken;
		uint64_t Next = 1;
		uint64_t Cancelled = 0;

		void Stock(const CellBakeReport &report) {
			for (const BakedCell &cell : report.Cells)
				Content[cell.Content] = cell.Bytes;
		}
		// Finishes the open request `pick` places from the front.
		bool Deliver(size_t pick) {
			std::vector<uint64_t> waiting;
			for (const auto &[id, name] : Open)
				if (!Arrived.contains(id)) waiting.push_back(id);
			if (waiting.empty()) return false;
			Arrived.insert(waiting[pick % waiting.size()]);
			return true;
		}
		void DeliverAll() {
			while (Deliver(0)) {}
		}
		CellSource Source() {
			return {
				[this](std::string_view name) { return Content.contains(name); },
				[this](std::string_view name) {
					Open.emplace(Next, std::string(name));
					return Next++;
				},
				[this](uint64_t id) {
					if (!Arrived.contains(id)) return CellFetch::Pending;
					return Broken.contains(Open.at(id)) ? CellFetch::Failed : CellFetch::Ready;
				},
				[this](uint64_t id) -> std::optional<std::vector<std::byte>> {
					const auto open = Open.find(id);
					if (open == Open.end() || Broken.contains(open->second)) return std::nullopt;
					auto bytes = Content.at(open->second);
					Open.erase(open);
					return bytes;
				},
				[this](uint64_t id) { Cancelled += Open.erase(id); },
			};
		}
	};

	// Sixty-four cells of houses, with always-loaded siblings between them, names
	// that repeat and references in every direction.
	void FillTown(ecs::Store &store) {
		CellAuthor town(store);
		// A saved script component, so a field of one crosses a cell too.
		const std::array<ecs::FieldSpec, 1> fields{{{"Partner", ecs::PropertyType::Reference}}};
		const auto declared = ecs::Schemas::Register("CellStreamerTestLink", fields);
		REQUIRE(declared.Why == ecs::Schemas::Status::Ok);
		std::vector<Entity> walls;
		const Entity folder = town.Make("Folder", "Street", town.Workspace);
		for (int x = -4; x < 4; x++) {
			for (int z = -4; z < 4; z++) {
				const Entity parent = (x + z) % 2 == 0 ? town.Workspace : folder;
				const Entity house = town.Make("Model", "House", parent);
				const Vector3 at{x * 10.0f + 5.0f, 5.0f, z * 10.0f + 5.0f};
				walls.push_back(town.Part("Wall", house, at, {4.0f, 1.0f, 1.0f}));
				(void)town.Part("Wall", house, {at.X, at.Y + 2.0f, at.Z});
				if (z == 0) {
					const Entity kept = town.Part("Lamp", parent, at);
					REQUIRE(town.Set(kept, "StreamingMode", Name("AlwaysLoaded")));
				}
				const Entity partner = walls[walls.size() / 2];
				store.SetComponent(house, declared.Id, &partner);
			}
		}
		const Entity pointers = town.Make("Folder", "Pointers", town.Workspace);
		for (size_t at = 0; at < walls.size(); at += 5) {
			const Entity outward = town.Make("ObjectValue", "Out", walls[at]);
			const Entity inward = town.Make("ObjectValue", "In", pointers);
			const Entity fixed = town.Make("ObjectValue", "Fixed", walls[at]);
			REQUIRE(store.RestoreReference(outward, Name("Value"), walls[(at * 7 + 3) % walls.size()]));
			REQUIRE(store.RestoreReference(inward, Name("Value"), walls[at]));
			REQUIRE(store.RestoreReference(fixed, Name("Value"), inward));
		}
	}

	std::string Document(world::Universe &universe, world::WorldId id, bool partitioned = false) {
		std::string error;
		std::string text =
			WriteWorldDocument(universe, id, error, nullptr, std::numeric_limits<size_t>::max(), partitioned);
		REQUIRE(error.empty());
		return text;
	}

	// The same world baked, as a whole document, a partitioned one and a shelf.
	struct BakedTown {
		world::Universe Universe;
		world::WorldId Id;
		CellBakeReport Report;
		Shelf Content;
		std::string Whole;
		std::string Partitioned;

		explicit BakedTown(void (*fill)(ecs::Store &)) {
			Id = Universe.Create({.Name = Name("Town")});
			Universe.Enter(Id, [&](ecs::Store &store) {
				fill(store);
				std::string error;
				const bool baked = BakeCells(store, "Town", nullptr, Report, error);
				INFO(error);
				REQUIRE(baked);
			});
			Content.Stock(Report);
			Whole = Document(Universe, Id);
			Partitioned = Document(Universe, Id, true);
		}
	};

	// Four scenery cells in a row along X, ten metres apart, and a sign that
	// stands in for the first.
	void FillScenery(ecs::Store &store) {
		CellAuthor town(store);
		const Entity service = scene::WorldStreamingServiceOf(store);
		REQUIRE(town.Set(service, "StreamingRange", 12.0f));
		REQUIRE(town.Set(service, "LeaveRange", 16.0f));
		REQUIRE(town.Set(service, "NearRange", 2.0f));
		REQUIRE(town.Set(service, "GraceSeconds", 0.5f));
		const Entity sign = town.Part("Sign", town.Workspace, {5.0f, 5.0f, 5.0f});
		REQUIRE(town.Set(sign, "StreamingMode", Name("AlwaysLoaded")));
		const Entity trees = town.Make("Folder", "Trees", town.Workspace);
		for (int x = 0; x < 4; x++) {
			const Entity tree = town.Part("Tree", trees, {x * 100.0f + 5.0f, 5.0f, 5.0f}, {}, "MeshPart");
			REQUIRE(town.Set(tree, "MeshId", Name(x < 2 ? "tree.amesh" : "bush.amesh")));
			for (const char *off : {"CanCollide", "CanQuery", "CanTouch"})
				REQUIRE(town.Set(tree, off, false));
			REQUIRE(town.Set(tree, "Anchored", true));
		}
		scene::DeclareCells(store);
		scene::StreamingIndex index;
		scene::BuildStreamingIndex(store, index);
		for (const Entity row : index.Rows)
			REQUIRE(town.Set(row, "Policy", Name("PresentationOnly")));
		REQUIRE(store.RestoreReference(index.Rows[0], Name("Placeholder"), sign));
	}

	// The same, with the last tree in a room of its own.
	void FillRoom(ecs::Store &store) {
		FillScenery(store);
		const Entity room = store.CreateInstance(scene::StreamingRegionClass(), "Room");
		REQUIRE(store.SetParent(room, scene::WorkspaceOf(store)));
		store.Set(room, scene::Transform{core::CFrame(core::Vector3{305.0f, 5.0f, 5.0f})});
		store.Set(room, scene::Bounds{{4.0f, 4.0f, 4.0f}});
		scene::StreamingRegion settings;
		settings.Group = true;
		settings.Load = scene::RegionLoad::Inside;
		store.Set(room, settings);
		scene::DeclareCells(store);
		store.Each<scene::StreamingCellDeclaration>([](Entity, scene::StreamingCellDeclaration &cell) {
			cell.Policy = world::CellPolicy::PresentationOnly;
		});
	}

	// A replica holding what the host sends of that world.
	struct Viewer {
		BakedTown Town;
		world::Universe Universe;
		world::WorldId Id;
		std::vector<Entity> Rows;
		CellStreamer Streamer;
		CellSource Source = Town.Content.Source();

		explicit Viewer(void (*fill)(ecs::Store &) = FillScenery) : Town{fill} {
			std::string error;
			Id = ReadWorldDocument(Universe, Town.Partitioned, {}, error);
			REQUIRE(Id.IsValid());
			Enter([&](ecs::Store &store) {
				store.RemoveResource<CellPartition>();
				scene::StreamingIndex index;
				scene::BuildStreamingIndex(store, index);
				Rows = index.Rows;
				const Entity service = scene::WorldStreamingServiceOf(store);
				auto settings = *store.Get<scene::StreamingSettings>(service);
				settings.SceneryFromBundles = true;
				store.Set(service, settings);
				store.SetAdoptOnly(true);
			});
		}
		template <class Body> void Enter(Body &&body) {
			Universe.Enter(Id, [&](ecs::Store &store) { body(store); });
		}
		// One tick with the viewer at `x`.
		void Look(float x, int ticks = 1) {
			Enter([&](ecs::Store &store) {
				for (int tick = 0; tick < ticks; tick++) {
					store.AdvanceTick(0.1f);
					world::InterestSource eye;
					eye.Name = Name("camera");
					eye.Position = {x, 5.0f, 5.0f};
					eye.EnterRange = 12.0f;
					eye.LeaveRange = 16.0f;
					Streamer.Tick(store, &Source, {&eye, 1});
				}
			});
		}
		CellState StateOf(size_t cell) {
			CellState state = CellState::Absent;
			Enter([&](ecs::Store &store) {
				const auto *row = store.Get<scene::CellResidency>(Rows[cell]);
				if (row != nullptr) state = row->Life.State;
			});
			return state;
		}
		size_t Trees() {
			size_t trees = 0;
			Enter([&](ecs::Store &store) {
				store.EachChild(FindAuthored(store, "Workspace/Trees"), [&](Entity tree) {
					trees += store.Has<ecs::ClientLocal>(tree) && store.Has<scene::CellMember>(tree);
				});
			});
			return trees;
		}
	};
}

TEST_CASE("a staged load is the world the document was cut from", "[game][streaming]") {
	BakedTown town(FillTown);
	REQUIRE(town.Report.Cells.size() == 64);
	REQUIRE(town.Partitioned.size() < town.Whole.size());

	const unsigned workers = GENERATE(0u, 3u);
	const size_t pick = GENERATE(size_t(0), size_t(5), size_t(1'000'003));
	parallel::Jobs::Start(workers);
	world::Universe loaded;
	std::string error;
	const world::WorldId id = ReadWorldDocument(loaded, town.Partitioned, {}, error);
	REQUIRE(id.IsValid());
	Shelf shelf;
	shelf.Content = town.Content.Content;
	loaded.Enter(id, [&](ecs::Store &store) {
		CellStreamer streamer({.Role = CellRole::Authority, .MaximumRequests = 7, .Retry = {}});
		const CellSource source = shelf.Source();
		const bool whole = streamer.LoadAll(store, source, [&] { return shelf.Deliver(pick); }, error);
		INFO(error);
		REQUIRE(whole);
		CHECK(store.Resource<CellPartition>() == nullptr);
		CHECK(streamer.Counters().Published == 64);
		CHECK(streamer.State().Cells[static_cast<size_t>(CellState::Active)] == 64);

		// The membership the bundles carried is the one the placements give.
		const uint64_t members = store.ComponentMutationVersion(ecs::Components::Of<scene::CellMember>());
		const scene::CellAssignment again = scene::AssignCells(store);
		CHECK(again.Members == 64);
		CHECK(store.ComponentMutationVersion(ecs::Components::Of<scene::CellMember>()) == members);
	});
	parallel::Jobs::Stop();
	CHECK(Document(loaded, id) == town.Whole);
	// And what was put back bakes to the same bundles.
	loaded.Enter(id, [&](ecs::Store &store) {
		CellBakeReport again;
		REQUIRE(BakeCells(store, "Town", nullptr, again, error));
		REQUIRE(again.Cells.size() == town.Report.Cells.size());
		for (size_t cell = 0; cell < again.Cells.size(); cell++)
			CHECK(again.Cells[cell].Root == town.Report.Cells[cell].Root);
	});
}

TEST_CASE("a cell baked under one origin is in its place under another", "[game][streaming]") {
	using Steps = std::array<int64_t, 3>;
	BakedTown town(FillTown);
	BakedTown away([](ecs::Store &store) {
		FillTown(store);
		REQUIRE(world::ShiftWorldOrigin(store, {3, 0, -2}));
	});
	REQUIRE(away.Report.Cells.size() == town.Report.Cells.size());
	// A bundle holds the origin it was baked under, so its hash differs, and with it
	// its name.
	const auto withoutRoots = [](std::string text) {
		for (const std::string_view open :
			 {"name=\"BundleRoot\" type=\"string\">", "name=\"Bundle\" type=\"string\">"})
			for (size_t at = 0; (at = text.find(open, at)) != std::string::npos;) {
				at += open.size();
				text.erase(at, text.find('<', at) - at);
			}
		return text;
	};
	const std::string authored = withoutRoots(town.Whole);
	CHECK(withoutRoots(away.Whole) != authored);

	for (const Steps &origin : {Steps{}, Steps{3, 0, -2}, Steps{-7, 1, 1}}) {
		CAPTURE(origin);
		world::Universe loaded;
		std::string error;
		const world::WorldId id = ReadWorldDocument(loaded, away.Partitioned, {}, error);
		REQUIRE(id.IsValid());
		Shelf shelf;
		shelf.Content = away.Content.Content;
		const auto moveTo = [](ecs::Store &store, const Steps &to) {
			Steps steps = world::WorldOriginOf(store).Steps;
			for (size_t axis = 0; axis < 3; axis++)
				steps[axis] = to[axis] - steps[axis];
			REQUIRE(world::ShiftWorldOrigin(store, steps));
		};
		loaded.Enter(id, [&](ecs::Store &store) {
			// The document says which origin it was written under.
			REQUIRE(world::WorldOriginOf(store).Steps == Steps{3, 0, -2});
			moveTo(store, origin);
			CellStreamer streamer({.Role = CellRole::Authority, .Retry = {}});
			const CellSource source = shelf.Source();
			REQUIRE(streamer.LoadAll(store, source, [&] { return shelf.Deliver(0); }, error));
			CHECK(scene::AssignCells(store).Members == 64);
			moveTo(store, {});
		});
		CHECK((withoutRoots(Document(loaded, id)) == authored));
	}

	for (const auto &[from, to] :
		 {std::pair{" x=\"3\"", " x=\"3.5\""}, std::pair{"step=\"1024\"", "step=\"1000\""}}) {
		std::string damaged = away.Whole;
		const size_t at = damaged.find(from);
		REQUIRE(at != std::string::npos);
		damaged.replace(at, std::string_view(from).size(), to);
		world::Universe none;
		std::string error;
		CHECK_FALSE(ReadWorldDocument(none, damaged, {}, error).IsValid());
		CHECK(error.find("WorldOrigin") != std::string::npos);
	}
}

TEST_CASE("a staged load is whole or the world is as it was read", "[game][streaming]") {
	BakedTown town(FillTown);
	const std::string victim = town.Report.Cells[40].Content;
	const auto attempt = [&](Shelf &shelf, bool patient, std::string_view expected) {
		world::Universe loaded;
		std::string error;
		const world::WorldId id = ReadWorldDocument(loaded, town.Partitioned, {}, error);
		loaded.Enter(id, [&](ecs::Store &store) {
			CellStreamer streamer({.Role = CellRole::Authority, .Retry = {}});
			const CellSource source = shelf.Source();
			CHECK_FALSE(streamer.LoadAll(store, source, [&] { return patient && shelf.Deliver(0); }, error));
		});
		INFO(error);
		CHECK(error.find(expected) != std::string::npos);
		const std::string after = Document(loaded, id);
		const auto at =
			std::mismatch(after.begin(), after.end(), town.Partitioned.begin(), town.Partitioned.end());
		INFO(after.substr(std::max<ptrdiff_t>(0, at.first - after.begin() - 200), 400));
		CHECK((at.first == after.end() && at.second == town.Partitioned.end()));
	};
	Shelf damaged = town.Content;
	damaged.Content[victim].back() ^= std::byte{1};
	attempt(damaged, true, "content root mismatch");
	Shelf missing = town.Content;
	missing.Content.erase(victim);
	attempt(missing, true, "unknown content");
	Shelf broken = town.Content;
	broken.Broken.insert(victim);
	attempt(broken, true, "source failed");
	Shelf silent = town.Content;
	attempt(silent, false, "gave up waiting");
}

TEST_CASE("opening a streamed world settles who builds the scenery", "[game][streaming]") {
	BakedTown town(FillScenery);
	const bool buildsScenery = GENERATE(true, false);
	const bool partitioned = GENERATE(true, false);
	std::string error;
	// Opens a fresh copy, after `edit` has changed it, and hands it to `check`.
	const auto open = [&](const CellSource *source, auto &&edit, auto &&check) {
		world::Universe loaded;
		const world::WorldId id =
			ReadWorldDocument(loaded, partitioned ? town.Partitioned : town.Whole, {}, error);
		REQUIRE(id.IsValid());
		loaded.Enter(id, [&](ecs::Store &store) {
			CHECK(IsStreamedWorld(store));
			edit(store);
			CellOpenReport report;
			const auto pump = [&] { return town.Content.Deliver(0); };
			const bool opened = OpenStreamedWorld(store, "Town", source, pump, buildsScenery, report, error);
			check(store, opened, report);
		});
	};
	const auto scenery = [](ecs::Store &store) {
		return scene::StreamingSettingsOf(store).SceneryFromBundles;
	};
	const auto nothing = [](ecs::Store &) {};
	const CellSource source = town.Content.Source();

	open(&source, nothing, [&](ecs::Store &store, bool opened, const CellOpenReport &report) {
		INFO(error);
		REQUIRE(opened);
		CHECK(report.Loaded == (partitioned ? 4 : 0));
		CHECK(report.Members == 4);
		CHECK(report.Scenery == (buildsScenery ? 4 : 0));
		CHECK(report.Unmatched == 0);
		CHECK(scenery(store) == buildsScenery);
	});
	// With nowhere to fetch from, a whole world still opens and a cut one cannot.
	open(nullptr, nothing, [&](ecs::Store &store, bool opened, const CellOpenReport &report) {
		CHECK(opened == !partitioned);
		CHECK(report.Unmatched == (buildsScenery && !partitioned ? 4 : 0));
		CHECK_FALSE(scenery(store));
	});
	if (partitioned) return;
	// A tree moved since the bake is sent to viewers, and the others are not.
	const auto move = [](ecs::Store &store) {
		Entity tree = NULL_ENTITY;
		store.EachChild(FindAuthored(store, "Workspace/Trees"), [&](Entity child) { tree = child; });
		store.GetMutable<scene::Transform>(tree)->Frame.Position.Y += 1.0f;
	};
	open(&source, move, [&](ecs::Store &store, bool opened, const CellOpenReport &report) {
		REQUIRE(opened);
		CHECK(report.Scenery == (buildsScenery ? 3 : 0));
		CHECK(report.Unmatched == (buildsScenery ? 1 : 0));
		CHECK(scenery(store) == buildsScenery);
	});
}

TEST_CASE("a hostile bundle is refused before anything is built", "[game][streaming]") {
	BakedTown town(FillScenery);
	world::CellGrid grid{{10.0f, 10.0f, 10.0f}};
	scene::StreamingCellDeclaration declared;
	town.Universe.Enter(town.Id, [&](ecs::Store &store) {
		declared = *store.Get<scene::StreamingCellDeclaration>(town.Report.Cells[1].Row);
	});
	assets::CellBundle good;
	REQUIRE(assets::CellBundle::Read(town.Report.Cells[1].Bytes, good) == assets::CellBundleStatus::Ok);
	PreparedCell out;
	std::string error;
	// Writes a changed bundle with a declaration that names it.
	const auto attempt = [&](auto &&change, bool scenery = true) {
		assets::CellBundle bundle = good;
		change(bundle);
		bundle.Sort();
		core::ByteWriter writer;
		REQUIRE(assets::CellBundle::Write(writer, bundle));
		scene::StreamingCellDeclaration named = declared;
		named.Root = assets::Hasher::Of(writer.Bytes()).Digest;
		error.clear();
		return PrepareCell(writer.Bytes(), named, grid, scenery, out, error);
	};
	const auto replace = [](std::string &text, std::string_view from, std::string_view to) {
		const size_t at = text.find(from);
		REQUIRE(at != std::string::npos);
		text.replace(at, from.size(), to);
	};
	CHECK(attempt([](auto &) {}) == CellFailure::None);
	CHECK(out.Forest.Instances == 1);
	CHECK(
		PrepareCell(town.Report.Cells[0].Bytes, declared, grid, true, out, error) == CellFailure::RootMismatch
	);
	CHECK(attempt([](auto &bundle) { bundle.Cell = "Town/cell/9/9/9"; }) == CellFailure::WrongCell);
	CHECK(attempt([](auto &bundle) { bundle.CellSize = {20, 10, 10}; }) == CellFailure::WrongCell);
	CHECK(attempt([](auto &bundle) { bundle.DocumentVersion = 900; }) == CellFailure::UnsupportedVersion);
	CHECK(attempt([](auto &bundle) { bundle.EntityCount = 2; }) == CellFailure::Malformed);
	CHECK(attempt([](auto &bundle) {
			  bundle.EntityCount = 7;
			  bundle.Roots[0].Item = 7;
		  }) == CellFailure::Malformed);
	CHECK(attempt([](auto &bundle) { bundle.Document = "<Instance"; }) == CellFailure::Malformed);
	CHECK(attempt([](auto &bundle) { bundle.Document = ""; }) == CellFailure::Malformed);
	CHECK(attempt([&](auto &bundle) {
			  replace(bundle.Document, "MeshPart", "NoSuchClass");
		  }) == CellFailure::Malformed);
	CHECK(attempt([&](auto &bundle) {
			  replace(bundle.Document, "MeshPart", "Script");
		  }) == CellFailure::Malformed);
	CHECK(attempt([&](auto &bundle) {
			  replace(bundle.Document, "MeshPart", "Workspace");
		  }) == CellFailure::Malformed);
	CHECK(attempt([&](auto &bundle) { replace(bundle.Document, ">105", ">nan"); }) == CellFailure::Malformed);
}

TEST_CASE("a viewer builds the scenery around it and lets it go", "[game][streaming]") {
	Viewer viewer;
	viewer.Look(5.0f);
	CHECK(viewer.StateOf(0) == CellState::Requested);
	CHECK(viewer.Trees() == 0);
	viewer.Town.Content.DeliverAll();
	viewer.Look(5.0f);
	CHECK(viewer.StateOf(0) == CellState::Active);
	CHECK(viewer.StateOf(1) == CellState::Absent);
	CHECK(viewer.Trees() == 1);
	std::vector<Name> leased;
	viewer.Streamer.LeasedContent(leased);
	CHECK(leased == std::vector<Name>{Name("tree.amesh")});
	viewer.Enter([&](ecs::Store &store) {
		const Entity sign = FindAuthored(store, "Workspace/Sign");
		CHECK(scene::LocalTransparencyOf(store, sign) == 1.0f);
		const auto *events = store.Resource<scene::StreamingEvents>();
		REQUIRE(events != nullptr);
		REQUIRE(events->Log.size() == 1);
		CHECK(events->Log[0].Kind == scene::StreamingEventKind::Activated);
	});

	// Out and straight back costs nothing, and staying away lets it go.
	viewer.Look(50.0f, 3);
	CHECK(viewer.StateOf(0) == CellState::Cooling);
	viewer.Look(5.0f);
	CHECK(viewer.StateOf(0) == CellState::Active);
	CHECK(viewer.Streamer.Counters().Requests == 1);
	CHECK(viewer.Streamer.Counters().Reactivated == 1);
	viewer.Look(50.0f, 8);
	CHECK(viewer.StateOf(0) == CellState::Absent);
	CHECK(viewer.Trees() == 0);
	CHECK(viewer.Streamer.State().ActiveBytes == 0);
	leased.clear();
	viewer.Streamer.LeasedContent(leased);
	CHECK(leased.empty());
	viewer.Enter([&](ecs::Store &store) {
		CHECK(scene::LocalTransparencyOf(store, FindAuthored(store, "Workspace/Sign")) == 0.0f);
	});

	// Leaving before the bytes arrive drops the fetch, and a late answer with it.
	viewer.Look(105.0f);
	CHECK(viewer.StateOf(1) == CellState::Requested);
	viewer.Look(50.0f);
	CHECK(viewer.StateOf(1) == CellState::Absent);
	CHECK(viewer.Town.Content.Cancelled == 1);
	viewer.Town.Content.DeliverAll();
	viewer.Look(50.0f);
	CHECK(viewer.Trees() == 0);

	// A fetch that fails is tried again by itself, later each time.
	const std::string third = viewer.Town.Report.Cells[2].Content;
	viewer.Town.Content.Broken.insert(third);
	viewer.Look(205.0f);
	viewer.Town.Content.DeliverAll();
	viewer.Look(205.0f);
	CHECK(viewer.StateOf(2) == CellState::Failed);
	viewer.Town.Content.Broken.clear();
	viewer.Look(205.0f, 5);
	CHECK(viewer.StateOf(2) == CellState::Failed);
	for (int tick = 0; tick < 200 && viewer.StateOf(2) != CellState::Active; tick++) {
		viewer.Look(205.0f);
		viewer.Town.Content.DeliverAll();
	}
	CHECK(viewer.StateOf(2) == CellState::Active);
	CHECK(viewer.Streamer.Counters().Retries == 1);

	viewer.Enter([&](ecs::Store &store) { viewer.Streamer.Clear(store, &viewer.Source); });
	CHECK(viewer.Trees() == 0);
}

TEST_CASE("a new bundle replaces a live cell at one barrier", "[game][streaming]") {
	Viewer viewer;
	viewer.Look(5.0f);
	viewer.Town.Content.DeliverAll();
	viewer.Look(5.0f);
	REQUIRE(viewer.Trees() == 1);

	CellBakeReport edited;
	std::string error;
	viewer.Town.Universe.Enter(viewer.Town.Id, [&](ecs::Store &store) {
		const Entity tree = FindAuthored(store, "Workspace/Trees/Tree@0,0,0");
		const float faded = 0.25f;
		REQUIRE(store.SetProperty(tree, Name("Transparency"), &faded, sizeof(faded)));
		REQUIRE(BakeCells(store, "Town", nullptr, edited, error));
	});
	const auto announce = [&](const std::string &name, const std::array<uint8_t, 32> &root) {
		viewer.Enter([&](ecs::Store &store) {
			auto row = *store.Get<scene::StreamingCellDeclaration>(viewer.Rows[0]);
			row.Bundle = Name(name);
			row.Root = root;
			store.Set(viewer.Rows[0], row);
		});
	};
	const auto fade = [&] {
		float value = -1.0f;
		viewer.Enter([&](ecs::Store &store) {
			store.EachChild(FindAuthored(store, "Workspace/Trees"), [&](Entity tree) {
				value = store.Get<scene::Visual>(tree)->Transparency;
			});
		});
		return value;
	};

	// One that does not verify leaves the live cell alone.
	announce(viewer.Town.Report.Cells[0].Content, {1, 2, 3});
	viewer.Look(5.0f);
	viewer.Town.Content.DeliverAll();
	viewer.Look(5.0f, 2);
	CHECK(viewer.StateOf(0) == CellState::Active);
	CHECK(viewer.Streamer.Counters().Failed == 1);
	CHECK(fade() == 0.0f);

	viewer.Town.Content.Stock(edited);
	CHECK(edited.Cells[0].Content != viewer.Town.Report.Cells[0].Content);
	announce(edited.Cells[0].Content, edited.Cells[0].Root.Digest);
	viewer.Look(5.0f);
	CHECK(fade() == 0.0f);
	viewer.Town.Content.DeliverAll();
	viewer.Look(5.0f);
	CHECK(fade() == 0.25f);
	CHECK(viewer.Trees() == 1);
	CHECK(viewer.Streamer.Counters().Replaced == 1);

	// The host takes the cell back: its own rows arrive and these go.
	viewer.Enter([](ecs::Store &store) {
		const Entity service = scene::WorldStreamingServiceOf(store);
		auto settings = *store.Get<scene::StreamingSettings>(service);
		settings.SceneryFromBundles = false;
		store.Set(service, settings);
	});
	viewer.Look(5.0f);
	CHECK(viewer.Trees() == 0);
}

TEST_CASE("a budget keeps the nearest cells and says so", "[game][streaming]") {
	Viewer viewer;
	viewer.Enter([](ecs::Store &store) {
		const Entity service = scene::WorldStreamingServiceOf(store);
		auto settings = *store.Get<scene::StreamingSettings>(service);
		settings.MaximumActiveCells = 2;
		store.Set(service, settings);
	});
	const auto look = [&](float x) {
		viewer.Enter([&](ecs::Store &store) {
			store.AdvanceTick(0.1f);
			world::InterestSource eye;
			eye.Name = Name("camera");
			eye.Position = {x, 5.0f, 5.0f};
			eye.EnterRange = eye.LeaveRange = 1'000.0f;
			viewer.Streamer.Tick(store, &viewer.Source, {&eye, 1});
		});
		viewer.Town.Content.DeliverAll();
	};
	const auto active = [&] {
		std::vector<size_t> cells;
		for (size_t cell = 0; cell < 4; cell++)
			if (viewer.StateOf(cell) == CellState::Active) cells.push_back(cell);
		return cells;
	};
	for (int tick = 0; tick < 4; tick++)
		look(5.0f);
	CHECK(active() == std::vector<size_t>{0, 1});
	CHECK(viewer.Streamer.State().Refused == 2);
	viewer.Enter([](ecs::Store &store) { CHECK(store.Resource<scene::StreamingEvents>()->UnderPressure); });
	// Crossing over trades the far cells for the near ones without ever holding
	// more than it may.
	for (int tick = 0; tick < 12; tick++) {
		look(305.0f);
		CHECK(viewer.Trees() <= 2);
	}
	CHECK(active() == std::vector<size_t>{2, 3});
}

TEST_CASE("a client reads a group region's bundle when its player goes in", "[game][streaming][region]") {
	Viewer viewer(FillRoom);
	const auto look = [&](const core::Vector3 &at, world::InterestKind kind) {
		for (int tick = 0; tick < 60; tick++) {
			viewer.Enter([&](ecs::Store &store) {
				store.AdvanceTick(0.1f);
				world::InterestSource source;
				source.Name = Name("somebody");
				source.Kind = kind;
				source.Position = at;
				source.EnterRange = 12.0f;
				source.LeaveRange = 16.0f;
				viewer.Streamer.Tick(store, &viewer.Source, {&source, 1});
			});
			viewer.Town.Content.DeliverAll();
		}
		return viewer.Trees();
	};
	using enum world::InterestKind;
	// A camera that follows a body is beside it here as elsewhere.
	CHECK(look({205.0f, 5.0f, 5.0f}, Character) == 1);
	CHECK(look({305.0f, 14.5f, 5.0f}, Character) == 0);
	CHECK(look({305.0f, 11.0f, 5.0f}, Character) == 1);
	CHECK(look({305.0f, 5.0f, 5.0f}, Audio) == 0);
	CHECK(look({5.0f, 5.0f, 5.0f}, Character) == 1);
}
