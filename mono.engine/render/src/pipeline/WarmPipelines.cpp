// The pipelines a document needs at its own precisions, built when it is installed.
//
// Every pass draws with the recipe the engine keeps for it. A document whose
// images have other formats needs a twin of that recipe, and building one takes
// the driver milliseconds, so it happens here and not in the first frame.

#include "RendererState.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/graph/PipelineCatalogue.hpp>

#include <vector>

namespace engine::render {
	SDL_GPUTextureFormat
	Renderer::Impl::StoredFormat(const InstalledPipeline &pipeline, graph::ResourceId resource) const {
		const ImageUse &use = pipeline.Images[resource.Value - 1];
		return use.Presented && !use.Asked
				   ? ColourFormat()
				   : DeviceFormat(pipeline.Graph.FindResourceDesc(resource)->Format, DepthFormat);
	}

	std::vector<Renderer::Impl::PipelineTwin>
	Renderer::Impl::TwinsOf(const InstalledPipeline &pipeline) const {
		std::vector<PipelineTwin> twins;
		for (uint32_t value = 1; value <= pipeline.Graph.Count(); ++value) {
			const graph::Node &node = *pipeline.Graph.Find(graph::NodeId{value});
			const graph::NodeKindSpec *spec = graph::FindNodeKind(node.Kind);
			if (!node.Enabled || spec == nullptr) continue;
			const auto add = [&](std::span<const SDL_GPUTextureFormat> kept,
								 std::span<const SDL_GPUTextureFormat> stored) {
				for (const SDL_GPUTextureFormat depth : {SDL_GPU_TEXTUREFORMAT_INVALID, DepthFormat}) {
					const PipelineTwin twin{
						.Node = node.Name,
						.Kept = PackTargetFormats(kept, depth),
						.Stored = PackTargetFormats(stored, depth),
					};
					if (twin.Kept != twin.Stored) twins.push_back(twin);
				}
			};
			// The geometry pass always has every attachment, whether or not the
			// document names them all.
			if (node.Kind == core::Name("gbuffer")) {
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
				kept.push_back(
					pipeline.Images[resource.Value - 1].Presented ? ColourFormat()
																  : DeviceFormat(port->Format, DepthFormat)
				);
				stored.push_back(format);
				// A node draws some of its outputs in passes of their own.
				add(std::span(&kept.back(), 1), std::span(&format, 1));
			}
			if (kept.size() > 1) add(kept, stored);
		}
		return twins;
	}

	bool Renderer::Impl::WarmPipeline(const InstalledPipeline &pipeline, core::Name &offender) {
		ENGINE_PROFILE_CAT("renderer.warm pipelines", core::ProfileCategory::Render);
		for (const PipelineTwin &twin : TwinsOf(pipeline))
			if (!Graphics.WarmAll(twin.Kept, twin.Stored)) {
				offender = twin.Node;
				return false;
			}
		return true;
	}

	void Renderer::Impl::WarmInstalled() {
		core::Name offender;
		for (const InstalledPipeline &pipeline : InstalledPipelines)
			(void)WarmPipeline(pipeline, offender);
	}
}
