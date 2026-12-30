#include <engine/render/capture/VisibilityObservation.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <vector>

TEST_SUITE_ID("engine.render.visibilityobservation")

namespace {
	engine::scene::DrawInstance Instance(uint64_t entity, float transparency = 0.0f) {
		engine::scene::DrawInstance instance;
		instance.Source = entity;
		instance.Transparency = transparency;
		return instance;
	}

	engine::scene::DrawInstance InstanceIn(engine::core::Name world, uint64_t entity) {
		auto instance = Instance(entity);
		instance.SourceWorld = world;
		return instance;
	}
}

TEST_CASE(
	"visibility observations record each state, and a main draw outranks culling and eligibility",
	"[render][visibility]"
) {
	using engine::render::VisibilityCause;
	using engine::render::VisibilityState;
	// A completed submission with nothing observed is still a valid snapshot.
	engine::render::VisibilityObservations empty;
	empty.Begin(12, 5, engine::core::Name("empty.world"));
	const auto emptySnapshot = empty.Snapshot();
	REQUIRE(emptySnapshot.Valid);
	CHECK(emptySnapshot.Frame == 12);
	CHECK(emptySnapshot.ViewSlot == 5);
	CHECK(emptySnapshot.World == engine::core::Name("empty.world"));
	CHECK(emptySnapshot.Observations.empty());
	CHECK(emptySnapshot.Dropped == 0);

	// Submission is distinguished from missing evidence.
	engine::render::VisibilityObservations observations;
	observations.Begin(7, 3, engine::core::Name("visibility.world"));
	observations.Observe(Instance(4));
	observations.Observe(Instance(8));
	observations.Submitted(Instance(8));
	observations.Observe(Instance(12, 0.25f));
	observations.Submitted(Instance(12, 0.25f));
	observations.Observe(Instance(16));
	observations.FrustumCulled(Instance(16));
	const auto snapshot = observations.Snapshot();
	REQUIRE(snapshot.Valid);
	CHECK(snapshot.Frame == 7);
	CHECK(snapshot.ViewSlot == 3);
	const auto &rows = snapshot.Observations;
	REQUIRE(rows.size() == 4);
	CHECK(rows[0].State == VisibilityState::Unavailable);
	CHECK(rows[0].Cause == VisibilityCause::Unavailable);
	CHECK(rows[1].State == VisibilityState::SubmittedOpaqueOrMasked);
	CHECK(rows[1].Cause == VisibilityCause::OpaqueOrMaskedDraw);
	CHECK(rows[2].State == VisibilityState::SubmittedBlended);
	CHECK(rows[2].Cause == VisibilityCause::BlendedDraw);
	CHECK(rows[3].State == VisibilityState::FrustumCulled);
	CHECK(rows[3].Cause == VisibilityCause::Frustum);

	// An authored opaque submission survives later occlusion eligibility.
	engine::render::VisibilityObservations authored;
	authored.Begin(1, 0, engine::core::Name("view.world"));
	const auto authoredOpaque = Instance(24);
	authored.Observe(authoredOpaque);
	authored.Submitted(authoredOpaque);
	authored.GpuIndirectCandidate(authoredOpaque);
	const auto authoredSnapshot = authored.Snapshot();
	const auto &row = authoredSnapshot.Observations.front();
	CHECK(row.State == VisibilityState::SubmittedOpaqueOrMasked);
	CHECK(row.Cause == VisibilityCause::OpaqueOrMaskedDraw);

	// Exact frustum culling beats indirect eligibility until a main draw.
	engine::render::VisibilityObservations culled;
	culled.Begin(1, 0, engine::core::Name("view.world"));
	const auto candidate = Instance(25);
	culled.Observe(candidate);
	culled.GpuIndirectCandidate(candidate);
	culled.FrustumCulled(candidate);
	CHECK(culled.Snapshot().Observations.front().State == VisibilityState::FrustumCulled);
	culled.Submitted(candidate);
	CHECK(culled.Snapshot().Observations.front().State == VisibilityState::SubmittedOpaqueOrMasked);
}

TEST_CASE("visibility observations keep variants together and worlds apart", "[render][visibility]") {
	engine::render::VisibilityObservations observations;
	observations.Begin(1, 0, engine::core::Name("view.world"));
	const auto first = InstanceIn(engine::core::Name("first.world"), 8);
	auto variant = first;
	variant.Variant = 4;
	const auto second = InstanceIn(engine::core::Name("second.world"), 8);
	observations.Observe(first);
	observations.Observe(variant);
	observations.GpuIndirectCandidate(variant);
	observations.Observe(second);
	observations.FrustumCulled(second);

	const auto snapshot = observations.Snapshot();
	REQUIRE(snapshot.Observations.size() == 2);
	CHECK(snapshot.Observations[0].World == engine::core::Name("first.world"));
	CHECK(snapshot.Observations[0].State == engine::render::VisibilityState::GpuIndirectCandidate);
	CHECK(snapshot.Observations[0].Cause == engine::render::VisibilityCause::GpuIndirectEligibility);
	CHECK(snapshot.Observations[1].World == engine::core::Name("second.world"));
	CHECK(snapshot.Observations[1].State == engine::render::VisibilityState::FrustumCulled);
	CHECK(snapshot.Observations[1].Cause == engine::render::VisibilityCause::Frustum);
}

