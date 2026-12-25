#include "RenderPipelineCanvas.hpp"
#include "RenderPipelineDocumentAdapter.hpp"

#include <engine/angview/Layout.hpp>
#include <engine/core/Chars.hpp>
#include <engine/graph/PipelineCatalogue.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <studio/RenderPipelineGraph.hpp>
#include <unordered_map>
#include <unordered_set>

namespace studio {

	namespace render_pipeline {
		using engine::core::Name;
		using namespace engine::graph;

		std::string ResourceParam(std::string_view port, std::string_view setting) {
			return "resource." + std::string(port) + "." + std::string(setting);
		}

		std::string ResolutionOf(const Edit &resource) {
			return resource.Width > 0 && resource.Height > 0 ? "fixed"
				   : resource.Divisor >= 8					 ? "eighth"
				   : resource.Divisor >= 4					 ? "quarter"
				   : resource.Divisor >= 2					 ? "half"
															 : "full";
		}

		std::string LifetimeOf(const Edit &resource) {
			return resource.External || resource.Lifetime != ResourceLifetime::Transient ? "external"
																						 : "transient";
		}

		std::string TextOf(const engine::ang::NodeInstance &node, const std::string &key) {
			const auto held = node.Params.find(key);
			const std::string *text = held == node.Params.end() ? nullptr : held->second.Get<std::string>();
			return text == nullptr ? std::string() : *text;
		}

		std::unordered_map<uint32_t, Edit>
		ResourceEdits(const PipelineDocument &document, const PipelineSet &library) {
			std::unordered_map<uint32_t, Edit> resources;
			for (const PipelineDocument &source : {document, FlatDocument(document, &library)})
				for (const Edit &edit : source.Edits())
					if (edit.Kind == EditKind::AddResource) resources.emplace(edit.Name.Id(), edit);
			return resources;
		}

		Edit ImpliedResource(Name kind, Name port, Name resource) {
			PipelineDocument one;
			one.Record({.Kind = EditKind::AddNode, .Name = Name("node"), .NodeKind = kind});
			one.Record({.Kind = EditKind::Writes, .Target = resource, .Key = port});
			const PipelineDocument stated = FlatDocument(one);
			for (const Edit &edit : stated.Edits())
				if (edit.Kind == EditKind::AddResource) return edit;
			return {.Kind = EditKind::AddResource, .Name = resource};
		}

		std::string PlaceText(const EffectPlace &place) {
			return std::string(place.Layer.Text()) + '\n' + Describe(place.Point) + '\n' +
				   std::string(place.Anchor.Text());
		}

		bool ReadPlace(const engine::ang::NodeInstance &node, EffectPlace &place) {
			const std::string text = TextOf(node, LAYER_PLACE);
			const size_t point = text.find('\n');
			const size_t anchor = point == std::string::npos ? point : text.find('\n', point + 1);
			if (anchor == std::string::npos) return false;
			place.Layer = Name(text.substr(0, point));
			place.Anchor = Name(text.substr(anchor + 1));
			return ParseLayerPoint(text.substr(point + 1, anchor - point - 1), place.Point);
		}

		std::string BoundPort(Name kind, PortDirection direction, Name key, Name resource, size_t index) {
			if (key.IsValid()) return std::string(key.Text());
			if (kind == Name(COMPOSITE_KIND)) return std::string(resource.Text());
			const NodeKindSpec *spec = NodeCatalogue::Find(kind);
			const auto *port = spec == nullptr ? nullptr : spec->DeclaredPort(direction, index);
			return port == nullptr ? std::string() : port->Id;
		}
	}

	namespace {
		using engine::core::Name;
		using namespace engine::graph;
		namespace ang = engine::ang;
		using namespace render_pipeline;

		ang::NodeStatus StatusOf(const engine::render::RenderNodeRecord &record) {
			return record.Accepted ? ang::NodeStatus::Ran : ang::NodeStatus::Failed;
		}

		// The value a setting's text gives a param of this definition.
		ang::Value ParamValue(const ang::ParamDef &param, const std::string &text) {
			if (param.Widget == "toggle") return ang::Value(text == "true");
			if (param.Widget != "number") return ang::Value(text);
			double value = param.Default.AsNumber(0.0);
			double parsed = value;
			const auto read = engine::core::FromChars(text.data(), text.data() + text.size(), parsed);
			if (read.ec == std::errc{} && read.ptr == text.data() + text.size() && std::isfinite(parsed))
				value = parsed;
			if (param.Minimum < param.Maximum) value = std::clamp(value, param.Minimum, param.Maximum);
			return ang::Value(value);
		}

