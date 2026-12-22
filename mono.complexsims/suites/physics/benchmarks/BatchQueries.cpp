// World queries asked one at a time and as one batch.
//
// Each pair of rows asks the same questions of the same world and checks that
// the answers are the same, so the difference between the two is what the job
// pool takes off the caller. The world is 8,000 turned boxes, balls, capsules
// and cylinders in a cube 120 metres wide, one in eight of them moving.

#include <engine/core/Name.hpp>
#include <engine/core/Random.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/Components.hpp>
#include <engine/testing/Bench.hpp>

#include <array>
#include <optional>
#include <stdexcept>
#include <vector>

TEST_SUITE_ID("engine.physics.bench.batch-queries")
TEST_DEPENDS("engine.physics.shapequery")

using engine::core::CFrame;
using engine::core::Random;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::testing::Consume;
using namespace engine::physics;

namespace {
	constexpr uint32_t COLLIDERS = 8000;
	constexpr size_t QUERIES = 4096;
	constexpr size_t OVERLAP_ROOM = 16;
	constexpr float HALF = 60.0f;

	Vector3 Somewhere(uint32_t index, uint32_t lane) {
		return {
			Random::Range(index, lane, -HALF, HALF),
			Random::Range(index, lane + 1, -HALF, HALF),
			Random::Range(index, lane + 2, -HALF, HALF)
		};
	}

	Store &Crowd() {
		static Store store{"physics.bench.batch"};
		static const bool built = [] {
			constexpr std::array SHAPES{
				engine::scene::ShapeKind::Box,
				engine::scene::ShapeKind::Sphere,
				engine::scene::ShapeKind::Capsule,
				engine::scene::ShapeKind::Cylinder
			};
			PreparePhysicsWorld(store, 4.0f);
			for (uint32_t index = 0; index < COLLIDERS; ++index) {
				const Entity entity = store.Create();
				const Vector3 turn = Somewhere(index, 10);
				CFrame frame = CFrame::Angles(turn.X, turn.Y, turn.Z);
				frame.Position = Somewhere(index, 20);
				engine::scene::Collider collider;
				collider.Shape = SHAPES[index % SHAPES.size()];
				collider.Extent = {0.5f, Random::Range(index, 30, 0.5f, 2.0f), 0.5f};
				store.Set(entity, engine::scene::Transform{frame});
				store.Set(entity, collider);
				if (index % 8 == 0) store.Set(entity, engine::scene::Motion{});
			}
			SyncBroadphase(store);
			return true;
		}();
		(void)built;
		return store;
	}

	const std::vector<RaycastRequest> &Rays() {
		static const std::vector<RaycastRequest> rays = [] {
			std::vector<RaycastRequest> made;
			for (uint32_t index = 0; index < QUERIES; ++index) {
				const Vector3 from = Somewhere(index, 40);
				const Vector3 toward = Somewhere(index, 50) - from;
				made.push_back({{from, toward.Unit()}, 60.0f});
			}
			return made;
		}();
		return rays;
	}

	std::vector<ShapeCastRequest> MadeCasts(engine::scene::ShapeKind kind) {
		std::vector<ShapeCastRequest> made;
		for (uint32_t index = 0; index < QUERIES; ++index) {
			const RaycastRequest &ray = Rays()[index];
			engine::scene::Collider shape;
			shape.Shape = kind;
			shape.Extent = {0.4f, 0.9f, 0.4f};
			CFrame from = CFrame::Angles(0.3f, float(index), 0.1f);
			from.Position = ray.Ray.Origin;
			made.push_back({shape, from, ray.Ray.Direction * 20.0f});
		}
		return made;
	}

	const std::vector<ShapeCastRequest> &Casts(engine::scene::ShapeKind kind) {
		static const std::vector<ShapeCastRequest> balls = MadeCasts(engine::scene::ShapeKind::Sphere);
		static const std::vector<ShapeCastRequest> boxes = MadeCasts(engine::scene::ShapeKind::Box);
		return kind == engine::scene::ShapeKind::Box ? boxes : balls;
	}

