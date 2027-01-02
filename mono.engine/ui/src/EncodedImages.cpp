#include "EncodedImages.hpp"

#include <engine/render/Renderer.hpp>
#include <engine/render/interface/PanelImages.hpp>

#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <backends/imgui_impl_sdlgpu3.h>
#include <cstdint>
#include <imgui.h>

namespace engine::ui::encoded_images_detail {
	namespace {
		// The pass `RecordDrawData` is in, for the callbacks it runs.
		thread_local SDL_GPURenderPass *RecordingPass = nullptr;

		void BindEncoding(const ImDrawList *, const ImDrawCmd *command) {
			if (RecordingPass != nullptr)
				SDL_BindGPUGraphicsPipeline(
					RecordingPass, static_cast<SDL_GPUGraphicsPipeline *>(command->UserCallbackData)
				);
		}

		bool IsDecoded(const ImDrawCmd &command, const std::unordered_set<const void *> &decoded) {
			// ImGui's own atlas is the one with `_TexData`, and it is no colour texture.
			return command.UserCallback == nullptr && command.TexRef._TexData == nullptr &&
				   decoded.contains(
					   reinterpret_cast<const void *>(static_cast<uintptr_t>(command.TexRef._TexID))
				   );
		}

		void MarkList(ImDrawList &list, const std::unordered_set<const void *> &decoded, void *pipeline) {
			const auto isDecoded = [&](const ImDrawCmd &command) { return IsDecoded(command, decoded); };
			if (std::none_of(list.CmdBuffer.begin(), list.CmdBuffer.end(), isDecoded)) return;

			const ImGuiPlatformIO &platform = ImGui::GetPlatformIO();
			// The sampler a panel chose. The reset of the state takes it back to the linear one.
			ImDrawCallback sampler = nullptr;
			bool encoding = false;
			ImVector<ImDrawCmd> marked;
			marked.reserve(list.CmdBuffer.Size + 8);
			const auto call = [&](ImDrawCallback callback, void *data) {
				ImDrawCmd command;
				command.UserCallback = callback;
				command.UserCallbackData = data;
				marked.push_back(command);
			};
			const auto restore = [&] {
				call(platform.DrawCallback_ResetRenderState, nullptr);
				if (sampler != nullptr) call(sampler, nullptr);
				encoding = false;
			};
			for (const ImDrawCmd &command : list.CmdBuffer) {
				if (isDecoded(command)) {
					if (!encoding) call(BindEncoding, pipeline);
					encoding = true;
				} else if (command.UserCallback == nullptr) {
					// An empty command draws nothing, so it ends no run.
					if (encoding && command.ElemCount != 0) restore();
				} else if (command.UserCallback == platform.DrawCallback_ResetRenderState) {
					sampler = nullptr;
					encoding = false;
				} else if (command.UserCallback == platform.DrawCallback_SetSamplerLinear ||
						   command.UserCallback == platform.DrawCallback_SetSamplerNearest) {
					sampler = command.UserCallback;
				} else if (encoding) {
					// A panel's own callback finds the state it would have found.
					restore();
				}
				marked.push_back(command);
			}
			if (encoding) restore();
			list.CmdBuffer.swap(marked);
		}

		// What the backend does for a detached window, recorded through `RecordDrawData`.
		// `device` is the renderer's argument of `ImGui::RenderPlatformWindowsDefault`.
		void RenderWindow(ImGuiViewport *viewport, void *device) {
			SDL_Window *const window = SDL_GetWindowFromID(
				static_cast<SDL_WindowID>(reinterpret_cast<intptr_t>(viewport->PlatformHandle))
			);
			SDL_GPUCommandBuffer *const command =
				SDL_AcquireGPUCommandBuffer(static_cast<SDL_GPUDevice *>(device));
			if (command == nullptr) return;
			SDL_GPUTexture *target = nullptr;
			SDL_AcquireGPUSwapchainTexture(command, window, &target, nullptr, nullptr);
			if (target != nullptr) {
				ImGui_ImplSDLGPU3_PrepareDrawData(viewport->DrawData, command);
				SDL_GPUColorTargetInfo info{};
				info.texture = target;
				info.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f};
				info.load_op = SDL_GPU_LOADOP_CLEAR;
				info.store_op = SDL_GPU_STOREOP_STORE;
				SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(command, &info, 1, nullptr);
				RecordDrawData(*viewport->DrawData, command, pass);
				SDL_EndGPURenderPass(pass);
			}
			SDL_SubmitGPUCommandBuffer(command);
		}
	}

	void MarkDraws(ImDrawData &draw, const std::unordered_set<const void *> &decoded, void *pipeline) {
		if (pipeline == nullptr || decoded.empty()) return;
		for (ImDrawList *const list : draw.CmdLists)
			MarkList(*list, decoded, pipeline);
	}

	void RecordDrawData(ImDrawData &draw, SDL_GPUCommandBuffer *command, SDL_GPURenderPass *pass) {
		RecordingPass = pass;
		ImGui_ImplSDLGPU3_RenderDrawData(&draw, command, pass);
		RecordingPass = nullptr;
	}

	void EncodedImages::Initialise(const render::BackendHandles &backend) {
		Backend = backend;
		Pipeline = render::CreatePanelImagePipeline(backend);
		ImGuiPlatformIO &platform = ImGui::GetPlatformIO();
		if (platform.Renderer_RenderWindow != nullptr) platform.Renderer_RenderWindow = RenderWindow;
	}

	void EncodedImages::Shutdown() {
		render::ReleasePanelImagePipeline(Backend, Pipeline);
		*this = {};
	}

	void EncodedImages::Mark(const render::Renderer &renderer) {
		if (const uint64_t now = renderer.SRGBTextures(Handles, Seen); now != Seen) {
			Seen = now;
			Decoded.clear();
			Decoded.insert(Handles.begin(), Handles.end());
		}
		for (ImGuiViewport *const viewport : ImGui::GetPlatformIO().Viewports)
			if (viewport->DrawData != nullptr) MarkDraws(*viewport->DrawData, Decoded, Pipeline);
	}
}
