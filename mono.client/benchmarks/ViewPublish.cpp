// What a world's draw list costs between its store and the compositor, at the
// StressPhysics size: collected into a packet and published (two copies), or
// collected straight into the channel slot (one copy), or only the frames of rows that moved.
#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Bench.hpp>

#include <client/Compositor.hpp>
#include <memory>
#include <string>
#include <utility>

TEST_SUITE_ID("client.bench.view-publish")

namespace view_publish_bench {
	constexpr size_t ROWS = 100'000;
	const engine::world::WorldId WORLD{1};

	// One store holding a 100,000-row draw list, and a compositor tracking it.
	struct Fixture {
		engine::core::Name Name{"view-publish-bench"};
		std::unique_ptr<engine::ecs::Store> World;
		client::Compositor Views;
		engine::render::WorldViewFrame Frame;
		// Another for every publish, so that none is taken for the one before.
		uint64_t Revision = 0;

		Fixture() {
			engine::scene::RegisterSceneComponents();
			engine::render::RegisterPresentationComponents();
			World = std::make_unique<engine::ecs::Store>(std::string(Name.Text()));
			engine::render::DrawList list;
			list.Instances.resize(ROWS);
			for (size_t index = 0; index < ROWS; index++) {
				list.Instances[index].Source = index + 1;
				list.Instances[index].Frame.Position.X = static_cast<float>(index);
			}
			World->SetResource(std::move(list));
			Views.Track(WORLD, Name, ROWS);
		}
	};

	Fixture &Shared() {
		static Fixture fixture;
		return fixture;
	}
}

BENCH("Collect into a packet, then publish · 100,000 rows", 1) {
	using namespace view_publish_bench;
	Fixture &fixture = Shared();
	engine::render::CollectWorldView(*fixture.World, fixture.Name, fixture.Frame);
	engine::testing::Consume(fixture.Views.Publish(
		WORLD, {}, {}, fixture.Frame.Rows, fixture.Frame.Tick, 0.0f, fixture.Frame.Joints, ++fixture.Revision
	));
	fixture.Views.Compose(0);
	engine::testing::Consume(fixture.Views.Instances().data());
}

BENCH("Collect straight into the channel · 100,000 rows", 1) {
	using namespace view_publish_bench;
	Fixture &fixture = Shared();
	const engine::render::DrawRowSink sink{
		.Open = [&](size_t rows, size_t joints) { return fixture.Views.OpenRows(WORLD, rows, joints); },
		.SourceWorld = fixture.Name,
	};
	engine::render::CollectWorldView(*fixture.World, fixture.Name, fixture.Frame, sink);
	engine::testing::Consume(fixture.Views.CloseRows(
		WORLD, {}, {}, fixture.Frame.Tick, 0.0f, fixture.Frame.Joints, ++fixture.Revision
	));
	fixture.Views.Compose(0);
	engine::testing::Consume(fixture.Views.Instances().data());
}

BENCH("Collect frames alone into a slot that stands · 100,000 rows", 1) {
	using namespace view_publish_bench;
	Fixture &fixture = Shared();
	const engine::render::DrawRowSink sink{
		.Open = [&](size_t rows, size_t joints) { return fixture.Views.OpenRows(WORLD, rows, joints); },
		.SourceWorld = fixture.Name,
		.Missed = [&] { return fixture.Views.MissedRows(WORLD); },
	};
	auto &list = *fixture.World->ResourceMutable<engine::render::DrawList>();
	list.Written.From = list.RowsRevision;
	list.Written.To = list.RowsRevision = engine::render::NextDrawRowsRevision();
	list.Written.Count = 0;
	list.Written.Moved = true;
	engine::render::CollectWorldView(*fixture.World, fixture.Name, fixture.Frame, sink);
	engine::testing::Consume(fixture.Views.CloseRows(
		WORLD,
		{},
		{},
		fixture.Frame.Tick,
		0.0f,
		fixture.Frame.Joints,
		fixture.Frame.InstanceRevision,
		&fixture.Frame.Written
	));
	fixture.Views.Compose(0);
	engine::testing::Consume(fixture.Views.Instances().data());
}