		// The distance between two columns of nodes the document never placed.
		constexpr float COLUMN = RENDER_PIPELINE_NODE_WIDTH + 80.0f;
		constexpr float ROW_GAP = 32.0f;

		// The height the canvas gives a node: its rows, and a square picture,
		// as tall as a shadow map's, when it writes an image.
		float NodeHeight(const ang::NodeDef *def) {
			const engine::angview::Theme theme = RenderPipelineTheme();
			const size_t rows = def == nullptr ? 1 : std::max(def->Inputs.size(), def->Outputs.size());
			float height = theme.HeaderHeight + theme.NodePadding * 2.0f +
						   theme.RowHeight * static_cast<float>(std::max<size_t>(rows, 1));
			const bool image =
				def != nullptr &&
				std::any_of(def->Outputs.begin(), def->Outputs.end(), [](const ang::PortDef &port) {
					return port.Type == RENDER_IMAGE_TYPE;
				});
			if (image) height += theme.NodeWidth - theme.NodePadding;
			return height;
		}

		// No wire says where an effect belongs, so one the author never moved stands
		// below the end of its layer it was put at.
		void PlaceEffectNodes(
			const PipelineDocument &document,
			const std::vector<AuthoredNode> &authored,
			const ang::Registry &types,
			std::span<const ang::NodeInstance> nodes,
			std::vector<engine::core::Vector2> &positions
		) {
			std::unordered_map<uint32_t, size_t> at;
			for (size_t index = 0; index < authored.size(); index++)
				at.emplace(authored[index].Name.Id(), index);
			for (const FrameLayer &layer : LayersOf(document))
				for (const EffectPlace &effect : layer.Effects) {
					const size_t own = at.at(effect.Node.Id());
					if (authored[own].Moved || layer.Nodes.empty()) continue;
					const bool first = effect.Point == LayerPoint::Start;
					const auto anchor = at.find(effect.Anchor.Id());
					float x = positions[at.at(layer.Nodes.front().Id())].X;
					for (const Name node : layer.Nodes) {
						const float held = positions[at.at(node.Id())].X;
						x = first ? std::min(x, held) : std::max(x, held);
					}
					if (anchor != at.end()) x = positions[anchor->second].X;
					float y = 0.0f;
					bool any = false;
					for (size_t index = 0; index < authored.size(); index++) {
						if (index == own || std::abs(positions[index].X - x) >= COLUMN) continue;
						const float under =
							positions[index].Y + NodeHeight(types.FindNode(nodes[index].Def).get()) + ROW_GAP;
						y = any ? std::max(y, under) : under;
						any = true;
					}
					positions[own] = {x, y};
				}
		}
	}

	engine::angview::Theme RenderPipelineTheme() {
		engine::angview::Theme theme = engine::angview::Theme::Dark();
		theme.NodeWidth = RENDER_PIPELINE_NODE_WIDTH;
		return theme;
	}

	const ang::Registry &RenderPipelineTypes() {
		return BuiltinRenderPipelineCatalogue().Types();
	}

	ang::Value RenderPipelineParam(const ang::NodeInstance &node, std::string_view key) {
		if (const auto held = node.Params.find(std::string(key)); held != node.Params.end()) {
			return held->second;
		}
		// Its other settings are its subgraph's parameters, which only the catalogue
		// that holds the subgraph knows.
		if (RenderCompositeGraph(node.Def).IsValid())
			return key == "enabled" ? ang::Value(true) : ang::Value();
		if (const auto def = RenderPipelineTypes().FindNode(node.Def)) {
			if (const ang::ParamDef *param = def->FindParam(key)) {
				return param->Default;
			}
		}
		return {};
	}

