#include "EditorState.hpp"
#include "RenderPipelineLayers.hpp"
#include "RenderPipelineRecursion.hpp"

#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/ui/NodeGraphPainter.hpp>

#include <functional>
#include <optional>
#include <studio/Editor.hpp>
#include <studio/RenderPipelineGraph.hpp>

namespace studio {

	void Editor::PrepareRenderPipelineCanvas() {
		if (RenderPipelineCanvas != nullptr) return;
		RenderPipelineCanvas = std::make_unique<engine::angview::View>(
			State->RenderPipelines.ViewedCanvas(),
			State->RenderPipelines.Catalogue().Types(),
			RenderPipelineTheme()
		);
		RenderPipelineCanvas->NodeTitle = [](const engine::ang::NodeInstance &node) {
			return RenderPipelineLabel(node);
		};
		// Headers keep the catalogue's category colours.
		RenderPipelineCanvas->NodeHeader =
			[this](const engine::ang::NodeInstance &node) -> std::optional<engine::angview::Rgba> {
			using engine::graph::NodeCategory;
			const auto def = State->RenderPipelines.Catalogue().Types().FindNode(node.Def);
			if (def == nullptr) return std::nullopt;
			const auto hex = [](uint32_t rgb) {
				return engine::angview::Rgba{
					((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f, 1.0f
				};
			};
			if (def->Category == engine::graph::Describe(NodeCategory::Draw)) return hex(0x4776A8);
			if (def->Category == engine::graph::Describe(NodeCategory::Composite)) return hex(0x8059A6);
			if (def->Category == engine::graph::Describe(NodeCategory::Interface)) return hex(0xA86F47);
			if (def->Category == engine::graph::Describe(NodeCategory::Output)) return hex(0x4A9164);
			return std::nullopt;
		};
		RenderPipelineCanvas->NodeImages = [this](const engine::ang::NodeInstance &node) {
			const auto handle = RenderPipelinePreviewHandles.find(node.Id);
			if (handle == RenderPipelinePreviewHandles.end()) return engine::angview::NodeImage{};
			const auto aspect = RenderPipelinePreviewAspects.find(handle->second);
			return engine::angview::NodeImage{
				.Handle = handle->second,
				.Aspect = aspect == RenderPipelinePreviewAspects.end() ? 1.0f : aspect->second,
			};
		};
		RenderPipelineCanvas->CustomPaint = [this](engine::angview::DrawList &list, const auto &view) {
			if (const RenderPipelineTrace *trace = State->RenderPipelines.Trace())
				PaintRenderRecursion(list, RenderPipelineCanvas->Geometry(), view, *trace);
			PaintRenderLayers(
				list, RenderPipelineCanvas->Geometry(), view, State->RenderPipelines.LayerCaptions()
			);
		};
	}

	bool Editor::ApplyRenderPipelineEdit(const engine::ang::Edit &edit, bool amend) {
		if (!State->RenderPipelines.Apply(edit, amend)) return false;
		RenderPipelineCanvas->GraphChanged();
		return true;
	}

	void Editor::UndoRenderPipeline() {
		if (!State->RenderPipelines.Undo()) return;
		RenderPipelineCanvas->GraphChanged();
		RenderPipelineEditing.clear();
	}

	void Editor::RedoRenderPipeline() {
		if (!State->RenderPipelines.Redo()) return;
		RenderPipelineCanvas->GraphChanged();
		RenderPipelineEditing.clear();
	}
}
