#include <engine/angview/Layout.hpp>

#include <algorithm>
#include <cmath>

namespace engine::angview {

	Rect Rect::Union(const Rect &other) const {
		return {
			{std::min(Min.X, other.Min.X), std::min(Min.Y, other.Min.Y)},
			{std::max(Max.X, other.Max.X), std::max(Max.Y, other.Max.Y)},
		};
	}

	const PortLayout *NodeLayout::Find(std::string_view port, ang::Direction dir) const {
		const auto &ports = dir == ang::Direction::Input ? Inputs : Outputs;
		for (const auto &entry : ports) {
			if (entry.Name == port) {
				return &entry;
			}
		}
		return nullptr;
	}

	std::vector<ang::PortDef> PortsOf(
		const ang::Graph &graph,
		const ang::Registry &registry,
		const ang::NodeInstance &node,
		ang::Direction dir
	) {
		const bool input = dir == ang::Direction::Input;
		if (const auto def = registry.FindNode(node.Def)) {
			std::vector<ang::PortDef> ports = input ? def->Inputs : def->Outputs;
			for (auto &port : ports) {
				if (!port.Generic.empty()) {
					port.Type = ang::PortType(graph, registry, node.Id, port.Name, dir);
				}
			}
			return ports;
		}
		if (const ang::SubgraphDef *subgraph = registry.FindSubgraph(node.Def)) {
			std::vector<ang::PortDef> ports;
			for (const auto &exposed : input ? subgraph->Inputs : subgraph->Outputs) {
				ports.push_back(exposed.Port);
			}
			return ports;
		}
		// Unknown definition: show the ports its links name, so nothing is lost.
		std::vector<ang::PortDef> ports;
		for (const ang::Link &wire : graph.Links()) {
			const bool mine = input ? wire.ToNode == node.Id : wire.FromNode == node.Id;
			const std::string &name = input ? wire.ToPort : wire.FromPort;
			const bool seen = std::any_of(ports.begin(), ports.end(), [&](const ang::PortDef &port) {
				return port.Name == name;
			});
			if (mine && !seen) {
				ports.push_back(
					{.Name = name, .Type = ang::TypeId(ang::ANY_TYPE), .Dir = dir, .MaximumLinks = 0}
				);
			}
		}
		return ports;
	}

	void Layout::Clear() {
		NodeList.clear();
		Index.clear();
	}

	void Layout::Add(NodeLayout node) {
		Index[node.Id] = NodeList.size();
		NodeList.push_back(std::move(node));
	}

	void Layout::Offset(const std::vector<std::string> &nodes, core::Vector2 offset) {
		for (const std::string &id : nodes) {
			const auto found = Index.find(id);
			if (found == Index.end()) {
				continue;
			}
			NodeLayout &node = NodeList[found->second];
			node.Bounds.Min = node.Bounds.Min + offset;
			node.Bounds.Max = node.Bounds.Max + offset;
			node.ImageBounds.Min = node.ImageBounds.Min + offset;
			node.ImageBounds.Max = node.ImageBounds.Max + offset;
			for (auto *ports : {&node.Inputs, &node.Outputs}) {
				for (PortLayout &port : *ports) {
					port.Centre = port.Centre + offset;
				}
			}
		}
	}

