#include "ProbeOrbs.hpp"

#include "ReflectionBoxes.hpp"

#include <engine/core/Log.hpp>
#include <engine/render/View.hpp>
#include <engine/render/raytrace/ProbePicture.hpp>
#include <engine/render/raytrace/ReflectionPicture.hpp>

#include <algorithm>
#include <array>
#include <vector>

namespace engine::render {
	namespace {
		// `ProbeOrbs` of probe-orb.glsl.
		struct OrbUniforms {
			PassClip ViewProjection;
			glm::vec4 Eye{0.0f}, First{0.0f};
			glm::vec4 Across{0.0f}, Up{0.0f}, Along{0.0f};
			glm::vec4 EyeAt{0.0f}, Picture{0.0f}, Sky{0.0f}, Depth{0.0f};
		};

		enum Kind : uint8_t { Unbaked, Light, Reflection };

		struct OrbDraw {
			OrbUniforms Uniforms;
			SDL_GPUTexture *Picture = nullptr;
			uint32_t Balls = 1;
			float Away = 0.0f;
		};

		glm::vec4 With(const core::Vector3 &value, float last) {
			return {value.X, value.Y, value.Z, last};
		}

		OrbDraw LightOrbs(
			const RendererAccess::Impl &state,
			const scene::LightProbeState &probes,
			const ProbeOrbFrame &frame
		) {
			OrbDraw draw;
			const auto &counts = probes.Counts;
			draw.Balls = counts[0] * counts[1] * counts[2];
			const core::Vector3 apart{
				probes.Size.X / float(std::max(counts[0], 1u)),
				probes.Size.Y / float(std::max(counts[1], 1u)),
				probes.Size.Z / float(std::max(counts[2], 1u))
			};
			const core::Vector3 first{
				(apart.X - probes.Size.X) * 0.5f,
				(apart.Y - probes.Size.Y) * 0.5f,
				(apart.Z - probes.Size.Z) * 0.5f
			};
			const float radius = std::clamp(0.12f * std::min({apart.X, apart.Y, apart.Z}), 0.03f, 0.4f);
			const core::Vector3 in = probes.Frame.PointToObjectSpace(frame.Eye);
			OrbUniforms &uniforms = draw.Uniforms;
			uniforms.Eye = With(frame.Eye, radius);
			uniforms.Across = With(probes.Frame.VectorToWorldSpace({apart.X, 0, 0}), float(counts[0]));
			uniforms.Up = With(probes.Frame.VectorToWorldSpace({0, apart.Y, 0}), float(counts[1]));
			uniforms.Along = With(probes.Frame.VectorToWorldSpace({0, 0, apart.Z}), float(counts[2]));
			uniforms.EyeAt = {
				(in.X - first.X) / std::max(apart.X, 1e-4f),
				(in.Y - first.Y) / std::max(apart.Y, 1e-4f),
				(in.Z - first.Z) / std::max(apart.Z, 1e-4f),
				0.0f
			};
			const ProbePicture layout = ProbePictureOf(draw.Balls);
			uint32_t width = 0, height = 0;
			draw.Picture = state.Textures.Find(probes.Baked, state.ActiveContentOwner);
			// One baked for other counts would show the wrong probes.
			if (draw.Picture != nullptr &&
				(!state.Textures.SizeOf(probes.Baked, width, height, state.ActiveContentOwner) ||
				 width != layout.Width || height != layout.Height))
				draw.Picture = nullptr;
			uniforms.First =
				With(probes.Frame.PointToWorldSpace(first), draw.Picture != nullptr ? Light : Unbaked);
			uniforms.Picture = {
				1.0f / float(layout.Width), 1.0f / float(layout.Height), float(layout.Across), 0.0f
			};
			uniforms.Sky.w = probes.Intensity;
			return draw;
		}

