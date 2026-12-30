// The `bounced-light` node: puts light that has come off other surfaces in the place of the flat
// ambient light of the lit image.
//
// First the light of the baked `LightProbeVolume`s round each place goes in. From that image the
// trace gathers what the surfaces in the picture give each other (`bounced-light-trace.comp`), three
// blurs even it out along surfaces, and it goes over the image with what the probes, or the flat
// light, give from where nothing was found. Every pass adds a difference, so with neither the image
// stays as it was.

#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "capture/ViewRecording.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/raytrace/ProbePicture.hpp>
#include <engine/scene/environment/BouncedLight.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace engine::render {
	namespace {
		// The boxes one view is lit by at most. As `PROBE_VOLUMES` of bounced-light.glsl.
		constexpr size_t MOST_VOLUMES = 4;
		// How far the trace looks to each side, as a share of the picture's height.
		constexpr float TRACE_REACH = 0.9f;
		// Metres a surface in the picture is taken to be thick.
		constexpr float TRACE_THICKNESS = 0.4f;
		constexpr uint32_t LIT_LEVELS = 4;
		// Texels between the places each blur reads; the first gathers the square whose pixels each
		// looked another way.
		constexpr std::array<int32_t, 3> BLURS{0, 1, 3};

		struct ProbeVolumeRow {
			glm::vec4 Across{0.0f}, Up{0.0f}, Along{0.0f};
			glm::vec4 Counts{0.0f}, Spacing{0.0f}, Picture{0.0f};
		};

		struct BounceUniforms {
			glm::mat4 ViewProjection{1.0f};
			PassUnclip InverseViewProjection;
			glm::vec4 CameraDepth{0.0f};
			glm::vec4 Eye{0.0f};
			glm::vec4 Target{0.0f};
			glm::vec4 Geometry{0.0f};
			glm::vec4 Trace{0.0f};
			glm::vec4 Ambient{0.0f}, OutdoorAmbient{0.0f}, Direct{0.0f};
			glm::vec4 Fog{0.0f};
			glm::vec4 Crowns{0.0f};
			std::array<ProbeVolumeRow, MOST_VOLUMES> Volumes{};
		};

		struct StepUniforms {
			glm::vec4 Step{0.0f};
			glm::vec4 Gathered{0.0f};
		};

		// The boxes one view is lit by, with their pictures.
		struct SeenProbes {
			std::array<ProbeVolumeRow, MOST_VOLUMES> Rows{};
			std::array<SDL_GPUTexture *, MOST_VOLUMES> Pictures{};
			size_t Count = 0;
		};

		// A row that takes a place in the world to one in probes along one side of the box.
		glm::vec4 RowOf(const core::Vector3 &axis, const core::Vector3 &middle, float side, float apart) {
			const float reciprocal = 1.0f / std::max(apart, 1e-4f);
			return {
				axis.X * reciprocal,
				axis.Y * reciprocal,
				axis.Z * reciprocal,
				(side * 0.5f - axis.Dot(middle)) * reciprocal - 0.5f
			};
		}

		ProbeVolumeRow RowsOf(const scene::LightProbeState &probes) {
			ProbeVolumeRow row;
			const auto &counts = probes.Counts;
			const core::Vector3 apart{
				probes.Size.X / float(counts[0]),
				probes.Size.Y / float(counts[1]),
				probes.Size.Z / float(counts[2])
			};
			const core::Vector3 &middle = probes.Frame.Position;
			row.Across = RowOf(probes.Frame.VectorToWorldSpace({1, 0, 0}), middle, probes.Size.X, apart.X);
			row.Up = RowOf(probes.Frame.VectorToWorldSpace({0, 1, 0}), middle, probes.Size.Y, apart.Y);
			row.Along = RowOf(probes.Frame.VectorToWorldSpace({0, 0, 1}), middle, probes.Size.Z, apart.Z);
			row.Counts = {float(counts[0]), float(counts[1]), float(counts[2]), probes.Intensity};
			row.Spacing = {apart.X, apart.Y, apart.Z, probes.Fade};
			const ProbePicture picture = ProbePictureOf(counts[0] * counts[1] * counts[2]);
			row.Picture = {
				1.0f / float(picture.Width),
				1.0f / float(picture.Height),
				float(picture.Across),
				float(picture.Down * ProbePicture::TILE)
			};
			return row;
		}

		// How far the eye is from a box, in metres, and nought in it.
		float Away(const scene::LightProbeState &probes, const core::Vector3 &eye) {
			const core::Vector3 in = probes.Frame.PointToObjectSpace(eye);
			const core::Vector3 out{
				std::max(std::fabs(in.X) - probes.Size.X * 0.5f, 0.0f),
				std::max(std::fabs(in.Y) - probes.Size.Y * 0.5f, 0.0f),
				std::max(std::fabs(in.Z) - probes.Size.Z * 0.5f, 0.0f)
			};
			return out.Magnitude();
		}

		// The boxes nearest the eye whose pictures have arrived, in the order they count.
		SeenProbes ProbesFor(const RendererAccess::Impl &state, const core::Vector3 &eye) {
			struct Found {
				size_t Index;
				float Away;
				SDL_GPUTexture *Picture;
			};
			std::array<Found, scene::MAX_SCENE_LIGHT_PROBES> found{};
			size_t count = 0;
			for (size_t index = 0; index < state.LightProbeCount; ++index) {
				const scene::LightProbeState &probes = state.LightProbes[index];
				SDL_GPUTexture *const picture = state.Textures.Find(probes.Baked, state.ActiveContentOwner);
				if (picture != nullptr) found[count++] = {index, Away(probes, eye), picture};
			}
			if (count > MOST_VOLUMES) {
				std::partial_sort(
					found.begin(),
					found.begin() + MOST_VOLUMES,
					found.begin() + std::ptrdiff_t(count),
					[](const Found &left, const Found &right) { return left.Away < right.Away; }
				);
				count = MOST_VOLUMES;
				std::sort(
					found.begin(), found.begin() + MOST_VOLUMES, [](const Found &left, const Found &right) {
						return left.Index < right.Index;
					}
				);
			}
			SeenProbes seen;
			for (; seen.Count < count; ++seen.Count) {
				seen.Rows[seen.Count] = RowsOf(state.LightProbes[found[seen.Count].Index]);
				seen.Pictures[seen.Count] = found[seen.Count].Picture;
			}
			return seen;
		}
	}

	// What the node keeps between frames.
	struct BounceResources {
		SDL_GPUDevice *Device = nullptr;
		// The lit image at half its size and smaller, for places far from the pixel that asks.
		SDL_GPUTexture *Lit = nullptr;
		SDL_GPUTextureFormat LitFormat = SDL_GPU_TEXTUREFORMAT_INVALID;
		uint32_t LitWidth = 0, LitHeight = 0, LitLevels = 0;
		std::array<SDL_GPUTexture *, 2> Gathered{};
		uint32_t Width = 0, Height = 0;
		SDL_GPUComputePipeline *Trace = nullptr, *Blur = nullptr;
		SDL_GPUSampler *Smooth = nullptr;
		TargetPipeline Composite;
		bool Tried = false;

		BounceResources() = default;
		BounceResources(const BounceResources &) = delete;
		BounceResources &operator=(const BounceResources &) = delete;
		~BounceResources() {
			if (Device == nullptr) return;
			ReleaseImages();
			for (SDL_GPUComputePipeline *pipeline : {Trace, Blur})
				if (pipeline != nullptr) SDL_ReleaseGPUComputePipeline(Device, pipeline);
			if (Smooth != nullptr) SDL_ReleaseGPUSampler(Device, Smooth);
		}

		void ReleaseImages() {
			for (SDL_GPUTexture **image : {&Lit, &Gathered[0], &Gathered[1]})
				if (SDL_GPUTexture *const old = std::exchange(*image, nullptr)) gpu::ParkTarget(Device, old);
			LitWidth = LitHeight = LitLevels = Width = Height = 0;
		}

		bool EnsurePipelines(RendererAccess::Impl &state, SDL_GPUTextureFormat image) {
			if (Tried) return Trace && Blur && Smooth && Composite;
			Tried = true;
			Trace = state.LoadComputePipeline("bounced-light-trace.comp", 3, 0, 1, 0, 8, 8);
			Blur = state.LoadComputePipeline("bounced-light-blur.comp", 3, 0, 1, 0, 8, 8, 2);
			SDL_GPUSamplerCreateInfo smooth{};
			smooth.min_filter = smooth.mag_filter = SDL_GPU_FILTER_LINEAR;
			smooth.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
			smooth.address_mode_u = smooth.address_mode_v = smooth.address_mode_w =
				SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
			smooth.max_lod = 16.0f;
			Smooth = SDL_CreateGPUSampler(state.Device, &smooth);
			// The difference is added to the lit image and leaves its alpha.
			state.EnsureFullscreen(
				Composite,
				"bounced-light.frag",
				7 + uint32_t(MOST_VOLUMES),
				3,
				std::array{image},
				{
					.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
					.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
					.color_blend_op = SDL_GPU_BLENDOP_ADD,
					.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO,
					.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
					.alpha_blend_op = SDL_GPU_BLENDOP_ADD,
					.color_write_mask = 0,
					.enable_blend = true,
					.enable_color_write_mask = false,
					.padding1 = 0,
					.padding2 = 0,
				}
			);
			return Trace && Blur && Smooth && Composite;
		}

		bool EnsureImages(const RendererAccess::Impl::NamedTexture &lit, uint32_t width, uint32_t height) {
			const uint32_t litWidth = std::max(lit.Width / 2, 1u), litHeight = std::max(lit.Height / 2, 1u);
			if (Lit != nullptr && LitWidth == litWidth && LitHeight == litHeight && LitFormat == lit.Format &&
				Width == width && Height == height)
				return true;
			ReleaseImages();
			const auto make = [this](SDL_GPUTextureCreateInfo info) {
				info.type = SDL_GPU_TEXTURETYPE_2D;
				info.layer_count_or_depth = 1;
				return gpu::TakeTarget(Device, &info);
			};
			SDL_GPUTextureCreateInfo small{};
			small.format = lit.Format;
			small.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
			small.width = litWidth;
			small.height = litHeight;
			small.num_levels = 1;
			while (small.num_levels < LIT_LEVELS && std::max(litWidth, litHeight) >> small.num_levels > 0)
				++small.num_levels;
			Lit = make(small);
			SDL_GPUTextureCreateInfo gathered{};
			gathered.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			gathered.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
			gathered.width = width;
			gathered.height = height;
			gathered.num_levels = 1;
			for (SDL_GPUTexture *&image : Gathered)
				image = make(gathered);
			if (Lit == nullptr || Gathered[0] == nullptr || Gathered[1] == nullptr) {
				ReleaseImages();
				return false;
			}
			LitWidth = litWidth;
			LitHeight = litHeight;
			LitFormat = lit.Format;
			LitLevels = small.num_levels;
			Width = width;
			Height = height;
			return true;
		}
	};

	bool ViewRecording::BouncedLightIdle() const {
		if (State->BouncedLight != scene::BouncedLightQuality::Off && State->Caps.HasCompute) return false;
		return std::none_of(
			State->LightProbes.begin(),
			State->LightProbes.begin() + std::ptrdiff_t(State->LightProbeCount),
			[this](const scene::LightProbeState &probes) {
				return State->Textures.Find(probes.Baked, State->ActiveContentOwner) != nullptr;
			}
		);
	}

	bool ViewRecording::RecordNodeBouncedLight(const graph::RunContext &context) {
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (node == nullptr || OverpaintIdle(*node)) return true;
		const Impl::NamedTexture lit = ReadPort(context, core::Name("colour")),
								 depth = ReadPort(context, core::Name("depth")),
								 normal = ReadPort(context, core::Name("normal")),
								 material = ReadPort(context, core::Name("material")),
								 albedo = ReadPort(context, core::Name("albedo")),
								 occlusion = ReadPort(context, core::Name("occlusion"));
		if (!lit.IsValid() || !depth.IsValid() || !normal.IsValid() || !material.IsValid() ||
			!albedo.IsValid())
			return true;
		ENGINE_PROFILE_CAT("bounced light", core::ProfileCategory::Render);
		if (!State->Bounces) {
			State->Bounces = std::make_shared<BounceResources>();
			State->Bounces->Device = State->Device;
		}
		BounceResources &bounces = *State->Bounces;
		if (!bounces.EnsurePipelines(*State, lit.Format)) return true;
		const bool traces = State->BouncedLight != scene::BouncedLightQuality::Off;
		const uint32_t divisor = State->BouncedLight == scene::BouncedLightQuality::Half ? 2u : 1u;
		const uint32_t width = std::max(lit.Width / divisor, 1u), height = std::max(lit.Height / divisor, 1u);
		if (traces && !bounces.EnsureImages(lit, width, height)) {
			ENGINE_ERROR("bounced light: could not allocate {}x{} images", width, height);
			return true;
		}
		InvalidateBackgroundTexture(lit.Texture, context.Kind);
		EnterNamedPass(context.Name);

		const glm::vec4 &eye = Prepared.Uniforms.Eye;
		const SeenProbes probes = ProbesFor(*State, {eye.x, eye.y, eye.z});
		BounceUniforms uniforms;
		uniforms.ViewProjection = Prepared.Matrices.ViewProjection;
		uniforms.InverseViewProjection = Prepared.Uniforms.InverseViewProjection;
		uniforms.CameraDepth = Prepared.Uniforms.CameraDepth;
		uniforms.Eye = {eye.x, eye.y, eye.z, Prepared.Uniforms.Planes.y};
		uniforms.Target = {float(width), float(height), 1.0f / float(width), 1.0f / float(height)};
		// The view fills part of its own G-buffer and the whole of any other image.
		const bool own = Prepared.Pbr != nullptr && normal.Texture == Prepared.Pbr->Normal.Texture;
		uniforms.Geometry = {
			own ? Prepared.Uniforms.Target.z : 1.0f,
			own ? Prepared.Uniforms.Target.w : 1.0f,
			Prepared.Uniforms.Fog.z,
			Prepared.Uniforms.Fog.w
		};
		uniforms.Trace = {TRACE_REACH, TRACE_THICKNESS, float(bounces.LitHeight), float(bounces.LitLevels)};
		uniforms.Ambient = Prepared.Uniforms.Ambient;
		uniforms.OutdoorAmbient = glm::vec4(glm::vec3(Prepared.Uniforms.OutdoorAmbient), float(probes.Count));
		uniforms.Direct = Prepared.Uniforms.Direct;
		uniforms.Fog = Prepared.Uniforms.Fog;
		uniforms.Crowns = Prepared.Uniforms.Crowns;
		uniforms.Volumes = probes.Rows;

		SDL_GPUSampler *const nearest = State->Textures.PixelSampler();
		// Draws the difference `step` makes over the lit image.
		const auto compose = [&](float step, SDL_GPUTexture *gathered) {
			SDL_GPUColorTargetInfo target{};
			target.texture = lit.Texture;
			target.load_op = SDL_GPU_LOADOP_LOAD;
			target.store_op = SDL_GPU_STOREOP_STORE;
			SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(Live.Command, &target, 1, nullptr);
			if (pass == nullptr) return false;
			State->Graphics.Bind(pass, bounces.Composite, PackTargetFormats(lit.Format));
			std::array<SDL_GPUTextureSamplerBinding, 7 + MOST_VOLUMES> images{{
				{depth.Texture, nearest},
				{normal.Texture, nearest},
				{material.Texture, nearest},
				{albedo.Texture, nearest},
				{occlusion.IsValid() ? occlusion.Texture : State->FallbackTexture, bounces.Smooth},
				CrownBinding(),
				{gathered, nearest},
			}};
			for (size_t volume = 0; volume < MOST_VOLUMES; ++volume)
				images[7 + volume] = {
					volume < probes.Count ? probes.Pictures[volume] : State->FallbackTexture, bounces.Smooth
				};
			SDL_BindGPUFragmentSamplers(pass, 0, images.data(), uint32_t(images.size()));
			SDL_PushGPUFragmentUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
			const StepUniforms which{{step, 0, 0, 0}, uniforms.Target};
			SDL_PushGPUFragmentUniformData(Live.Command, 1, &which, sizeof(which));
			SDL_PushGPUFragmentUniformData(Live.Command, 2, &Prepared.Place, sizeof(Prepared.Place));
			const SDL_GPUViewport viewport{0, 0, float(lit.Width), float(lit.Height), 0, 1};
			SDL_SetGPUViewport(pass, &viewport);
			SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
			SDL_EndGPURenderPass(pass);
			++Result.DrawCalls;
			return true;
		};

		if (probes.Count > 0) {
			if (!compose(0.0f, State->FallbackTexture)) return false;
			Count(RenderCounter::BouncedLightProbeVolumes, probes.Count);
		}
		if (!traces) return true;

		// The surfaces as the probes lit them, small, so that a place far off gives the mean of what
		// is round it.
		SDL_GPUBlitInfo shrink{};
		shrink.source.texture = lit.Texture;
		shrink.source.w = lit.Width;
		shrink.source.h = lit.Height;
		shrink.destination.texture = bounces.Lit;
		shrink.destination.w = bounces.LitWidth;
		shrink.destination.h = bounces.LitHeight;
		shrink.load_op = SDL_GPU_LOADOP_DONT_CARE;
		shrink.filter = SDL_GPU_FILTER_LINEAR;
		shrink.cycle = true;
		SDL_BlitGPUTexture(Live.Command, &shrink);
		if (bounces.LitLevels > 1) SDL_GenerateMipmapsForGPUTexture(Live.Command, bounces.Lit);

		const auto dispatch = [&](SDL_GPUComputePipeline *pipeline,
								  SDL_GPUTexture *from,
								  SDL_GPUSampler *sampler,
								  SDL_GPUTexture *into,
								  const glm::ivec4 *blur) {
			const SDL_GPUStorageTextureReadWriteBinding output{into, 0, 0, true, 0, 0, 0};
			SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(Live.Command, &output, 1, nullptr, 0);
			if (pass == nullptr) return false;
			SDL_BindGPUComputePipeline(pass, pipeline);
			const std::array<SDL_GPUTextureSamplerBinding, 3> images{
				{{from, sampler}, {depth.Texture, nearest}, {normal.Texture, nearest}}
			};
			SDL_BindGPUComputeSamplers(pass, 0, images.data(), uint32_t(images.size()));
			SDL_PushGPUComputeUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
			if (blur != nullptr) SDL_PushGPUComputeUniformData(Live.Command, 1, blur, sizeof(*blur));
			SDL_DispatchGPUCompute(pass, (width + 7) / 8, (height + 7) / 8, 1);
			SDL_EndGPUComputePass(pass);
			++Result.ComputeDispatches;
			return true;
		};
		if (!dispatch(bounces.Trace, bounces.Lit, bounces.Smooth, bounces.Gathered[0], nullptr)) return false;
		size_t newest = 0;
		for (const int32_t apart : BLURS) {
			const glm::ivec4 step{apart, 0, 0, 0};
			if (!dispatch(
					bounces.Blur, bounces.Gathered[newest], nearest, bounces.Gathered[1 - newest], &step
				))
				return false;
			newest = 1 - newest;
		}
		Count(RenderCounter::BouncedLightTraces, 1);
		return compose(1.0f, bounces.Gathered[newest]);
	}
}