	std::string RenderPipelineLabel(const ang::NodeInstance &node) {
		if (node.Def == RENDER_INPUTS) return "Inputs";
		if (node.Def == RENDER_OUTPUTS) return "Outputs";
		if (std::string label = TextOf(node, RENDER_PIPELINE_LABEL); !label.empty()) return label;
		if (const Name graph = RenderCompositeGraph(node.Def); graph.IsValid()) {
			const std::string_view text = graph.Text();
			return std::string(text.substr(text.find_last_of("./") + 1));
		}
		return node.Def.starts_with(RENDER_PASS_PREFIX) ? node.Def.substr(RENDER_PASS_PREFIX.size())
														: node.Def;
	}

	std::string RenderPipelinePreviewPort(std::string_view def) {
		RegisterRenderNodeKinds();
		if (!def.starts_with(RENDER_PASS_PREFIX)) return {};
		const NodeKindSpec *spec = NodeCatalogue::Find(Name(def.substr(RENDER_PASS_PREFIX.size())));
		return spec == nullptr ? std::string() : RenderPipelinePreviewPort(spec->Outputs);
	}

	std::string RenderPipelinePreviewPort(std::span<const PortSpec> outputs) {
		for (const PortSpec &port : outputs)
			if (port.Kind == ResourceKind::Colour || port.Kind == ResourceKind::Depth ||
				port.Kind == ResourceKind::Texture || port.Kind == ResourceKind::Storage)
				return std::string(port.Name.Text());
		return {};
	}