	void Layout::Build(
		const ang::Graph &graph, const ang::Registry &registry, const Theme &theme, const LayoutHooks &hooks
	) {
		Clear();
		for (const ang::NodeInstance &node : graph.Nodes()) {
			NodeLayout layout;
			layout.Id = node.Id;
			layout.Collapsed = node.Collapsed;
			const auto def = registry.FindNode(node.Def);
			const ang::SubgraphDef *subgraph = registry.FindSubgraph(node.Def);
			layout.Known = def != nullptr || subgraph != nullptr;
			layout.Title = def != nullptr									 ? def->Label
						   : subgraph != nullptr && !subgraph->Label.empty() ? subgraph->Label
																			 : node.Def;
			if (hooks.Title) {
				std::string title = hooks.Title(node);
				if (!title.empty()) {
					layout.Title = std::move(title);
				}
			}
			const core::Vector2 origin = node.Position;
			const auto inputs = PortsOf(graph, registry, node, ang::Direction::Input);
			const auto outputs = PortsOf(graph, registry, node, ang::Direction::Output);
			const size_t rows = std::max<size_t>(1, std::max(inputs.size(), outputs.size()));
			float height =
				theme.HeaderHeight + theme.NodePadding * 2.0f + theme.RowHeight * static_cast<float>(rows);
			if (node.Collapsed) {
				height = theme.HeaderHeight;
			}
			if (hooks.Image && !node.Collapsed) {
				const NodeImage image = hooks.Image(node);
				if (image.Handle != 0) {
					// Full inner width; very wide or tall pictures are clamped so a node stays usable.
					const float width = theme.NodeWidth - theme.NodePadding * 2.0f;
					const float aspect = std::clamp(image.Aspect > 0.0f ? image.Aspect : 1.0f, 0.25f, 4.0f);
					const core::Vector2 min{origin.X + theme.NodePadding, origin.Y + height};
					layout.Image = image.Handle;
					layout.ImageBounds = {min, {min.X + width, min.Y + width / aspect}};
					height += width / aspect + theme.NodePadding;
				}
			}
			layout.Bounds = {origin, {origin.X + theme.NodeWidth, origin.Y + height}};
			const float firstRow =
				node.Collapsed ? origin.Y + theme.HeaderHeight * 0.5f
							   : origin.Y + theme.HeaderHeight + theme.NodePadding + theme.RowHeight * 0.5f;
			const float rowStep = node.Collapsed ? 0.0f : theme.RowHeight;
			for (size_t index = 0; index < inputs.size(); ++index) {
				layout.Inputs.push_back(
					{inputs[index].Name,
					 inputs[index].Type,
					 ang::Direction::Input,
					 {origin.X, firstRow + rowStep * static_cast<float>(index)}}
				);
			}
			for (size_t index = 0; index < outputs.size(); ++index) {
				layout.Outputs.push_back(
					{outputs[index].Name,
					 outputs[index].Type,
					 ang::Direction::Output,
					 {origin.X + theme.NodeWidth, firstRow + rowStep * static_cast<float>(index)}}
				);
			}
			Add(std::move(layout));
		}
	}

	const NodeLayout *Layout::Find(std::string_view node) const {
		const auto found = Index.find(std::string(node));
		return found == Index.end() ? nullptr : &NodeList[found->second];
	}

	Rect Layout::Bounds(const std::vector<std::string> *only) const {
		bool first = true;
		Rect bounds{};
		for (const NodeLayout &node : NodeList) {
			if (only != nullptr && std::find(only->begin(), only->end(), node.Id) == only->end()) {
				continue;
			}
			bounds = first ? node.Bounds : bounds.Union(node.Bounds);
			first = false;
		}
		return bounds;
	}

