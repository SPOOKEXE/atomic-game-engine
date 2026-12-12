#include "PipelineInternal.hpp"

#include <engine/graph/PipelineDocument.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace engine::graph {

	namespace {
		using Status = PipelineDocumentStatus;

		core::Name Under(core::Name composite, core::Name inner) {
			return core::Name(std::string(composite.Text()) + '/' + std::string(inner.Text()));
		}

		// A document with its composites inlined, still in pieces so that an outer
		// document can rename, rebind and switch what is in it.
		struct FlatFrame {
			struct FlatNode {
				Edit Declared;
				// Its `reads`, `writes` and `set` lines.
				std::vector<Edit> Body;
				// Its own state, whatever the composites around it say.
				bool Enabled = true;
				// The composites it sits in, outermost first. Empty for a plain node.
				std::vector<core::Name> Inside;
			};

			// Declarations in document order: a resource edit, or a node by index.
			struct Item {
				std::vector<Edit> Resource;
				size_t Node = 0;
			};

			std::vector<Item> Items;
			std::vector<FlatNode> Nodes;
			std::unordered_map<uint32_t, size_t> NodeAt;
			// Every resource a line declares or writes, in first-seen order.
			std::vector<core::Name> Resources;
			std::unordered_set<uint32_t> Known;
			std::unordered_set<uint32_t> Declared;
			// Composite path to whether it is switched on.
			std::unordered_map<uint32_t, bool> Composites;
			std::vector<Edit> Canvas;
			std::vector<Edit> Boundary;

			void Know(core::Name resource) {
				if (Known.insert(resource.Id()).second) Resources.push_back(resource);
			}

			void AddNode(FlatNode node) {
				NodeAt[node.Declared.Name.Id()] = Nodes.size();
				Items.push_back({.Resource = {}, .Node = Nodes.size()});
				Nodes.push_back(std::move(node));
			}

			void AddResource(Edit edit) {
				Know(edit.Name);
				Declared.insert(edit.Name.Id());
				Items.push_back({.Resource = {std::move(edit)}, .Node = 0});
			}
		};

		// A composite whose lines are still being read.
		struct OpenComposite {
			Edit Declared;
			core::Name Graph;
			std::vector<Edit> Binds;
			// Settings aimed by name at the nodes it is about to add.
			std::vector<Edit> Inner;
		};

		class Expander {
		  public:
			Expander(const PipelineSet *library, PipelineDocumentError &error)
				: Library(library), Error(error) {}

			Status Expand(const PipelineDocument &document, FlatFrame &out) {
				// Names this document declares are taken before any composite gets to
				// use them, wherever their lines stand.
				std::unordered_set<uint32_t> nodeNames;
				std::unordered_set<uint32_t> resourceNames;
				for (const Edit &edit : document.Edits()) {
					if (edit.Kind == EditKind::AddNode) nodeNames.insert(edit.Name.Id());
					if (edit.Kind == EditKind::AddResource) resourceNames.insert(edit.Name.Id());
					if (edit.Kind == EditKind::Writes) resourceNames.insert(edit.Target.Id());
				}

				std::unique_ptr<OpenComposite> composite;
				FlatFrame::FlatNode node;
				bool building = false;
				const auto close = [&] {
					if (building) out.AddNode(std::exchange(node, {}));
					building = false;
					if (composite == nullptr) return Status::Ok;
					const auto closing = std::move(composite);
					const Status inlined = Inline(*closing, nodeNames, resourceNames, out);
					if (inlined != Status::Ok) return inlined;
					for (const Edit &edit : closing->Inner)
						if (const Status set = SetByName(edit, out); set != Status::Ok) return set;
					return Status::Ok;
				};

				for (const Edit &edit : document.Edits()) {
					if (edit.Kind == EditKind::AddResource || edit.Kind == EditKind::AddNode ||
						edit.Kind == EditKind::Enable)
						if (const Status closed = close(); closed != Status::Ok) return closed;

					switch (edit.Kind) {
					case EditKind::AddResource:
						if (out.Known.contains(edit.Name.Id()))
							return Deny(
								Status::Refused,
								edit.Name,
								"resource " + Quoted(edit.Name) + " is already declared above this line"
							);
						out.AddResource(edit);
						break;

					case EditKind::AddNode:
						if (out.NodeAt.contains(edit.Name.Id()) || out.Composites.contains(edit.Name.Id()))
							return Deny(
								Status::Refused,
								edit.Name,
								"node " + Quoted(edit.Name) + " is already declared above this line"
							);
						if (edit.NodeKind == core::Name(COMPOSITE_KIND)) {
							composite = std::make_unique<OpenComposite>();
							composite->Declared = edit;
						} else {
							building = true;
							node.Declared = edit;
						}
						break;

					case EditKind::Reads:
					case EditKind::Writes:
						if (composite != nullptr) {
							composite->Binds.push_back(edit);
							break;
						}
						if (!building)
							return Deny(Status::UnknownName, edit.Target, "no node is open above it");
						if (edit.Kind == EditKind::Writes && edit.Target.IsValid()) out.Know(edit.Target);
						if (edit.Target.IsValid() && !out.Known.contains(edit.Target.Id()))
							return Deny(
								Status::UnknownName,
								edit.Target,
								"node " + Quoted(node.Declared.Name) + " reads " + Quoted(edit.Target) +
									", which nothing above it declares or writes"
							);
						node.Body.push_back(edit);
						break;

					case EditKind::Set: {
						const core::Name open = composite != nullptr ? composite->Declared.Name
												: building			 ? node.Declared.Name
																	 : core::Name{};
						if (edit.Name.IsValid() && edit.Name != open) {
							if (composite != nullptr) {
								composite->Inner.push_back(edit);
								break;
							}
							if (const Status set = SetByName(edit, out); set != Status::Ok) return set;
							break;
						}
						if (composite != nullptr) {
							if (edit.Key != core::Name(COMPOSITE_GRAPH_SETTING))
								return Deny(
									Status::BadSetting,
									edit.Key,
									"composite " + Quoted(open) + " takes only `graph`, not " +
										Quoted(edit.Key) + "; set it on an inner node by name"
								);
							composite->Graph = core::Name(edit.Value);
							break;
						}
						if (!building) return Deny(Status::UnknownName, edit.Key, "no node is open above it");
						node.Body.push_back(edit);
						break;
					}

					case EditKind::Enable:
						if (const auto found = out.NodeAt.find(edit.Name.Id()); found != out.NodeAt.end()) {
							out.Nodes[found->second].Enabled = edit.Enabled;
						} else if (const auto inner = out.Composites.find(edit.Name.Id());
								   inner != out.Composites.end()) {
							inner->second = edit.Enabled;
						} else {
							return Deny(
								Status::UnknownName,
								edit.Name,
								"no node " + Quoted(edit.Name) + " is declared above it"
							);
						}
						break;

					case EditKind::Input:
					case EditKind::Output:
						out.Boundary.push_back(edit);
						break;

					case EditKind::Move:
					case EditKind::Group:
					case EditKind::Comment:
					case EditKind::Mute:
					case EditKind::Preview:
						out.Canvas.push_back(edit);
						break;
					}
				}
				if (const Status closed = close(); closed != Status::Ok) return closed;
				return CheckBoundary(out);
			}

		  private:
			Status Deny(Status status, core::Name offender, std::string reason) {
				return Refuse(Error, status, offender, std::move(reason));
			}

			Status SetByName(const Edit &edit, FlatFrame &out) {
				const auto found = out.NodeAt.find(edit.Name.Id());
				if (found == out.NodeAt.end()) {
					if (out.Composites.contains(edit.Name.Id()))
						return Deny(
							Status::BadSetting,
							edit.Key,
							"composite " + Quoted(edit.Name) + " takes only `graph`, on its own lines"
						);
					return Deny(
						Status::UnknownName,
						edit.Name,
						"no node " + Quoted(edit.Name) + " is declared above it"
					);
				}
				std::vector<Edit> &body = out.Nodes[found->second].Body;
				std::erase_if(body, [&](const Edit &existing) {
					return existing.Kind == EditKind::Set && existing.Key == edit.Key;
				});
				Edit own = edit;
				own.Name = {};
				body.push_back(std::move(own));
				return Status::Ok;
			}

			// The subgraph a composite names, flattened once per expansion.
			Status Subgraph(core::Name name, std::shared_ptr<const FlatFrame> &out) {
				if (std::find(Open.begin(), Open.end(), name) != Open.end())
					return Deny(
						Status::RecursiveSubgraph, name, "subgraph " + Quoted(name) + " contains itself"
					);
				if (const auto done = Done.find(name.Id()); done != Done.end()) {
					out = done->second;
					return Status::Ok;
				}
				const PipelineDocument *document = Library == nullptr ? nullptr : Library->Find(name);
				if (document == nullptr) document = BuiltinSubgraph(name);
				if (document == nullptr)
					return Deny(
						Status::UnknownSubgraph,
						name,
						"no pipeline in this set and no built-in subgraph is called " + Quoted(name)
					);
				if (!IsSubgraph(*document))
					return Deny(
						Status::NotSubgraph,
						name,
						"pipeline " + Quoted(name) +
							" has no `input` or `output` line, so it is a whole frame"
					);
				if (Open.size() >= MAXIMUM_SUBGRAPH_DEPTH)
					return Deny(
						Status::TooDeep,
						name,
						"composites nest more than " + std::to_string(MAXIMUM_SUBGRAPH_DEPTH) + " deep at " +
							Quoted(name)
					);

				auto flat = std::make_shared<FlatFrame>();
				Open.push_back(name);
				const Status expanded = Expand(*document, *flat);
				Open.pop_back();
				if (expanded != Status::Ok) return expanded;
				out = flat;
				Done.emplace(name.Id(), std::move(flat));
				return Status::Ok;
			}

			// Puts a composite's nodes and resources into the document around it.
			Status Inline(
				const OpenComposite &composite,
				std::unordered_set<uint32_t> &nodeNames,
				std::unordered_set<uint32_t> &resourceNames,
				FlatFrame &out
			) {
				const core::Name name = composite.Declared.Name;
				const std::string who = "composite " + Quoted(name);
				if (!name.IsValid()) return Deny(Status::Refused, name, "a composite has no name");
				if (!composite.Graph.IsValid())
					return Deny(
						Status::UnknownSubgraph, name, who + " names no subgraph; add a `set \"graph\"` line"
					);

				std::shared_ptr<const FlatFrame> inner;
				if (const Status found = Subgraph(composite.Graph, inner); found != Status::Ok) {
					Error.Reason = who + ": " + Error.Reason;
					return found;
				}

				// Boundary resources to the caller's, and the optional ones nobody gave.
				std::unordered_map<uint32_t, core::Name> bound;
				std::unordered_set<uint32_t> absent;
				if (const Status binds = Bind(composite, *inner, out, bound, absent); binds != Status::Ok)
					return binds;

				for (const auto &node : inner->Nodes)
					if (node.Declared.Scope != composite.Declared.Scope)
						return Deny(
							Status::ScopeMismatch,
							node.Declared.Name,
							who + " runs per " + Describe(composite.Declared.Scope) + " but its node " +
								Quoted(node.Declared.Name) + " runs per " + Describe(node.Declared.Scope)
						);

				for (const auto &[path, on] : inner->Composites) {
					const core::Name outer = Under(name, core::Name::FromId(path));
					out.Composites.emplace(outer.Id(), on);
					nodeNames.insert(outer.Id());
				}
				out.Composites.emplace(name.Id(), true);

				std::unordered_map<uint32_t, core::Name> nodeName;
				for (const auto &node : inner->Nodes)
					if (!Place(node.Declared.Name, name, nodeNames, nodeName[node.Declared.Name.Id()]))
						return Deny(
							Status::Refused,
							node.Declared.Name,
							who + " adds a node " + Quoted(node.Declared.Name) +
								" and both names for it are taken"
						);
				std::unordered_map<uint32_t, core::Name> resourceName = bound;
				for (const core::Name resource : inner->Resources) {
					if (bound.contains(resource.Id()) || absent.contains(resource.Id())) continue;
					if (!Place(resource, name, resourceNames, resourceName[resource.Id()]))
						return Deny(
							Status::Refused,
							resource,
							who + " adds a resource " + Quoted(resource) + " and both names for it are taken"
						);
				}

				for (const FlatFrame::Item &item : inner->Items) {
					if (!item.Resource.empty()) {
						Edit resource = item.Resource.front();
						if (absent.contains(resource.Name.Id())) continue;
						const bool given = bound.contains(resource.Name.Id());
						resource.Name = resourceName.at(resource.Name.Id());
						// The caller's own descriptor wins over the subgraph's.
						if (given && out.Known.contains(resource.Name.Id())) continue;
						out.AddResource(std::move(resource));
						continue;
					}
					FlatFrame::FlatNode node = inner->Nodes[item.Node];
					node.Declared.Name = nodeName.at(node.Declared.Name.Id());
					node.Inside.insert(node.Inside.begin(), name);
					for (size_t index = 1; index < node.Inside.size(); ++index)
						node.Inside[index] = Under(name, node.Inside[index]);
					std::erase_if(node.Body, [&](const Edit &edit) {
						return edit.Kind == EditKind::Reads && absent.contains(edit.Target.Id());
					});
					for (Edit &edit : node.Body) {
						if (edit.Kind == EditKind::Set || !edit.Target.IsValid()) continue;
						edit.Target = resourceName.at(edit.Target.Id());
						if (edit.Kind == EditKind::Writes) out.Know(edit.Target);
					}
					out.AddNode(std::move(node));
				}
				// Subgraphs inside subgraphs multiply, so the graph's own limits are
				// applied at every level rather than once at the end.
				if (out.Nodes.size() > RenderGraph::MAXIMUM_NODES ||
					out.Resources.size() > RenderGraph::MAXIMUM_RESOURCES)
					return Deny(
						Status::Refused,
						name,
						who + " takes the document past " + std::to_string(RenderGraph::MAXIMUM_NODES) +
							" nodes or " + std::to_string(RenderGraph::MAXIMUM_RESOURCES) + " resources"
					);
				return Status::Ok;
			}

			// Keeps a free name, or puts it under the composite's.
			static bool Place(
				core::Name inner, core::Name composite, std::unordered_set<uint32_t> &taken, core::Name &out
			) {
				out = taken.contains(inner.Id()) ? Under(composite, inner) : inner;
				return taken.insert(out.Id()).second;
			}

			Status Bind(
				const OpenComposite &composite,
				const FlatFrame &inner,
				const FlatFrame &outer,
				std::unordered_map<uint32_t, core::Name> &bound,
				std::unordered_set<uint32_t> &absent
			) {
				const std::string who = "composite " + Quoted(composite.Declared.Name);
				std::unordered_set<uint32_t> given[2];
				for (const Edit &bind : composite.Binds) {
					// An empty slot, as it is on a plain node.
					if (!bind.Target.IsValid()) continue;
					const core::Name port = bind.Key.IsValid() ? bind.Key : bind.Target;
					const bool input = bind.Kind == EditKind::Reads;
					const EditKind side = input ? EditKind::Input : EditKind::Output;
					const bool exists =
						std::any_of(inner.Boundary.begin(), inner.Boundary.end(), [&](const Edit &edit) {
							return edit.Kind == side && edit.Name == port;
						});
					if (!exists)
						return Deny(
							Status::UnknownPort,
							port,
							who + " has no " + (input ? "input " : "output ") + Quoted(port) + "; " +
								Ports(inner, side)
						);
					if (!given[input ? 0 : 1].insert(port.Id()).second)
						return Deny(
							Status::UnknownPort,
							port,
							who + " binds its " + (input ? "input " : "output ") + Quoted(port) + " twice"
						);
					if (input && !outer.Known.contains(bind.Target.Id()))
						return Deny(
							Status::UnknownName,
							bind.Target,
							who + " reads " + Quoted(bind.Target) +
								", which nothing above it declares or writes"
						);
					const auto [existing, fresh] = bound.emplace(port.Id(), bind.Target);
					if (!fresh && existing->second != bind.Target)
						return Deny(
							Status::UnknownPort,
							port,
							who + " reads and writes " + Quoted(port) +
								" in place, so both lines must name one resource, not " +
								Quoted(existing->second) + " and " + Quoted(bind.Target)
						);
				}
				for (const Edit &edit : inner.Boundary) {
					if (edit.Kind != EditKind::Input || given[0].contains(edit.Name.Id())) continue;
					if (!edit.Optional)
						return Deny(
							Status::UnboundInput,
							edit.Name,
							who + " needs its input " + Quoted(edit.Name) + "; add a `reads` line for it"
						);
					absent.insert(edit.Name.Id());
				}
				return Status::Ok;
			}

			static std::string Ports(const FlatFrame &inner, EditKind side) {
				std::string list;
				for (const Edit &edit : inner.Boundary)
					if (edit.Kind == side) list += (list.empty() ? "" : ", ") + Quoted(edit.Name);
				return list.empty() ? "it has none" : "it has " + list;
			}

			Status CheckBoundary(const FlatFrame &flat) {
				for (size_t index = 0; index < flat.Boundary.size(); ++index) {
					const Edit &edit = flat.Boundary[index];
					const std::string who = std::string(Describe(edit.Kind)) + ' ' + Quoted(edit.Name);
					if (!flat.Known.contains(edit.Name.Id()))
						return Deny(
							Status::UnknownName,
							edit.Name,
							who + " names a resource this document never declares"
						);
					for (size_t earlier = 0; earlier < index; ++earlier)
						if (flat.Boundary[earlier].Kind == edit.Kind &&
							flat.Boundary[earlier].Name == edit.Name)
							return Deny(Status::BadInput, edit.Name, who + " is listed twice");
					if (edit.Kind != EditKind::Input || !edit.Optional) continue;
					for (const auto &node : flat.Nodes)
						if (const Status checked = CheckOptional(node, edit.Name); checked != Status::Ok)
							return checked;
				}
				return Status::Ok;
			}

			// An optional input disappears when nobody binds it, so every node that
			// reads it has to be able to run without.
			Status CheckOptional(const FlatFrame::FlatNode &node, core::Name input) {
				const NodeKindSpec *kind = FindNodeKind(node.Declared.NodeKind);
				size_t slot = 0;
				for (const Edit &edit : node.Body) {
					if (edit.Kind == EditKind::Writes && edit.Target == input)
						return Deny(
							Status::BadInput,
							input,
							"input " + Quoted(input) + " cannot be optional: node " +
								Quoted(node.Declared.Name) + " writes it"
						);
					if (edit.Kind != EditKind::Reads) continue;
					const size_t position = slot++;
					if (edit.Target != input || kind == nullptr) continue;
					for (size_t index = 0; index < kind->Inputs.size(); ++index) {
						const PortSpec &port = kind->Inputs[index];
						if (edit.Key.IsValid() ? port.Name != edit.Key : index != position) continue;
						if (port.Required)
							return Deny(
								Status::BadInput,
								input,
								"input " + Quoted(input) + " cannot be optional: node " +
									Quoted(node.Declared.Name) + " needs its port " + Quoted(port.Name)
							);
					}
				}
				return Status::Ok;
			}

			const PipelineSet *Library;
			PipelineDocumentError &Error;
			// The subgraphs being expanded, outermost first.
			std::vector<core::Name> Open;
			std::unordered_map<uint32_t, std::shared_ptr<const FlatFrame>> Done;
		};

		bool HasComposite(const PipelineDocument &document) {
			const core::Name composite(COMPOSITE_KIND);
			return std::any_of(document.Edits().begin(), document.Edits().end(), [&](const Edit &edit) {
				return edit.Kind == EditKind::AddNode && edit.NodeKind == composite;
			});
		}
	}

	bool IsSubgraph(const PipelineDocument &document) {
		return std::any_of(document.Edits().begin(), document.Edits().end(), [](const Edit &edit) {
			return edit.Kind == EditKind::Input || edit.Kind == EditKind::Output;
		});
	}

	std::vector<core::Name> FrameNames(const PipelineSet &set) {
		std::vector<core::Name> names;
		for (const core::Name name : set.Names())
			if (!IsSubgraph(*set.Find(name))) names.push_back(name);
		return names;
	}

	std::unordered_map<uint32_t, core::Name>
	MergePipelines(PipelineSet &into, const PipelineSet &from, std::string_view prefix) {
		std::unordered_map<uint32_t, core::Name> names;
		const auto rename = [&](core::Name name) {
			const std::string base = std::string(prefix) + "/" + std::string(name.Text());
			core::Name free(base);
			for (uint32_t suffix = 2; into.Find(free) != nullptr || from.Find(free) != nullptr; ++suffix)
				free = core::Name(base + " " + std::to_string(suffix));
			names[name.Id()] = free;
		};
		for (const core::Name name : from.Names()) {
			names[name.Id()] = name;
			const PipelineDocument *existing = into.Find(name);
			if (existing == nullptr ? BuiltinSubgraph(name) != nullptr
									: Write(*existing) != Write(*from.Find(name)))
				rename(name);
		}

		// A `graph` setting on a composite, which is the only edit that names
		// another document.
		const auto eachReference = [](std::vector<Edit> &edits, const auto &visit) {
			bool composite = false;
			for (Edit &edit : edits) {
				if (edit.Kind == EditKind::AddNode) composite = edit.NodeKind == core::Name(COMPOSITE_KIND);
				if (composite && edit.Kind == EditKind::Set &&
					edit.Key == core::Name(COMPOSITE_GRAPH_SETTING))
					visit(edit);
			}
		};
		const auto renamed = [&](const std::string &name) {
			const auto found = names.find(core::Name(name).Id());
			return found == names.end() || found->second.Text() == name ? core::Name{} : found->second;
		};
		const auto editsOf = [&](core::Name name) {
			const std::span<const Edit> edits = from.Find(name)->Edits();
			return std::vector<Edit>(edits.begin(), edits.end());
		};
		for (bool settled = false; !settled;) {
			settled = true;
			for (const core::Name name : from.Names()) {
				if (names.at(name.Id()) != name || into.Find(name) == nullptr) continue;
				std::vector<Edit> edits = editsOf(name);
				bool moved = false;
				eachReference(edits, [&](Edit &edit) { moved = moved || renamed(edit.Value).IsValid(); });
				if (!moved) continue;
				rename(name);
				settled = false;
			}
		}

		for (const core::Name name : from.Names()) {
			std::vector<Edit> edits = editsOf(name);
			eachReference(edits, [&](Edit &edit) {
				if (const core::Name now = renamed(edit.Value); now.IsValid())
					edit.Value = std::string(now.Text());
			});
			PipelineDocument arriving;
			for (Edit &edit : edits)
				arriving.Record(std::move(edit));
			into.Set(names.at(name.Id()), std::move(arriving));
		}
		return names;
	}

	PipelineDocumentStatus ExpandDocument(
		const PipelineDocument &document,
		const PipelineSet *library,
		PipelineExpansion &out,
		PipelineDocumentError &error
	) {
		out = {};
		const bool composites = HasComposite(document);
		if (!composites && !IsSubgraph(document)) {
			out.Flat = document;
			return Status::Ok;
		}

		FlatFrame flat;
		if (const Status expanded = Expander(library, error).Expand(document, flat); expanded != Status::Ok)
			return expanded;
		if (!composites) {
			out.Flat = document;
			return Status::Ok;
		}

		for (FlatFrame::Item &item : flat.Items) {
			if (!item.Resource.empty()) {
				out.Flat.Record(std::move(item.Resource.front()));
				continue;
			}
			FlatFrame::FlatNode &node = flat.Nodes[item.Node];
			const core::Name name = node.Declared.Name;
			const bool enabled =
				node.Enabled && std::all_of(node.Inside.begin(), node.Inside.end(), [&](core::Name path) {
					return flat.Composites.at(path.Id());
				});
			if (!node.Inside.empty()) out.CompositeOf.emplace(name.Id(), node.Inside.back());
			out.Flat.Record(std::move(node.Declared));
			for (Edit &edit : node.Body)
				out.Flat.Record(std::move(edit));
			if (!enabled) out.Flat.Record({.Kind = EditKind::Enable, .Name = name, .Enabled = false});
		}
		for (std::vector<Edit> *rest : {&flat.Canvas, &flat.Boundary})
			for (Edit &edit : *rest)
				out.Flat.Record(std::move(edit));
		return Status::Ok;
	}

	PipelineDocument FlatDocument(const PipelineDocument &document, const PipelineSet *library) {
		PipelineExpansion expansion;
		PipelineDocumentError error;
		if (ExpandDocument(document, library, expansion, error) != Status::Ok) return {};

		PipelineDocument stated;
		std::unordered_set<uint32_t> known;
		// The open node and its lines, held back until what it declares is out.
		std::vector<Edit> node;
		size_t written = 0;
		const auto close = [&] {
			for (Edit &edit : node)
				stated.Record(std::move(edit));
			node.clear();
			written = 0;
		};
		for (const Edit &edit : expansion.Flat.Edits()) {
			const bool continues =
				edit.Kind == EditKind::Reads || edit.Kind == EditKind::Writes || edit.Kind == EditKind::Set;
			if (!continues || node.empty()) close();
			if (edit.Kind == EditKind::AddResource) known.insert(edit.Name.Id());
			if (edit.Kind == EditKind::Writes && !node.empty()) {
				const size_t position = written++;
				if (edit.Target.IsValid() && !known.contains(edit.Target.Id()))
					if (auto implied = DeclaredByPort(node.front().NodeKind, edit, position)) {
						known.insert(edit.Target.Id());
						stated.Record(std::move(*implied));
					}
			}
			if (edit.Kind == EditKind::AddNode || !node.empty())
				node.push_back(edit);
			else
				stated.Record(edit);
		}
		close();
		return stated;
	}

	std::vector<BoundaryPort> BoundaryOf(const PipelineDocument &document, const PipelineSet *library) {
		if (!IsSubgraph(document)) return {};
		const PipelineDocument flat = FlatDocument(document, library);
		RenderGraph graph;
		PipelineDocumentError error;
		if (ReplayDocument(flat, library, graph, error) != Status::Ok) return {};

		std::vector<BoundaryPort> ports;
		for (const Edit &edit : flat.Edits()) {
			if (edit.Kind != EditKind::Input && edit.Kind != EditKind::Output) continue;
			for (uint32_t index = 1; index <= graph.ResourceCount(); ++index) {
				const ResourceDesc *resource = graph.FindResourceDesc({index});
				if (resource->Name != edit.Name) continue;
				const bool input = edit.Kind == EditKind::Input;
				ports.push_back({
					.Name = edit.Name,
					.Kind = resource->Kind,
					.Format = resource->Format,
					.Direction = input ? PortDirection::Input : PortDirection::Output,
					.Required = input && !edit.Optional,
				});
			}
		}
		return ports;
	}
}
