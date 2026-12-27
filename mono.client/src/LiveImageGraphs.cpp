#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/imagegraph/Reference.hpp>
#include <engine/render/compute/ImageGraph.hpp>
#include <engine/render/compute/ImageGraphMeshes.hpp>
#include <engine/scene/editable/ImageGraph.hpp>

#include <algorithm>
#include <bit>
#include <client/LiveImageGraphs.hpp>
#include <utility>

namespace client {
	using namespace engine;

	namespace {
		uint64_t Fold(uint64_t hash, uint64_t word) {
			return (hash ^ word) * 1099511628211ull + (hash >> 29);
		}

		// Changes whenever any override does. Computed rather than taken from
		// ImageGraph::Revision, which a replica never advances.
		uint64_t InputFingerprint(std::span<const scene::ImageGraphInput> inputs) {
			uint64_t hash = 0xcbf29ce484222325ull;
			for (const auto &input : inputs) {
				hash = Fold(hash, input.Name.Id());
				hash = Fold(hash, uint64_t(input.Kind));
				hash = Fold(hash, std::bit_cast<uint64_t>(input.Number));
				hash = Fold(hash, uint64_t(input.Boolean) << 32 | std::bit_cast<uint32_t>(input.Colour));
				hash = Fold(hash, std::hash<std::string>{}(input.String));
			}
			return hash;
		}

		imagegraph::InputValue ValueOf(const scene::ImageGraphInput &input) {
			switch (input.Kind) {
			case scene::ImageGraphInputKind::Number:
				return input.Number;
			case scene::ImageGraphInputKind::Boolean:
				return input.Boolean;
			case scene::ImageGraphInputKind::Colour:
				return input.Colour;
			case scene::ImageGraphInputKind::String:
				return input.String;
			}
			return {};
		}

		// World-local pixels, other instances' outputs and lowered mesh tiles are named
		// within the world. Every other source is a content file.
		bool LivesInWorld(const std::string &path) {
			return imagegraph::IsEditableImageReference(path) || imagegraph::IsInstanceSource(path) ||
				   path.starts_with("imagegraph-mesh-attribute/");
		}

		// Moves when a graph of the world does, or what decides which of them count.
		uint64_t VersionOf(ecs::Store &store, bool skipTemplates) {
			store.Observe<scene::ImageGraph>();
			uint64_t version = Fold(1, store.Identity());
			version = Fold(version, store.ComponentChangeVersion<scene::ImageGraph>());
			version = Fold(version, store.ComponentMembershipVersion<scene::ImageGraph>());
			// Which instance is a template hangs on where it stands in the tree.
			if (skipTemplates && store.CountMatching<scene::ImageGraph>() != 0) {
				store.Observe<ecs::Hierarchy>();
				version = Fold(version, store.ComponentChangeVersion<ecs::Hierarchy>());
				version = Fold(version, store.ComponentMembershipVersion<ecs::Hierarchy>());
			}
			return version;
		}
	}

