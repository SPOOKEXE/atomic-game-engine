#pragma once

// Reference path tracing (R08) on a renderer.
//
// Traces `samples` more paths per pixel of `view` through the scene's real
// geometry (mirrors, the sun, its lights and every surface's colour and
// emission) and returns the running average as RGBA floats, rows top first.
// A different camera or set of instances starts the average again. Up to
// `MESH_BUILD_BUDGET` new mesh trees are built per call; instances whose mesh
// waits are left out.
//
//     std::vector<float> rgba;
//     render::TraceReference(renderer, view, 64, rgba);
//     const uint32_t paths = render::ReferenceSamples(renderer);
//
// @tier L12 · client

#include <cstdint>
#include <vector>

namespace engine::render {

	class Renderer;
	struct View;

	// Adds `samples` paths per pixel to the running average and writes it to
	// `rgba`. False when the renderer has no device or the view no target.
	bool TraceReference(
		Renderer &renderer, const View &view, uint32_t samples, std::vector<float> &rgba, uint32_t bounces = 3
	);

	// Paths per pixel in the running average.
	uint32_t ReferenceSamples(const Renderer &renderer);
}
