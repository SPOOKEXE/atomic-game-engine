#include "ShellPicture.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/View.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/scene/materials/MaterialRef.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

namespace studio {
	namespace {
		constexpr uint32_t PICTURE_SIDE = 512;
		// Frames a capture waits after the last, so the draw data that shows the older one
		// has retired.
		constexpr uint32_t PICTURE_SPACING = 4;
	}

	bool StockShaderReady(
		std::unique_ptr<engine::ecs::Store> &world,
		engine::core::Name shader,
		engine::core::Name owner,
		engine::render::Renderer &renderer,
		engine::render::ShaderLibrary &shaders,
		engine::render::ShaderEdits edits,
		std::string &error
	) {
		using namespace engine;
		if (!renderer.HasShader(shader, owner)) {
			if (world == nullptr) {
				world = std::make_unique<ecs::Store>(owner.Text());
				scene::MaterialRef material;
				material.Shader = shader;
				world->Set(world->Create(), material);
			}
			(void)render::PrepareWorldShaders(*world, owner, shaders, renderer, nullptr, false, edits);
			if (!renderer.HasShader(shader, owner)) {
				if (const auto *made = shaders.Find(shader, owner)) error = made->Error;
				if (error.empty() && edits == render::ShaderEdits::Finish)
					error = "the renderer refused " + std::string(shader.Text());
				return false;
			}
		}
		world.reset();
		return true;
	}

	ShellPicture::ShellPicture(const char *owner, const char *stock, float orbit, float tip)
		: PictureOwner(owner), PictureShader(stock), Orbit(orbit), Tip(tip) {}

	ShellPicture::~ShellPicture() = default;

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

	bool ShellPicture::Ready(
		engine::render::Renderer &renderer,
		engine::render::ShaderLibrary &shaders,
		engine::render::ShaderEdits edits
	) {
		using namespace engine;
		if (!PictureWanted || PictureAge < PICTURE_SPACING) return false;
		if (!StockShaderReady(
				ShaderWorld, PictureShader, PictureOwner, renderer, shaders, edits, ShaderError
			))
			return false;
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
