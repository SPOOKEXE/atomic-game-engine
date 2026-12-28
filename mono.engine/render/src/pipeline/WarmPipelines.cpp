// The pipelines a document needs at its own precisions, built when it is installed.
//
// Every pass draws with the recipe the engine keeps for it. A document whose
// images have other formats needs a twin of that recipe, and building one takes
// the driver milliseconds, so it happens here and not in the first frame.

#include "RendererState.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/graph/PipelineCatalogue.hpp>

#include <array>
#include <utility>
#include <vector>

namespace engine::render {
	SDL_GPUTextureFormat
	Renderer::Impl::StoredFormat(const InstalledPipeline &pipeline, graph::ResourceId resource) const {
		const ImageUse &use = pipeline.Images[resource.Value - 1];
		return use.Presented && !use.Asked
				   ? ColourFormat()
				   : DeviceFormat(pipeline.Graph.FindResourceDesc(resource)->Format, DepthFormat);
	}

	namespace {
		// Whether a pass draws into the whole of the surface images.
		bool SurfacePass(core::Name kind) {
			static const std::array kinds{
				core::Name("gbuffer"),
				core::Name("terrain"),
				core::Name("foliage"),
				core::Name("impostors"),
				core::Name("particle-meshes")
			};
			return std::ranges::find(kinds, kind) != kinds.end();
		}

		// Whether a pass draws materials lit, into light or display colour.
		bool LitPass(core::Name kind) {
			static const std::array kinds{
				core::Name("forward"), core::Name("transparent"), core::Name("mirror-overlay")
			};
			return std::ranges::find(kinds, kind) != kinds.end();
		}
	}

	std::vector<Renderer::Impl::PipelineTwin>
	Renderer::Impl::TwinsOf(const InstalledPipeline &pipeline) const {
		std::vector<PipelineTwin> twins;
		for (uint32_t value = 1; value <= pipeline.Graph.Count(); ++value) {
			const graph::Node &node = *pipeline.Graph.Find(graph::NodeId{value});
			const graph::NodeKindSpec *spec = graph::FindNodeKind(node.Kind);
			if (!node.Enabled || spec == nullptr) continue;
			// A pass tests against its own depth output, or else against the scene's.
			SDL_GPUTextureFormat depth = pipeline.Formats.Depth;
			for (const graph::ResourceId resource : node.Writes)
				if (pipeline.Graph.FindResourceDesc(resource)->Kind == graph::ResourceKind::Depth)
					depth = node.Kind == core::Name("shadow")		   ? pipeline.Formats.Shadow
							: node.Kind == core::Name("local-shadows") ? pipeline.Formats.LocalShadows
							: SurfacePass(node.Kind)				   ? pipeline.Formats.Depth
																	   : StoredFormat(pipeline, resource);
			const auto add = [&](std::span<const SDL_GPUTextureFormat> kept,
								 std::span<const SDL_GPUTextureFormat> stored) {
				const std::array pairs{
					std::pair{SDL_GPU_TEXTUREFORMAT_INVALID, SDL_GPU_TEXTUREFORMAT_INVALID},
					std::pair{DepthFormat, depth},
				};
				for (const auto &[keptDepth, storedDepth] : pairs) {
					const PipelineTwin twin{
						.Node = node.Name,
						.Kept = PackTargetFormats(kept, keptDepth),
						.Stored = PackTargetFormats(stored, storedDepth),
					};
					if (twin.Kept != twin.Stored) twins.push_back(twin);
				}
			};
			if (node.Kind == core::Name("shadow") || node.Kind == core::Name("local-shadows")) {
				add({}, {});
				continue;
			}
			// The surface passes always have every attachment, whether or not the
			// document names them all.
			if (SurfacePass(node.Kind)) {
				add(GBufferTargets({}), GBufferTargets(pipeline.Formats));
				continue;
			}
			std::vector<SDL_GPUTextureFormat> kept;
			std::vector<SDL_GPUTextureFormat> stored;
			for (size_t output = 0; output < node.Writes.size(); ++output) {
				const graph::ResourceId resource = node.Writes[output];
				const graph::PortSpec *port = WrittenPort(node, *spec, output);
				if (port == nullptr || kept.size() == MAXIMUM_TARGET_COLOURS ||
					pipeline.Graph.FindResourceDesc(resource)->Kind != graph::ResourceKind::Colour)
					continue;
				const SDL_GPUTextureFormat format = StoredFormat(pipeline, resource);
				if (format == SDL_GPU_TEXTUREFORMAT_INVALID) continue;
				// Every recipe that writes light was written for half floats.
				kept.push_back(
					pipeline.Images[resource.Value - 1].Presented ? ColourFormat()
					: HoldsLight(port->Format)					  ? SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
																  : DeviceFormat(port->Format, DepthFormat)
				);
				stored.push_back(format);
				// A node draws some of its outputs in passes of their own.
				add(std::span(&kept.back(), 1), std::span(&format, 1));
				if (!HoldsLight(format) && LitPass(node.Kind))
					twins.push_back(
						{.Node = node.Name,
						 .Kept = PackTargetFormats(SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, DepthFormat),
						 .Stored = PackTargetFormats(format, depth),
						 .Materials = true}
					);
			}
			if (kept.size() > 1) add(kept, stored);
		}
		return twins;
	}

	bool Renderer::Impl::WarmPipeline(const InstalledPipeline &pipeline, core::Name &offender) {
		ENGINE_PROFILE_CAT("renderer.warm pipelines", core::ProfileCategory::Render);
		for (const PipelineTwin &twin : TwinsOf(pipeline)) {
			bool warmed = true;
			if (twin.Materials) {
				for (auto &[key, variant] : ShaderVariants)
					for (TargetPipeline *kept : variant.Pipelines())
						if (kept->Formats == twin.Kept) warmed &= Graphics.Warm(*kept, twin.Stored);
			} else {
				warmed = Graphics.WarmAll(twin.Kept, twin.Stored);
			}
			if (!warmed) {
				offender = twin.Node;
				return false;
			}
		}
		return true;
	}

	void Renderer::Impl::AddTwins(ShaderBuild &build) const {
		for (const InstalledPipeline &pipeline : InstalledPipelines)
			for (const PipelineTwin &twin : TwinsOf(pipeline))
				build.AddTwins(twin.Kept, twin.Stored);
	}

	void Renderer::Impl::WarmInstalled() {
		core::Name offender;
		for (const InstalledPipeline &pipeline : InstalledPipelines)
			(void)WarmPipeline(pipeline, offender);
	}
}
