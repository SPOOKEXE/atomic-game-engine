#include "PipelineInternal.hpp"

#include <engine/ang/Value.hpp>
#include <engine/graph/Recursion.hpp>
#include <engine/graph/SubgraphAssets.hpp>

#include <algorithm>
#include <format>
#include <ranges>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace engine::graph {

	namespace {
		using Status = PipelineDocumentStatus;

		// Lines that place or describe a node and never change what a frame computes.
		bool IsCanvasLine(EditKind kind) {
			return kind == EditKind::Move || kind == EditKind::Group || kind == EditKind::Comment ||
				   kind == EditKind::Mute || kind == EditKind::Preview;
		}

		// Why the frames a document names for its inner views (`Recursion.hpp`) are not
		// there to draw with, or empty.
		std::string InnerFrameFault(const PipelineDocument &document, const PipelineSet &set) {
			PipelineExpansion expansion;
			PipelineDocumentError ignored;
			if (ExpandDocument(document, &set, expansion, ignored) != Status::Ok) return {};
			for (const Edit &edit : expansion.Flat.Edits()) {
				if (edit.Kind != EditKind::Set || edit.Value.empty() || !NamesRecursionGraph(edit.Key))
					continue;
				const core::Name inner(edit.Value);
				const PipelineDocument *held = set.Find(inner);
				if (held != nullptr && !IsSubgraph(*held)) continue;
				return Quoted(edit.Key) + " names " + Quoted(inner) + ", which is " +
					   (held == nullptr ? "no frame of this set" : "a subgraph, not a frame");
			}
			return {};
		}

		const PipelineDocument *Held(const PipelineSet *library, core::Name name) {
			const PipelineDocument *document = library == nullptr ? nullptr : library->Find(name);
			return document != nullptr ? document : BuiltinSubgraph(name);
		}

		// Revisions of one set, each worked out once.
		class Revisions {
		  public:
			explicit Revisions(const PipelineSet *library) : Library(library) {}

			uint64_t Of(const PipelineDocument &document) {
				PipelineDocument computed;
				for (Edit edit : document.Edits()) {
					if (IsCanvasLine(edit.Kind)) continue;
					// Whether a layer is shown closed is for the canvas too.
					if (edit.Kind == EditKind::Layer) edit.Optional = false;
					computed.Record(std::move(edit));
				}
				uint64_t hash = ang::HashText(ang::HASH_SEED, Write(computed));
				for (const SubgraphInstance &placed : CompositesOf(document))
					hash = ang::HashMix(hash, OfNamed(placed.Graph));
				return hash;
			}

			// Zero for a name nothing holds, and for one that contains itself.
			uint64_t OfNamed(core::Name name) {
				const auto [known, fresh] = Known.emplace(name.Id(), 0);
				if (!fresh) return known->second;
				const PipelineDocument *document = Held(Library, name);
				if (document == nullptr) return 0;
				const uint64_t revision = Of(*document);
				Known[name.Id()] = revision;
				return revision;
			}

		  private:
			const PipelineSet *Library;
			std::unordered_map<uint32_t, uint64_t> Known;
		};

		core::Name PublishedName(core::Name name, uint32_t version) {
			return core::Name(std::string(name.Text()) + '@' + std::to_string(version));
		}

		// Stops at what one frame may hold: subgraphs inside subgraphs multiply, and a
		// frame past that limit is never expanded.
		void Instances(
			const PipelineSet &set,
			core::Name document,
			const PipelineDocument &source,
			const std::string &prefix,
			size_t depth,
			std::vector<SubgraphInstance> &out
		) {
			if (depth > MAXIMUM_SUBGRAPH_DEPTH) return;
			for (SubgraphInstance placed : CompositesOf(source)) {
				if (out.size() >= RenderGraph::MAXIMUM_NODES) return;
				const PipelineDocument *inner = Held(&set, placed.Graph);
				const std::string path = prefix + std::string(placed.Path.Text());
				placed.Document = document;
				placed.Path = core::Name(path);
				out.push_back(placed);
				if (inner != nullptr) Instances(set, document, *inner, path + '/', depth + 1, out);
			}
		}

		// Whether a frame draws the same from both sets, or is refused in both for one
		// reason.
		bool SameFlat(
			const PipelineDocument &left,
			const PipelineSet &leftSet,
			const PipelineDocument &right,
			const PipelineSet &rightSet
		) {
			PipelineExpansion flat[2];
			PipelineDocumentError error[2];
			const Status status[2] = {
				ExpandDocument(left, &leftSet, flat[0], error[0]),
				ExpandDocument(right, &rightSet, flat[1], error[1])
			};
			if (status[0] != status[1] || error[0].Reason != error[1].Reason) return false;
			const auto computed =
				std::views::filter([](const Edit &edit) { return !IsCanvasLine(edit.Kind); });
			return std::ranges::equal(flat[0].Flat.Edits() | computed, flat[1].Flat.Edits() | computed);
		}
	}

	std::vector<SubgraphParameter>
	ParametersOf(const PipelineDocument &document, const PipelineSet *library) {
		PipelineExpansion expansion;
		PipelineDocumentError error;
		if (ExpandDocument(document, library, expansion, error) != Status::Ok) return {};

		struct FlatNode {
			core::Name Kind;
			std::unordered_map<uint32_t, const std::string *> Settings;
		};
		std::unordered_map<uint32_t, FlatNode> nodes;
		FlatNode *open = nullptr;
		for (const Edit &edit : expansion.Flat.Edits()) {
			if (edit.Kind == EditKind::AddNode) {
				open = &nodes[edit.Name.Id()];
				open->Kind = edit.NodeKind;
			} else if (edit.Kind == EditKind::AddResource || edit.Kind == EditKind::Enable) {
				open = nullptr;
			} else if (edit.Kind == EditKind::Set) {
				FlatNode *node = open;
				if (edit.Name.IsValid()) {
					const auto named = nodes.find(edit.Name.Id());
					node = named == nodes.end() ? nullptr : &named->second;
				}
				if (node != nullptr) node->Settings[edit.Key.Id()] = &edit.Value;
			}
		}

		std::vector<SubgraphParameter> parameters;
		for (const Edit &edit : expansion.Flat.Edits()) {
			if (edit.Kind != EditKind::Parameter) continue;
			const auto held = std::find_if(parameters.begin(), parameters.end(), [&](const auto &parameter) {
				return parameter.Spec.Name == edit.Name;
			});
			if (held != parameters.end()) {
				held->Targets.push_back({edit.Target, edit.Key});
				continue;
			}
			SubgraphParameter made;
			const FlatNode &node = nodes[edit.Target.Id()];
			if (const NodeKindSpec *kind = FindNodeKind(node.Kind))
				for (const ParameterSpec &spec : kind->Params)
					if (spec.Name == edit.Key) made.Spec = spec;
			made.Spec.Name = edit.Name;
			made.Spec.Label = std::string(edit.Name.Text());
			if (const auto set = node.Settings.find(edit.Key.Id()); set != node.Settings.end())
				made.Spec.Default = *set->second;
			made.Targets.push_back({edit.Target, edit.Key});
			parameters.push_back(std::move(made));
		}
		return parameters;
	}

	std::vector<SubgraphInstance> CompositesOf(const PipelineDocument &document) {
		std::vector<SubgraphInstance> composites;
		bool open = false;
		for (const Edit &edit : document.Edits()) {
			if (edit.Kind == EditKind::AddNode) {
				open = edit.NodeKind == core::Name(COMPOSITE_KIND);
				if (open) composites.push_back({.Path = edit.Name});
			} else if (edit.Kind == EditKind::AddResource || edit.Kind == EditKind::Enable) {
				open = false;
			}
			if (!open || edit.Kind != EditKind::Set ||
				(edit.Name.IsValid() && edit.Name != composites.back().Path))
				continue;
			if (edit.Key == core::Name(COMPOSITE_GRAPH_SETTING))
				composites.back().Graph = core::Name(edit.Value);
			std::string_view digits = edit.Value;
			if (edit.Key == core::Name(COMPOSITE_VERSION_SETTING) &&
				!graphcore::text::TakeUnsigned(digits, composites.back().WiredFor))
				composites.back().WiredFor = 0;
		}
		return composites;
	}

	uint32_t VersionOf(const PipelineDocument &document) {
		uint32_t version = 1;
		for (const Edit &edit : document.Edits())
			if (edit.Kind == EditKind::Version) version = edit.Number;
		return version;
	}

	uint64_t RevisionOf(const PipelineDocument &document, const PipelineSet *library) {
		return Revisions(library).Of(document);
	}

	std::string RevisionText(uint64_t revision) {
		return std::format("{:016x}", revision);
	}

	bool IsPublishedName(core::Name name) {
		if (!name.IsValid()) return false;
		const std::string_view text = name.Text();
		const size_t at = text.rfind('@');
		if (at == std::string_view::npos || at == 0) return false;
		std::string_view digits = text.substr(at + 1);
		uint32_t version = 0;
		return graphcore::text::TakeUnsigned(digits, version) && graphcore::text::AtEnd(digits) &&
			   version > 0;
	}

	core::Name PublishSubgraph(PipelineSet &set, core::Name name, std::string &error) {
		const PipelineDocument *document = Held(&set, name);
		if (document == nullptr || !IsSubgraph(*document)) {
			error = "no subgraph is called " + Quoted(name);
			return {};
		}
		if (IsPublishedName(name)) {
			error = Quoted(name) + " is published already";
			return {};
		}
		PipelineExpansion expansion;
		PipelineDocumentError refused;
		if (ExpandDocument(*document, &set, expansion, refused) != Status::Ok) {
			error = std::move(refused.Reason);
			return {};
		}
		const core::Name published = PublishedName(name, VersionOf(*document));
		if (const PipelineDocument *held = set.Find(published)) {
			if (RevisionOf(*held) == RevisionOf(expansion.Flat)) return published;
			error = Quoted(published) + " is published with other content; raise the version of " +
					Quoted(name) + " to publish this one";
			return {};
		}
		set.Set(published, std::move(expansion.Flat));
		return published;
	}

	std::vector<SubgraphInstance>
	InstancesIn(const PipelineSet &set, core::Name document, const PipelineDocument &source) {
		std::vector<SubgraphInstance> instances;
		Instances(set, document, source, {}, 1, instances);
		return instances;
	}

	std::string ReplacementPlan::Summary() const {
		const auto counted = [](size_t count, const char *noun) {
			return std::to_string(count) + ' ' + noun + (count == 1 ? "" : "s");
		};
		return counted(Touched.size(), "instance") + " in " + counted(Frames.size(), "frame");
	}

	ReplacementPlan
	PlanReplacement(const PipelineSet &before, const PipelineSet &after, const PipelineAdmission &admit) {
		ReplacementPlan plan;
		if (before.Revision() == after.Revision()) return plan;
		for (const core::Name name : before.Names()) {
			const PipelineDocument *now = after.Find(name);
			if (now != nullptr && std::ranges::equal(now->Edits(), before.Find(name)->Edits())) continue;
			plan.Changed.push_back(name);
			if (!IsPublishedName(name) ||
				(now != nullptr && RevisionOf(*now) == RevisionOf(*before.Find(name))))
				continue;
			plan.Refused = name;
			plan.Reason =
				"a published subgraph never changes; edit the subgraph it was made from and publish "
				"that as a new version";
			return plan;
		}
		for (const core::Name name : after.Names())
			if (before.Find(name) == nullptr) plan.Changed.push_back(name);

		// Subgraphs first: a frame that uses a broken one is broken too, and the subgraph
		// is the one to name.
		for (const core::Name name : plan.Changed) {
			const PipelineDocument *document = after.Find(name);
			if (document == nullptr || !IsSubgraph(*document) || admit(*document, after, plan.Reason))
				continue;
			plan.Refused = name;
			return plan;
		}

		// A frame nobody edited can still name one that is gone.
		const bool lost = std::any_of(plan.Changed.begin(), plan.Changed.end(), [&](core::Name name) {
			const PipelineDocument *held = after.Find(name);
			return held == nullptr || IsSubgraph(*held);
		});
		Revisions was(&before);
		Revisions is(&after);
		for (const core::Name name : after.Names()) {
			const PipelineDocument &document = *after.Find(name);
			if (IsSubgraph(document)) continue;
			const PipelineDocument *old = before.Find(name);
			const bool edited =
				std::find(plan.Changed.begin(), plan.Changed.end(), name) != plan.Changed.end();
			// The revision is the cheap answer, and says no more than that a line changed.
			if (old != nullptr &&
				(was.Of(*old) == is.Of(document) || SameFlat(*old, before, document, after))) {
				if (lost) plan.Reason = InnerFrameFault(document, after);
				if (plan.Reason.empty() || !InnerFrameFault(*old, before).empty()) continue;
				plan.Refused = name;
				return plan;
			}
			plan.Frames.push_back(name);
			for (SubgraphInstance &instance : InstancesIn(after, name, document))
				if (was.OfNamed(instance.Graph) != is.OfNamed(instance.Graph))
					plan.Touched.push_back(std::move(instance));
			if (admit(document, after, plan.Reason)) {
				if (edited) plan.Reason = InnerFrameFault(document, after);
				if (plan.Reason.empty()) continue;
				plan.Refused = name;
				return plan;
			}
			// A frame nobody edited that was broken before is not this edit's doing.
			std::string ignored;
			if (!edited && old != nullptr && !admit(*old, before, ignored)) {
				plan.Reason.clear();
				continue;
			}
			plan.Refused = name;
			return plan;
		}
		plan.Reason.clear();
		return plan;
	}

	bool MigrateComposite(
		PipelineDocument &document,
		const PipelineSet *library,
		core::Name composite,
		std::string &error,
		core::Name onto
	) {
		const std::vector<SubgraphInstance> composites = CompositesOf(document);
		const auto found =
			std::find_if(composites.begin(), composites.end(), [&](const SubgraphInstance &placed) {
				return placed.Path == composite;
			});
		if (found == composites.end()) {
			error = "this document has no composite " + Quoted(composite);
			return false;
		}
		const core::Name target = onto.IsValid() ? onto : found->Graph;
		const PipelineDocument *inner = Held(library, target);
		if (inner == nullptr) {
			error = "no subgraph is called " + Quoted(target);
			return false;
		}
		// One that states no version was wired for whatever it names now.
		uint32_t from = found->WiredFor;
		if (from == 0)
			if (const PipelineDocument *named = Held(library, found->Graph)) from = VersionOf(*named);
		const std::string now = std::to_string(VersionOf(*inner));
		std::vector<Edit> steps;
		for (const Edit &edit : inner->Edits())
			if (edit.Kind == EditKind::Migrate && edit.Number >= from) steps.push_back(edit);
		std::stable_sort(steps.begin(), steps.end(), [](const Edit &left, const Edit &right) {
			return left.Number < right.Number;
		});

		PipelineDocument made;
		bool open = false;
		for (const Edit &line : document.Edits()) {
			if (line.Kind == EditKind::AddNode)
				open = line.Name == composite;
			else if (line.Kind == EditKind::AddResource || line.Kind == EditKind::Enable)
				open = false;
			Edit edit = line;
			const bool row = open && (edit.Kind == EditKind::Reads || edit.Kind == EditKind::Writes);
			const bool setting =
				edit.Kind == EditKind::Set && (edit.Name.IsValid() ? edit.Name == composite : open);
			if (setting && edit.Key == core::Name(COMPOSITE_VERSION_SETTING)) continue;
			if (setting && edit.Key == core::Name(COMPOSITE_GRAPH_SETTING)) {
				edit.Value = std::string(target.Text());
				made.Record(std::move(edit));
				made.Record(
					{.Kind = EditKind::Set, .Key = core::Name(COMPOSITE_VERSION_SETTING), .Value = now}
				);
				continue;
			}
			// A parameter of this document may drive one of the composite's.
			const bool drives = edit.Kind == EditKind::Parameter && edit.Target == composite;
			if (setting || drives || (row && edit.Target.IsValid())) {
				const core::Name was = edit.Key.IsValid() ? edit.Key : edit.Target;
				const std::string_view side = setting || drives				 ? "parameter"
											  : edit.Kind == EditKind::Reads ? "input"
																			 : "output";
				const core::Name renamed = MigratedName(steps, side, was, from);
				if (!renamed.IsValid()) continue;
				if (renamed != was) edit.Key = row && renamed == edit.Target ? core::Name{} : renamed;
			}
			made.Record(std::move(edit));
		}
		PipelineExpansion expansion;
		PipelineDocumentError refused;
		if (ExpandDocument(made, library, expansion, refused) != Status::Ok) {
			error = std::move(refused.Reason);
			return false;
		}
		document = std::move(made);
		return true;
	}

	void RecordRenames(PipelineDocument &document, std::string_view side, std::span<const Renamed> renames) {
		const uint32_t version = VersionOf(document);
		if (version < 2) return;
		const uint32_t before = version - 1;
		const core::Name on(side);
		std::vector<Edit> edits(document.Edits().begin(), document.Edits().end());
		size_t at = 0;
		std::vector<bool> noted(renames.size(), false);
		for (size_t index = 0; index < edits.size(); ++index) {
			Edit &edit = edits[index];
			if (edit.Kind == EditKind::Version || edit.Kind == EditKind::Migrate) at = index + 1;
			if (edit.Kind != EditKind::Migrate || edit.Number != before || edit.Key != on) continue;
			const core::Name target = edit.Target;
			for (size_t each = 0; each < renames.size(); ++each) {
				// A name the older version had is noted under that name already.
				noted[each] = noted[each] || edit.Name == renames[each].Was;
				if (!target.IsValid() || target != renames[each].Was) continue;
				edit.Target = renames[each].Now;
				noted[each] = true;
			}
		}
		std::vector<Edit> added;
		for (size_t each = 0; each < renames.size(); ++each)
			if (!noted[each] && renames[each].Was != renames[each].Now)
				added.push_back(
					{.Kind = EditKind::Migrate,
					 .Name = renames[each].Was,
					 .Target = renames[each].Now,
					 .Key = on,
					 .Number = before}
				);
		edits.insert(edits.begin() + static_cast<ptrdiff_t>(at), added.begin(), added.end());
		document.Clear();
		for (Edit &edit : edits)
			// One that got its first name back needs no line.
			if (edit.Kind != EditKind::Migrate || edit.Number != before || edit.Key != on ||
				edit.Name != edit.Target)
				document.Record(std::move(edit));
	}

	std::vector<core::Name> UnchangedResources(const RenderGraph &before, const RenderGraph &after) {
		// Per resource, everything that decided its content: its descriptor, then each
		// enabled node that wrote it with that node's settings and what it read. A read
		// of history nobody wrote yet sees the descriptor alone, which is the same in
		// both graphs exactly when the resource is.
		const auto fingerprints = [](const RenderGraph &graph) {
			std::unordered_map<uint32_t, uint64_t> of;
			for (uint32_t value = 1; value <= graph.ResourceCount(); ++value) {
				const ResourceDesc &desc = *graph.FindResourceDesc({value});
				uint64_t hash = ang::HashText(ang::HASH_SEED, desc.Name.Text());
				for (const uint64_t field :
					 {static_cast<uint64_t>(desc.Kind),
					  static_cast<uint64_t>(desc.Format),
					  static_cast<uint64_t>(desc.Width),
					  static_cast<uint64_t>(desc.Height),
					  static_cast<uint64_t>(desc.Divisor),
					  static_cast<uint64_t>(desc.Access),
					  static_cast<uint64_t>(desc.Samples),
					  static_cast<uint64_t>(desc.Depth),
					  static_cast<uint64_t>(desc.Layers),
					  static_cast<uint64_t>(desc.FirstMip),
					  static_cast<uint64_t>(desc.MipCount),
					  static_cast<uint64_t>(desc.ColourSpace),
					  static_cast<uint64_t>(desc.AlphaSpace),
					  static_cast<uint64_t>(desc.BufferStride),
					  static_cast<uint64_t>(desc.Lifetime),
					  static_cast<uint64_t>(desc.HistoryGeneration)})
					hash = ang::HashMix(hash, field);
				of[value] = hash;
			}
			for (uint32_t value = 1; value <= graph.Count(); ++value) {
				const Node &node = *graph.Find({value});
				if (!node.Enabled) continue;
				uint64_t hash = ang::HashText(ang::HASH_SEED, node.Kind.Text());
				hash = ang::HashMix(hash, static_cast<uint64_t>(node.Scope));
				for (const NodeParameter &parameter : node.Parameters)
					hash = ang::HashText(ang::HashText(hash, parameter.Key.Text()), parameter.Value);
				for (size_t slot = 0; slot < node.Reads.size(); ++slot)
					hash = ang::HashMix(
						ang::HashText(hash, node.ReadPorts[slot].Text()), of.at(node.Reads[slot].Value)
					);
				for (size_t slot = 0; slot < node.Writes.size(); ++slot) {
					uint64_t &written = of.at(node.Writes[slot].Value);
					written = ang::HashMix(ang::HashText(written, node.WritePorts[slot].Text()), hash);
				}
			}
			return of;
		};

		const std::unordered_map<uint32_t, uint64_t> old = fingerprints(before);
		std::unordered_map<uint32_t, uint64_t> oldByName;
		for (uint32_t value = 1; value <= before.ResourceCount(); ++value)
			oldByName[before.FindResourceDesc({value})->Name.Id()] = old.at(value);
		const std::unordered_map<uint32_t, uint64_t> now = fingerprints(after);
		std::vector<core::Name> unchanged;
		for (uint32_t value = 1; value <= after.ResourceCount(); ++value) {
			const ResourceDesc &desc = *after.FindResourceDesc({value});
			const auto held = oldByName.find(desc.Name.Id());
			if (held != oldByName.end() && held->second == now.at(value)) unchanged.push_back(desc.Name);
		}
		return unchanged;
	}
}