	bool LiveImageGraphs::Survey(const Host &host, std::span<const ImageGraphWorld> worlds) {
		bool moved = false;
		for (auto &[index, world] : Worlds)
			world.Open = false;
		for (const ImageGraphWorld &shown : worlds) {
			host.Worlds.Enter(shown.World, [&](ecs::Store &store) {
				WorldDemand &world = Worlds[shown.World.Index];
				world.Open = true;
				const uint64_t seen =
					Fold(Fold(VersionOf(store, host.SkipTemplates), shown.Owner.Id()), shown.AssetOwner.Id());
				if (world.Seen == seen && std::ranges::equal(world.References, shown.References)) return;
				world.Seen = seen;
				world.References.assign(shown.References.begin(), shown.References.end());
				world.Demands.clear();
				moved = true;

				// Every reference is parsed once, and not once for every instance.
				std::unordered_map<std::string, std::vector<core::Name>> instances;
				for (const auto uri : shown.References) {
					imagegraph::Reference reference;
					if (!imagegraph::ParseReference(uri.Text(), reference)) continue;
					if (reference.Kind == imagegraph::ReferenceKind::Instance) {
						instances[reference.Name].push_back(uri);
						continue;
					}
					if (reference.Kind != imagegraph::ReferenceKind::Asset) continue;
					const core::Name name("imagegraph://" + reference.Name);
					auto found = std::ranges::find(world.Demands, name, &Demand::Name);
					if (found == world.Demands.end()) {
						world.Demands.push_back(
							{.Owner = shown.AssetOwner,
							 .AssetOwner = shown.AssetOwner,
							 .Name = name,
							 .Asset = core::Name(reference.Name),
							 .World = shown.World}
						);
						found = std::prev(world.Demands.end());
					}
					found->Outputs.push_back(uri);
				}
				// Copy controls while in the world. GPU work runs after leaving it.
				if (!instances.empty())
					store.Each<const scene::ImageGraph>([&](ecs::Entity instance,
															const scene::ImageGraph &graph) {
						if (!imagegraph::IsReferenceToken(graph.InstanceKey.Text()) ||
							(!imagegraph::IsRuntimeAsset(graph.Graph.Text()) && graph.Document.empty()))
							return;
						const auto outputs = instances.find(std::string(graph.InstanceKey.Text()));
						if (outputs == instances.end()) return;
						// PlayerGui keeps canonical templates beside the live local copy, and
						// only the copy owns the reference at run time.
						if (host.SkipTemplates && gui::IsPlayerGuiSource(store, instance)) return;
						Demand demand{
							.Owner = shown.Owner,
							.AssetOwner = shown.AssetOwner,
							.Name =
								core::Name("imagegraph-instance://" + std::string(graph.InstanceKey.Text())),
							.Asset = graph.Graph,
							.Outputs = outputs->second,
							.Revision = InputFingerprint(graph.Inputs),
							.World = shown.World,
							// A row written without the setter has no hash yet.
							.DocumentHash = graph.DocumentHash != 0 || graph.Document.empty()
												? graph.DocumentHash
												: scene::ImageGraphDocumentHash(graph.Document),
							.CacheGeneration = graph.CacheGeneration
						};
						const auto known = Graphs.find(KeyOf(demand.Owner, demand.Name));
						if (known == Graphs.end() || known->second.DocumentHash != demand.DocumentHash ||
							known->second.CacheGeneration != demand.CacheGeneration)
							demand.Document = graph.Document;
						for (const auto &input : graph.Inputs)
							demand.Inputs.push_back({std::string(input.Name.Text()), ValueOf(input)});
						world.Demands.push_back(std::move(demand));
					});
				Built += world.Demands.size();
			});
		}
		moved = std::erase_if(Worlds, [](const auto &entry) { return !entry.second.Open; }) != 0 || moved;
		if (!moved) return false;

		// One entry for one graph, whichever worlds name it.
		Demands.clear();
		std::unordered_map<uint64_t, size_t> placed;
		for (const ImageGraphWorld &shown : worlds) {
			const auto world = Worlds.find(shown.World.Index);
			if (world == Worlds.end()) continue;
			for (const Demand &demand : world->second.Demands) {
				const auto [at, fresh] = placed.try_emplace(KeyOf(demand.Owner, demand.Name), Demands.size());
				if (fresh) {
					Demands.push_back(demand);
					continue;
				}
				Demand &first = Demands[at->second];
				const bool shared = demand.Name.Text().starts_with("imagegraph://");
				first.Disputed = first.Disputed || !shared;
				if (shared)
					first.Outputs.insert(first.Outputs.end(), demand.Outputs.begin(), demand.Outputs.end());
			}
		}
		for (Demand &demand : Demands) {
			std::ranges::sort(demand.Outputs, {}, &core::Name::Id);
			demand.Outputs.erase(
				std::unique(demand.Outputs.begin(), demand.Outputs.end()), demand.Outputs.end()
			);
			for (const auto uri : demand.Outputs) {
				imagegraph::Reference reference;
				demand.OutputNames.push_back(
					imagegraph::ParseReference(uri.Text(), reference) ? reference.Output : std::string{}
				);
			}
		}
		return true;
	}

