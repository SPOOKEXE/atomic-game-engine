#include "ShellPicture.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/View.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/content/StockShaders.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <vector>

namespace studio {
	namespace {
		constexpr uint32_t PICTURE_SIDE = 512;
		// Frames a capture waits after the last, so the draw data that shows the older one
		// has retired.
		constexpr uint32_t PICTURE_SPACING = 4;
	}

	uint64_t ShellPicture::Fold(uint64_t key, float value) {
		return (key ^ std::bit_cast<uint32_t>(value)) * 0x9e3779b97f4a7c15ull;
	}

	void ShellPicture::Want(uint64_t key) {
		for (const float value : {Orbit, Tip, Near})
			key = Fold(key, value);
		PictureKey = key;
		PictureWanted = ShaderError.empty() && key != Pictured;
	}

	void ShellPicture::ShowPicture(float side) {
		if (side <= 8.0f) return;
		if (PictureHandle == nullptr) {
			ImGui::Dummy({side, side});
			return;
		}
		ImGui::Image(ImTextureRef(PictureHandle), {side, side});
		ImGui::SetCursorScreenPos(ImGui::GetItemRectMin());
		ImGui::InvisibleButton("##picture", {side, side});
		const ImGuiIO &io = ImGui::GetIO();
		if (ImGui::IsItemActive()) {
			Orbit -= io.MouseDelta.x * 0.01f;
			Tip = std::clamp(Tip + io.MouseDelta.y * 0.01f, -1.5f, 1.5f);
		}
		ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
		if (ImGui::IsItemHovered() && io.MouseWheel != 0.0f)
			Near = std::clamp(Near * std::exp2(io.MouseWheel * 0.25f), 0.05f, 8.0f);
	}

	engine::core::Name ShellPicture::PictureName(std::string_view leaf) const {
		return engine::core::Name(std::string(PictureOwner.Text()) + "/" + std::string(leaf));
	}

	bool ShellPicture::Ready(engine::render::Renderer &renderer, engine::render::ShaderCompiler &compiler) {
		using namespace engine;
		if (!PictureWanted || PictureAge < PICTURE_SPACING) return false;
		// Compiled here rather than by a world, because no part of any world wears it.
		if (!ShaderTried) {
			ShaderTried = true;
			const auto modules = [](std::string_view module) -> std::optional<std::string> {
				if (const auto text = scene::StockShaderModule(module)) return std::string(*text);
				return std::nullopt;
			};
			const render::ShaderAssembly assembled = render::AssembleShader(
				PictureShader.Text(), scene::StockSurfaceShader(PictureStock).value_or(""), modules
			);
			ShaderError = assembled.Error;
			const auto words = [&](const std::string &text, render::ShaderStage stage) {
				if (text.empty() || !ShaderError.empty()) return std::vector<uint32_t>{};
				auto compiled = compiler.Compile(text, stage, PictureShader.Text());
				if (compiled.Failed) ShaderError = compiled.Error;
				return std::move(compiled.SpirV);
			};
			std::vector<std::vector<uint32_t>> vertex;
			for (const std::string &stage : assembled.Vertex)
				vertex.push_back(words(stage, render::ShaderStage::Vertex));
			const auto forward = words(assembled.Forward, render::ShaderStage::Fragment);
			const auto gbuffer = words(assembled.GBuffer, render::ShaderStage::Fragment);
			if (ShaderError.empty() &&
				!renderer.AddMaterialShader(
					PictureShader, forward, PictureOwner, gbuffer, vertex, assembled.Shells
				))
				ShaderError = std::string("the renderer refused ") + PictureStock;
		}
		if (!ShaderError.empty()) return false;
		if (!MeshesAdded) {
			(void)renderer.AddMesh(
				PictureName("ball"), assets::MakeBuiltin(assets::BuiltinMesh::Sphere), PictureOwner
			);
			(void)renderer.AddMesh(
				PictureName("block"), assets::MakeBuiltin(assets::BuiltinMesh::Cube), PictureOwner
			);
			MeshesAdded = true;
		}
		return true;
	}

	void ShellPicture::Capture(
		engine::render::Renderer &renderer,
		engine::render::OverlayImage &overlay,
		engine::render::FrameOverlayHook &interface,
		size_t slot,
		std::span<const engine::scene::DrawInstance> rows,
		float radius
	) {
		using namespace engine;
		scene::Camera camera;
		camera.FieldOfViewRadians = 0.6109f;
		const float away = radius / std::tan(camera.FieldOfViewRadians * 0.5f) * 1.08f;
		// Coming nearer goes to the skin and not into it.
		const float distance = radius * 0.75f + std::max(away - radius * 0.75f, 0.0f) / Near;
		camera.NearPlane = std::max(0.002f, radius * 0.01f);
		camera.FarPlane = radius * 200.0f;
		const core::Vector3 direction{
			std::sin(Orbit) * std::cos(Tip), std::sin(Tip), std::cos(Orbit) * std::cos(Tip)
		};
		render::SceneTarget target;
		target.Width = target.Height = PICTURE_SIDE;
		render::View view;
		view.Camera = camera;
		view.CameraFrame = core::CFrame::LookAt(direction * distance, {});
		view.Instances = rows;
		view.Target = &target;
		view.Slot = slot;
		view.WorldName = PictureOwner;
		view.ContentOwner = PictureOwner;
		const auto drawn =
			renderer.Render(std::span<const render::View>(&view, 1), overlay, nullptr, true, &interface);
		DrawCalls = drawn.DrawCalls;
		Triangles = drawn.Triangles;

		const int next = PictureShown == 0 ? 1 : 0;
		if (!Pictures[next].IsValid()) Pictures[next] = PictureName("picture" + std::to_string(next));
		if (render::CaptureSceneTexture(renderer, slot, Pictures[next]))
			if (void *const handle = renderer.TextureHandle(Pictures[next]); handle != nullptr) {
				PictureHandle = handle;
				PictureShown = next;
				Pictured = PictureKey;
			}
		PictureAge = 0;
	}
}
