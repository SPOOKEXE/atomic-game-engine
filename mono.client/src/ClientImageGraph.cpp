#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/imagegraph/Content.hpp>
#include <engine/imagegraph/Reference.hpp>
#include <engine/render/compute/ImageGraph.hpp>
#include <engine/render/compute/ImageGraphMeshes.hpp>
#include <engine/scene/editable/ImageGraph.hpp>

#include <algorithm>
#include <bit>
#include <client/Client.hpp>

namespace client {
	namespace {
		// Changes whenever any override does. Computed rather than taken from
		// ImageGraph::Revision, which a replica never advances.
		uint64_t InputFingerprint(std::span<const engine::scene::ImageGraphInput> inputs) {
			uint64_t hash = 0xcbf29ce484222325ull;
			const auto fold = [&](uint64_t word) { hash = (hash ^ word) * 1099511628211ull + (hash >> 29); };
			for (const auto &input : inputs) {
				fold(input.Name.Id());
				fold(uint64_t(input.Kind));
				fold(std::bit_cast<uint64_t>(input.Number));
				fold(uint64_t(input.Boolean) << 32 | std::bit_cast<uint32_t>(input.Colour));
				fold(std::hash<std::string>{}(input.String));
			}
			return hash;
		}
	}

	void Client::RefreshImageGraphs(ContentSession &content, std::span<const engine::world::WorldId> worlds) {
		ENGINE_PROFILE_CAT("content.imagegraphs", engine::core::ProfileCategory::Images);
		using namespace engine;
		struct Demand {
			core::Name Owner;
			core::Name Name;
			core::Name Asset;
			std::vector<core::Name> Outputs;
			std::vector<imagegraph::InputOverride> Inputs;
			// Fingerprint of Inputs, so one graph moving never reinstalls the others:
			// an install abandons a sliced evaluation that is still running.
			uint64_t Revision = 0;
			// World that owns the instance, for mesh attribute lowering.
			world::WorldId World{};
			// Hash of the script-authored graph JSON that replaces Asset, or zero.
			uint64_t DocumentHash = 0;
			// That JSON, copied only when its hash is not the one already applied.
			std::string Document{};
			// The instance's cache generation; zero for a direct asset reference.
			uint32_t CacheGeneration = 0;
		};
		std::vector<Demand> demands;
		std::erase_if(content.GraphReferences, [&](const auto &entry) {
			return std::none_of(worlds.begin(), worlds.end(), [&](const auto world) {
				return Universe_->NameOf(world).Id() == entry.first;
			});
		});
		for (auto &[key, applied] : content.AppliedGraphs)
			applied.Seen = false;
		for (const auto world : worlds) {
			const auto owner = Universe_->NameOf(world);
			const auto references = content.GraphReferences.find(owner.Id());
			if (references != content.GraphReferences.end()) {
				for (const auto uri : references->second) {
					imagegraph::Reference reference;
					if (!imagegraph::ParseReference(uri.Text(), reference) ||
						reference.Kind != imagegraph::ReferenceKind::Asset)
						continue;
					const core::Name graphName("imagegraph://" + reference.Name);
					auto found = std::find_if(demands.begin(), demands.end(), [&](const Demand &demand) {
						return demand.Owner == owner && demand.Name == graphName;
					});
					if (found == demands.end()) {
						demands.push_back(
							{owner, graphName, core::Name(reference.Name), {uri}, {}, 0, world}
						);
					} else
						found->Outputs.push_back(uri);
				}
			}
			// Copy controls while entering the world. GPU work runs after leaving it.
			Universe_->Enter(world, [&](ecs::Store &store) {
				store.Each<const scene::ImageGraph>([&](ecs::Entity, const scene::ImageGraph &graph) {
					if (!imagegraph::IsReferenceToken(graph.InstanceKey.Text()) ||
						(!imagegraph::IsRuntimeAsset(graph.Graph.Text()) && graph.Document.empty()))
						return;
					Demand demand{
						owner,
						core::Name("imagegraph-instance://" + std::string(graph.InstanceKey.Text())),
						graph.Graph,
						{},
						{},
						InputFingerprint(graph.Inputs),
						world,
						// A row written without the setter has no hash yet.
						graph.DocumentHash != 0 || graph.Document.empty()
							? graph.DocumentHash
							: scene::ImageGraphDocumentHash(graph.Document),
						{},
						graph.CacheGeneration
					};
					if (references != content.GraphReferences.end()) {
						for (const auto uri : references->second) {
							imagegraph::Reference reference;
							if (imagegraph::ParseReference(uri.Text(), reference) &&
								reference.Kind == imagegraph::ReferenceKind::Instance &&
								reference.Name == graph.InstanceKey.Text())
								demand.Outputs.push_back(uri);
						}
					}
					if (demand.Outputs.empty()) return;
					const auto known =
						content.AppliedGraphs.find((uint64_t(owner.Id()) << 32) | demand.Name.Id());
					if (known == content.AppliedGraphs.end() ||
						known->second.DocumentHash != demand.DocumentHash ||
						known->second.CacheGeneration != demand.CacheGeneration)
						demand.Document = graph.Document;
					for (const auto &input : graph.Inputs) {
						imagegraph::InputValue value;
						switch (input.Kind) {
						case scene::ImageGraphInputKind::Number:
							value = input.Number;
							break;
						case scene::ImageGraphInputKind::Boolean:
							value = input.Boolean;
							break;
						case scene::ImageGraphInputKind::Colour:
							value = input.Colour;
							break;
						case scene::ImageGraphInputKind::String:
							value = input.String;
							break;
						}
						demand.Inputs.push_back({std::string(input.Name.Text()), std::move(value)});
					}
					demands.push_back(std::move(demand));
				});
			});
		}
		for (Demand &demand : demands) {
			std::sort(demand.Outputs.begin(), demand.Outputs.end(), [](auto a, auto b) {
				return a.Id() < b.Id();
			});
			demand.Outputs.erase(
				std::unique(demand.Outputs.begin(), demand.Outputs.end()), demand.Outputs.end()
			);
			const uint64_t key = (uint64_t(demand.Owner.Id()) << 32) | demand.Name.Id();
			auto &applied = content.AppliedGraphs[key];
			applied.Seen = true;
			applied.Owner = demand.Owner;
			applied.Name = demand.Name;
			// ClearCache: forget every cached image and install the graph again.
			if (applied.CacheGeneration != demand.CacheGeneration) {
				applied.CacheGeneration = demand.CacheGeneration;
				VisualResourcesChanged =
					engine::render::DropImageGraph(Renderer, demand.Owner, demand.Name) ||
					VisualResourcesChanged;
				applied.ContentRevision = 0;
				applied.DocumentHash = 0;
				applied.Runtime.reset();
				applied.Outputs.clear();
			}
			if (std::count_if(demands.begin(), demands.end(), [&](const Demand &other) {
					return other.Owner == demand.Owner && other.Name == demand.Name;
				}) != 1)
				continue;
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
				// once per text; it needs no asset request.
				const uint64_t hash = demand.DocumentHash;
				if (applied.DocumentHash != hash) {
					applied.DocumentHash = hash;
					applied.Runtime.reset();
					imagegraph::Document parsed;
					if (imagegraph::AdmitRuntimeDocument(demand.Document, parsed, diagnostic))
						applied.Runtime = std::move(parsed);
				}
				if (!applied.Runtime) continue;
				authored = &*applied.Runtime;
				contentRevision = hash;
			} else {
				RequestAsset(content, demand.Asset, demand.Owner);
				const auto *record = content.GraphContent.Find(demand.Asset.Text());
				if (!record) continue;
				applied.DocumentHash = 0;
				applied.Runtime.reset();
				authored = &record->Authored;
				contentRevision = record->Revision;
			}
			const bool edited = applied.Asset != demand.Asset || applied.ContentRevision != contentRevision ||
								applied.InputRevision != demand.Revision || applied.Outputs != demand.Outputs;
			// Mesh revisions are not graph revisions, so a mesh graph is resolved and lowered again
			// when a mesh it reads changes, and otherwise not on every scan.
			const bool lowers = render::HasMeshAttributes(*authored);
			bool current = false;
			if (lowers && !edited && applied.MeshSignature != 0)
				Universe_->Enter(demand.World, [&](ecs::Store &store) {
					current =
						ImageGraphMeshes.LoweringSignature(store, applied.Meshes) == applied.MeshSignature;
				});
			if (edited || (lowers && !current)) {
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
					continue;
				for (const auto &source : sources) {
					const core::Name texture(source);
					RequestAsset(content, texture, demand.Owner);
				}
				std::vector<render::ImageGraphSourceBinding> bindings;
				uint64_t lowered = 0, meshSignature = 0;
				std::vector<std::string> meshes;
				if (lowers) {
					for (const auto &node : resolved.Nodes)
						if (const auto *mesh = imagegraph::MeshReference(node.Value)) meshes.push_back(*mesh);
					bool accepted = false;
					Universe_->Enter(demand.World, [&](ecs::Store &store) {
						accepted =
							ImageGraphMeshes.Lower(store, demand.Owner, resolved, bindings, diagnostic);
						if (accepted) meshSignature = ImageGraphMeshes.LoweringSignature(store, meshes);
					});
					if (!accepted) {
						report();
						continue;
					}
					for (const auto &node : resolved.Nodes)
						if (const auto *source = std::get_if<imagegraph::Source>(&node.Value))
							lowered = (lowered ^ std::hash<std::string>{}(source->Path)) * 1099511628211ull;
				}
				if (edited || lowered != applied.Lowered) {
					// Each output admits its own sources; an unavailable cone must not stall another.
					for (const auto &node : resolved.Nodes) {
						const auto *source = std::get_if<imagegraph::Source>(&node.Value);
						if (!source ||
							std::any_of(bindings.begin(), bindings.end(), [&](const auto &binding) {
								return binding.Path == source->Path &&
									   binding.Interpretation == source->Interpretation;
							}))
							continue;
						bindings.push_back(
							{source->Path, core::Name(source->Path), demand.Owner, source->Interpretation}
						);
					}
					if (!engine::render::SetImageGraph(
							Renderer, demand.Owner, demand.Name, resolved, bindings, diagnostic
						)) {
						report();
						continue;
					}
					applied.Asset = demand.Asset;
					applied.ContentRevision = contentRevision;
					applied.InputRevision = demand.Revision;
					applied.Outputs = demand.Outputs;
					applied.Lowered = lowered;
				}
				applied.Meshes = std::move(meshes);
				applied.MeshSignature = meshSignature;
			}
			for (const auto output : demand.Outputs) {
				imagegraph::Reference reference;
				if (!imagegraph::ParseReference(output.Text(), reference)) continue;
				const auto evaluation = engine::render::EvaluateImageGraph(
					Renderer, demand.Owner, demand.Name, reference.Output, output, diagnostic
				);
				if (evaluation == render::ImageGraphEvaluation::Updated) VisualResourcesChanged = true;
				if (evaluation == render::ImageGraphEvaluation::Refused) {
					// The picture it reads may still be on its way to the device.
					report(GraphRefusals::PATIENCE);
					continue;
				}
				const core::Name needed =
					engine::render::ImageGraphNeededSource(Renderer, demand.Owner, demand.Name);
				if (!needed.IsValid()) continue;
				bool provided = true;
				Universe_->Enter(demand.World, [&](ecs::Store &store) {
					provided = ImageGraphMeshes.Provide(store, Renderer, demand.Owner, needed, diagnostic);
				});
				if (!provided) report();
			}
		}
		std::vector<core::Name> retired;
		std::erase_if(content.AppliedGraphs, [&](const auto &entry) {
			const auto &applied = entry.second;
			if (applied.Seen) return false;
			retired.push_back(applied.Owner);
			VisualResourcesChanged = engine::render::DropImageGraph(Renderer, applied.Owner, applied.Name) ||
									 VisualResourcesChanged;
			return true;
		});
		// Tiles are shared by content, so they go when their world's last graph does.
		for (const core::Name owner : retired)
			if (std::none_of(
					content.AppliedGraphs.begin(), content.AppliedGraphs.end(), [&](const auto &entry) {
						return entry.second.Owner == owner;
					}
				))
				ImageGraphMeshes.Forget(Renderer, owner);
	}
}
