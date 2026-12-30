#pragma once

// The pipeline that draws a colour texture into a panel of an editor.
//
// A colour texture is decoded from sRGB as it is sampled, which is right for a lit scene.
// Panels are blended as encoded colours, so a toolkit that writes what it samples shows
// such a texture far too dark. This pipeline encodes it again.
//
//     void *const pipeline = render::CreatePanelImagePipeline(renderer.Backend());
//     // ...bound for the draws whose texture is among `Renderer::SRGBTextures`...
//     render::ReleasePanelImagePipeline(renderer.Backend(), pipeline);
//
// @tier L12 · client

#include <engine/render/interface/FrameOverlayHook.hpp>

namespace engine::render {
	// For vertices as Dear ImGui makes them, 20 bytes: a position and a uv of two floats
	// each and four bytes of colour. The constants of the vertex stage are a scale and a
	// translation, and the one sampler of the fragment stage is the texture.
	//
	// @return An `SDL_GPUGraphicsPipeline *`, or null when the device refuses, which is logged.
	void *CreatePanelImagePipeline(const BackendHandles &backend);

	// @param pipeline May be null.
	void ReleasePanelImagePipeline(const BackendHandles &backend, void *pipeline);
}
