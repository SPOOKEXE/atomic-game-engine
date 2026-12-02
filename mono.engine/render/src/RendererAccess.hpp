#pragma once

// How a feature's free functions reach the renderer's private state.
//
// A renderer feature (path tracing, texture streaming, image graphs, data
// capture and the rest) is declared as free functions taking a `Renderer &` in
// its own public header, not as members of `Renderer`. Adding a feature then
// adds a header and a source file and leaves `Renderer.hpp` alone, so the ~300
// outputs that include it do not rebuild.
//
// The definitions live in `src/` and bind the state once at the top:
//
//     bool TraceReference(Renderer &renderer, const View &view, ...) {
//         auto &State = RendererAccess::State(renderer);
//         ...the body reads `State->` exactly as a member function would.
//     }
//
// @tier L12 · client

#include <engine/render/Renderer.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <utility>

namespace engine::render {

	class RendererAccess {
	  public:
		// The private state type, for feature bodies that name its nested types.
		using Impl = Renderer::Impl;

		static std::unique_ptr<Renderer::Impl> &State(Renderer &renderer) {
			return renderer.State;
		}
		static const std::unique_ptr<Renderer::Impl> &State(const Renderer &renderer) {
			return renderer.State;
		}
		// Aborts when the caller is not the renderer's owning thread.
		static void RequireOwningThread(const Renderer &renderer, const char *what) {
			renderer.RequireOwningThread(what);
		}
		// Adopts resident captures into portal ownership; see `render::AdoptResourceImages`.
		static bool AdoptResourceImagesInternal(
			Renderer &renderer,
			std::span<const uint64_t> tokens,
			std::span<const PortalImageBinding> bindings,
			std::span<uint64_t> handles,
			bool replaceExisting
		) {
			return renderer.AdoptResourceImagesInternal(tokens, bindings, handles, replaceExisting);
		}
		// Composes one body image into `output`; see `Renderer::ComposePortalBodyImageInternal`.
		template <typename... Args>
		static uint64_t ComposePortalBodyImageInternal(Renderer &renderer, Args &&...args) {
			return renderer.ComposePortalBodyImageInternal(std::forward<Args>(args)...);
		}
	};
}
