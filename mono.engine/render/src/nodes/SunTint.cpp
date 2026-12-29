// See `SunTint.hpp`.

#include "SunTint.hpp"

#include "RenderTypes.hpp"
#include "RendererState.hpp"
#include "bodies/BodyField.hpp"
#include "resources/GpuHeap.hpp"
#include "resources/PackedMeshDescriptor.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

namespace engine::render {
	namespace {
		constexpr SDL_GPUTextureFormat FORMAT = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		// The depth of a texel without a clear thing, past any receiver's.
		constexpr float NOTHING = 2.0f;

		// Matched by sun-tint.frag.
		struct TintUniforms {
			// What goes through, and how much of the surface is there.
			glm::vec4 Colour{1.0f};
			// x the share that goes through, y the metres that leave `Colour` or 0 for a sheet,
			// z 1 with a picture, w 1 where the picture's alpha is cover.
			glm::vec4 Kind{};
			glm::vec4 Flipbook{1.0f, 0.0f, 0.0f, 0.0f};
			// Dot with a homogeneous place gives metres from the sun's plane.
			glm::vec4 Metres{};
			// The same metres of the middle of the thing at a texel: a x + b y + c. w how far from
			// it the thing reaches.
			glm::vec4 Middle{};
			// x how much of the map's depth a metre is.
			glm::vec4 Depth{};
		};

		// Metres are counted from the plane through the thing's middle that lies across its
		// thinnest way for the light, so that what the blend adds up stays as small as the way.
		glm::vec4 MiddleOf(const scene::DrawInstance &row, const glm::dmat4 &back, double perMetre) {
			const glm::dvec3 right(back[0]), up(back[1]), from(back[3]);
			const glm::dvec3 along = glm::dvec3(back[2]) * perMetre;
			const glm::dvec3 place(row.Frame.Position.X, row.Frame.Position.Y, row.Frame.Position.Z);
			const core::Vector3 axes[] = {row.Frame.RightVector(), row.Frame.UpVector(), row.Frame.ZVector()};
			const float halves[] = {row.HalfExtent.X, row.HalfExtent.Y, row.HalfExtent.Z};
			glm::dvec3 across = along;
			double reach = std::numeric_limits<double>::infinity();
			for (int axis = 0; axis < 3; ++axis) {
				const glm::dvec3 normal(axes[axis].X, axes[axis].Y, axes[axis].Z);
				const double way =
					std::abs(double(halves[axis])) / std::max(std::abs(glm::dot(normal, along)), 1e-6);
				if (way >= reach) continue;
				reach = way;
				across = normal;
			}
			const double facing = glm::dot(across, along);
			// The texel's clip place, from the middle of the first one.
			const double step = 2.0 / SHADOW_RESOLUTION;
			const double x = -glm::dot(across, right) / facing, y = -glm::dot(across, up) / facing;
			const double rest = glm::dot(across, place - from) / facing;
			// A skin or a deformer may reach past the box.
			return {float(x * step), float(-y * step), float(rest - x + y), float(2.0 * reach + 0.01)};
		}

		bool Casts(const scene::DrawInstance &row) {
			return row.CastShadow && 1.0f - row.Transparency > 0.0f;
		}
	}

	SunTint::~SunTint() {
		if (Map != nullptr) gpu::ReleaseTexture(Device, Map);
	}

