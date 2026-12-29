// See `EyeTint.hpp`.

#include "EyeTint.hpp"

#include "RenderTypes.hpp"
#include "RendererState.hpp"
#include "bodies/BodyField.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <cmath>

namespace engine::render {
	namespace {
		// `Tint` in eye-tint.frag, which says what is in it.
		struct PlaceUniforms {
			glm::vec4 Eye{};
			glm::vec4 Ahead{};
			glm::vec4 Middle{};
			glm::vec4 Axes[3]{};
			glm::vec4 Stuff{1.0f, 0.0f, 0.0f, 0.0f};
		};

		bool IsWhite(const core::Color3 &colour) {
			return colour.R >= 1.0f && colour.G >= 1.0f && colour.B >= 1.0f;
		}

		// Whether a thing leaves all light as it is, so that no image need say so.
		bool TakesNothing(const scene::DrawInstance &row, const MeshEntry &mesh) {
			const auto plain = [](const std::array<float, 4> &base) {
				return base[0] >= 1.0f && base[1] >= 1.0f && base[2] >= 1.0f;
			};
			return IsWhite(row.Tint) && IsWhite(row.SurfaceColour) && !row.Texture.IsValid() &&
				   std::ranges::none_of(mesh.Textures, &core::Name::IsValid) &&
				   std::ranges::all_of(mesh.Colours, plain);
		}

		// The eye's place on the thing's own axes, and whether it is in the thing's box.
		bool Holds(const scene::DrawInstance &row, const glm::vec3 &eye) {
			const core::Vector3 away = core::Vector3{eye.x, eye.y, eye.z} - row.Frame.Position;
			return std::abs(away.Dot(row.Frame.RightVector())) <= row.HalfExtent.X &&
				   std::abs(away.Dot(row.Frame.UpVector())) <= row.HalfExtent.Y &&
				   std::abs(away.Dot(row.Frame.ZVector())) <= row.HalfExtent.Z;
		}

		// How a look bends in it, as `Middle.w` tells the shader. The built-in block has no name.
		float BendsAs(const scene::DrawInstance &row) {
			static const core::Name ball("engine.Sphere");
			if (!row.Mesh.IsValid()) return 1.0f;
			const core::Vector3 &half = row.HalfExtent;
			const float off = std::max(std::abs(half.X - half.Y), std::abs(half.X - half.Z));
			return row.Mesh == ball && off <= 0.01f * half.X ? 2.0f : 0.0f;
		}
	}

	EyeTint::~EyeTint() {
		if (Takes != nullptr) gpu::ReleaseTexture(Device, Takes);
	}

	bool EyeTint::Ensure(RendererAccess::Impl &state, uint32_t width, uint32_t height) {
		if (!Look.Ensure(state, "eye-tint.frag", true)) return false;
		if (Takes != nullptr && Width >= width && Height >= height) return true;
		// One image for all views of a frame, as large as the largest.
		if (Takes != nullptr) gpu::ReleaseTexture(Device, Takes);
		Device = state.Device;
		Width = std::max(Width, width);
		Height = std::max(Height, height);
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = ClearLook::FORMAT;
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = Width;
		info.height = Height;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		Takes = gpu::CreateTexture(Device, &info);
		if (Takes == nullptr) {
			Width = Height = 0;
			ENGINE_ERROR("eye tint image: {}", SDL_GetError());
		}
		return Takes != nullptr;
	}

	bool EyeTint::Record(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		std::span<const ClearLook::Thing> things,
		uint32_t drawn,
		const View &view,
		uint32_t &draws
	) {
		Clear.clear();
		bool coloured = false;
		for (const auto &[slot, unknown, overSky] : things) {
			if (slot >= drawn + state.DrawOrder.size()) break;
			const scene::DrawInstance &row = state.SceneInstances[state.DrawOrder[slot - drawn]];
			const MeshEntry *const mesh = state.SlotMesh[slot];
			if (mesh == nullptr || !(row.TransmissionFactor > 0.00001f) || !(row.Transparency < 1.0f))
				continue;
			// The device alone knows where these are.
			if (state.Bodies != nullptr && state.Bodies->CarrierAt(slot) != nullptr) continue;
			coloured = coloured || !TakesNothing(row, *mesh);
			Clear.push_back({slot, &row, overSky});
		}
		if (!coloured || view.Depth == nullptr || !Ensure(state, view.Width, view.Height)) return false;

		ENGINE_PROFILE_CAT("eye tint", core::ProfileCategory::Render);
		SDL_GPUColorTargetInfo target{};
		target.texture = Takes;
		target.load_op = SDL_GPU_LOADOP_CLEAR;
		target.store_op = SDL_GPU_STOREOP_STORE;
		target.cycle = true;
		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
		if (pass == nullptr) return false;
		const SDL_GPUViewport window{0.0f, 0.0f, float(view.Width), float(view.Height), 0.0f, 1.0f};
		const SDL_Rect scissor{0, 0, int(view.Width), int(view.Height)};
		SDL_SetGPUViewport(pass, &window);
		SDL_SetGPUScissor(pass, &scissor);
		const auto frame = ShadowCasterUniforms::OfScene(view.ViewProjection);
		SDL_PushGPUVertexUniformData(command, 0, &frame, sizeof(frame));
		const SDL_GPUTextureSamplerBinding stops{view.Depth, state.Textures.Sampler()};
		SDL_BindGPUFragmentSamplers(pass, 1, &stops, 1);

		const glm::mat4 &clip = view.ViewProjection;
		const glm::vec3 lens(clip[0][3], clip[1][3], clip[2][3]);
		PlaceUniforms place;
		place.Eye = glm::vec4(view.Eye, glm::dot(lens, lens) < 1e-12f ? 1.0f : 0.0f);
		place.Ahead = view.CameraDepth;
		const auto put = [&](const ClearLook::Thing &thing) {
			const scene::DrawInstance &row = *thing.Row;
			const core::Vector3 middle =
				row.Frame.Position - core::Vector3{view.Eye.x, view.Eye.y, view.Eye.z};
			const core::Vector3 axes[] = {row.Frame.RightVector(), row.Frame.UpVector(), row.Frame.ZVector()};
			const float halves[] = {row.HalfExtent.X, row.HalfExtent.Y, row.HalfExtent.Z};
			place.Middle = {middle.X, middle.Y, middle.Z, Holds(row, view.Eye) ? -1.0f : BendsAs(row)};
			for (int axis = 0; axis < 3; ++axis)
				place.Axes[axis] = {axes[axis].X, axes[axis].Y, axes[axis].Z, halves[axis]};
			place.Stuff.x = std::clamp(row.IndexOfRefraction, 1.0f, 3.0f);
			place.Stuff.y = thing.OverSky ? 0.99f * view.Far : 0.0f;
			SDL_PushGPUFragmentUniformData(command, 1, &place, sizeof(place));
		};
		Look.Draw(state, command, pass, Clear, false, put, draws);
		SDL_EndGPURenderPass(pass);
		return true;
	}
}