	bool LiveImageGraphs::Apply(const Host &host, Demand &demand) {
		bool changed = false;
		Applied &applied = Graphs[KeyOf(demand.Owner, demand.Name)];
		applied.Seen = true;
		applied.Owner = demand.Owner;
		applied.Name = demand.Name;
		// ClearCache: forget every cached image and install the graph again.
		if (applied.CacheGeneration != demand.CacheGeneration) {
			applied.CacheGeneration = demand.CacheGeneration;
			changed = render::DropImageGraph(host.Renderer, demand.Owner, demand.Name);
			applied.ContentRevision = 0;
			applied.DocumentHash = 0;
			applied.Runtime.reset();
			applied.Outputs.clear();
		}
		if (demand.Disputed) return changed;
		imagegraph::Diagnostic diagnostic;
		// Says once why a graph does not publish, rather than every frame it retries.
		const auto report = [&](uint32_t patience = 0) {
			const std::string message = diagnostic.Node + ": " + diagnostic.Message;
			if (applied.Refusals.Due(message, patience))
				ENGINE_WARN("image graph {}: {}", demand.Name.Text(), message);
		};
		const imagegraph::Document *authored = nullptr;
		uint64_t contentRevision = 0;
		if (demand.DocumentHash != 0) {
			// A script-authored document is admitted like signed content and parsed
			// once per text. It needs no asset request.
			if (applied.DocumentHash != demand.DocumentHash) {
				applied.DocumentHash = demand.DocumentHash;
				applied.Runtime.reset();
				imagegraph::Document parsed;
				if (imagegraph::AdmitRuntimeDocument(demand.Document, parsed, diagnostic))
					applied.Runtime = std::move(parsed);
				demand.Document = {};
			}
			if (!applied.Runtime) return changed;
			authored = &*applied.Runtime;
			contentRevision = demand.DocumentHash;
		} else {
			if (applied.ContentRevision == 0) host.Request(demand.Asset, demand.Owner);
			const auto *record = host.Content.Find(demand.Asset.Text());
			if (!record) return changed;
			applied.DocumentHash = 0;
			applied.Runtime.reset();
			authored = &record->Authored;
			contentRevision = record->Revision;
		}
		const bool replaced = applied.Asset != demand.Asset || applied.ContentRevision != contentRevision;
		const bool edited =
			replaced || applied.InputRevision != demand.Revision || applied.Outputs != demand.Outputs;
		// Mesh revisions are not graph revisions, so a mesh graph is resolved and lowered again
		// when a mesh it reads changes, and otherwise not on every call.
		const bool lowers = replaced ? render::HasMeshAttributes(*authored) : applied.Lowers;
		// Lowering needs the owning world, which a shared asset lacks.
		if (lowers && !demand.Owner.IsValid()) return changed;
		bool current = !lowers;
		if (lowers && !edited && applied.MeshSignature != 0)
			host.Worlds.Enter(demand.World, [&](ecs::Store &store) {
				current = host.Meshes.LoweringSignature(store, applied.Meshes) == applied.MeshSignature;
			});
		if (edited || !current) {
			applied.MeshSignature = 0;
			imagegraph::Document resolved;
			std::vector<std::string> sources;
			std::vector<std::string_view> selectedOutputs;
			for (const auto uri : demand.Outputs) {
				const auto text = uri.Text();
				selectedOutputs.push_back(text.substr(text.find('#') + 1));
			}
			imagegraph::Plan plan;
			if (!imagegraph::ResolveInputs(*authored, demand.Inputs, resolved, plan, diagnostic) ||
				!imagegraph::RuntimeSources(resolved, plan, sources, diagnostic, selectedOutputs))
				return changed;
			for (const auto &source : sources)
				host.Request(core::Name(source), demand.Owner);
			std::vector<render::ImageGraphSourceBinding> bindings;
			uint64_t lowered = 0, meshSignature = 0;
			std::vector<std::string> meshes;
			if (lowers) {
				for (const auto &node : resolved.Nodes)
					if (const auto *mesh = imagegraph::MeshReference(node.Value)) meshes.push_back(*mesh);
				bool accepted = false;
				host.Worlds.Enter(demand.World, [&](ecs::Store &store) {
					accepted = host.Meshes.Lower(store, demand.Owner, resolved, bindings, diagnostic);
					if (accepted) meshSignature = host.Meshes.LoweringSignature(store, meshes);
				});
				if (!accepted) {
					report();
					return changed;
				}
				for (const auto &node : resolved.Nodes)
					if (const auto *source = std::get_if<imagegraph::Source>(&node.Value))
						lowered = (lowered ^ std::hash<std::string>{}(source->Path)) * 1099511628211ull;
			}
			if (edited || lowered != applied.Lowered) {
				// Each output admits its own sources; an unavailable cone must not stall another.
				for (const auto &node : resolved.Nodes) {
					const auto *source = std::get_if<imagegraph::Source>(&node.Value);
					if (!source || std::ranges::any_of(bindings, [&](const auto &binding) {
							return binding.Path == source->Path &&
								   binding.Interpretation == source->Interpretation;
						}))
						continue;
					bindings.push_back(
						{source->Path,
						 core::Name(source->Path),
						 LivesInWorld(source->Path) ? demand.Owner : demand.AssetOwner,
						 source->Interpretation}
					);
				}
				if (!render::SetImageGraph(
						host.Renderer, demand.Owner, demand.Name, resolved, bindings, diagnostic
					)) {
					report();
					return changed;
				}
				applied.Asset = demand.Asset;
				applied.ContentRevision = contentRevision;
				applied.InputRevision = demand.Revision;
				applied.Outputs = demand.Outputs;
				applied.Lowers = lowers;
				applied.Lowered = lowered;
			}
			applied.Meshes = std::move(meshes);
			applied.MeshSignature = meshSignature;
		}
		for (size_t index = 0; index < demand.Outputs.size(); ++index) {
			if (demand.OutputNames[index].empty()) continue;
			const auto evaluation = render::EvaluateImageGraph(
				host.Renderer,
				demand.Owner,
				demand.Name,
				demand.OutputNames[index],
				demand.Outputs[index],
				diagnostic
			);
			if (evaluation == render::ImageGraphEvaluation::Updated) changed = true;
			if (evaluation == render::ImageGraphEvaluation::Refused) {
				// The picture it reads may still be on its way to the device.
				report(GraphRefusals::PATIENCE);
				continue;
			}
			const core::Name needed =
				render::ImageGraphNeededSource(host.Renderer, demand.Owner, demand.Name);
			if (!needed.IsValid()) continue;
			bool provided = true;
			host.Worlds.Enter(demand.World, [&](ecs::Store &store) {
				provided = host.Meshes.Provide(store, host.Renderer, demand.Owner, needed, diagnostic);
			});
			if (!provided) report();
		}
		return changed;
	}

	bool LiveImageGraphs::Refresh(const Host &host, std::span<const ImageGraphWorld> worlds) {
		ENGINE_PROFILE_CAT("content.imagegraphs", core::ProfileCategory::Images);
		const bool moved = Survey(host, worlds);
		bool changed = false;
		if (moved)
			for (auto &[key, applied] : Graphs)
				applied.Seen = false;
		for (Demand &demand : Demands)
			changed = Apply(host, demand) || changed;
		if (!moved) return changed;

		std::vector<core::Name> retired;
		std::erase_if(Graphs, [&](const auto &entry) {
			const Applied &applied = entry.second;
			if (applied.Seen) return false;
			retired.push_back(applied.Owner);
			changed = render::DropImageGraph(host.Renderer, applied.Owner, applied.Name) || changed;
			return true;
		});
		// Tiles are shared by content, so they go when their world's last graph does.
		for (const core::Name owner : retired)
			if (std::ranges::none_of(Graphs, [&](const auto &entry) { return entry.second.Owner == owner; }))
				host.Meshes.Forget(host.Renderer, owner);
		return changed;
	}
}
