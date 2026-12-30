#pragma once

// Images of the panels in their own colours.
//
// Dear ImGui writes what it samples, and the device decodes a colour texture from sRGB as
// it is sampled, so every such image came out far too dark. The draws of those textures
// are found here, once for all panels, and drawn with `render::CreatePanelImagePipeline`.
// A texture that holds ready colours, such as a drawn viewport, is left alone.

#include <engine/render/interface/FrameOverlayHook.hpp>

#include <cstdint>
#include <unordered_set>
#include <vector>

struct ImDrawData;
struct SDL_GPUCommandBuffer;
struct SDL_GPURenderPass;

namespace engine::render {
	class Renderer;
}

namespace engine::ui::encoded_images_detail {
	// Puts a change of pipeline round every run of draws whose texture is decoded. Call it
	// once for a frame's draw data, after `ImGui::Render`.
	//
	// @param decoded  The handles of the decoded textures.
	// @param pipeline What `CreatePanelImagePipeline` answered. Null changes nothing.
	void MarkDraws(ImDrawData &draw, const std::unordered_set<const void *> &decoded, void *pipeline);

	// `ImGui_ImplSDLGPU3_RenderDrawData` for marked draw data. The backend does not tell a
	// draw callback which pass it is in, so marked draw data is recorded through here only.
	void RecordDrawData(ImDrawData &draw, SDL_GPUCommandBuffer *command, SDL_GPURenderPass *pass);

	// The marking for one ImGui context, which is the current one in every call.
	class EncodedImages final {
	  public:
		// After ImGui's SDL GPU backend. A failure leaves the images dark and is logged.
		void Initialise(const render::BackendHandles &backend);

		// Before ImGui's SDL GPU backend.
		void Shutdown();

		// Marks the draw data of the context's every window.
		void Mark(const render::Renderer &renderer);

	  private:
		render::BackendHandles Backend{};
		void *Pipeline = nullptr;
		std::vector<const void *> Handles;
		std::unordered_set<const void *> Decoded;
		uint64_t Seen = 0;
	};
}