	std::vector<core::Vector2> ArrangeByDepth(
		std::span<const ang::NodeInstance> nodes,
		std::span<const ang::Link> links,
		float column,
		const std::function<float(const ang::NodeInstance &)> &height
	) {
		constexpr float GAP = 32.0f;
		std::unordered_map<std::string_view, size_t> at;
		for (size_t index = 0; index < nodes.size(); index++)
			at.emplace(nodes[index].Id, index);
		std::vector<std::vector<size_t>> feeds(nodes.size());
		for (const ang::Link &link : links)
			feeds[at.at(link.ToNode)].push_back(at.at(link.FromNode));

		// Links have no cycle, so this settles within one pass per column.
		std::vector<size_t> depth(nodes.size(), 0);
		for (bool moved = true; moved;) {
			moved = false;
			for (size_t index = 0; index < nodes.size(); index++)
				for (const size_t source : feeds[index])
					if (depth[index] <= depth[source]) {
						depth[index] = depth[source] + 1;
						moved = true;
					}
		}

		std::vector<std::vector<size_t>> columns;
		for (size_t index = 0; index < nodes.size(); index++) {
			if (columns.size() <= depth[index]) columns.resize(depth[index] + 1);
			columns[depth[index]].push_back(index);
		}
		std::vector<core::Vector2> positions(nodes.size());
		std::vector<float> middle(nodes.size(), 0.0f);
		for (size_t x = 0; x < columns.size(); x++) {
			std::vector<std::pair<float, size_t>> order;
			for (const size_t index : columns[x]) {
				float wanted = 0.0f;
				for (const size_t source : feeds[index])
					wanted += middle[source] / static_cast<float>(feeds[index].size());
				order.push_back({wanted, index});
			}
			std::stable_sort(order.begin(), order.end(), [](const auto &left, const auto &right) {
				return left.first < right.first;
			});
			float y = 0.0f;
			for (const auto &[wanted, index] : order) {
				const float tall = height(nodes[index]);
				positions[index] = {static_cast<float>(x) * column, y};
				middle[index] = y + tall * 0.5f;
				y += tall + GAP;
			}
		}
		return positions;
	}

	WireCurve CurveBetween(core::Vector2 from, core::Vector2 to, float scale) {
		// Handles reach out horizontally so a wire leaves an output rightwards and
		// enters an input from the left, even when the input is behind the output.
		const float reach = std::max(50.0f * scale, std::abs(to.X - from.X) * 0.5f);
		return {from, {from.X + reach, from.Y}, {to.X - reach, to.Y}, to};
	}

	namespace {
		core::Vector2 BezierAt(const WireCurve &curve, float t) {
			const float u = 1.0f - t;
			const float a = u * u * u;
			const float b = 3.0f * u * u * t;
			const float c = 3.0f * u * t * t;
			const float d = t * t * t;
			return {
				a * curve.From.X + b * curve.ControlFrom.X + c * curve.ControlTo.X + d * curve.To.X,
				a * curve.From.Y + b * curve.ControlFrom.Y + c * curve.ControlTo.Y + d * curve.To.Y,
			};
		}

		float SegmentDistance(core::Vector2 a, core::Vector2 b, core::Vector2 point) {
			const core::Vector2 edge = b - a;
			const float lengthSquared = edge.Dot(edge);
			float t = lengthSquared > 0.0f ? (point - a).Dot(edge) / lengthSquared : 0.0f;
			t = std::clamp(t, 0.0f, 1.0f);
			const core::Vector2 nearest = a + edge * t;
			const core::Vector2 gap = point - nearest;
			return std::sqrt(gap.Dot(gap));
		}
	}

	float DistanceToWire(const WireCurve &curve, WireStyle style, core::Vector2 point) {
		if (style == WireStyle::Straight) {
			return SegmentDistance(curve.From, curve.To, point);
		}
		if (style == WireStyle::Orthogonal) {
			const float middle = (curve.From.X + curve.To.X) * 0.5f;
			const core::Vector2 bendA{middle, curve.From.Y};
			const core::Vector2 bendB{middle, curve.To.Y};
			return std::min(
				{SegmentDistance(curve.From, bendA, point),
				 SegmentDistance(bendA, bendB, point),
				 SegmentDistance(bendB, curve.To, point)}
			);
		}
		constexpr int SEGMENTS = 24;
		float best = std::numeric_limits<float>::max();
		core::Vector2 previous = curve.From;
		for (int step = 1; step <= SEGMENTS; ++step) {
			const core::Vector2 next = BezierAt(curve, static_cast<float>(step) / SEGMENTS);
			best = std::min(best, SegmentDistance(previous, next, point));
			previous = next;
		}
		return best;
	}
}
