#pragma once

// What the `upscale` render node can draw a view's scene up with, and which of
// the known upscalers this engine can run (R07).
//
//     const render::UpscalerCapability dlss =
//         render::UpscalerCapabilityOf(renderer, render::UpscaleMethod::Dlss);
//     if (!dlss.Available) ENGINE_INFO("no DLSS: {}", dlss.Reason);
//
// A pipeline document picks one with the node's `method`, and one that names an
// upscaler this engine cannot run is refused with the same reason.
//
// @tier L12 · client

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace engine::render {
	class Renderer;

	// How a scene drawn small is made the size of its view.
	enum class UpscaleMethod : uint8_t {
		// Nothing: the scene is drawn at its view's size and shown as it is.
		None = 0,
		// The engine's own: a jittered camera and a history for each view.
		Temporal = 1,
		// AMD FidelityFX Super Resolution 1: one frame, edge-aware, no history.
		Fsr1 = 2,
		// AMD FidelityFX Super Resolution 2.2: temporal.
		Fsr2 = 3,
		// NVIDIA Deep Learning Super Sampling.
		Dlss = 4,
		// Intel Xe Super Sampling.
		Xess = 5,
		// The engine's own network, in compute shaders.
		Neural = 6,
	};

	// Every method, in the enum's order.
	std::span<const UpscaleMethod> UpscaleMethods();

	// The word a document's `method` names it with.
	const char *Describe(UpscaleMethod method);

	// @param method Filled on success and left alone otherwise.
	// @return Whether `text` is a method's word.
	bool ParseUpscaleMethod(std::string_view text, UpscaleMethod &method);

	// Whether a method jitters the camera and keeps a history for each view.
	bool IsTemporal(UpscaleMethod method);

	// Why this engine cannot run a method on any device, or empty when it can.
	std::string WhyUpscalerUnavailable(UpscaleMethod method);

	// Whether a method can run on this renderer, and why not.
	struct UpscalerCapability {
		bool Available = false;
		// Empty when available.
		std::string Reason;
	};
	UpscalerCapability UpscalerCapabilityOf(const Renderer &renderer, UpscaleMethod method);
}
