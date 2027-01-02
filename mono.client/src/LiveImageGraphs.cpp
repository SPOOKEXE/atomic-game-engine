#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/imagegraph/Reference.hpp>
#include <engine/parallel/Jobs.hpp>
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

		// Moves with what decides which graphs of the world count, and not with their values.
		uint64_t VersionOf(ecs::Store &store, bool skipTemplates) {
			store.Observe<scene::ImageGraph>();
			uint64_t version = Fold(1, store.Identity());
			version = Fold(version, store.ComponentMembershipVersion<scene::ImageGraph>());
			// Which instance is a template hangs on where it stands in the tree.
			if (skipTemplates && store.CountMatching<scene::ImageGraph>() != 0) {
				store.Observe<ecs::Hierarchy>();
				version = Fold(version, store.ComponentChangeVersion<ecs::Hierarchy>());
				version = Fold(version, store.ComponentMembershipVersion<ecs::Hierarchy>());
			}
			return version;
		}

		// A row written without the setter has no hash yet.
		uint64_t DocumentHashOf(const scene::ImageGraph &graph) {
			return graph.DocumentHash != 0 || graph.Document.empty()
					   ? graph.DocumentHash
					   : scene::ImageGraphDocumentHash(graph.Document);
		}

		// Everything of a row that is not an input value.
		uint64_t ShapeOf(ecs::Entity instance, const scene::ImageGraph &graph) {
			uint64_t shape = Fold(1, instance.Id);
			shape = Fold(shape, uint64_t(graph.InstanceKey.Id()) << 32 | graph.Graph.Id());
			return Fold(Fold(shape, DocumentHashOf(graph)), graph.CacheGeneration);
		}

		std::vector<imagegraph::InputOverride> OverridesOf(const scene::ImageGraph &graph) {
			std::vector<imagegraph::InputOverride> inputs;
			inputs.reserve(graph.Inputs.size());
			for (const auto &input : graph.Inputs)
				inputs.push_back({std::string(input.Name.Text()), ValueOf(input)});
			return inputs;
		}
	}

	bool LiveImageGraphs::MoveInputs(ecs::Store &store, WorldDemand &world) {
		size_t at = 0;
		bool same = true;
		store.Each<const scene::ImageGraph>([&](ecs::Entity instance, const scene::ImageGraph &graph) {
			same = same && at < world.Rows.size() && world.Rows[at].Shape == ShapeOf(instance, graph);
			++at;
		});
		if (!same || at != world.Rows.size()) return false;
		at = 0;
		store.Each<const scene::ImageGraph>([&](ecs::Entity, const scene::ImageGraph &graph) {
			const Row &row = world.Rows[at++];
			if (row.Demand == Row::NONE) return;
			Demand &demand = world.Demands[row.Demand];
			const uint64_t revision = InputFingerprint(graph.Inputs);
			if (demand.Revision == revision) return;
			demand.Revision = revision;
			demand.Inputs = OverridesOf(graph);
			++Built;
			// The same graph in the list of all worlds. One that two instances claim is not shown.
			const auto shown = std::ranges::find_if(Demands, [&](const Demand &other) {
				return other.Name == demand.Name && other.Owner == demand.Owner;
			});
			if (shown == Demands.end() || shown->Disputed) return;
			shown->Revision = revision;
			shown->Inputs = demand.Inputs;
		});
		return true;
	}

	bool LiveImageGraphs::Survey(const Host &host, std::span<const ImageGraphWorld> worlds) {
		ENGINE_PROFILE_CAT("imagegraph survey", core::ProfileCategory::Images);
		bool moved = false;
		for (auto &[index, world] : Worlds)
			world.Open = false;
		for (const ImageGraphWorld &shown : worlds) {
			host.Worlds.Enter(shown.World, [&](ecs::Store &store) {
				WorldDemand &world = Worlds[shown.World.Index];
				world.Open = true;
				const uint64_t seen =
					Fold(Fold(VersionOf(store, host.SkipTemplates), shown.Owner.Id()), shown.AssetOwner.Id());
				const uint64_t values = store.ComponentChangeVersion<scene::ImageGraph>();
				if (world.Seen == seen && std::ranges::equal(world.References, shown.References)) {
					if (world.Values == values) return;
					world.Values = values;
					// An animated graph writes its row on every frame and asks for nothing new.
					if (!world.ReadsRows || MoveInputs(store, world)) return;
				}
				ENGINE_DELTA("client.imagegraphs.survey");
				world.Seen = seen;
				world.Values = values;
				world.References.assign(shown.References.begin(), shown.References.end());
				world.Demands.clear();
				world.Rows.clear();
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
				world.ReadsRows = !instances.empty();
				if (world.ReadsRows)
					store.Each<const scene::ImageGraph>([&](ecs::Entity instance,
															const scene::ImageGraph &graph) {
						world.Rows.push_back({.Shape = ShapeOf(instance, graph)});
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
							.Inputs = OverridesOf(graph),
							.Revision = InputFingerprint(graph.Inputs),
							.World = shown.World,
							.DocumentHash = DocumentHashOf(graph),
							.CacheGeneration = graph.CacheGeneration
						};
						const auto known = Graphs.find(KeyOf(demand.Owner, demand.Name));
						if (known == Graphs.end() || known->second.DocumentHash != demand.DocumentHash ||
							known->second.CacheGeneration != demand.CacheGeneration)
							demand.Document = graph.Document;
						world.Rows.back().Demand = world.Demands.size();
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

	void LiveImageGraphs::ReadDocuments() {
		std::vector<Demand *> unread;
		for (Demand &demand : Demands) {
			if (demand.Disputed || demand.DocumentHash == 0 || demand.Document.empty()) continue;
			const auto known = Graphs.find(KeyOf(demand.Owner, demand.Name));
			if (known == Graphs.end() || known->second.DocumentHash != demand.DocumentHash ||
				known->second.CacheGeneration != demand.CacheGeneration)
				unread.push_back(&demand);
		}
		if (unread.empty()) return;
		ENGINE_PROFILE_CAT("imagegraph document read", core::ProfileCategory::Images);
		ENGINE_DELTA("client.imagegraphs.read");
		// A document is parsed and compiled twice over, so even two are worth a dispatch.
		parallel::Jobs::For(
			unread.size(),
			1,
			[&](size_t begin, size_t end) {
				for (size_t index = begin; index < end; ++index) {
					Demand &demand = *unread[index];
					imagegraph::Diagnostic refused;
					imagegraph::Document parsed;
					if (imagegraph::AdmitRuntimeDocument(demand.Document, parsed, refused))
						demand.Runtime = std::move(parsed);
					demand.Document = {};
				}
			},
			2
		);
	}

	bool LiveImageGraphs::IsComing(uint64_t graph) const {
		// Graphs that wait for each other are walked once, and none of them is coming.
		std::vector<uint64_t> asked{graph};
		for (size_t at = 0; at < asked.size(); ++at) {
			const auto found = Graphs.find(asked[at]);
			if (found == Graphs.end()) continue;
			if (found->second.Drawing) return true;
			for (const uint64_t next : found->second.Awaits)
				if (std::ranges::find(asked, next) == asked.end()) asked.push_back(next);
		}
		return false;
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
			applied.Resolved = {};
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
			// once per text, by ReadDocuments. It needs no asset request.
			if (applied.DocumentHash != demand.DocumentHash) {
				applied.DocumentHash = demand.DocumentHash;
				applied.Runtime = std::exchange(demand.Runtime, std::nullopt);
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
		const bool reshaped = replaced || applied.Outputs != demand.Outputs;
		// The picture it has stays up, and one that is still being drawn is finished as it was begun:
		// new values would start it over on every call.
		const bool resting = demand.Resting && applied.Pictured && !reshaped;
		if (resting && applied.Settled) return changed;
		bool edited = reshaped || (!resting && applied.InputRevision != demand.Revision);
		// Mesh revisions are not graph revisions, so a mesh graph is resolved and lowered again
		// when a mesh it reads changes, and otherwise not on every call.
		const bool lowers = replaced ? render::HasMeshAttributes(*authored) : applied.Lowers;
		// Lowering needs the owning world, which a shared asset lacks.
		if (lowers && !demand.Owner.IsValid()) return changed;
		bool current = !lowers || resting;
		if (!current && !reshaped && applied.MeshSignature != 0)
			host.Worlds.Enter(demand.World, [&](ecs::Store &store) {
				current = host.Meshes.LoweringSignature(store, applied.Meshes) == applied.MeshSignature;
			});
		// Moving values are the case of every frame. They go straight into the installed graph, which
		// keeps its plan and draws again only the nodes behind them.
		if (edited && !reshaped && current) {
			std::vector<size_t> moved;
			if (imagegraph::UpdateInputs(*authored, demand.Inputs, applied.Resolved, moved)) {
				if (render::EditImageGraph(
						host.Renderer, demand.Owner, demand.Name, applied.Resolved, moved
					)) {
					applied.InputRevision = demand.Revision;
					edited = false;
				} else
					applied.Resolved = {};
			}
		}
		if (edited || !current) {
			applied.MeshSignature = 0;
			imagegraph::Document resolved;
			std::vector<std::string> sources;
			std::vector<std::string_view> selectedOutputs;
			for (const auto uri : demand.Outputs) {
				const auto text = uri.Text();
				selectedOutputs.push_back(text.substr(text.find('#') + 1));
			}
			// A mesh that changed moves only the tiles, so the resolved graph is still the one.
			if (edited || applied.Resolved.Nodes.empty()) {
				imagegraph::Plan plan;
				if (!imagegraph::ResolveInputs(*authored, demand.Inputs, resolved, plan, diagnostic) ||
					!imagegraph::RuntimeSources(resolved, plan, sources, diagnostic, selectedOutputs))
					return changed;
				for (const auto &source : sources)
					host.Request(core::Name(source), demand.Owner);
			} else
				resolved = applied.Resolved;
			imagegraph::Document unlowered;
			if (lowers && edited) unlowered = resolved;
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
				applied.Pictured = applied.Pictured && !reshaped;
				applied.Lowers = lowers;
				applied.Lowered = lowered;
				// The renderer took a copy, so an unlowered graph can be kept as it is.
				if (edited) applied.Resolved = lowers ? std::move(unlowered) : std::move(resolved);
			}
			applied.Meshes = std::move(meshes);
			applied.MeshSignature = meshSignature;
		}
		applied.Settled = true;
		applied.Drawing = false;
		applied.Awaits.clear();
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
			applied.Settled = applied.Settled && (evaluation == render::ImageGraphEvaluation::Updated ||
												  evaluation == render::ImageGraphEvaluation::Reused);
			if (evaluation == render::ImageGraphEvaluation::Refused) {
				const core::Name missed =
					render::ImageGraphMissingSource(host.Renderer, demand.Owner, demand.Name);
				const std::string_view missing = missed.Text();
				if (imagegraph::IsInstanceSource(missing)) {
					const uint64_t read =
						KeyOf(demand.Owner, core::Name(missing.substr(0, missing.find('#'))));
					applied.Awaits.push_back(read);
					// A large picture is drawn in slices, which takes as long as the device needs.
					if (IsComing(read)) continue;
				}
				if (missed.IsValid()) diagnostic.Message.append(": ").append(missing);
				// The picture it reads may still be on its way to the device.
				report(GraphRefusals::PATIENCE);
				continue;
			}
			applied.Drawing = applied.Drawing || evaluation == render::ImageGraphEvaluation::Pending;
			const core::Name needed =
				render::ImageGraphNeededSource(host.Renderer, demand.Owner, demand.Name);
			if (!needed.IsValid()) continue;
			bool provided = true;
			host.Worlds.Enter(demand.World, [&](ecs::Store &store) {
				provided = host.Meshes.Provide(store, host.Renderer, demand.Owner, needed, diagnostic);
			});
			if (!provided) report();
		}
		applied.Pictured = applied.Pictured || applied.Settled;
		return changed;
	}

	bool LiveImageGraphs::Refresh(const Host &host, std::span<const ImageGraphWorld> worlds) {
		ENGINE_PROFILE_CAT("content.imagegraphs", core::ProfileCategory::Images);
		const bool moved = Survey(host, worlds);
		bool changed = false;
		if (moved)
			for (auto &[key, applied] : Graphs)
				applied.Seen = false;
		if (moved) ReadDocuments();
		for (Demand &demand : Demands) {
			// The owner names one world, except for the assets that worlds share.
			demand.Resting = demand.Owner.IsValid() && std::ranges::any_of(worlds, [&](const auto &world) {
								 return world.Resting && world.World == demand.World;
							 });
			changed = Apply(host, demand) || changed;
		}
		if (!Demands.empty()) ENGINE_DELTA("client.imagegraphs.apply");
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
