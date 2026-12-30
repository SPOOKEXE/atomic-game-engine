#pragma once

// The renderer's `test.*` hooks. `docs/hooks.toml` lists every one declared with
// `ENGINE_TEST_HOOK` here, and `just hooks-check` fails when the two disagree.

#include <engine/core/TestHook.hpp>

namespace engine::render::test_support {
	// Stops a batch before the view group `Value` names records. The frame still
	// owns a real command buffer, so cleanup follows the partial-submit path.
	ENGINE_TEST_HOOK(FrameBatchGroupFailure, "test.frame-batch-group-failure");

	// Leaves the pieces of scattered parts to the slices, to compare the two.
	ENGINE_TEST_HOOK(ScatterPointsOff, "test.scatter-points-off");

	// Has rays pass every body of water by, to compare a picture with and without.
	ENGINE_TEST_HOOK(RayWaterOff, "test.ray-water-off");

	// Has rays go by the mouths of wormholes, likewise.
	ENGINE_TEST_HOOK(RayDoorsOff, "test.ray-doors-off");

	// Leaves the sun behind clear things white in drawn frames, likewise.
	ENGINE_TEST_HOOK(SunTintOff, "test.sun-tint-off");

	// Leaves each clear thing of a drawn frame to colour what is behind it alone, likewise.
	ENGINE_TEST_HOOK(EyeTintOff, "test.eye-tint-off");

	// Makes slow pipelines behind the frames of a renderer without a window, as before one.
	ENGINE_TEST_HOOK(PipelinesBehind, "test.pipelines-behind");

	// Fails the next batch's swapchain acquisition before the backend is called.
	ENGINE_TEST_HOOK(FrameBatchAcquisitionFailure, "test.frame-batch-acquisition-failure");

	// Cancels the next batch command at the submission boundary. Armed with `LOST_DEVICE`
	// the renderer takes the device for lost.
	inline constexpr int64_t LOST_DEVICE = 2;
	ENGINE_TEST_HOOK(FrameBatchSubmitFailure, "test.frame-batch-submit-failure");

	// Refuses the rest of a queue batch once `Value` packets were submitted.
	ENGINE_TEST_HOOK(QueueSubmissionFailure, "test.queue-submission-failure");

	// Reports the next packet handoff as failed after SDL submitted it.
	ENGINE_TEST_HOOK(QueueHandoffResultLoss, "test.queue-handoff-result-loss");

	// Reports the next successful owner cancellation as failed.
	ENGINE_TEST_HOOK(QueueCancellationResultLoss, "test.queue-cancellation-result-loss");

	// Refuses the device wait a partly submitted batch retires with.
	ENGINE_TEST_HOOK(QueueDrainFailure, "test.queue-drain-failure");

	// Refuses the eight-target G-buffer probe. Arm it before `Initialise`.
	ENGINE_TEST_HOOK(GBufferPipelineFailure, "test.gbuffer-pipeline-failure");

	// Refuses pipeline variants built on first use, so their cached failure and
	// the solid fallback run on a device that supports them.
	ENGINE_TEST_HOOK(DeferredPipelineFailure, "test.deferred-pipeline-failure");

	// Refuses the next device particle field reservation, so the field that was
	// already resident has to survive.
	ENGINE_TEST_HOOK(ParticleFieldAllocationFailure, "test.particle-field-allocation-failure");

	// Refuses the next larger buffer of the mesh table.
	ENGINE_TEST_HOOK(MeshBufferFailure, "test.mesh-buffer-failure");

	// Cancels piece `Value` of the mesh table's next upload instead of submitting it.
	ENGINE_TEST_HOOK(MeshSubmissionFailure, "test.mesh-submission-failure");

	// The wormhole pass writes each pixel's encoded exit (side and direction)
	// instead of colour, for the shader-against-library parity check.
	ENGINE_TEST_HOOK(WormholeExitOutput, "test.wormhole-exit-output");

	// The wormhole pass writes each lensed pixel's march step count instead of
	// colour, and -1 elsewhere, for the cost benchmark.
	ENGINE_TEST_HOOK(WormholeStepOutput, "test.wormhole-step-output");

	// Lens tables bake on the recording thread instead of a worker, so the first
	// frame already uses the table.
	ENGINE_TEST_HOOK(WormholeSynchronousBake, "test.wormhole-synchronous-bake");

	// Turns the wormhole cubes' parallax correction off, to measure what it buys.
	ENGINE_TEST_HOOK(WormholeParallaxOff, "test.wormhole-parallax-off");

	// Presents weather at `Value` nanoseconds instead of the live clock, so a
	// transition settles in a counted number of frames.
	ENGINE_TEST_HOOK(WeatherPresentationClock, "test.weather-presentation-clock");
}
