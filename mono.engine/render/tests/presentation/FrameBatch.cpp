// FrameBatch owns the partial-submit path, so these cases use a real headless
// device instead of replacing Renderer with a fake that cannot hold a command.

#include "presentation/FrameBatch.hpp"

#include "../RenderFixture.hpp"
#include "FrameBatchState.hpp"
#include "RendererTestHooks.hpp"

#include <engine/render/capture/DataFactoryHookBind.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <span>
#include <string>

TEST_SUITE_ID("engine.render.framebatch")

namespace {
	using namespace engine;

	render::View ViewFor(render::SceneTarget &target, uint64_t world, size_t slot) {
		render::View view;
		view.Target = &target;
		view.World = world;
		view.WorldName = core::Name("frame-batch-world-" + std::to_string(world));
		view.SnapshotId = "frame-batch-snapshot-" + std::to_string(world);
		view.Slot = slot;
		view.Camera.NearPlane = 0.1f;
		view.Camera.FarPlane = 100.0f;
		return view;
	}

	bool SameLighting(const scene::WorldLighting &left, const scene::WorldLighting &right) {
		return left.Direction.X == right.Direction.X && left.Direction.Y == right.Direction.Y &&
			   left.Direction.Z == right.Direction.Z && left.Ambient.R == right.Ambient.R &&
			   left.Ambient.G == right.Ambient.G && left.Ambient.B == right.Ambient.B &&
			   left.Direct.R == right.Direct.R && left.Direct.G == right.Direct.G &&
			   left.Direct.B == right.Direct.B;
	}

	struct ResetFrameBatchFailure {
		~ResetFrameBatchFailure() {
			render::test_support::FrameBatchGroupFailure.Disarm();
			render::test_support::FrameBatchAcquisitionFailure.Disarm();
			render::test_support::FrameBatchSubmitFailure.Disarm();
		}
	};
}

