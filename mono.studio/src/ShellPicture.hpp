#pragma once

// The picture of an editor whose shader draws in layers: a few meshes that wear it, turned by
// hand, drawn in the preview slot. The Strand Editor and the Biome Editor each hold one.
//
// @tier L12 · client

#include <engine/assets/Mesh.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <array>
#include <cstdint>
#include <imgui.h>
#include <span>
#include <string>

namespace engine::render {
	class Renderer;
	class ShaderCompiler;
	class FrameOverlayHook;
	class OverlayImage;
}

namespace studio {
	struct ShellPicture {
		// @param owner Who owns the meshes, the shader and the captures in the renderer.
		// @param stock The engine's shader that is shown.
		ShellPicture(const char *owner, const char *stock, float orbit, float tip)
			: PictureOwner(owner), PictureShader(std::string(owner) + "/shader"), PictureStock(stock),
			  Orbit(orbit), Tip(tip) {}

		engine::core::Name PictureOwner;
		engine::core::Name PictureShader;
		const char *PictureStock;

		// Radians the picture is turned and tipped, and how near it is.
		float Orbit;
		float Tip;
		float Near = 1.0f;

		// Whether the preview slot has something new to draw, and what it drew last.
		bool PictureWanted = false;
		uint64_t PictureKey = 0;
		uint64_t Pictured = 0;
		uint32_t DrawCalls = 0;
		uint64_t Triangles = 0;
		// Two captures, so the one on screen is never the one being replaced.
		std::array<engine::core::Name, 2> Pictures{};
		int PictureShown = -1;
		void *PictureHandle = nullptr;
		uint32_t PictureAge = 0;
		bool ShaderTried = false;
		bool MeshesAdded = false;
		std::string ShaderError;

		// Folds what the picture depends on into a key.
		static uint64_t Fold(uint64_t key, float value);
		// Asks for a new picture when `key` or the view is another.
		void Want(uint64_t key);

		// The picture as a square item. Dragging turns it and the wheel comes nearer.
		void ShowPicture(float side);

		// A name in the renderer that belongs to this picture.
		engine::core::Name PictureName(std::string_view leaf) const;

		// Compiles the shader the first time and puts in the ball and the block, `ball` and `block`.
		// Answers false until there is something to draw and the last capture has retired.
		bool Ready(engine::render::Renderer &renderer, engine::render::ShaderCompiler &compiler);
		// Draws `rows` as seen from the picture's side and keeps the capture.
		//
		// @param radius How far from the middle they reach.
		void Capture(
			engine::render::Renderer &renderer,
			engine::render::OverlayImage &overlay,
			engine::render::FrameOverlayHook &interface,
			size_t slot,
			std::span<const engine::scene::DrawInstance> rows,
			float radius
		);
	};
}