	bool LoadRenderPipelineGraph(
		const PipelineDocument &document,
		ang::Graph &graph,
		std::string &error,
		const RenderPipelineCatalogue &catalogue
	) {
		graph = {};
		error.clear();

		const std::unordered_map<uint32_t, Edit> resources = ResourceEdits(document, catalogue.Library());
		std::unordered_map<uint32_t, std::string> comments;
		std::unordered_map<uint32_t, bool> muteStates;
		// Each pass belongs to the last group that names it; groups keep first-mention order.
		std::unordered_map<uint32_t, std::string> groupOf;
		std::vector<std::string> groupOrder;
		std::array<std::vector<RenderPipelineBoundaryPort>, 2> boundary;
		for (const Edit &edit : document.Edits()) {
			if (edit.Kind == EditKind::Comment) {
				comments[edit.Name.Id()] = edit.Value;
			} else if (edit.Kind == EditKind::Mute) {
				muteStates[edit.Name.Id()] = edit.Enabled;
			} else if (edit.Kind == EditKind::Group) {
				const std::string title(edit.Name.Text());
				if (std::find(groupOrder.begin(), groupOrder.end(), title) == groupOrder.end())
					groupOrder.push_back(title);
				groupOf[edit.Target.Id()] = title;
			} else if (edit.Kind == EditKind::Input || edit.Kind == EditKind::Output) {
				RenderPipelineBoundaryPort port{
					.Name = edit.Name, .Loaded = edit.Name, .Optional = edit.Optional
				};
				if (const auto found = resources.find(edit.Name.Id()); found != resources.end()) {
					port.Kind = found->second.Resource;
					port.Format = found->second.Format;
				}
				boundary[edit.Kind == EditKind::Input ? 0 : 1].push_back(port);
			}
		}

		// Writers by resource, in document order. A subgraph's inputs come first.
		struct Writer {
			std::string Node;
			std::string Port;
			size_t Order = 0;
		};
		std::unordered_map<uint32_t, std::vector<Writer>> writers;
		std::vector<ang::NodeInstance> nodes;
		std::vector<ang::Link> links;
		std::unordered_set<std::string> ids;
		std::unordered_set<uint32_t> closed;
		for (const FrameLayer &layer : LayersOf(document)) {
			if (!layer.Closed) continue;
			for (const Name node : layer.Nodes)
				closed.insert(node.Id());
			for (const EffectPlace &effect : layer.Effects)
				closed.insert(effect.Node.Id());
		}
		const auto add = [&](ang::NodeInstance node) {
			ids.insert(node.Id);
			nodes.push_back(std::move(node));
		};
		for (const RenderPipelineBoundaryPort &port : boundary[0])
			writers[port.Name.Id()].push_back({RENDER_INPUTS, std::string(port.Name.Text()), 0});

		const std::vector<AuthoredNode> authored = AuthoredNodes(document);
		for (size_t index = 0; index < authored.size(); index++) {
			const AuthoredNode &source = authored[index];
			const std::string name(source.Name.Text());
			ang::NodeInstance node{.Id = name};
			// A canvas reads `outer/inner` as an inner node's id.
			std::replace(node.Id.begin(), node.Id.end(), '/', '.');
			if (node.Id.empty()) node.Id = "node";
			for (size_t copy = 2; ids.contains(node.Id); copy++)
				node.Id = name + "#" + std::to_string(copy);

			node.Def = std::string(RENDER_PASS_PREFIX) + std::string(source.Kind.Text());
			if (source.Kind == Name(COMPOSITE_KIND)) {
				node.Def = RENDER_COMPOSITE_PREFIX;
				for (const NodeParameter &parameter : source.Parameters)
					if (parameter.Key == Name(COMPOSITE_GRAPH_SETTING))
						node.Def = std::string(RENDER_COMPOSITE_PREFIX) + parameter.Value;
			}
			const auto definition = catalogue.Types().FindNode(node.Def);
			if (definition != nullptr) node.Version = definition->Version;

			auto &params = node.Params;
			params[RENDER_PIPELINE_LABEL] = ang::Value(name);
			params[ORIGINAL_NAME] = ang::Value(name);
			if (source.Place) params[LAYER_PLACE] = ang::Value(PlaceText(*source.Place));
			node.Collapsed = closed.contains(source.Name.Id());
			params["enabled"] = ang::Value(source.Enabled);
			if (source.Kind != Name(COMPOSITE_KIND))
				params["scope"] = ang::Value(std::string(Describe(source.Scope)));
			if (const auto comment = comments.find(source.Name.Id()); comment != comments.end())
				params[AUTHORING_COMMENT] = ang::Value(comment->second);
			if (const auto mute = muteStates.find(source.Name.Id()); mute != muteStates.end())
				params[AUTHORING_MUTED] = ang::Value(mute->second);
			if (const auto group = groupOf.find(source.Name.Id()); group != groupOf.end())
				node.Group = group->second;
			for (const NodeParameter &parameter : source.Parameters) {
				const std::string key(parameter.Key.Text());
				if (source.Kind == Name(COMPOSITE_KIND) && key == COMPOSITE_GRAPH_SETTING) continue;
				const ang::ParamDef *declared = definition == nullptr ? nullptr : definition->FindParam(key);
				if (declared == nullptr)
					params[UNKNOWN_PARAMETER + key] = ang::Value(parameter.Value);
				else
					params[key] = ParamValue(*declared, parameter.Value);
			}

			for (size_t slot = 0; slot < source.Reads.size(); slot++) {
				const Binding &read = source.Reads[slot];
				const std::string port =
					BoundPort(source.Kind, PortDirection::Input, Name(read.Port), read.Resource, slot);
				params[NAMED_READ + port] = ang::Value(std::string(read.Resource.Text()));
			}
			for (size_t slot = 0; slot < source.Writes.size(); slot++) {
				const Binding &write = source.Writes[slot];
				const std::string port =
					BoundPort(source.Kind, PortDirection::Output, Name(write.Port), write.Resource, slot);
				params[WRITTEN_RESOURCE + port] = ang::Value(std::string(write.Resource.Text()));
				if (!write.Resource.IsValid()) continue;
				writers[write.Resource.Id()].push_back({node.Id, port, index + 1});
				const auto found = resources.find(write.Resource.Id());
				if (found == resources.end() || source.Kind == Name(COMPOSITE_KIND)) continue;
				const Edit &resource = found->second;
				params[ResourceParam(port, "lifetime")] = ang::Value(LifetimeOf(resource));
				params[ResourceParam(port, "resolution")] = ang::Value(ResolutionOf(resource));
				params[ResourceParam(port, "width")] =
					ang::Value(static_cast<double>(resource.Width > 0 ? resource.Width : 1920));
				params[ResourceParam(port, "height")] =
					ang::Value(static_cast<double>(resource.Height > 0 ? resource.Height : 1080));
			}
			add(std::move(node));
		}

		for (size_t side = 0; side < boundary.size(); side++) {
			if (!IsSubgraph(document)) break;
			const char *id = side == 0 ? RENDER_INPUTS : RENDER_OUTPUTS;
			add(
				{.Id = id,
				 .Def = id,
				 .Params = {{RENDER_BOUNDARY_PARAM, RenderBoundaryValue(boundary[side])}}}
			);
		}

		for (const Edit &edit : document.Edits()) {
			if (edit.Kind != EditKind::Preview) continue;
			const auto found = writers.find(edit.Target.Id());
			if (found == writers.end()) continue;
			const Writer &writer = found->second.front();
			for (ang::NodeInstance &node : nodes)
				if (node.Id == writer.Node && !IsRenderBoundary(node.Def)) {
					node.Params[AUTHORING_PREVIEW] = ang::Value(true);
					node.Params[AUTHORING_PREVIEW_PORT] = ang::Value(writer.Port);
				}
		}

		std::vector<ang::Group> groups;
		for (const std::string &title : groupOrder)
			if (std::any_of(nodes.begin(), nodes.end(), [&](const auto &node) {
					return node.Group == title;
				}))
				groups.push_back({.Id = title, .Label = title});

		const ang::EditResult placed = graph.Load(nodes, {}, groups);
		if (!placed.Ok) {
			error = placed.Error;
			graph = {};
			return false;
		}

		// A canvas draws a read as a link from the last write before it. One it cannot
		// draw stays a name on the node, so nothing the document says is lost.
		RenderPipelineCatalogue shown = catalogue;
		shown.ShowBoundary(graph);
		const auto connect = [&](const Name resource, size_t order, size_t to, const std::string &port) {
			const auto found = writers.find(resource.Id());
			if (found == writers.end()) return;
			const Writer *producer = nullptr;
			for (const Writer &candidate : found->second)
				if (candidate.Order < order) producer = &candidate;
			if (producer == nullptr && found->second.size() == 1) producer = &found->second.front();
			if (producer == nullptr) return;
			const ang::Link link{producer->Node, producer->Port, nodes[to].Id, port};
			if (!ang::CheckNewLink(graph, shown.Types(), link).Ok) return;
			graph.Apply(ang::edit::AddLink{link});
			graph.Apply(ang::edit::SetParam{nodes[to].Id, NAMED_READ + port, {}});
		};
		for (size_t index = 0; index < authored.size(); index++)
			for (size_t slot = 0; slot < authored[index].Reads.size(); slot++) {
				const Binding &read = authored[index].Reads[slot];
				connect(
					read.Resource,
					index + 1,
					index,
					BoundPort(
						authored[index].Kind, PortDirection::Input, Name(read.Port), read.Resource, slot
					)
				);
			}
		for (const RenderPipelineBoundaryPort &port : boundary[1])
			connect(port.Name, authored.size() + 1, nodes.size() - 1, std::string(port.Name.Text()));

		const std::vector<engine::core::Vector2> arranged =
			engine::angview::ArrangeByDepth(graph.Nodes(), graph.Links(), COLUMN, [&](const auto &node) {
				return NodeHeight(shown.Types().FindNode(node.Def).get());
			});
		std::vector<engine::core::Vector2> positions = arranged;
		float left = 0.0f;
		float right = 0.0f;
		bool anyMoved = false;
		for (size_t index = 0; index < authored.size(); index++) {
			if (authored[index].Moved) positions[index] = {authored[index].X, authored[index].Y};
			anyMoved = anyMoved || authored[index].Moved;
			left = index == 0 ? positions[index].X : std::min(left, positions[index].X);
			right = index == 0 ? positions[index].X : std::max(right, positions[index].X);
		}
		PlaceEffectNodes(document, authored, shown.Types(), graph.Nodes(), positions);
		// The boundary has no place of its own in a document, so it stands at the two
		// ends of what the author laid out.
		if (anyMoved && nodes.size() == authored.size() + 2) {
			positions[authored.size()].X = left - COLUMN;
			positions[authored.size() + 1].X = right + COLUMN;
		}
		for (size_t index = 0; index < nodes.size(); index++)
			graph.Apply(ang::edit::MoveNode{nodes[index].Id, positions[index]});
		return true;
	}