// One headless device walks every FrameBatch outcome in turn. Each step
// measures against a snapshot taken just before it, so the steps only share
// the device, not their expectations.
TEST_CASE("FrameBatch submits, refuses, settles failures and recovers on one device", "[render][gpu][.]") {
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	const render::RenderHookScope records(fixture.Render);
	render::OverlayImage overlay;
	// An invalid earlier offscreen view is rejected before acquisition.
	{
		render::SceneTarget valid{19, 13};
		render::SceneTarget invalid{};
		std::array views{ViewFor(invalid, 2, 0), ViewFor(valid, 1, 1)};

		const render::FrameBatchResult skipped =
			render::FrameBatch(fixture.Render).Run(views, overlay, nullptr, false, nullptr);
		CHECK(skipped.Outcome == render::FrameBatchOutcome::SkippedBeforeAcquisition);
		CHECK_FALSE(skipped.Frame.Submitted);
		CHECK_FALSE(fixture.Render.Visibility().Valid);

		const render::FrameBatchResult recovered =
			render::FrameBatch(fixture.Render)
				.Run(std::span(views).last(1), overlay, nullptr, false, nullptr);
		CHECK(recovered.Outcome == render::FrameBatchOutcome::Submitted);
		CHECK(recovered.Frame.Submitted);
	}
	// Without a swapchain nothing else stops the CPU queueing frames, and every
	// queued frame holds its resources until the GPU reaches it.
	{
		render::SceneTarget target{19, 13};
		std::array views{ViewFor(target, 3, 0)};
		for (int frame = 0; frame < 8; ++frame) {
			REQUIRE(fixture.Render.Render(views, overlay, nullptr, false).Submitted);
			const auto frames = render::RenderStageRecords(fixture.Render);
			REQUIRE_FALSE(frames.empty());
			CHECK(frames.back().Boundary == render::RenderBoundary::Frame);
			// None is right too: on a busy card the pace waits for all of them and rests.
			CHECK(frames.back().FramesInFlight <= frames.back().FrameLimit);
		}
	}
	// An acquisition refusal leaves no batch state.
	{
		render::SceneTarget target{19, 13};
		std::array views{ViewFor(target, 3, 0)};
		ResetFrameBatchFailure reset;
		const auto before = render::test::ReadFrameBatchState(fixture.Render);
		render::test_support::FrameBatchAcquisitionFailure.Arm();

		const render::FrameBatchResult skipped =
			render::FrameBatch(fixture.Render).Run(views, overlay, nullptr, false, nullptr);
		CHECK(skipped.Outcome == render::FrameBatchOutcome::SkippedBeforeAcquisition);
		CHECK_FALSE(skipped.Frame.Submitted);
		const auto skippedState = render::test::ReadFrameBatchState(fixture.Render);
		CHECK_FALSE(skippedState.Active);
		CHECK_FALSE(skippedState.CommandOwned);
		CHECK_FALSE(skippedState.VisibilityValid);
		CHECK(skippedState.PendingHistoryWrites == 0);
		CHECK(skippedState.SubmissionAttempts == before.SubmissionAttempts);

		const render::FrameBatchResult recovered =
			render::FrameBatch(fixture.Render).Run(views, overlay, nullptr, false, nullptr);
		CHECK(recovered.Outcome == render::FrameBatchOutcome::Submitted);
		CHECK(recovered.Frame.Submitted);
		const auto recoveredState = render::test::ReadFrameBatchState(fixture.Render);
		CHECK_FALSE(recoveredState.Active);
		CHECK_FALSE(recoveredState.CommandOwned);
		CHECK(recoveredState.VisibilityValid);
		CHECK(recoveredState.SubmissionAttempts == before.SubmissionAttempts + 1);
	}
	// A failure before the first group settles.
	{
		render::SceneTarget firstTarget{19, 13};
		render::SceneTarget secondTarget{19, 13};
		std::array views{ViewFor(firstTarget, 4, 0), ViewFor(secondTarget, 5, 1)};
		ResetFrameBatchFailure reset;
		const auto before = render::test::ReadFrameBatchState(fixture.Render);
		render::test_support::FrameBatchGroupFailure.Arm(0);

		const render::FrameBatchResult failed =
			render::FrameBatch(fixture.Render).Run(views, overlay, nullptr, false, nullptr);
		CHECK(failed.Outcome == render::FrameBatchOutcome::SubmittedAfterViewFailure);
		CHECK(failed.Frame.Submitted);
		const auto failedState = render::test::ReadFrameBatchState(fixture.Render);
		CHECK_FALSE(failedState.Active);
		CHECK_FALSE(failedState.CommandOwned);
		CHECK_FALSE(failedState.VisibilityValid);
		CHECK(failedState.PendingHistoryWrites == 0);
		CHECK(failedState.SubmissionAttempts == before.SubmissionAttempts + 1);

		render::test_support::FrameBatchGroupFailure.Disarm();
		const render::FrameBatchResult recovered =
			render::FrameBatch(fixture.Render)
				.Run(std::span(views).first(1), overlay, nullptr, false, nullptr);
		CHECK(recovered.Outcome == render::FrameBatchOutcome::Submitted);
		CHECK(recovered.Frame.Submitted);
		const auto recoveredState = render::test::ReadFrameBatchState(fixture.Render);
		CHECK(recoveredState.VisibilityValid);
		CHECK(recoveredState.SubmissionAttempts == failedState.SubmissionAttempts + 1);
	}
	// A group failing after acquisition is discarded and batch-owned state restored.
	{
		render::SceneTarget firstTarget{23, 17};
		render::SceneTarget secondTarget{23, 17};
		std::array views{ViewFor(firstTarget, 11, 0), ViewFor(secondTarget, 12, 1)};

		scene::WorldLighting baseline;
		baseline.Direction = {0.0f, -1.0f, 0.0f};
		baseline.Ambient = {0.1f, 0.2f, 0.3f};
		baseline.Direct = {0.4f, 0.5f, 0.6f};
		fixture.Render.SetLighting(baseline);
		views[0].OverrideLighting = true;
		views[0].Lighting = baseline;
		views[0].Lighting.Ambient = {0.9f, 0.8f, 0.7f};

		const render::FrameBatchResult initial =
			render::FrameBatch(fixture.Render)
				.Run(std::span(views).first(1), overlay, nullptr, false, nullptr);
		REQUIRE(initial.Outcome == render::FrameBatchOutcome::Submitted);
		const auto beforeFailure = render::test::ReadFrameBatchState(fixture.Render);
		CHECK(beforeFailure.ReadyHistoryTargets > 0);

		const auto pipeline = fixture.Render.ResolvePipelineIdentity({});
		REQUIRE(pipeline);
		const render::ViewMutationIdentity identity{
			.WorldName = std::string(views[0].WorldName.Text()),
			.SnapshotId = views[0].SnapshotId,
			.Pipeline = pipeline->Name,
			.PipelineRevision = pipeline->Revision,
			.ViewSlot = views[0].Slot,
		};
		const render::HookHandle cameraHook = fixture.Render.Hooks().FindHook(core::Name("view.camera"));
		REQUIRE(cameraHook.IsValid());
		const render::ArmViewMutationResult mutation = fixture.Render.Hooks().ArmViewMutation(
			cameraHook,
			{.Identity = identity,
			 .CameraFrame = core::CFrame(core::Vector3{3.0f, 2.0f, 1.0f}),
			 .Camera = std::nullopt,
			 .Projection = std::nullopt}
		);
		REQUIRE(mutation.Status == render::HookBindStatus::Ok);

		ResetFrameBatchFailure reset;
		render::test_support::FrameBatchGroupFailure.Arm(1);
		const render::FrameBatchResult failed =
			render::FrameBatch(fixture.Render).Run(views, overlay, nullptr, false, nullptr);
		CHECK(failed.Outcome == render::FrameBatchOutcome::SubmittedAfterViewFailure);
		CHECK(failed.Frame.Submitted);
		CHECK_FALSE(fixture.Render.Visibility().Valid);
		const auto failedState = render::test::ReadFrameBatchState(fixture.Render);
		CHECK_FALSE(failedState.Active);
		CHECK_FALSE(failedState.CommandOwned);
		CHECK_FALSE(failedState.VisibilityValid);
		CHECK(failedState.PendingHistoryWrites == 0);
		CHECK(failedState.SubmissionAttempts == beforeFailure.SubmissionAttempts + 1);
		CHECK(failedState.ReadyHistoryTargets == beforeFailure.ReadyHistoryTargets);
		CHECK(failedState.HistoryFingerprint == beforeFailure.HistoryFingerprint);
		CHECK(
			fixture.Render.Hooks().PollViewMutation(mutation.Mutation).Status ==
			render::ViewMutationStatus::AppliedAwaitingRestore
		);
		CHECK(SameLighting(fixture.Render.CurrentLighting(), baseline));

		render::test_support::FrameBatchGroupFailure.Disarm();
		const render::FrameBatchResult recovered =
			render::FrameBatch(fixture.Render)
				.Run(std::span(views).first(1), overlay, nullptr, false, nullptr);
		CHECK(recovered.Outcome == render::FrameBatchOutcome::Submitted);
		CHECK(recovered.Frame.Submitted);
		CHECK(
			render::test::ReadFrameBatchState(fixture.Render).SubmissionAttempts ==
			failedState.SubmissionAttempts + 1
		);
		CHECK(fixture.Render.Visibility().Valid);
		CHECK(
			fixture.Render.Hooks().PollViewMutation(mutation.Mutation).Status ==
			render::ViewMutationStatus::Applied
		);
		CHECK(SameLighting(fixture.Render.CurrentLighting(), baseline));
	}
	// A failed final submit keeps history and mutations unsettled.
	{
		render::SceneTarget target{23, 17};
		std::array views{ViewFor(target, 21, 0)};

		scene::WorldLighting baseline;
		baseline.Direction = {0.0f, -1.0f, 0.0f};
		baseline.Ambient = {0.1f, 0.2f, 0.3f};
		baseline.Direct = {0.4f, 0.5f, 0.6f};
		fixture.Render.SetLighting(baseline);
		views[0].OverrideLighting = true;
		views[0].Lighting = baseline;
		views[0].Lighting.Ambient = {0.8f, 0.7f, 0.6f};

		const render::FrameBatchResult initial =
			render::FrameBatch(fixture.Render).Run(views, overlay, nullptr, false, nullptr);
		REQUIRE(initial.Outcome == render::FrameBatchOutcome::Submitted);
		const auto beforeFailure = render::test::ReadFrameBatchState(fixture.Render);
		CHECK(beforeFailure.ReadyHistoryTargets > 0);

		const auto pipeline = fixture.Render.ResolvePipelineIdentity({});
		REQUIRE(pipeline);
		const render::ViewMutationIdentity identity{
			.WorldName = std::string(views[0].WorldName.Text()),
			.SnapshotId = views[0].SnapshotId,
			.Pipeline = pipeline->Name,
			.PipelineRevision = pipeline->Revision,
			.ViewSlot = views[0].Slot,
		};
		const render::HookHandle cameraHook = fixture.Render.Hooks().FindHook(core::Name("view.camera"));
		REQUIRE(cameraHook.IsValid());
		const render::ArmViewMutationResult mutation = fixture.Render.Hooks().ArmViewMutation(
			cameraHook,
			{.Identity = identity,
			 .CameraFrame = core::CFrame(core::Vector3{5.0f, 3.0f, 2.0f}),
			 .Camera = std::nullopt,
			 .Projection = std::nullopt}
		);
		REQUIRE(mutation.Status == render::HookBindStatus::Ok);

		ResetFrameBatchFailure reset;
		render::test_support::FrameBatchSubmitFailure.Arm();
		const render::FrameBatchResult failed =
			render::FrameBatch(fixture.Render).Run(views, overlay, nullptr, false, nullptr);
		CHECK(failed.Outcome == render::FrameBatchOutcome::Aborted);
		CHECK_FALSE(failed.Frame.Submitted);
		const auto failedState = render::test::ReadFrameBatchState(fixture.Render);
		CHECK_FALSE(failedState.Active);
		CHECK_FALSE(failedState.CommandOwned);
		CHECK_FALSE(failedState.VisibilityValid);
		CHECK(failedState.PendingHistoryWrites == 0);
		CHECK(failedState.SubmissionAttempts == beforeFailure.SubmissionAttempts + 1);
		CHECK(failedState.ReadyHistoryTargets == beforeFailure.ReadyHistoryTargets);
		CHECK(failedState.HistoryFingerprint == beforeFailure.HistoryFingerprint);
		CHECK(
			fixture.Render.Hooks().PollViewMutation(mutation.Mutation).Status ==
			render::ViewMutationStatus::AppliedAwaitingRestore
		);
		CHECK(SameLighting(fixture.Render.CurrentLighting(), baseline));

		const render::FrameBatchResult recovered =
			render::FrameBatch(fixture.Render).Run(views, overlay, nullptr, false, nullptr);
		CHECK(recovered.Outcome == render::FrameBatchOutcome::Submitted);
		CHECK(recovered.Frame.Submitted);
		CHECK(
			render::test::ReadFrameBatchState(fixture.Render).SubmissionAttempts ==
			failedState.SubmissionAttempts + 1
		);
		CHECK(
			fixture.Render.Hooks().PollViewMutation(mutation.Mutation).Status ==
			render::ViewMutationStatus::Applied
		);
		CHECK(SameLighting(fixture.Render.CurrentLighting(), baseline));
	}
}

TEST_CASE("a view that settles smaller stops holding its larger targets", "[render][gpu][.]") {
	// An editor draws its first frames at window size and then at its
	// viewport's. Once the smaller size has held, the renderer must hold what
	// it would have held had it only ever drawn that size. Presented, as an
	// editor's frames are: a frame's start is what frees what the last retired.
	const auto settledBytes = [](bool startLarge) {
		render::test::FixtureDevice fixture;
		fixture.Initialise();
		render::OverlayImage overlay;
		render::SceneTarget large{1600, 896};
		render::SceneTarget small{1404, 525};
		if (startLarge) {
			std::array views{ViewFor(large, 3, 0)};
			for (int frame = 0; frame < 4; ++frame)
				REQUIRE(fixture.Render.Render(views, overlay, nullptr, true).Submitted);
		}
		std::array views{ViewFor(small, 3, 0)};
		for (int frame = 0; frame < 160; ++frame)
			REQUIRE(fixture.Render.Render(views, overlay, nullptr, true).Submitted);
		return fixture.Render.MemoryStatistics().TextureBytes;
	};
	const uint64_t only = settledBytes(false);
	CHECK(only > 0);
	CHECK(settledBytes(true) == only);
}
