#include <engine/graph/FrameLayers.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/RenderGraph.hpp>
#include <engine/render/presentation/UpscaledFrame.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		scene::Upscaler NextBest(scene::Upscaler upscaler) {
			switch (upscaler) {
			case scene::Upscaler::DLSS:
				return scene::Upscaler::FSR2;
			case scene::Upscaler::FSR1:
			case scene::Upscaler::FSR2:
			case scene::Upscaler::Neural:
				return scene::Upscaler::Temporal;
			case scene::Upscaler::Default:
			case scene::Upscaler::None:
			case scene::Upscaler::Temporal:
				break;
			}
			return scene::Upscaler::None;
		}

		using graph::Edit;
		using graph::EditKind;

		// One node of the flat frame with what it reads and writes, by port.
		struct FlatNode {
			core::Name Name, Kind;
			// The node or composite of the document it came out of.
			core::Name Root;
			std::vector<std::pair<core::Name, core::Name>> Reads, Writes;
			bool Enabled = true;

			core::Name At(const char *port, bool written = false) const {
				for (const auto &[name, resource] : written ? Writes : Reads)
					if (name == core::Name(port)) return resource;
				return {};
			}
		};

		std::vector<FlatNode>
		FlatNodes(const graph::PipelineDocument &document, const graph::PipelineExpansion &expansion) {
			std::unordered_set<uint32_t> roots;
			for (const Edit &edit : document.Edits())
				if (edit.Kind == EditKind::AddNode) roots.insert(edit.Name.Id());
			std::vector<FlatNode> nodes;
			for (const Edit &edit : expansion.Flat.Edits()) {
				if (edit.Kind == EditKind::AddNode) {
					FlatNode &node = nodes.emplace_back();
					node.Name = node.Root = edit.Name;
					node.Kind = edit.NodeKind;
					// `outer/inner`, and a composite may have a `/` in its own name.
					std::string path(expansion.CompositeOf(edit.Name).Text());
					while (!path.empty()) {
						node.Root = core::Name(path);
						const size_t cut = path.rfind('/');
						if (roots.contains(node.Root.Id()) || cut == std::string::npos) break;
						path.resize(cut);
					}
				} else if (nodes.empty()) {
					continue;
				} else if (edit.Kind == EditKind::Reads && edit.Target.IsValid()) {
					nodes.back().Reads.emplace_back(edit.Key, edit.Target);
				} else if (edit.Kind == EditKind::Writes && edit.Target.IsValid()) {
					nodes.back().Writes.emplace_back(edit.Key, edit.Target);
				} else if (edit.Kind == EditKind::Enable) {
					for (FlatNode &node : nodes)
						if (node.Name == edit.Name) node.Enabled = edit.Enabled;
				}
			}
			return nodes;
		}

		// What a camera's lens and film do to finished light. They come after an upscaler.
		bool OfTheLens(core::Name kind) {
			static const std::array KINDS{
				core::Name("shader-lenses"),
				core::Name("dof"),
				core::Name("god-rays"),
				core::Name("bloom"),
				core::Name("exposure-grade"),
				core::Name("tonemap"),
			};
			return std::ranges::find(KINDS, kind) != KINDS.end();
		}

		bool IsPicturePort(core::Name port) {
			static const std::array PORTS{core::Name("colour"), core::Name("source")};
			return std::ranges::find(PORTS, port) != PORTS.end();
		}

		// A node or composite of the document itself, in order.
		struct Root {
			core::Name Name;
			size_t Line = 0;
			bool Composite = false;
			// Whether all it holds is of the lens.
			bool Lens = false;
			core::Name Picture;
			std::vector<core::Name> Writes;
		};

		std::vector<Root>
		RootsOf(const graph::PipelineDocument &document, const std::vector<FlatNode> &nodes) {
			std::vector<Root> roots;
			const auto edits = document.Edits();
			for (size_t line = 0; line < edits.size(); ++line) {
				const Edit &edit = edits[line];
				if (edit.Kind == EditKind::AddNode) {
					Root &root = roots.emplace_back();
					root.Name = edit.Name;
					root.Line = line;
					root.Composite = edit.NodeKind == core::Name(graph::COMPOSITE_KIND);
					bool any = false, all = true;
					for (const FlatNode &node : nodes)
						if (node.Root == edit.Name) {
							any = true;
							all = all && OfTheLens(node.Kind);
						}
					root.Lens = any && all;
				} else if (roots.empty() || !edit.Target.IsValid()) {
					continue;
				} else if (edit.Kind == EditKind::Reads) {
					// A line of a composite without a port means the one of the resource's name.
					const core::Name port =
						edit.Key.IsValid() || !roots.back().Composite ? edit.Key : edit.Target;
					if (!roots.back().Picture.IsValid() && IsPicturePort(port))
						roots.back().Picture = edit.Target;
				} else if (edit.Kind == EditKind::Writes) {
					roots.back().Writes.push_back(edit.Target);
				}
			}
			return roots;
		}
	}

	UpscaledSize UpscaledSizeOf(uint32_t outputWidth, uint32_t outputHeight, uint32_t lines) {
		if (lines == 0 || lines == outputHeight || outputWidth == 0 || outputHeight == 0)
			return {outputWidth, outputHeight};
		// The filter that fits the picture reads as many pixels each way.
		constexpr double MOST_TIMES = 8.0;
		const double longest = std::max(outputWidth, outputHeight);
		const double times = std::min(
			{double(lines) / outputHeight, MOST_TIMES, graph::RenderGraph::MAXIMUM_IMAGE_EXTENT / longest}
		);
		const auto sized = [&](uint32_t side) {
			return std::max(1u, static_cast<uint32_t>(std::lround(side * times)));
		};
		return {sized(outputWidth), sized(outputHeight)};
	}

	UpscaleMethod MethodOf(scene::Upscaler upscaler) {
		switch (upscaler) {
		case scene::Upscaler::Default:
		case scene::Upscaler::None:
			return UpscaleMethod::None;
		case scene::Upscaler::Temporal:
			return UpscaleMethod::Temporal;
		case scene::Upscaler::FSR1:
			return UpscaleMethod::Fsr1;
		case scene::Upscaler::FSR2:
			return UpscaleMethod::Fsr2;
		case scene::Upscaler::Neural:
			return UpscaleMethod::Neural;
		case scene::Upscaler::DLSS:
			return UpscaleMethod::Dlss;
		}
		return UpscaleMethod::None;
	}

	UpscaleAnswer UpscaleHere(const Renderer &renderer, const scene::UpscaleOptions &wanted) {
		UpscaleAnswer answer{scene::ClampedUpscaleOptions(wanted), {}};
		// The drawn size the asker had in mind outlives the change of upscaler.
		if (answer.Options.Method != scene::Upscaler::Default)
			answer.Options.RenderScale =
				scene::FittedRenderScale(answer.Options.Method, answer.Options.RenderScale);
		while (answer.Options.Method > scene::Upscaler::None) {
			const auto capability = UpscalerCapabilityOf(renderer, MethodOf(answer.Options.Method));
			if (capability.Available) break;
			const scene::Upscaler next = NextBest(answer.Options.Method);
			if (answer.Reason.empty())
				answer.Reason =
					std::format("no {}: {}", scene::NameOf(answer.Options.Method), capability.Reason);
			answer.Options.Method = next;
		}
		answer.Options = scene::FittedUpscaleOptions(answer.Options);
		return answer;
	}

	std::optional<graph::PipelineDocument> UpscaledDocument(
		const graph::PipelineDocument &document,
		const scene::UpscaleOptions &options,
		std::string &why,
		const graph::PipelineSet *library
	) {
		graph::RegisterRenderNodeKinds();
		if (graph::IsSubgraph(document)) {
			why = "it is a part of a frame and not one";
			return std::nullopt;
		}
		graph::PipelineExpansion expansion;
		graph::PipelineDocumentError refused;
		if (graph::ExpandDocument(document, library, expansion, refused) !=
			graph::PipelineDocumentStatus::Ok) {
			why = refused.Reason;
			return std::nullopt;
		}
		const std::vector<FlatNode> nodes = FlatNodes(document, expansion);
		const UpscaleMethod method = MethodOf(options.Method);
		const auto last = [&](const auto &fits) -> const FlatNode * {
			const FlatNode *found = nullptr;
			for (const FlatNode &node : nodes)
				if (node.Enabled && fits(node)) found = &node;
			return found;
		};
		const auto lastOf = [&](const char *kind) {
			return last([name = core::Name(kind)](const FlatNode &node) { return node.Kind == name; });
		};
		const auto settle = [&](graph::PipelineDocument &into, core::Name node) {
			for (auto &[key, value] :
				 {std::pair<const char *, std::string>{"method", Describe(method)},
				  {"scale", std::format("{}", options.RenderScale)},
				  {"sharpness", std::format("{}", options.Sharpness)}})
				into.Record({.Kind = EditKind::Set, .Name = node, .Key = core::Name(key), .Value = value});
		};

		// The one that draws, or else one that was switched off.
		const FlatNode *own = lastOf("upscale");
		if (own == nullptr)
			for (const FlatNode &node : nodes)
				if (node.Kind == core::Name("upscale")) own = &node;
		if (own != nullptr) {
			graph::PipelineDocument set = document;
			if (!own->Enabled) set.Record({.Kind = EditKind::Enable, .Name = own->Name, .Enabled = true});
			// The last line about a setting holds, also for a node inside a composite.
			settle(set, own->Name);
			return set;
		}
		if (method == UpscaleMethod::None && options.TargetLines == 0) return document;

		// Back from the tone map to the light before the first thing a lens does to it.
		const std::vector<Root> roots = RootsOf(document, nodes);
		const FlatNode *film = lastOf("tonemap");
		if (film == nullptr) {
			why = "it has no tone map, so nothing says where its light is finished";
			return std::nullopt;
		}
		size_t first = 0;
		while (first < roots.size() && roots[first].Name != film->Root)
			++first;
		if (first == roots.size() || !roots[first].Lens || !roots[first].Picture.IsValid()) {
			why = std::format("its light is finished inside '{}'", film->Root.Text());
			return std::nullopt;
		}
		core::Name light = roots[first].Picture;
		for (size_t index = first; index-- > 0;) {
			if (std::ranges::find(roots[index].Writes, light) == roots[index].Writes.end()) {
				// Bloom reads the light and stands before what adds it.
				if (roots[index].Lens && roots[index].Picture == light) first = index;
				continue;
			}
			if (!roots[index].Lens || !roots[index].Picture.IsValid()) break;
			first = index;
			light = roots[index].Picture;
		}

		std::unordered_set<uint32_t> taken;
		for (const graph::PipelineDocument *edits :
			 std::array<const graph::PipelineDocument *, 2>{&document, &expansion.Flat})
			for (const Edit &edit : edits->Edits())
				if (edit.Kind == EditKind::AddNode || edit.Kind == EditKind::AddResource ||
					edit.Kind == EditKind::Writes || edit.Kind == EditKind::Layer) {
					taken.insert(edit.Name.Id());
					taken.insert(edit.Target.Id());
				}
		const auto free = [&](const char *wanted) {
			std::string name = wanted;
			while (taken.contains(core::Name(name).Id()))
				name = "player-" + name;
			taken.insert(core::Name(name).Id());
			return core::Name(name);
		};
		std::vector<Edit> added;
		const auto node = [&](core::Name name, const char *kind) {
			added.push_back({.Kind = EditKind::AddNode, .Name = name, .NodeKind = core::Name(kind)});
		};
		const auto row = [&](EditKind side, core::Name resource, const char *port) {
			if (resource.IsValid())
				added.push_back({.Kind = side, .Target = resource, .Key = core::Name(port)});
		};
		core::Name depth, velocity, mark, before, glass;
		if (IsTemporal(method)) {
			// The last pass over the solid scene knows its depth and what stands in it.
			const FlatNode *scene = last([](const FlatNode &candidate) {
				return candidate.At("depth").IsValid() && candidate.At("entities").IsValid() &&
					   candidate.At("instances").IsValid();
			});
			if (scene == nullptr) {
				why = std::format(
					"{} follows what moves, and no pass of this frame draws things over a depth image",
					scene::NameOf(options.Method)
				);
				return std::nullopt;
			}
			depth = scene->At("depth");
			// A view compares its rows with the frame before once.
			if (const FlatNode *moving = lastOf("velocity")) {
				velocity = moving->At("velocity", true);
			} else {
				velocity = free("velocity");
				node(velocity, "velocity");
				row(EditKind::Reads, depth, "depth");
				row(EditKind::Reads, scene->At("entities"), "entities");
				row(EditKind::Reads, scene->At("instances"), "instances");
				row(EditKind::Writes, velocity, "velocity");
			}
			const FlatNode *water = lastOf("water-surface");
			const FlatNode *clear = lastOf("transparent");
			if (const FlatNode *marked = lastOf("water-motion")) {
				mark = marked->At("mark", true);
			} else if (water != nullptr && water->At("linear-depth", true).IsValid()) {
				mark = free("water-mark");
				node(free("water-motion"), "water-motion");
				row(EditKind::Reads, water->At("linear-depth", true), "linear-depth");
				row(EditKind::Reads, velocity, "velocity");
				row(EditKind::Writes, mark, "mark");
				row(EditKind::Writes, velocity, "velocity");
			}
			// The scene before anything clear went over it, where that is an image of its own.
			if (clear != nullptr)
				for (const Root &root : roots)
					if (root.Name == clear->Root && root.Picture != light &&
						std::ranges::find(root.Writes, root.Picture) == root.Writes.end())
						before = root.Picture;
			for (const char *rays : {"ray-trace", "path-trace"})
				if (const FlatNode *traced = lastOf(rays)) glass = traced->At("glass", true);
		}
		const core::Name upscaled = free("upscaled"), upscaler = free("upscale");
		node(upscaler, "upscale");
		row(EditKind::Reads, light, "source");
		row(EditKind::Reads, depth, "depth");
		row(EditKind::Reads, velocity, "velocity");
		row(EditKind::Reads, before, "opaque");
		row(EditKind::Reads, mark, "mark");
		row(EditKind::Reads, glass, "glass");
		row(EditKind::Writes, upscaled, "colour");

		// A layer that opens with what comes next keeps what it held, and the upscaler gets one.
		const auto edits = document.Edits();
		size_t at = roots[first].Line;
		if (at > 0 && edits[at - 1].Kind == EditKind::Layer && edits[at - 1].Key == light) {
			--at;
			added.insert(
				added.begin(),
				Edit{.Kind = EditKind::Layer, .Name = free("upscaling"), .Target = upscaled, .Key = light}
			);
		}
		graph::PipelineDocument made;
		bool composite = false;
		for (size_t line = 0; line < edits.size(); ++line) {
			if (line == at)
				for (Edit &edit : added)
					made.Record(std::move(edit));
			Edit edit = edits[line];
			if (edit.Kind == EditKind::AddNode)
				composite = edit.NodeKind == core::Name(graph::COMPOSITE_KIND);
			const bool rows = edit.Kind == EditKind::Reads || edit.Kind == EditKind::Writes;
			if (line >= at && (rows || edit.Kind == EditKind::Layer)) {
				if (edit.Target == light) {
					if (rows && composite && !edit.Key.IsValid()) edit.Key = light;
					edit.Target = upscaled;
				}
				if (edit.Kind == EditKind::Layer && edit.Key == light) edit.Key = upscaled;
			}
			made.Record(std::move(edit));
		}
		settle(made, upscaler);
		return made;
	}
}