		OrbDraw MirrorOrb(
			const RendererAccess::Impl &state,
			const scene::ReflectionProbeState &probe,
			const ProbeOrbFrame &frame
		) {
			OrbDraw draw;
			uint32_t side = 0;
			draw.Picture = ReflectionPictureFor(state, probe, side);
			const float radius =
				std::clamp(0.08f * std::min({probe.Size.X, probe.Size.Y, probe.Size.Z}), 0.1f, 0.6f);
			OrbUniforms &uniforms = draw.Uniforms;
			uniforms.Eye = With(frame.Eye, radius);
			uniforms.First = With(
				probe.Frame.PointToWorldSpace(probe.Offset), draw.Picture != nullptr ? Reflection : Unbaked
			);
			uniforms.Across.w = uniforms.Up.w = uniforms.Along.w = 1.0f;
			if (draw.Picture != nullptr) {
				const ReflectionPicture layout = ReflectionPictureOf(side);
				uniforms.Picture = {
					1.0f / float(layout.Width), 1.0f / float(layout.Height), float(side), 0.0f
				};
			}
			uniforms.Sky.w = probe.Intensity;
			return draw;
		}
	}

	bool ProbeOrbs::Any(const View &view) {
		return !view.LightProbeOrbs.empty() || !view.ReflectionProbeOrbs.empty();
	}

	bool ProbeOrbs::Ensure(RendererAccess::Impl &state, SDL_GPUTextureFormat image) {
		if (Tried) return Pipeline != nullptr;
		Tried = true;
		SDL_GPUShader *vertex = state.LoadShader("probe-orb.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
		SDL_GPUShader *fragment = state.LoadShader("probe-orb.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1);
		if (vertex != nullptr && fragment != nullptr) {
			SDL_GPUColorTargetDescription target{};
			target.format = image;
			target.blend_state.enable_blend = true;
			target.blend_state.color_blend_op = target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
			target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
			target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
			target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
			target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.rasterizer_state.enable_depth_clip = true;
			info.target_info.color_target_descriptions = &target;
			info.target_info.num_color_targets = 1;
			Pipeline = state.Graphics.Create(info);
			if (Pipeline == nullptr) ENGINE_ERROR("probe orb pipeline: {}", SDL_GetError());
		}
		state.Graphics.ReleaseShader(vertex);
		state.Graphics.ReleaseShader(fragment);
		return Pipeline != nullptr;
	}

	uint32_t ProbeOrbs::Draw(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		SDL_GPUTextureFormat image,
		const View &view,
		const ProbeOrbFrame &frame
	) const {
		std::vector<OrbDraw> draws;
		draws.reserve(view.LightProbeOrbs.size() + view.ReflectionProbeOrbs.size());
		const auto add = [&](OrbDraw draw, const core::CFrame &middle) {
			draw.Uniforms.ViewProjection = frame.ViewProjection;
			draw.Uniforms.Sky = glm::vec4(frame.Sky, draw.Uniforms.Sky.w);
			draw.Uniforms.Depth = frame.Depth;
			draw.Away = (middle.Position - frame.Eye).Magnitude();
			draws.push_back(draw);
		};
		for (const scene::LightProbeState &probes : view.LightProbeOrbs)
			add(LightOrbs(state, probes, frame), probes.Frame);
		for (const scene::ReflectionProbeState &probe : view.ReflectionProbeOrbs)
			add(MirrorOrb(state, probe, frame), probe.Frame);
		std::ranges::stable_sort(draws, [](const OrbDraw &one, const OrbDraw &other) {
			return one.Away > other.Away;
		});
		state.Graphics.Bind(pass, Pipeline, PackTargetFormats(image));
		for (const OrbDraw &draw : draws) {
			const std::array<SDL_GPUTextureSamplerBinding, 2> images{
				SDL_GPUTextureSamplerBinding{frame.SceneDepth, frame.DepthSampler},
				SDL_GPUTextureSamplerBinding{
					draw.Picture != nullptr ? draw.Picture : state.FallbackTexture, state.Textures.Sampler()
				},
			};
			SDL_BindGPUFragmentSamplers(pass, 0, images.data(), uint32_t(images.size()));
			SDL_PushGPUVertexUniformData(command, 0, &draw.Uniforms, sizeof(draw.Uniforms));
			SDL_PushGPUFragmentUniformData(command, 0, &draw.Uniforms, sizeof(draw.Uniforms));
			SDL_DrawGPUPrimitives(pass, 6, draw.Balls, 0, 0);
		}
		return uint32_t(draws.size());
	}
}