	bool SunTint::Ensure(RendererAccess::Impl &state) {
		if (std::exchange(Tried, true)) return Map != nullptr && Plain != nullptr && Packed != nullptr;
		Device = state.Device;
		SDL_GPUShader *const vertex = state.LoadShader("shadow.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 6);
		SDL_GPUShader *const packedVertex =
			state.LoadShader("packed-shadow.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 5);
		SDL_GPUShader *const fragment = state.LoadShader("sun-tint.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1);
		if (vertex != nullptr && packedVertex != nullptr && fragment != nullptr) {
			SDL_GPUColorTargetDescription target{};
			target.format = FORMAT;
			target.blend_state.enable_blend = true;
			target.blend_state.src_color_blendfactor = target.blend_state.dst_color_blendfactor =
				target.blend_state.src_alpha_blendfactor = target.blend_state.dst_alpha_blendfactor =
					SDL_GPU_BLENDFACTOR_ONE;
			target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
			// The one nearest the sun: nothing before it is tinted.
			target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_MIN;
			SDL_GPUGraphicsPipelineCreateInfo info = state.VariantOpaqueInfo;
			info.fragment_shader = fragment;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			// A pane nearer to the sun than the map begins still colours what is in it.
			info.rasterizer_state.enable_depth_clip = false;
			info.depth_stencil_state = {};
			info.target_info = {};
			info.target_info.color_target_descriptions = &target;
			info.target_info.num_color_targets = 1;
			info.vertex_shader = vertex;
			Plain = state.Graphics.Create(info);
			info.vertex_shader = packedVertex;
			info.vertex_input_state = SDL_GPUVertexInputState{};
			Packed = state.Graphics.Create(info);
			if (Plain == nullptr || Packed == nullptr) ENGINE_ERROR("sun tint pipeline: {}", SDL_GetError());
		}
		state.Graphics.ReleaseShader(vertex);
		state.Graphics.ReleaseShader(packedVertex);
		state.Graphics.ReleaseShader(fragment);

		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = FORMAT;
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = info.height = SHADOW_RESOLUTION;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		Map = gpu::CreateTexture(Device, &info);
		if (Map == nullptr) ENGINE_ERROR("sun tint image: {}", SDL_GetError());
		return Map != nullptr && Plain != nullptr && Packed != nullptr;
	}

	bool SunTint::Record(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		uint32_t first,
		uint32_t count,
		SDL_GPUTexture *shadow,
		const glm::mat4 &light,
		uint32_t &draws
	) {
		Casters.clear();
		const glm::vec3 row{light[0][2], light[1][2], light[2][2]};
		const float perMetre = glm::length(row);
		const float across = glm::length(glm::vec3{light[0][0], light[1][0], light[2][0]});
		if (shadow == nullptr || !(perMetre > 0.0f) || !(across > 0.0f)) return false;
		for (uint32_t slot = first; slot < first + count && slot < state.SceneOrder.size(); ++slot) {
			const scene::DrawInstance &caster = state.SceneInstances[state.SceneOrder[slot]];
			if (!Casts(caster) || state.SlotMesh[slot] == nullptr) continue;
			// The device alone knows where these are.
			if (state.Bodies != nullptr && state.Bodies->CarrierAt(slot) != nullptr) continue;
			const core::Vector3 &place = caster.Frame.Position;
			const glm::vec4 at = light * glm::vec4{place.X, place.Y, place.Z, 1.0f};
			const float reach = 1.0f + caster.HalfExtent.Magnitude() * across;
			if (!(std::abs(at.x) <= reach && std::abs(at.y) <= reach)) continue;
			Casters.push_back(slot);
		}
		if (Casters.empty() || !Ensure(state)) return false;

		ENGINE_PROFILE_CAT("sun tint", core::ProfileCategory::Render);
		SDL_GPUColorTargetInfo target{};
		target.texture = Map;
		target.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, NOTHING};
		target.load_op = SDL_GPU_LOADOP_CLEAR;
		target.store_op = SDL_GPU_STOREOP_STORE;
		target.cycle = true;
		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
		if (pass == nullptr) return false;
		state.BindInstanceBuffers(pass);
		const SDL_GPUBufferBinding indices{state.Meshes.Indices(), 0};
		SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
		const auto frame = ShadowCasterUniforms::OfMap(light);
		SDL_PushGPUVertexUniformData(command, 0, &frame, sizeof(frame));
		const SDL_GPUTextureSamplerBinding stops{shadow, state.ShadowSampler};
		SDL_BindGPUFragmentSamplers(pass, 1, &stops, 1);

		const glm::dmat4 back = glm::inverse(glm::dmat4(light));
		TintUniforms uniforms;
		uniforms.Metres = glm::vec4{row, light[3][2]} / perMetre;
		uniforms.Depth.x = perMetre;
		const TargetFormats formats = PackTargetFormats(FORMAT);
		int packed = -1;
		for (const uint32_t slot : Casters) {
			const scene::DrawInstance &caster = state.SceneInstances[state.SceneOrder[slot]];
			const MeshEntry &mesh = *state.SlotMesh[slot];
			if (int(mesh.Packed) != packed) {
				packed = int(mesh.Packed);
				state.Graphics.Bind(pass, mesh.Packed ? Packed : Plain, formats);
				SDL_GPUBuffer *const bytes =
					mesh.Packed ? state.Meshes.PackedVertices() : state.Meshes.Attributes();
				if (bytes != nullptr) SDL_BindGPUVertexStorageBuffers(pass, 4, &bytes, 1);
			}
			if (mesh.Packed) {
				const auto layout = PackedMeshDescriptor::Of(mesh);
				SDL_PushGPUVertexUniformData(command, 1, &layout, sizeof(layout));
			}
			const float opacity = std::clamp(1.0f - caster.Transparency, 0.0f, 1.0f);
			// As the rays' scene has it: a mirror and a cutout are sheets.
			const bool covers = caster.Alpha == scene::AlphaMode::Transparency;
			const bool solid = caster.TransmissionFactor > 0.0f && caster.Thickness > 0.0f &&
							   caster.Surface < 0 && !(covers && opacity >= 0.98f);
			uniforms.Middle = MiddleOf(caster, back, perMetre);
			const auto draw = [&](const MeshRange &range,
								  core::Name texture,
								  const std::array<float, 4> &base) {
				if (range.IndexCount == 0) return;
				const core::Name owner = state.TextureContentOwnerWithFallback(
					texture,
					state.SlotContentOwner[slot],
					state.SlotImageGraphWorld[slot],
					state.SlotImageGraphFallbackWorld[slot]
				);
				// A solid has the mean of its picture all through. Where that is not known its colour
				// counts once.
				const std::optional<glm::vec4> mean =
					solid ? state.Textures.MeanOf(texture, owner) : std::nullopt;
				SDL_GPUTexture *picture = nullptr;
				if (!mean) {
					if (texture.IsValid()) picture = state.Textures.FindWorn(texture, owner);
					if (picture == nullptr) picture = state.Textures.Default();
				}
				const SDL_GPUTextureSamplerBinding worn{
					picture != nullptr ? picture : state.FallbackTexture, state.Textures.SamplerFor(picture)
				};
				SDL_BindGPUFragmentSamplers(pass, 0, &worn, 1);
				const FlipbookCell cell = state.Textures.CellOf(texture, state.AnimationSeconds, owner);
				const auto share = [](float value) { return std::clamp(value, 0.0f, 1.0f); };
				uniforms.Colour = {
					share(caster.Tint.R) * share(caster.SurfaceColour.R) * base[0],
					share(caster.Tint.G) * share(caster.SurfaceColour.G) * base[1],
					share(caster.Tint.B) * share(caster.SurfaceColour.B) * base[2],
					opacity
				};
				if (covers) uniforms.Colour.w *= base[3];
				if (mean) uniforms.Colour *= glm::vec4(glm::vec3(*mean), covers ? mean->a : 1.0f);
				uniforms.Kind = {
					share(caster.TransmissionFactor),
					solid ? caster.Thickness : 0.0f,
					picture != nullptr ? 1.0f : 0.0f,
					covers ? 1.0f : 0.0f
				};
				uniforms.Flipbook = {cell.Scale, cell.OffsetU, cell.OffsetV, 0.0f};
				SDL_PushGPUFragmentUniformData(command, 0, &uniforms, sizeof(uniforms));
				SDL_DrawGPUIndexedPrimitives(
					pass, range.IndexCount, 1, range.FirstIndex, range.VertexOffset, slot
				);
				++draws;
			};
			if (mesh.Runs.empty()) draw(mesh.Whole, caster.Texture, {1.0f, 1.0f, 1.0f, 1.0f});
			for (size_t run = 0; run < mesh.Runs.size(); ++run)
				draw(
					mesh.Runs[run],
					caster.Texture.IsValid() ? caster.Texture : mesh.Textures[run],
					mesh.Colours[run]
				);
		}
		SDL_EndGPURenderPass(pass);
		// What is bound now is not what `BindPipeline` last chose.
		state.ActivePipeline = {};
		return true;
	}
}