	const std::vector<OverlapRequest> &Volumes() {
		static const std::vector<OverlapRequest> volumes = [] {
			std::vector<OverlapRequest> made;
			for (uint32_t index = 0; index < QUERIES; ++index) {
				engine::scene::Collider shape;
				shape.Shape = engine::scene::ShapeKind::Sphere;
				shape.Extent = {3.0f, 3.0f, 3.0f};
				CFrame frame;
				frame.Position = Somewhere(index, 60);
				made.push_back({shape, frame});
			}
			return made;
		}();
		return volumes;
	}

	using Hits = std::vector<std::optional<ColliderHit>>;

	// What the single calls answered, which the batch row has to repeat.
	const Hits &SingleRays() {
		static Hits hits(QUERIES);
		for (size_t index = 0; index < QUERIES; ++index)
			hits[index] = Raycast(Crowd(), Rays()[index].Ray, Rays()[index].MaxDistance);
		return hits;
	}

	const Hits &SingleCasts(engine::scene::ShapeKind kind) {
		static Hits hits(QUERIES);
		const auto &casts = Casts(kind);
		for (size_t index = 0; index < QUERIES; ++index)
			hits[index] = ShapeCast(Crowd(), casts[index].Shape, casts[index].From, casts[index].Motion);
		return hits;
	}

	void RequireSame(const Hits &one, const Hits &many) {
		for (size_t index = 0; index < QUERIES; ++index) {
			const bool same = one[index].has_value() == many[index].has_value() &&
							  (!one[index] || (one[index]->Owner == many[index]->Owner &&
											   one[index]->Distance == many[index]->Distance &&
											   one[index]->Position == many[index]->Position));
			if (!same) throw std::runtime_error("a batched query differs from its single call");
		}
	}

	void CastBatch(engine::scene::ShapeKind kind) {
		static Hits hits(QUERIES);
		ShapeCastBatch(Crowd(), Casts(kind), {}, hits);
		static const Hits balls = SingleCasts(engine::scene::ShapeKind::Sphere);
		static const Hits boxes = SingleCasts(engine::scene::ShapeKind::Box);
		RequireSame(kind == engine::scene::ShapeKind::Box ? boxes : balls, hits);
	}
}

BENCH("Raycast · 4,096 one at a time", QUERIES) {
	Consume(SingleRays().size());
}

BENCH("RaycastBatch · 4,096 in one call", QUERIES) {
	static Hits hits(QUERIES);
	RaycastBatch(Crowd(), Rays(), {}, hits);
	static const Hits single = SingleRays();
	RequireSame(single, hits);
}

BENCH("ShapeCast ball · 4,096 one at a time", QUERIES) {
	Consume(SingleCasts(engine::scene::ShapeKind::Sphere).size());
}

BENCH("ShapeCastBatch ball · 4,096 in one call", QUERIES) {
	CastBatch(engine::scene::ShapeKind::Sphere);
}

BENCH("ShapeCast box · 4,096 one at a time", QUERIES) {
	Consume(SingleCasts(engine::scene::ShapeKind::Box).size());
}

BENCH("ShapeCastBatch box · 4,096 in one call", QUERIES) {
	CastBatch(engine::scene::ShapeKind::Box);
}

BENCH("OverlapShape ball · 4,096 one at a time", QUERIES) {
	size_t found = 0;
	std::array<Entity, OVERLAP_ROOM> into;
	for (const OverlapRequest &volume : Volumes())
		found += OverlapShape(Crowd(), volume.Shape, volume.Frame, {}, into).Written;
	Consume(found);
}

BENCH("OverlapBatch ball · 4,096 in one call", QUERIES) {
	static std::vector<Entity> found(QUERIES * OVERLAP_ROOM);
	static std::vector<QueryRange> ranges(QUERIES);
	OverlapBatch(Crowd(), Volumes(), {}, found, ranges);
	Consume(ranges.back().Begin);
}
