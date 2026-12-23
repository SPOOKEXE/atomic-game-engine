// Gives a saved document of version 3 or older the nodes whose passes other
// nodes used to run inside themselves, so it draws the frame it was saved with,
// and the terrain and foliage passes the default frame has gained since.

#include "PipelineInternal.hpp"

#include <engine/graph/PipelineCatalogue.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace engine::graph {

	namespace {
		// One `node` edit and the port lines that follow it.
		struct SavedNode {
			core::Name Name;
			core::Name Kind;
			NodeScope Scope = NodeScope::View;
			// Where its `node` line is, and one past its last port line.
			size_t First = 0;
			size_t End = 0;
			std::vector<size_t> Reads;
			std::vector<size_t> Writes;
		};

		// The edits of a document with the nodes an upgrade adds to it.
		class Upgrade {
		  public:
			explicit Upgrade(const PipelineDocument &document)
				: Edits(document.Edits().begin(), document.Edits().end()), Added(Edits.size() + 1) {
				for (size_t at = 0; at < Edits.size(); ++at) {
					const Edit &edit = Edits[at];
					if (edit.Kind == EditKind::AddResource) Resources.insert(edit.Name.Id());
					if (edit.Kind == EditKind::AddNode) {
						Names.insert(edit.Name.Id());
						Nodes.push_back({
							.Name = edit.Name,
							.Kind = edit.NodeKind,
							.Scope = edit.Scope,
							.First = at,
							.End = at + 1,
							.Reads = {},
							.Writes = {},
						});
					}
					if (edit.Kind != EditKind::Reads && edit.Kind != EditKind::Writes) continue;
					Resources.insert(edit.Target.Id());
					if (Nodes.empty()) continue;
					SavedNode &node = Nodes.back();
					(edit.Kind == EditKind::Reads ? node.Reads : node.Writes).push_back(at);
					node.End = at + 1;
				}
			}

			std::vector<SavedNode> NodesOf(std::string_view kind) const {
				std::vector<SavedNode> found;
				for (const SavedNode &node : Nodes)
					if (node.Kind == core::Name(kind)) found.push_back(node);
				return found;
			}

			// The edit that binds a port, whether its line names the port or takes
			// it by position. Null when the port is not bound.
			Edit *Port(const SavedNode &node, EditKind direction, std::string_view port) {
				const std::vector<size_t> &lines = direction == EditKind::Reads ? node.Reads : node.Writes;
				const NodeKindSpec *spec = FindNodeKind(node.Kind);
				for (size_t position = 0; position < lines.size(); ++position) {
					Edit &edit = Edits[lines[position]];
					if (edit.Key == core::Name(port)) return &edit;
					if (edit.Key.IsValid() || spec == nullptr) continue;
					const std::vector<PortSpec> &ports =
						direction == EditKind::Reads ? spec->Inputs : spec->Outputs;
					if (position < ports.size() && ports[position].Name == core::Name(port)) return &edit;
				}
				return nullptr;
			}

			// A resource of its own that is declared the way `like` is.
			core::Name ResourceLike(core::Name like, std::string_view wanted) {
				const core::Name name = Unused(Resources, wanted);
				for (size_t at = 0; at < Edits.size(); ++at) {
					if (Edits[at].Kind != EditKind::AddResource || Edits[at].Name != like) continue;
					Edit copy = Edits[at];
					copy.Name = name;
					Added[at].push_back(std::move(copy));
				}
				return name;
			}

			// Adds a node beside a saved one, in its scope, and off when that is off.
			//
			// @param at  `owner.First` to stand before it or `owner.End` after it.
			void Insert(
				size_t at,
				const SavedNode &owner,
				std::string_view name,
				std::string_view kind,
				std::vector<Edit> lines
			) {
				std::vector<Edit> &into = Added[at];
				const core::Name made = Unused(Names, name);
				into.push_back({
					.Kind = EditKind::AddNode,
					.Name = made,
					.NodeKind = core::Name(kind),
					.Scope = owner.Scope,
				});
				for (Edit &line : lines)
					into.push_back(std::move(line));
				bool enabled = true;
				for (const Edit &edit : Edits)
					if (edit.Kind == EditKind::Enable && edit.Name == owner.Name) enabled = edit.Enabled;
				if (!enabled) into.push_back({.Kind = EditKind::Enable, .Name = made, .Enabled = false});
			}

			// Adds a port line after the ones a node already has.
			void Bind(const SavedNode &node, Edit line) {
				Added[node.End].push_back(std::move(line));
			}

			// Declares a resource at the top of the document.
			void Declare(Edit resource) {
				Added.front().push_back(std::move(resource));
			}

			core::Name UnusedResource(std::string_view wanted) {
				return Unused(Resources, wanted);
			}

			PipelineDocument Finish() const {
				PipelineDocument document;
				for (size_t at = 0; at < Added.size(); ++at) {
					for (const Edit &edit : Added[at])
						document.Record(edit);
					if (at < Edits.size()) document.Record(Edits[at]);
				}
				return document;
			}

		  private:
			static core::Name Unused(std::unordered_set<uint32_t> &taken, std::string_view wanted) {
				core::Name name(wanted);
				for (size_t number = 2; !taken.insert(name.Id()).second; ++number)
					name = core::Name(std::string(wanted) + "-" + std::to_string(number));
				return name;
			}

			std::vector<Edit> Edits;
			// What goes in before each edit, and after the last one.
			std::vector<std::vector<Edit>> Added;
			std::vector<SavedNode> Nodes;
			std::unordered_set<uint32_t> Names;
			std::unordered_set<uint32_t> Resources;
		};

		Edit Reads(core::Name resource, std::string_view port) {
			return {.Kind = EditKind::Reads, .Target = resource, .Key = core::Name(port)};
		}

		Edit Writes(core::Name resource, std::string_view port) {
			return {.Kind = EditKind::Writes, .Target = resource, .Key = core::Name(port)};
		}

		// The first pass that sampled the shadows of local lights drew them. Version 3
		// clouds took no local light, so their node is wired here as well.
		void SplitLocalShadows(Upgrade &upgrade) {
			std::vector<SavedNode> readers;
			for (const char *kind :
				 {"surface-capture", "fog", "transparent", "transparent-layer", "weather-integrate"})
				for (const SavedNode &node : upgrade.NodesOf(kind))
					readers.push_back(node);
			const std::vector<SavedNode> worlds = upgrade.NodesOf("world");
			const std::vector<SavedNode> uploads = upgrade.NodesOf("delta-upload");
			if (readers.empty() || uploads.empty()) return;
			const SavedNode first =
				*std::min_element(readers.begin(), readers.end(), [](const SavedNode &a, const SavedNode &b) {
					return a.First < b.First;
				});
			const Edit *instances = upgrade.Port(uploads.front(), EditKind::Writes, "instances");
			// Casters that are not uploaded yet cannot be drawn.
			if (instances == nullptr || uploads.front().First > first.First) return;
			const core::Name atlas = upgrade.UnusedResource("local-shadows");
			upgrade.Declare({
				.Kind = EditKind::AddResource,
				.Name = atlas,
				.Resource = ResourceKind::Depth,
				.Format = ResourceFormat::D32F,
				.External = true,
			});
			std::vector<Edit> lines;
			const Edit *casters =
				worlds.empty() ? nullptr : upgrade.Port(worlds.front(), EditKind::Writes, "entities");
			if (casters != nullptr) lines.push_back(Reads(casters->Target, "entities"));
			lines.push_back(Reads(instances->Target, "instances"));
			lines.push_back(Writes(atlas, "atlas"));
			upgrade.Insert(first.First, uploads.front(), "local-shadows", "local-shadows", std::move(lines));
			for (const SavedNode &reader : readers)
				upgrade.Bind(reader, Reads(atlas, "local-shadows"));
		}

		// `transparent` drew the highlights over what it had blended.
		void SplitHighlights(Upgrade &upgrade) {
			for (const SavedNode &blended : upgrade.NodesOf("transparent")) {
				const Edit *colour = upgrade.Port(blended, EditKind::Writes, "colour");
				const Edit *depth = upgrade.Port(blended, EditKind::Reads, "depth");
				if (colour == nullptr || depth == nullptr) continue;
				std::vector<Edit> lines{Reads(colour->Target, "colour"), Reads(depth->Target, "depth")};
				for (const char *port : {"entities", "instances"})
					if (const Edit *draws = upgrade.Port(blended, EditKind::Reads, port))
						lines.push_back(Reads(draws->Target, port));
				lines.push_back(Writes(colour->Target, "colour"));
				upgrade.Insert(blended.End, blended, "highlights", "highlights", std::move(lines));
			}
		}

		// `deferred-lighting` added the reflections to what it had lit.
		void SplitReflections(Upgrade &upgrade) {
			for (const SavedNode &lighting : upgrade.NodesOf("deferred-lighting")) {
				const Edit *colour = upgrade.Port(lighting, EditKind::Writes, "colour");
				if (colour == nullptr) continue;
				std::vector<Edit> lines{Reads(colour->Target, "colour")};
				for (const char *port : {"depth", "normal", "material", "albedo"})
					if (const Edit *surface = upgrade.Port(lighting, EditKind::Reads, port))
						lines.push_back(Reads(surface->Target, port));
				const auto world = [&](const char *kind, const char *output, const char *port) {
					for (const SavedNode &node : upgrade.NodesOf(kind))
						if (const Edit *made = upgrade.Port(node, EditKind::Writes, output))
							lines.push_back(Reads(made->Target, port));
				};
				world("clouds-compute", "clouds", "environment");
				world("rain-exposure", "rain", "rain");
				lines.push_back(Writes(colour->Target, "colour"));
				upgrade.Insert(
					lighting.End,
					lighting,
					"screen-space-reflections",
					"screen-space-reflections",
					std::move(lines)
				);
			}
		}

		// `deferred-lighting` and `transparent` ran the passes scripts add at their
		// stage. Both read the surface planes the lighting was given.
		void SplitAuthoredPasses(Upgrade &upgrade) {
			const std::vector<SavedNode> lighting = upgrade.NodesOf("deferred-lighting");
			const std::vector<SavedNode> blended = upgrade.NodesOf("transparent");
			if (lighting.empty()) return;
			const auto split = [&](const SavedNode &node, const char *stage) {
				const Edit *colour = upgrade.Port(node, EditKind::Writes, "colour");
				if (colour == nullptr) return;
				std::vector<Edit> lines{Reads(colour->Target, "colour")};
				for (const char *port : {"depth", "normal", "albedo", "emissive"})
					if (const Edit *surface = upgrade.Port(lighting.front(), EditKind::Reads, port))
						lines.push_back(Reads(surface->Target, port));
				lines.push_back(Writes(colour->Target, "colour"));
				lines.push_back({.Kind = EditKind::Set, .Key = core::Name("stage"), .Value = stage});
				upgrade.Insert(
					node.End, node, std::string(stage) + "-passes", "authored-passes", std::move(lines)
				);
			};
			for (const SavedNode &node : lighting)
				split(node, "lighting");
			for (const SavedNode &node : blended)
				split(node, "transparent");
		}

		// The default frame draws the ground, foliage, impostors and mesh particles into the surface planes
		// straight after the geometry pass, and a saved copy of an older one gains
		// those passes with it.
		void AddSurfacePasses(Upgrade &upgrade) {
			for (const SavedNode &geometry : upgrade.NodesOf("gbuffer")) {
				std::vector<Edit> lines;
				std::vector<Edit> written;
				bool whole = true;
				for (const char *port : {"albedo", "normal", "material", "emissive", "depth"})
					if (const Edit *plane = upgrade.Port(geometry, EditKind::Writes, port))
						lines.push_back(Reads(plane->Target, port));
					else
						whole = false;
				if (!whole) continue;
				for (const char *port : {"mesh-uv", "object-ids", "semantic-ids", "part-ids"})
					if (const Edit *plane = upgrade.Port(geometry, EditKind::Writes, port))
						lines.push_back(Reads(plane->Target, port));
				for (const char *port :
					 {"albedo",
					  "normal",
					  "material",
					  "emissive",
					  "mesh-uv",
					  "object-ids",
					  "semantic-ids",
					  "part-ids",
					  "depth"})
					if (const Edit *plane = upgrade.Port(geometry, EditKind::Writes, port))
						written.push_back(Writes(plane->Target, port));
				lines.insert(lines.end(), written.begin(), written.end());
				upgrade.Insert(geometry.End, geometry, "terrain", "terrain", lines);
				upgrade.Insert(geometry.End, geometry, "foliage", "foliage", lines);
				upgrade.Insert(geometry.End, geometry, "impostors", "impostors", lines);
				upgrade.Insert(
					geometry.End, geometry, "particle-meshes", "particle-meshes", std::move(lines)
				);
			}
		}

		// Projected decals came after version 3. They go where a deferred frame has its
		// surfaces and their linear depth and has not lit them yet.
		void AddDecals(Upgrade &upgrade) {
			const std::vector<SavedNode> surfaces = upgrade.NodesOf("gbuffer");
			const std::vector<SavedNode> linear = upgrade.NodesOf("depth-linearise");
			const std::vector<SavedNode> lighting = upgrade.NodesOf("deferred-lighting");
			if (surfaces.size() != 1 || linear.empty() || lighting.empty()) return;
			const SavedNode &filled = surfaces.front();
			const Edit *hardware = upgrade.Port(filled, EditKind::Writes, "depth");
			if (hardware == nullptr) return;
			for (const SavedNode &node : linear) {
				const Edit *from = upgrade.Port(node, EditKind::Reads, "depth");
				const Edit *into = upgrade.Port(node, EditKind::Writes, "linear");
				if (from == nullptr || into == nullptr || from->Target != hardware->Target ||
					node.First < filled.First || node.First > lighting.front().First)
					continue;
				std::vector<Edit> lines;
				std::vector<Edit> painted;
				for (const char *port : {"albedo", "normal", "material", "emissive"}) {
					const Edit *surface = upgrade.Port(filled, EditKind::Writes, port);
					if (surface == nullptr) return;
					lines.push_back(Reads(surface->Target, port));
					painted.push_back(Writes(surface->Target, port));
				}
				lines.push_back(Reads(into->Target, "linear-depth"));
				lines.push_back(Reads(hardware->Target, "depth"));
				for (const char *port : {"entities", "instances"})
					if (const Edit *draws = upgrade.Port(filled, EditKind::Reads, port))
						lines.push_back(Reads(draws->Target, port));
				lines.insert(lines.end(), painted.begin(), painted.end());
				upgrade.Insert(node.End, filled, "decals", "decals", std::move(lines));
				return;
			}
		}

		// `ssao` traced at half the resolution and widened the result itself.
		void SplitOcclusion(Upgrade &upgrade) {
			for (const SavedNode &ssao : upgrade.NodesOf("ssao")) {
				Edit *written = upgrade.Port(ssao, EditKind::Writes, "occlusion");
				const Edit *depth = upgrade.Port(ssao, EditKind::Reads, "depth");
				if (written == nullptr || depth == nullptr) continue;
				const core::Name occlusion = written->Target;
				const core::Name traced =
					upgrade.ResourceLike(occlusion, std::string(occlusion.Text()) + "-trace");
				written->Target = traced;
				upgrade.Insert(
					ssao.End,
					ssao,
					"ssao-upsample",
					"ssao-upsample",
					{
						Reads(traced, "occlusion"),
						Reads(depth->Target, "depth"),
						Writes(occlusion, "occlusion"),
					}
				);
			}
		}
	}

	void StateHiddenPasses(PipelineDocument &document) {
		Upgrade upgrade(document);
		SplitLocalShadows(upgrade);
		AddSurfacePasses(upgrade);
		AddDecals(upgrade);
		SplitOcclusion(upgrade);
		SplitReflections(upgrade);
		SplitHighlights(upgrade);
		SplitAuthoredPasses(upgrade);
		document = upgrade.Finish();
	}
}
