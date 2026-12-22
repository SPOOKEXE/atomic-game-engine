#include "RenderPipelineRecursion.hpp"

#include <engine/graph/RenderGraph.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace studio {

	namespace {
		using namespace engine::graph;
		namespace angview = engine::angview;
		using engine::core::Vector2;

		// How far one arc rises over the node or the arc below it, in graph units.
		constexpr float RISE = 16.0f;

		void Line(
			angview::DrawList &list, Vector2 from, Vector2 to, const angview::Rgba &colour, float thickness
		) {
			angview::DrawCommand line;
			line.Kind = angview::DrawKind::Line;
			line.A = from;
			line.B = to;
			line.Stroke = colour;
			line.Thickness = thickness;
			list.push_back(std::move(line));
		}
	}

	std::vector<RenderRecursionEdge>
	RenderRecursionEdges(const RenderPipelineTrace &trace, const std::string &node) {
		std::vector<RenderRecursionEdge> edges;
		const auto held = trace.Nodes.find(node);
		if (held == trace.Nodes.end()) return edges;
		for (const NodeId id : held->second) {
			const Node *flat = trace.Graph.Find(id);
			if (flat == nullptr || !flat->Enabled) continue;
			for (const RecursionSource source : RecursionSourcesOf(flat->Kind)) {
				const RecursionSettings settings = RecursionOf(*flat, source);
				const bool always = source == RecursionSource::Mirror || source == RecursionSource::Doorway;
				if (!always && settings == RecursionSettings{}) continue;
				edges.push_back({source, settings, flat->Name});
			}
		}
		return edges;
	}

	std::string RenderRecursionLabel(const RenderRecursionEdge &edge) {
		const RecursionSettings &settings = edge.Settings;
		std::string label = Describe(edge.Source);
		if (settings.Depth != 0)
			label += std::format("  {} deep", settings.Depth);
		else if (edge.Source == RecursionSource::Mirror)
			label += "  world depth";
		if (settings.Scale < 1.0f) label += std::format("  {:g}x", settings.Scale);
		if (settings.Pixels != 0) label += std::format("  {:g} MP", double(settings.Pixels) / 1.0e6);
		if (settings.Graph.IsValid()) label += "  " + std::string(settings.Graph.Text());
		return label;
	}

	void PaintRenderRecursion(
		angview::DrawList &list,
		const angview::Layout &layout,
		const angview::View &view,
		const RenderPipelineTrace &trace
	) {
		const angview::Theme &theme = view.CurrentTheme();
		const float zoom = view.Zoom();
		for (const angview::NodeLayout &node : layout.Nodes()) {
			const std::vector<RenderRecursionEdge> edges = RenderRecursionEdges(trace, node.Id);
			// Drawn from the top down, so a lower label is never under an arc.
			for (size_t index = edges.size(); index-- > 0;) {
				const float inset = 10.0f + 6.0f * float(edges.size() - 1 - index);
				const float top = node.Bounds.Min.Y - RISE * float(index + 1);
				const Vector2 start = view.ToView({node.Bounds.Max.X - inset, node.Bounds.Min.Y});
				const Vector2 end = view.ToView({node.Bounds.Min.X + inset, node.Bounds.Min.Y});
				const Vector2 corner = view.ToView({node.Bounds.Max.X - inset, top});
				const Vector2 turn = view.ToView({node.Bounds.Min.X + inset, top});
				const float thickness = std::max(1.0f, zoom);
				Line(list, start, corner, theme.TextDim, thickness);
				Line(list, corner, turn, theme.TextDim, thickness);
				Line(list, turn, end, theme.TextDim, thickness);
				const float head = 4.0f * zoom;
				Line(list, end, {end.X - head, end.Y - head}, theme.TextDim, thickness);
				Line(list, end, {end.X + head, end.Y - head}, theme.TextDim, thickness);

				angview::DrawCommand text;
				text.Kind = angview::DrawKind::Text;
				text.TextSize = std::max(8.0f, theme.FontSize * 0.85f * zoom);
				text.A = {turn.X + 6.0f * zoom, turn.Y + 1.0f * zoom};
				text.B = {std::max(0.0f, corner.X - turn.X - 8.0f * zoom), 0.0f};
				text.Fill = theme.Text;
				text.Text = RenderRecursionLabel(edges[index]);
				list.push_back(std::move(text));
			}
		}
	}
}