TEST_CASE(
	"visibility overflow keeps first source order and counts each dropped source once", "[render][visibility]"
) {
	constexpr uint64_t BOUND = engine::render::MAX_VISIBILITY_OBSERVATIONS;
	// Rows keep first source order up to the bound, and later updates to a
	// dropped source do not count it again.
	engine::render::VisibilityObservations bounded;
	bounded.Begin(1, 0, engine::core::Name("visibility.world"));
	for (uint64_t entity = 1; entity <= BOUND + 1; entity++)
		bounded.Observe(Instance(entity));
	bounded.Observe(Instance(BOUND + 1));
	bounded.FrustumCulled(Instance(BOUND + 1));
	bounded.Submitted(Instance(BOUND + 1));
	const auto snapshot = bounded.Snapshot();
	const auto &rows = snapshot.Observations;
	REQUIRE(snapshot.Valid);
	REQUIRE(rows.size() == BOUND);
	CHECK(rows.front().Entity == 1);
	CHECK(rows.back().Entity == BOUND);
	CHECK(snapshot.Dropped == 1);

	// Repeated variants of a dropped source count once, exactly.
	engine::render::VisibilityObservations variants;
	variants.Begin(1, 0, engine::core::Name("overflow.variants"));
	for (uint64_t entity = 1; entity <= BOUND; entity++)
		variants.Observe(Instance(entity));
	for (uint64_t entity = BOUND + 1; entity <= BOUND + 2000; entity++) {
		variants.Observe(Instance(entity));
		variants.Observe(Instance(entity));
	}
	CHECK(variants.Snapshot().Dropped == 2000);
	CHECK(variants.Snapshot().DroppedExact);
	CHECK_FALSE(variants.Saturated());

	// Past what the dropped-source set can track, the count saturates and
	// says it is no longer exact.
	engine::render::VisibilityObservations saturated;
	saturated.Begin(1, 0, engine::core::Name("overflow.world"));
	for (uint64_t entity = 1; entity <= BOUND * 2; entity++)
		saturated.Observe(Instance(entity));
	// Both tables full while every drop is still counted.
	CHECK_FALSE(saturated.Saturated());
	for (uint64_t entity = BOUND * 2 + 1; entity <= BOUND * 3; entity++)
		saturated.Observe(Instance(entity));
	CHECK(saturated.Saturated());
	CHECK(saturated.Snapshot().Dropped == BOUND);
	CHECK_FALSE(saturated.Snapshot().DroppedExact);
}

TEST_CASE(
	"visibility snapshots are invalidated and share scene transparency semantics", "[render][visibility]"
) {
	engine::render::VisibilityObservations observations;
	observations.Begin(9, 2, engine::core::Name("first.world"));
	observations.Observe(Instance(7, 1.0f / 2048.0f));
	observations.Submitted(Instance(7, 1.0f / 2048.0f));
	observations.Submitted(Instance(7, 0.5f));

	const auto snapshot = observations.Snapshot();
	REQUIRE(snapshot.Observations.size() == 1);
	CHECK(snapshot.Observations.front().State == engine::render::VisibilityState::SubmittedBlended);

	observations.Invalidate();
	const auto invalid = observations.Snapshot();
	CHECK_FALSE(invalid.Valid);
	CHECK(invalid.Observations.empty());
}

TEST_CASE("visibility rows are kept while a draw list is promised to stand", "[render][visibility]") {
	using engine::render::VisibilityState;
	const engine::core::Name world("promised.world");
	std::vector<engine::scene::DrawInstance> list{Instance(3), Instance(5, 0.5f), Instance(9)};
	engine::render::VisibilityObservations observations;
	const auto begin = [&](uint64_t frame, uint64_t revision) {
		const bool stands = observations.Begin(frame, 0, world, list, revision);
		if (!stands)
			for (const auto &row : list)
				observations.Observe(row);
		return stands;
	};
	CHECK_FALSE(begin(1, 40));
	CHECK(observations.PlaceOf(list[2]) == 2);
	CHECK(observations.PlaceOf(Instance(77)) == -1);
	observations.Submitted(observations.PlaceOf(list[1]), true);
	observations.FrustumCulled(observations.PlaceOf(list[2]));
	observations.Submitted(-1, false);
	auto snapshot = observations.Snapshot();
	REQUIRE(snapshot.Observations.size() == 3);
	CHECK(snapshot.Observations[1].State == VisibilityState::SubmittedBlended);
	CHECK(snapshot.Observations[2].State == VisibilityState::FrustumCulled);

	// The next frame has the rows and places of the last one, and nothing of what became of them,
	// also after a frame was given up.
	observations.Invalidate();
	CHECK_FALSE(observations.Snapshot().Valid);
	CHECK(begin(2, 40));
	snapshot = observations.Snapshot();
	CHECK(snapshot.Valid);
	CHECK(snapshot.Frame == 2);
	REQUIRE(snapshot.Observations.size() == 3);
	for (const auto &row : snapshot.Observations)
		CHECK(row.State == VisibilityState::Unavailable);
	CHECK(observations.PlaceOf(list[2]) == 2);

	// No promise, another one, or another length, and they are looked at again.
	CHECK_FALSE(begin(3, 41));
	CHECK_FALSE(begin(4, 0));
	CHECK_FALSE(begin(5, 0));
	CHECK_FALSE(begin(6, 41));
	list.pop_back();
	CHECK_FALSE(begin(7, 41));
	CHECK(observations.Snapshot().Observations.size() == 2);
	// A plain start in between keeps nothing for a promise.
	observations.Begin(8, 0, world);
	CHECK_FALSE(begin(9, 41));
}
