// See `ClearLook.hpp`.

#include "ClearLook.hpp"

#include "RendererState.hpp"
#include "resources/PackedMeshDescriptor.hpp"

#include <engine/core/Log.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <utility>

namespace engine::render {
	namespace {
		// `Look` in clear-look.glsl, which says what is in it.
		struct ClearLookUniforms {
			glm::vec4 Colour{1.0f};
			glm::vec4 Kind{};
			glm::vec4 Flipbook{1.0f, 0.0f, 0.0f, 0.0f};
		};
	}

	bool ClearLook::Ensure(
		RendererAccess::Impl &state, const char *fragment, bool clips, SDL_GPUTextureFormat depth
	) {
		if (std::exchange(Tried, true)) return Plain != nullptr && Packed != nullptr;
		const bool behind = depth != SDL_GPU_TEXTUREFORMAT_INVALID;
		Formats = PackTargetFormats(FORMAT, depth);
		SDL_GPUShader *const vertex = state.LoadShader("shadow.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 6);
		SDL_GPUShader *const packedVertex =
			state.LoadShader("packed-shadow.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 5);
		SDL_GPUShader *const pixel =
			state.LoadShader(fragment, SDL_GPU_SHADERSTAGE_FRAGMENT, behind ? 1 : 2, 2);
		if (vertex != nullptr && packedVertex != nullptr && pixel != nullptr) {
			SDL_GPUColorTargetDescription target{};
			target.format = FORMAT;
			target.blend_state.enable_blend = true;
			target.blend_state.src_color_blendfactor = target.blend_state.dst_color_blendfactor =
				target.blend_state.src_alpha_blendfactor = target.blend_state.dst_alpha_blendfactor =
					SDL_GPU_BLENDFACTOR_ONE;
			target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
			target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_MIN;
			if (behind) {
				target.blend_state.src_color_blendfactor = target.blend_state.src_alpha_blendfactor =
					SDL_GPU_BLENDFACTOR_ZERO;
				target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_COLOR;
				target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
			}
			SDL_GPUGraphicsPipelineCreateInfo info = state.VariantOpaqueInfo;
			info.fragment_shader = pixel;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.rasterizer_state.enable_depth_clip = clips;
			if (behind)
				info.depth_stencil_state.enable_depth_write = false;
			else
				info.depth_stencil_state = {};
			info.target_info = {};
			info.target_info.has_depth_stencil_target = behind;
			info.target_info.depth_stencil_format = depth;
			info.target_info.color_target_descriptions = &target;
			info.target_info.num_color_targets = 1;
			info.vertex_shader = vertex;
			Plain = state.Graphics.Create(info);
			info.vertex_shader = packedVertex;
			info.vertex_input_state = SDL_GPUVertexInputState{};
			Packed = state.Graphics.Create(info);
			if (Plain == nullptr || Packed == nullptr)
				ENGINE_ERROR("{} pipeline: {}", fragment, SDL_GetError());
		}
		state.Graphics.ReleaseShader(vertex);
		state.Graphics.ReleaseShader(packedVertex);
		state.Graphics.ReleaseShader(pixel);
		return Plain != nullptr && Packed != nullptr;
	}

	void ClearLook::Draw(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		std::span<const Thing> things,
		bool sheet,
		const std::function<void(const Thing &)> &place,
		uint32_t &draws
	) const {
		state.BindInstanceBuffers(pass);
		const SDL_GPUBufferBinding indices{state.Meshes.Indices(), 0};
		SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
		int packed = -1;
		for (const Thing &thing : things) {
			const uint32_t slot = thing.Slot;
			const scene::DrawInstance &row = *thing.Row;
			const MeshEntry &mesh = *state.SlotMesh[slot];
			if (int(mesh.Packed) != packed) {
				packed = int(mesh.Packed);
				state.Graphics.Bind(pass, mesh.Packed ? Packed : Plain, Formats);
				SDL_GPUBuffer *const bytes =
					mesh.Packed ? state.Meshes.PackedVertices() : state.Meshes.Attributes();
				if (bytes != nullptr) SDL_BindGPUVertexStorageBuffers(pass, 4, &bytes, 1);
			}
			if (mesh.Packed) {
				const auto layout = PackedMeshDescriptor::Of(mesh);
				SDL_PushGPUVertexUniformData(command, 1, &layout, sizeof(layout));
			}
			place(thing);
			const float opacity = std::clamp(1.0f - row.Transparency, 0.0f, 1.0f);
			// As the rays' scene has it: a mirror and a cutout are sheets.
			const bool covers = row.Alpha == scene::AlphaMode::Transparency;
			const bool solid = row.TransmissionFactor > 0.0f && row.Thickness > 0.0f && row.Surface < 0 &&
							   !(covers && opacity >= 0.98f);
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
				const bool pictured = sheet || texture.IsValid();
				const std::optional<glm::vec4> mean =
					solid && pictured ? state.Textures.MeanOf(texture, owner) : std::nullopt;
				SDL_GPUTexture *picture = nullptr;
				if (!mean && pictured) {
					if (texture.IsValid()) picture = state.Textures.FindWorn(texture, owner);
					if (picture == nullptr) picture = state.Textures.Default();
				}
				const SDL_GPUTextureSamplerBinding worn{
					picture != nullptr ? picture : state.FallbackTexture, state.Textures.SamplerFor(picture)
				};
				SDL_BindGPUFragmentSamplers(pass, 0, &worn, 1);
				const FlipbookCell cell = state.Textures.CellOf(texture, state.AnimationSeconds, owner);
				const auto share = [](float value) { return std::clamp(value, 0.0f, 1.0f); };
				ClearLookUniforms uniforms;
				uniforms.Colour = {
					share(row.Tint.R) * share(row.SurfaceColour.R) * base[0],
					share(row.Tint.G) * share(row.SurfaceColour.G) * base[1],
					share(row.Tint.B) * share(row.SurfaceColour.B) * base[2],
					opacity
				};
				if (covers) uniforms.Colour.w *= base[3];
				if (mean) uniforms.Colour *= glm::vec4(glm::vec3(*mean), covers ? mean->a : 1.0f);
				uniforms.Kind = {
					share(row.TransmissionFactor),
					solid ? row.Thickness : 0.0f,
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
			if (mesh.Runs.empty()) draw(mesh.Whole, row.Texture, {1.0f, 1.0f, 1.0f, 1.0f});
			for (size_t run = 0; run < mesh.Runs.size(); ++run)
				draw(
					mesh.Runs[run],
					row.Texture.IsValid() ? row.Texture : mesh.Textures[run],
					mesh.Colours[run]
				);
		}
		// What is bound now is not what `BindPipeline` last chose.
		state.ActivePipeline = {};
	}
}
