#pragma once

#include <optional>

namespace engine::render::test_support {
	// Test-only fault injection for the native eight-target G-buffer probe.
	// It must be set before Initialise and reset after the fixture finishes.
	void SetForceGBufferPipelineFailure(bool enabled);
	// Refuses first-use built-in variants so their cached failure and native
	// wireframe fallback can be exercised on a device that supports them.
	void SetForceDeferredPipelineFailure(bool enabled);

	// Forces only the next device-field buffer reservation path to refuse.
	// It proves a larger requested preset retains the last working device field.
	void SetForceGpuParticleFieldAllocationFailure(bool enabled);

	// Stops a batch before the selected view group records. The frame still owns
	// a real command buffer, so cleanup follows the same partial-submit path.
	// Passing no group disables the hook; release builds always leave it disabled.
	void SetFrameBatchFailureBeforeGroupForTests(std::optional<size_t> group);

	// Simulates a failed acquisition before the backend is called.
	void SetFrameBatchAcquisitionFailureForTests(bool enabled);

	// Cancels the next batch command at the submission boundary.
	void SetFrameBatchSubmissionFailureForTests(bool enabled);

	// The wormhole pass writes each pixel's encoded exit (side and direction)
	// instead of colour, for the shader-against-library parity check.
	void SetWormholeExitOutputForTests(bool enabled);
	// Sphere lens tables bake on the recording thread instead of a worker, so
	// the first frame already uses the table.
	void SetWormholeSynchronousBakeForTests(bool enabled);
	// The wormhole pass writes each lensed pixel's march step count instead of
	// colour, and -1 elsewhere, for the cost benchmark.
	void SetWormholeStepOutputForTests(bool enabled);
	// Turns the wormhole cubes' parallax correction off, to measure what it buys.
	void SetWormholeParallaxDisabledForTests(bool disabled);
	bool ConsumeFrameBatchSubmissionFailureForTests();
}
