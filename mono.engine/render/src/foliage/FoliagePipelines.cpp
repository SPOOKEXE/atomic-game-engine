#include "foliage/FoliagePipelines.hpp"

#include "RendererState.hpp"
#include "SceneDepth.hpp"
#include "impostor/ImpostorLibrary.hpp"

#include <engine/assets/Mesh.hpp>

#include <array>
#include <cstddef>
#include <iterator>

namespace engine::render {
	namespace {
		constexpr SDL_GPUVertexBufferDescription FOLIAGE_VERTICES[] = {
			{0, sizeof(assets::MeshVertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0},
		};
		constexpr SDL_GPUVertexAttribute FOLIAGE_ATTRIBUTES[] = {
			{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(assets::MeshVertex, Position)},
			{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(assets::MeshVertex, Normal)},
			{2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(assets::MeshVertex, TexCoord)},
		};
	}

	FoliageBuild::FoliageBuild(const RendererAccess::Impl &state)
		: Build(state.Device, state.Binary, "the plants' ") {
		constexpr ShaderStage VERTEX = ShaderStage::Vertex, FRAGMENT = ShaderStage::Fragment;
		// Plants are drawn without what only an optional one is for.
		const auto shader =
			[&](const char *name, ShaderStage stage, const ShaderSlots &slots, bool optional = true) {
				return Build.AddProgram(ShaderBuild::BuiltIn(name, stage, slots, optional));
			};
		const ShaderSlots plants{.StorageBuffers = 6, .Uniforms = 1};
		const ShaderSlots cut{.Samplers = 1, .Uniforms = 1};
		const size_t vertex = shader("foliage.vert", VERTEX, plants, false);
		const size_t fragment = shader("foliage.frag", FRAGMENT, cut, false);
		const size_t shadowVertex = shader("foliage-shadow.vert", VERTEX, plants, false);
		const size_t shadowFragment = shader("foliage-shadow.frag", FRAGMENT, cut, false);
		const size_t far = shader("foliage-impostor.vert", VERTEX, {.StorageBuffers = 5, .Uniforms = 2});

		SDL_GPUGraphicsPipelineCreateInfo info{};
		info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		info.vertex_input_state.vertex_buffer_descriptions = FOLIAGE_VERTICES;
		info.vertex_input_state.num_vertex_buffers = uint32_t(std::size(FOLIAGE_VERTICES));
		info.vertex_input_state.vertex_attributes = FOLIAGE_ATTRIBUTES;
		info.vertex_input_state.num_vertex_attributes = uint32_t(std::size(FOLIAGE_ATTRIBUTES));
		// A leaf is one sheet seen from both sides.
		info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
		info.rasterizer_state.enable_depth_clip = true;
		info.depth_stencil_state.enable_depth_test = true;
		info.depth_stencil_state.enable_depth_write = true;
		info.depth_stencil_state.compare_op = SceneDepth::NEARER;
		info.target_info.has_depth_stencil_target = true;
		info.target_info.color_target_descriptions = state.VariantGBufferTargets.data();
		info.target_info.num_color_targets = Uint32(state.VariantGBufferTargets.size());
		info.target_info.depth_stencil_format = state.DepthFormat;

		// Each for the meshes, and for the impostors: a square whose corners come from their
		// number, so it binds no vertices.
		const auto both = [&](TargetPipeline &near,
							  TargetPipeline &impostors,
							  SDL_GPUGraphicsPipelineCreateInfo recipe,
							  std::array<size_t, 2> meshes,
							  std::array<size_t, 2> squares) {
			Build.AddPipeline(near, recipe, meshes[0], meshes[1]);
			recipe.vertex_input_state = {};
			Build.AddPipeline(impostors, recipe, squares[0], squares[1]);
		};
		const ShaderSlots atlas{.Samplers = 3, .Uniforms = 1};
		both(
			Made.Surface,
			Made.ImpostorSurface,
			info,
			{vertex, fragment},
			{far, shader("foliage-impostor.frag", FRAGMENT, atlas)}
		);

		SDL_GPUGraphicsPipelineCreateInfo shadow = info;
		// A caster nearer the sun than the map still lands in it, as a part does.
		shadow.rasterizer_state.enable_depth_clip = false;
		shadow.depth_stencil_state.compare_op = OwnDepth::NEARER;
		shadow.target_info.color_target_descriptions = nullptr;
		shadow.target_info.num_color_targets = 0;
		shadow.target_info.depth_stencil_format = state.ShadowFormat;
		both(
			Made.Shadow,
			Made.ImpostorShadow,
			shadow,
			{shadowVertex, shadowFragment},
			{far, shader("foliage-impostor-shadow.frag", FRAGMENT, atlas)}
		);

		SDL_GPUColorTargetDescription light{};
		light.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		SDL_GPUGraphicsPipelineCreateInfo picture = info;
		picture.target_info.color_target_descriptions = &light;
		picture.target_info.num_color_targets = 1;
		both(
			Made.Picture,
			Made.ImpostorPicture,
			picture,
			{shader("foliage-forward.vert", VERTEX, plants),
			 shader("foliage-forward.frag", FRAGMENT, {.Samplers = 4, .StorageBuffers = 1, .Uniforms = 4})},
			{far,
			 shader(
				 "foliage-impostor-forward.frag",
				 FRAGMENT,
				 {.Samplers = 6, .StorageBuffers = 1, .Uniforms = 4}
			 )}
		);

		SDL_GPUColorTargetDescription moved{};
		moved.format = SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
		SDL_GPUGraphicsPipelineCreateInfo motion = info;
		SceneDepth::PullNearer(motion.rasterizer_state);
		motion.depth_stencil_state.enable_depth_write = false;
		motion.depth_stencil_state.compare_op = SceneDepth::NEARER_OR_SAME;
		motion.target_info.color_target_descriptions = &moved;
		motion.target_info.num_color_targets = 1;
		both(
			Made.Motion,
			Made.ImpostorMotion,
			motion,
			{shader("foliage-velocity.vert", VERTEX, {.StorageBuffers = 6, .Uniforms = 2}),
			 shader("foliage-velocity.frag", FRAGMENT, cut)},
			{shader("foliage-impostor-velocity.vert", VERTEX, {.StorageBuffers = 5, .Uniforms = 3}),
			 shader("foliage-impostor-velocity.frag", FRAGMENT, atlas)}
		);
		// An installed document's own precisions, as its first frame would ask for them.
		state.AddTwins(Build);

		// These draw into images of the engine's own, whatever a document says.
		std::array<SDL_GPUColorTargetDescription, IMPOSTOR_FORMATS.size()> images{};
		for (size_t image = 0; image < images.size(); ++image)
			images[image].format = IMPOSTOR_FORMATS[image];
		SDL_GPUGraphicsPipelineCreateInfo bake = info;
		bake.depth_stencil_state.compare_op = OwnDepth::NEARER;
		bake.target_info.color_target_descriptions = images.data();
		bake.target_info.num_color_targets = Uint32(images.size());
		Build.AddPipeline(
			Made.ImpostorBake,
			bake,
			shader("impostor-bake.vert", VERTEX, {.StorageBuffers = 1, .Uniforms = 1}),
			shader("impostor-bake.frag", FRAGMENT, cut)
		);

		SDL_GPUColorTargetDescription crowns{};
		crowns.format = CROWN_FORMAT;
		SDL_GPUGraphicsPipelineCreateInfo above{};
		above.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		above.target_info.color_target_descriptions = &crowns;
		above.target_info.num_color_targets = 1;
		Build.AddPipeline(
			Made.CrownClosed,
			above,
			shader("overlay.vert", VERTEX, {}),
			shader("crown-closed.frag", FRAGMENT, {.Samplers = 1})
		);
		crowns.blend_state.enable_blend = true;
		crowns.blend_state.color_blend_op = crowns.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
		crowns.blend_state.src_color_blendfactor = crowns.blend_state.dst_color_blendfactor =
			crowns.blend_state.src_alpha_blendfactor = crowns.blend_state.dst_alpha_blendfactor =
				SDL_GPU_BLENDFACTOR_ONE;
		Build.AddPipeline(
			Made.CrownCover,
			above,
			shader("crown-cover.vert", VERTEX, {.StorageBuffers = 1, .Uniforms = 1}),
			shader("crown-cover.frag", FRAGMENT, {})
		);
	}
}
