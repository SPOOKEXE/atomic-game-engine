#pragma once

// Reference path tracing (R08): the picture a view would make if light were
// followed properly, for checking the rasteriser and the screen-space effects
// against.
//
// Paths run through the world's real geometry, on screen or not, and are lit by
// the sun, the local lights, every emissive surface and the sky. The picture
// builds up over frames while nothing changes and starts again when anything
// does. The same seed gives the same picture after the same number of samples,
// however they were spread over frames.
//
//     std::vector<float> rgba;
//     render::TraceReference(renderer, view, 64, rgba);   // now, and wait
//     const ReferenceState state = render::ReferenceStateOf(renderer, view.Slot);
//
// The `reference-trace` node draws it inside a render graph, a few samples a
// frame, without waiting.
//
// Glass with a thickness bends light and takes its colour from how far light goes in it.
// Rays towards a light go straight through, so glass throws a coloured shadow and no caustic.
//
// Lakes, ponds and seas are in it with their waves, which stand still as they were when the
// picture began.
//
// It goes through doorways and the round mouths of wormholes; `RayDoors.hpp` has which.
//
// What it does not follow: wormholes of other shapes, rivers, particles, fog and clouds in
// front of surfaces, and what an authored shader draws.
//
// @tier L12 · client

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::render {

	class Renderer;
	struct View;

	// Limits on what a saved graph or a caller may ask for.
	inline constexpr uint32_t MAXIMUM_REFERENCE_BOUNCES = 32;
	inline constexpr uint32_t MAXIMUM_REFERENCE_SAMPLES_PER_FRAME = 64;
	inline constexpr uint32_t MAXIMUM_REFERENCE_SAMPLES = 1u << 20;

	// How the reference path tracer samples a view.
	struct ReferenceSettings {
		// Paths per pixel added each frame, where the time allows them.
		uint32_t SamplesPerFrame = 1;
		// Surfaces a path may scatter at. Zero shows emission and the sky alone.
		uint32_t Bounces = 8;
		uint32_t Seed = 0;
		// Noise at which the picture is done; zero goes by samples alone.
		float NoiseTarget = 0.02f;
		// Paths per pixel at which it is done whatever its noise.
		uint32_t SampleTarget = 4096;
		// Milliseconds of the device's time one submission should trace for, so that a heavy
		// scene never holds it: a frame then adds part of a sample. At most 15. The picture
		// after so many whole samples is the same either way. `render.frame-rate` at 0, for runs
		// that measure time, lifts this and the brake.
		float MostMilliseconds = 4.0f;

		bool operator==(const ReferenceSettings &) const = default;
	};

	// Places that each look all round, in the place of a view's camera. The picture then has a
	// tile of `Side` pixels squared a probe, in the order of their numbers: X first, then Y. A tile
	// is an octahedron laid flat with its middle up.
	struct ProbeRays {
		// A whole number of eights.
		uint32_t Side = 8;

		core::Vector3 First;
		// From one probe to the next along each way of the grid.
		core::Vector3 Across, Up, Along;
		std::array<uint32_t, 3> Counts{1, 1, 1};
		// Tiles in a row.
		uint32_t Row = 1;
		// Above nought the picture holds no light but the distance to the first surface, no more
		// than this, its square, and one where that surface shows its back.
		float Farthest = 0.0f;
		// Above nought a way that meets nothing within that distance brings no light at all, where it
		// would have brought that of the sky.
		float SkyBeyond = 0.0f;
	};

	enum class ReferencePhase : uint8_t {
		// Nothing has been traced here.
		Idle = 0,
		// The device cannot trace this scene.
		Unavailable = 1,
		// Part of the world is still on its way, so the picture will start again.
		Building = 2,
		Accumulating = 3,
		// The noise or the sample target is met, and no more paths are traced.
		Converged = 4,
		// The smallest piece of the picture held the device for longer than 15 ms, so it is
		// given up for good. The log names the scene and the time.
		Stopped = 5,
	};

	// How far one reference picture has come.
	struct ReferenceState {
		ReferencePhase Phase = ReferencePhase::Idle;
		// Paths per pixel in the picture.
		uint32_t Samples = 0;
		// Tiles of 8 by 8 pixels that already have one more.
		uint32_t Tiles = 0;
		// Mean over the pixels of the standard error against the brightness, as last
		// measured: after 16 samples and each doubling. One until then.
		float Noise = 1.0f;
		uint32_t NoiseSamples = 0;
		// The device's time for a whole sample, and for the longest piece of one since the
		// picture was first asked for. Zero until measured.
		float SampleMilliseconds = 0.0f, LongestMilliseconds = 0.0f;
		// Times the picture has started again.
		uint64_t Restarts = 0;
	};

	// Adds `samples` paths per pixel to the running picture of `view`'s slot,
	// waits for it, and writes it to `rgba` as floats, rows top first. Builds
	// whatever the world still lacks first. False when the renderer has no device
	// or the view no target.
	bool TraceReference(
		Renderer &renderer, const View &view, uint32_t samples, std::vector<float> &rgba, uint32_t bounces = 3
	);
	// The same with a seed of the caller's. `SamplesPerFrame` and the targets do
	// not apply; `MostMilliseconds` holds for each submission, with a rest after it.
	bool TraceReference(
		Renderer &renderer,
		const View &view,
		uint32_t samples,
		std::vector<float> &rgba,
		const ReferenceSettings &settings
	);

	// The same from probes. It has a picture of its own in the view's slot, one for light and one
	// for distances, and needs no target.
	bool TraceProbes(
		Renderer &renderer,
		const View &view,
		const ProbeRays &probes,
		uint32_t samples,
		std::vector<float> &rgba,
		const ReferenceSettings &settings
	);

	// How far the picture of a view slot has come: `TraceReference`'s own, or that
	// of the graph node named `node`.
	ReferenceState ReferenceStateOf(const Renderer &renderer, size_t slot = 0, core::Name node = {});

	// Paths per pixel in the picture `TraceReference` drew last.
	uint32_t ReferenceSamples(const Renderer &renderer);
}