	void RenderPipelineFeedback(
		const ang::Graph &graph,
		const RenderPipelineTrace &trace,
		const PipelineProfile &profile,
		std::span<const engine::render::RenderNodeRecord> records,
		ang::Plan &plan,
		ang::RunReport &report,
		ang::RunTimeline &timeline
	) {
		plan = {};
		report = {};
		// Frame node name to its place in the plan.
		std::unordered_map<uint32_t, uint32_t> planAt;
		const auto add = [&](std::string id, const Node *pass, NodeId nodeId) {
			ang::PlannedNode planned;
			planned.Id = std::move(id);
			ang::NodeReport entry;
			if (pass != nullptr) {
				planAt.emplace(pass->Name.Id(), static_cast<uint32_t>(plan.Nodes.size()));
				for (const ResourceId written : pass->Writes)
					for (const ProfileResource &resource : profile.Resources)
						if (resource.Id == written) entry.Bytes += static_cast<size_t>(resource.Bytes);
				for (const engine::render::RenderNodeRecord &record : records) {
					if (record.Name != pass->Name) continue;
					// Per-view nodes add up; a refusal outranks a pass that ran.
					if (entry.Status != ang::NodeStatus::Failed) entry.Status = StatusOf(record);
					entry.Milliseconds += record.CpuMilliseconds;
				}
			}
			for (const ProfilePass &measured : profile.Passes) {
				if (pass == nullptr || measured.Node != nodeId) continue;
				const double microseconds = measured.Elapsed > 0.0 ? measured.Elapsed : measured.Wall;
				if (microseconds > 0.0) {
					if (entry.Status == ang::NodeStatus::Idle) entry.Status = ang::NodeStatus::Ran;
					entry.Milliseconds = microseconds / 1000.0;
				}
			}
			plan.Nodes.push_back(std::move(planned));
			report.Nodes.push_back(std::move(entry));
		};
		for (const ang::NodeInstance &node : graph.Nodes()) {
			const auto found = trace.Nodes.find(node.Id);
			if (found == trace.Nodes.end() || found->second.empty()) {
				add(node.Id, nullptr, {});
				continue;
			}
			const bool composite = RenderCompositeGraph(node.Def).IsValid();
			for (const NodeId id : found->second) {
				const Node *pass = trace.Graph.Find(id);
				std::string planned = node.Id;
				if (composite) {
					// The view sums `outer/inner` into `outer`.
					std::string inner(pass->Name.Text());
					std::replace(inner.begin(), inner.end(), '/', '.');
					planned += "/" + inner;
				}
				add(std::move(planned), pass, id);
			}
		}
		plan.Reindex();
		for (const engine::render::RenderNodeRecord &record : records)
			report.Milliseconds =
				std::max(report.Milliseconds, record.BeginMilliseconds + record.CpuMilliseconds);
		timeline = ang::RunTimeline(1);
		if (!records.empty()) {
			ang::TimelineRun frame{.RunNumber = 1, .Milliseconds = report.Milliseconds};
			for (const engine::render::RenderNodeRecord &record : records) {
				// A subgraph's canvas shows its own part of the frame.
				const auto at = planAt.find(record.Name.Id());
				if (at == planAt.end()) continue;
				const auto begin = static_cast<int64_t>(record.BeginMilliseconds * 1.0e6);
				frame.Samples.push_back(
					{.Node = at->second,
					 .BeginNanoseconds = begin,
					 .EndNanoseconds = begin + static_cast<int64_t>(record.CpuMilliseconds * 1.0e6),
					 .Outcome = StatusOf(record)}
				);
			}
			timeline.Push(std::move(frame));
		}
	}

	std::vector<RenderPipelinePassGroup>
	GroupRenderPasses(const RenderPipelineTrace &trace, const PipelineProfile &profile) {
		std::vector<RenderPipelinePassGroup> groups;
		for (size_t index = 0; index < profile.Passes.size(); index++) {
			const ProfilePass &pass = profile.Passes[index];
			Name composite;
			if (const auto source = trace.Sources.find(pass.Name.Id()); source != trace.Sources.end()) {
				const std::string_view text = source->second.Composite.Text();
				composite = Name(text.substr(0, text.find('/')));
			}
			auto group = std::find_if(groups.begin(), groups.end(), [&](const RenderPipelinePassGroup &held) {
				return composite.IsValid() && held.Composite == composite;
			});
			if (group == groups.end()) group = groups.insert(group, {.Composite = composite, .Passes = {}});
			group->Elapsed += pass.Elapsed;
			group->Wall += pass.Wall;
			group->Passes.push_back(index);
		}
		return groups;
	}
}
