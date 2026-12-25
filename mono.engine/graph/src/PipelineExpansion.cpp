#include "LayerExpansion.hpp"
#include "PipelineInternal.hpp"

#include <engine/core/Chars.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/Recursion.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <memory>
#include <span>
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
				// The subgraph whose line it is and its name there. Invalid for a node of
				// the document itself.
				core::Name Graph{};
				core::Name Inner{};
			};

			// A setting of a node that a parameter of this document drives.
			struct Driven {
				core::Name Parameter;
				size_t Node = 0;
				core::Name Setting;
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

			// The document's `parameter` lines, down to the nodes they reach, and the
			// same for each composite placed here, by its path.
			std::vector<Driven> Parameters;
			std::unordered_map<uint32_t, std::vector<Driven>> CompositeParameters;
			// What the parameters of a composite wired for an older version are called
			// now, by its path. Lines outside its own block use the old names as well.
			std::unordered_map<uint32_t, std::unordered_map<uint32_t, core::Name>> OldParameters;
			uint32_t Version = 1;
			// The `version` line and the `migrate` lines, oldest version first.
			std::vector<Edit> Stated;
			std::vector<Edit> Migrations;
			// Resources that came out of a composite, by flat name id.
			std::unordered_map<uint32_t, PipelineExpansion::Source> ResourceSources;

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
			// Its own `set` lines except `graph`: a version and parameters.
			std::vector<Edit> Settings;
			// Settings aimed by name at the nodes it is about to add.
			std::vector<Edit> Inner;
			std::unordered_map<uint32_t, core::Name> OldParameters;
		};

		std::string Listed(std::string list, core::Name name) {
			return std::move(list) + (list.empty() ? "" : ", ") + Quoted(name);
		}

		// Whether a setting of a node kind takes a value. A setting the kind does not
		// declare is an authored shader's own and takes any text.
		bool TakesValue(core::Name kind, core::Name setting, const std::string &value, std::string &reason) {
			const NodeKindSpec *spec = FindNodeKind(kind);
			if (spec == nullptr) return true;
			for (const ParameterSpec &parameter : spec->Params) {
				if (parameter.Name != setting) continue;
				switch (parameter.Widget) {
				case ParameterWidget::Text:
					return true;
				case ParameterWidget::Toggle:
					reason = "takes `true` or `false`";
					return value == "true" || value == "false";
				case ParameterWidget::Number: {
					double number = 0.0;
					const char *end = value.data() + value.size();
					const auto read = core::FromChars(value.data(), end, number);
					reason = "takes a number";
					if (value.empty() || read.ec != std::errc{} || read.ptr != end || !std::isfinite(number))
						return false;
					if (!parameter.HasRange || (number >= parameter.Minimum && number <= parameter.Maximum))
						return true;
					reason =
						std::format("takes a number from {:g} to {:g}", parameter.Minimum, parameter.Maximum);
					return false;
				}
				case ParameterWidget::Select:
					if (std::find(parameter.Options.begin(), parameter.Options.end(), value) !=
						parameter.Options.end())
						return true;
					reason = "takes one of:";
					for (const std::string &option : parameter.Options)
						reason += ' ' + option;
					return false;
				}
			}
			return true;
		}

		void SetOn(std::vector<Edit> &body, core::Name setting, std::string value) {
			std::erase_if(body, [&](const Edit &existing) {
				return existing.Kind == EditKind::Set && existing.Key == setting;
			});
			body.push_back({.Kind = EditKind::Set, .Key = setting, .Value = std::move(value)});
		}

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

				std::vector<const Edit *> parameters;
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
							if (edit.Key == core::Name(COMPOSITE_GRAPH_SETTING))
								composite->Graph = core::Name(edit.Value);
							else
								composite->Settings.push_back(edit);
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

					case EditKind::Version:
						out.Version = edit.Number;
						out.Stated.push_back(edit);
						break;
					case EditKind::Parameter:
						parameters.push_back(&edit);
						break;
					case EditKind::Migrate:
						out.Migrations.push_back(edit);
						break;

					case EditKind::Move:
					case EditKind::Group:
					case EditKind::Comment:
					case EditKind::Mute:
					case EditKind::Preview:
						out.Canvas.push_back(edit);
						break;

					case EditKind::Layer:
					case EditKind::At:
						return Deny(
							Status::BadLayer,
							edit.Kind == EditKind::Layer ? edit.Name : edit.Target,
							"a subgraph has no layers; the frame that places it does"
						);
					}
				}
				if (const Status closed = close(); closed != Status::Ok) return closed;
				if (const Status exposed = Expose(parameters, out); exposed != Status::Ok) return exposed;
				if (const Status boundary = CheckBoundary(out); boundary != Status::Ok) return boundary;
				return CheckMigrations(out);
			}

		  private:
			Status Deny(Status status, core::Name offender, std::string reason) {
				return Refuse(Error, status, offender, std::move(reason));
			}

			Status SetByName(const Edit &edit, FlatFrame &out) {
				const auto found = out.NodeAt.find(edit.Name.Id());
				if (found == out.NodeAt.end()) {
					if (out.Composites.contains(edit.Name.Id())) {
						Edit setting = edit;
						setting.Key = ParameterNow(out, edit.Name, edit.Key);
						return setting.Key.IsValid() ? SetParameter(edit.Name, setting, out) : Status::Ok;
					}
					return Deny(
						Status::UnknownName,
						edit.Name,
						"no node " + Quoted(edit.Name) + " is declared above it"
					);
				}
				SetOn(out.Nodes[found->second].Body, edit.Key, edit.Value);
				return Status::Ok;
			}

			// What a parameter of a composite is called now. Invalid for one that is gone.
			static core::Name ParameterNow(const FlatFrame &out, core::Name composite, core::Name parameter) {
				const auto old = out.OldParameters.find(composite.Id());
				if (old == out.OldParameters.end()) return parameter;
				const auto found = old->second.find(parameter.Id());
				return found == old->second.end() ? parameter : found->second;
			}

			// Gives one instance's parameter a value.
			Status SetParameter(core::Name composite, const Edit &edit, FlatFrame &out) {
				const std::string who = "composite " + Quoted(composite);
				if (edit.Key == core::Name(COMPOSITE_GRAPH_SETTING) ||
					edit.Key == core::Name(COMPOSITE_VERSION_SETTING))
					return Deny(
						Status::BadSetting,
						edit.Key,
						who + " takes " + Quoted(edit.Key) + " on its own lines only"
					);
				bool known = false;
				std::string names;
				core::Name last;
				for (const FlatFrame::Driven &driven : out.CompositeParameters[composite.Id()]) {
					if (driven.Parameter != last) names = Listed(std::move(names), driven.Parameter);
					last = driven.Parameter;
					if (driven.Parameter != edit.Key) continue;
					known = true;
					FlatFrame::FlatNode &node = out.Nodes[driven.Node];
					std::string reason;
					if (!TakesValue(node.Declared.NodeKind, driven.Setting, edit.Value, reason))
						return Deny(
							Status::BadSetting,
							edit.Key,
							who + " sets " + Quoted(edit.Key) + " to \"" + edit.Value + "\", and " +
								Quoted(driven.Setting) + " of its node " + Quoted(node.Declared.Name) + ' ' +
								reason
						);
					SetOn(node.Body, driven.Setting, edit.Value);
				}
				if (known) return Status::Ok;
				return Deny(
					Status::BadSetting,
					edit.Key,
					who + " has no parameter " + Quoted(edit.Key) + "; " +
						(names.empty() ? "its subgraph has none, so set it on an inner node by name"
									   : "it has " + names)
				);
			}

			// Follows each `parameter` line to the nodes it reaches, through a composite's
			// own parameters when it names one.
			Status Expose(std::span<const Edit *const> lines, FlatFrame &out) {
				for (const Edit *line : lines) {
					const std::string who = "parameter " + Quoted(line->Name);
					if (!line->Name.IsValid() || line->Name == core::Name(COMPOSITE_GRAPH_SETTING) ||
						line->Name == core::Name(COMPOSITE_VERSION_SETTING) ||
						line->Name == core::Name("enabled"))
						return Deny(
							Status::BadParameter,
							line->Name,
							who + " cannot have that name; a composite uses it"
						);
					std::vector<FlatFrame::Driven> reached;
					if (const auto node = out.NodeAt.find(line->Target.Id()); node != out.NodeAt.end()) {
						reached.push_back({line->Name, node->second, line->Key});
					} else if (const auto inner = out.CompositeParameters.find(line->Target.Id());
							   inner != out.CompositeParameters.end()) {
						const core::Name now = ParameterNow(out, line->Target, line->Key);
						for (const FlatFrame::Driven &driven : inner->second)
							if (driven.Parameter == now)
								reached.push_back({line->Name, driven.Node, driven.Setting});
						if (reached.empty())
							return Deny(
								Status::BadParameter,
								line->Name,
								who + " drives " + Quoted(line->Key) +
									", which is no parameter of composite " + Quoted(line->Target)
							);
					} else {
						return Deny(
							Status::BadParameter,
							line->Name,
							who + " drives a node " + Quoted(line->Target) + " this document does not have"
						);
					}
					for (const FlatFrame::Driven &driven : reached) {
						for (const FlatFrame::Driven &held : out.Parameters)
							if (held.Node == driven.Node && held.Setting == driven.Setting)
								return Deny(
									Status::BadParameter,
									line->Name,
									who + " drives " + Quoted(driven.Setting) + " of node " +
										Quoted(out.Nodes[driven.Node].Declared.Name) + ", which " +
										Quoted(held.Parameter) + " drives already"
								);
						out.Parameters.push_back(driven);
					}
				}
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
				if (expanded != Status::Ok) {
					// The innermost document is the one that holds the line.
					if (!std::exchange(Located, true)) Error.Reason += " (in subgraph " + Quoted(name) + ')';
					return expanded;
				}
				out = flat;
				Done.emplace(name.Id(), std::move(flat));
				return Status::Ok;
			}

			static std::string_view SideOf(EditKind row) {
				return row == EditKind::Reads ? "input" : row == EditKind::Writes ? "output" : "parameter";
			}

			// Rewrites a composite wired for an older version of its subgraph.
			Status Migrate(OpenComposite &composite, const FlatFrame &inner) {
				Migrated.clear();
				const std::string who = "composite " + Quoted(composite.Declared.Name);
				const core::Name key(COMPOSITE_VERSION_SETTING);
				uint32_t version = inner.Version;
				for (const Edit &setting : composite.Settings) {
					if (setting.Key != key) continue;
					std::string_view digits = setting.Value;
					if (!graphcore::text::TakeUnsigned(digits, version) || !graphcore::text::AtEnd(digits) ||
						version == 0)
						return Deny(
							Status::BadSetting,
							key,
							who + " states version \"" + setting.Value +
								"\", which is not a whole number from 1"
						);
				}
				std::erase_if(composite.Settings, [&](const Edit &setting) { return setting.Key == key; });
				if (version > inner.Version)
					return Deny(
						Status::NewerVersion,
						composite.Declared.Name,
						who + " is wired for version " + std::to_string(version) + " of " +
							Quoted(composite.Graph) + ", which is version " + std::to_string(inner.Version) +
							" here"
					);
				if (version == inner.Version) return Status::Ok;
				Migrated = " (it is wired for version " + std::to_string(version) + " of " +
						   Quoted(composite.Graph) + ", now version " + std::to_string(inner.Version) + ')';
				for (Edit &bind : composite.Binds) {
					if (!bind.Target.IsValid()) continue;
					const core::Name port = bind.Key.IsValid() ? bind.Key : bind.Target;
					bind.Key = MigratedName(inner.Migrations, SideOf(bind.Kind), port, version);
					if (!bind.Key.IsValid()) bind.Target = {};
				}
				for (Edit &setting : composite.Settings)
					setting.Key = MigratedName(inner.Migrations, SideOf(setting.Kind), setting.Key, version);
				std::erase_if(composite.Settings, [](const Edit &setting) { return !setting.Key.IsValid(); });
				for (const Edit &step : inner.Migrations)
					if (step.Number >= version && step.Key.Text() == "parameter")
						composite.OldParameters.emplace(
							step.Name.Id(), MigratedName(inner.Migrations, "parameter", step.Name, version)
						);
				return Status::Ok;
			}

			Status CheckMigrations(FlatFrame &flat) {
				if (flat.Version == 0)
					return Deny(Status::BadParameter, {}, "a subgraph's versions start at 1");
				std::stable_sort(
					flat.Migrations.begin(), flat.Migrations.end(), [](const Edit &left, const Edit &right) {
						return left.Number < right.Number;
					}
				);
				for (size_t index = 0; index < flat.Migrations.size(); ++index) {
					const Edit &step = flat.Migrations[index];
					const std::string_view side = step.Key.Text();
					const std::string who = "the migration of " + std::string(side) + ' ' +
											Quoted(step.Name) + " from version " +
											std::to_string(step.Number);
					if (step.Number == 0 || step.Number >= flat.Version)
						return Deny(
							Status::BadParameter,
							step.Name,
							who + " starts at no version older than this one, which is " +
								std::to_string(flat.Version)
						);
					for (size_t earlier = 0; earlier < index; ++earlier)
						if (flat.Migrations[earlier].Number == step.Number &&
							flat.Migrations[earlier].Key == step.Key &&
							flat.Migrations[earlier].Name == step.Name)
							return Deny(Status::BadParameter, step.Name, who + " is listed twice");
					const core::Name now = MigratedName(flat.Migrations, side, step.Name, step.Number);
					if (!now.IsValid()) continue;
					const bool held =
						side == "parameter"
							? std::any_of(
								  flat.Parameters.begin(),
								  flat.Parameters.end(),
								  [&](const FlatFrame::Driven &driven) { return driven.Parameter == now; }
							  )
							: std::any_of(flat.Boundary.begin(), flat.Boundary.end(), [&](const Edit &edit) {
								  return edit.Name == now && Describe(edit.Kind) == side;
							  });
					if (!held)
						return Deny(
							Status::BadParameter,
							step.Name,
							who + " ends at " + Quoted(now) + ", which this version does not have"
						);
				}
				return Status::Ok;
			}

			// Puts a composite's nodes and resources into the document around it.
			Status Inline(
				OpenComposite &composite,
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

				if (const Status migrated = Migrate(composite, *inner); migrated != Status::Ok)
					return migrated;

				// Boundary resources to the caller's, and the optional ones nobody gave.
				std::unordered_map<uint32_t, core::Name> bound;
				std::unordered_set<uint32_t> absent;
				if (const Status binds = Bind(composite, *inner, out, bound, absent); binds != Status::Ok) {
					Error.Reason += Migrated;
					return binds;
				}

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

				for (const core::Name resource : inner->Resources) {
					if (bound.contains(resource.Id()) || absent.contains(resource.Id())) continue;
					const auto deeper = inner->ResourceSources.find(resource.Id());
					PipelineExpansion::Source source{name, composite.Graph, resource};
					if (deeper != inner->ResourceSources.end()) {
						source = deeper->second;
						source.Composite = Under(name, source.Composite);
					}
					out.ResourceSources.emplace(resourceName.at(resource.Id()).Id(), source);
				}

				// Where each inner node went.
				std::vector<size_t> placed(inner->Nodes.size());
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
					if (!node.Graph.IsValid()) {
						node.Graph = composite.Graph;
						node.Inner = node.Declared.Name;
					}
					placed[item.Node] = out.Nodes.size();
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
				const auto keep = [&](core::Name path, const std::vector<FlatFrame::Driven> &parameters) {
					std::vector<FlatFrame::Driven> &kept = out.CompositeParameters[path.Id()];
					for (const FlatFrame::Driven &driven : parameters)
						kept.push_back({driven.Parameter, placed[driven.Node], driven.Setting});
				};
				keep(name, inner->Parameters);
				if (!composite.OldParameters.empty())
					out.OldParameters.emplace(name.Id(), std::move(composite.OldParameters));
				for (const auto &[path, parameters] : inner->CompositeParameters)
					keep(Under(name, core::Name::FromId(path)), parameters);
				for (const auto &[path, old] : inner->OldParameters)
					out.OldParameters.emplace(Under(name, core::Name::FromId(path)).Id(), old);
				for (const Edit &setting : composite.Settings)
					if (const Status set = SetParameter(name, setting, out); set != Status::Ok) {
						Error.Reason += Migrated;
						return set;
					}

				// Subgraphs inside subgraphs multiply, so the graph's own limits are
				// applied at every level rather than once at the end.
				// Composites count by themselves, since one need not hold any node.
				if (out.Nodes.size() > RenderGraph::MAXIMUM_NODES ||
					out.Composites.size() > RenderGraph::MAXIMUM_NODES ||
					out.Resources.size() > RenderGraph::MAXIMUM_RESOURCES)
					return Deny(
						Status::Refused,
						name,
						who + " takes the document past " + std::to_string(RenderGraph::MAXIMUM_NODES) +
							" nodes or composites, or " + std::to_string(RenderGraph::MAXIMUM_RESOURCES) +
							" resources"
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
			// Whether the error already says which subgraph holds the refused line.
			bool Located = false;
			// What to add to a refusal of the composite being closed when its ports were
			// taken from an older version.
			std::string Migrated;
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

		// Which subgraph each composite of a document places.
		std::unordered_map<uint32_t, core::Name> PlacedSubgraphs(const PipelineDocument &document) {
			std::unordered_map<uint32_t, core::Name> placed;
			core::Name open;
			bool composite = false;
			for (const Edit &edit : document.Edits()) {
				if (edit.Kind == EditKind::AddNode) {
					open = edit.Name;
					composite = edit.NodeKind == core::Name(COMPOSITE_KIND);
				}
				if (composite && edit.Kind == EditKind::Set && (!edit.Name.IsValid() || edit.Name == open) &&
					edit.Key == core::Name(COMPOSITE_GRAPH_SETTING))
					placed[open.Id()] = core::Name(edit.Value);
			}
			return placed;
		}

		// Which subgraph parameters end in a setting that names a frame. Worked out
		// backwards from those settings, so each line is looked at once however the
		// subgraphs place one another.
		class FrameParameters {
		  public:
			explicit FrameParameters(const PipelineSet &set) {
				const auto names = set.Names();
				std::vector<core::Name> open(names.begin(), names.end());
				std::unordered_set<uint32_t> seen;
				for (const core::Name name : open)
					seen.insert(name.Id());
				std::unordered_map<uint64_t, std::vector<uint64_t>> drivenBy;
				std::vector<uint64_t> found;
				while (!open.empty()) {
					const core::Name name = open.back();
					open.pop_back();
					const PipelineDocument *document = set.Find(name);
					if (document == nullptr) document = BuiltinSubgraph(name);
					if (document == nullptr) continue;
					const auto placed = PlacedSubgraphs(*document);
					for (const auto &[composite, graph] : placed)
						if (seen.insert(graph.Id()).second) open.push_back(graph);
					for (const Edit &edit : document->Edits()) {
						if (edit.Kind != EditKind::Parameter) continue;
						const uint64_t own = KeyOf(name, edit.Name);
						const auto inner = placed.find(edit.Target.Id());
						if (inner != placed.end())
							drivenBy[KeyOf(inner->second, edit.Key)].push_back(own);
						else if (NamesRecursionGraph(edit.Key) && Naming.insert(own).second)
							found.push_back(own);
					}
				}
				while (!found.empty()) {
					const auto outer = drivenBy.find(found.back());
					found.pop_back();
					if (outer == drivenBy.end()) continue;
					for (const uint64_t parameter : outer->second)
						if (Naming.insert(parameter).second) found.push_back(parameter);
				}
			}

			bool Names(core::Name subgraph, core::Name parameter) const {
				return Naming.contains(KeyOf(subgraph, parameter));
			}

		  private:
			static uint64_t KeyOf(core::Name subgraph, core::Name parameter) {
				return static_cast<uint64_t>(subgraph.Id()) << 32 | parameter.Id();
			}

			std::unordered_set<uint64_t> Naming;
		};
	}

	core::Name
	MigratedName(std::span<const Edit> steps, std::string_view side, core::Name name, uint32_t from) {
		uint32_t taken = 0;
		for (const Edit &step : steps) {
			if (step.Number < from || step.Number == taken || step.Key.Text() != side || step.Name != name)
				continue;
			taken = step.Number;
			name = step.Target;
			if (!name.IsValid()) return {};
		}
		return name;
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

		// The edits that name another document: the subgraph of a composite, and the
		// frame of a node's inner views, set on the node or through a parameter.
		const FrameParameters frames(from);
		const auto eachReference = [&](core::Name document, std::vector<Edit> &edits, const auto &visit) {
			const auto placed = PlacedSubgraphs(*from.Find(document));
			core::Name open;
			for (Edit &edit : edits) {
				if (edit.Kind == EditKind::AddNode) open = edit.Name;
				if (edit.Kind != EditKind::Set) continue;
				const auto composite = placed.find((edit.Name.IsValid() ? edit.Name : open).Id());
				if (composite == placed.end() ? NamesRecursionGraph(edit.Key)
											  : edit.Key == core::Name(COMPOSITE_GRAPH_SETTING) ||
													frames.Names(composite->second, edit.Key))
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
				eachReference(name, edits, [&](Edit &edit) {
					moved = moved || renamed(edit.Value).IsValid();
				});
				if (!moved) continue;
				rename(name);
				settled = false;
			}
		}

		for (const core::Name name : from.Names()) {
			std::vector<Edit> edits = editsOf(name);
			eachReference(name, edits, [&](Edit &edit) {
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
		if (HasLayers(document)) {
			// Layers are a way to write a frame: they become plain wires here.
			LayerPlan plan;
			if (const Status planned = PlanLayers(document, library, plan, error); planned != Status::Ok)
				return planned;
			if (const Status expanded = ExpandDocument(plan.Document, library, out, error);
				expanded != Status::Ok)
				return expanded;
			return PlaceEffects(plan, out, error);
		}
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

		std::vector<core::Name> nodeNames;
		for (const FlatFrame::FlatNode &node : flat.Nodes)
			nodeNames.push_back(node.Declared.Name);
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
			if (!node.Inside.empty())
				out.NodeSources.emplace(
					name.Id(), PipelineExpansion::Source{node.Inside.back(), node.Graph, node.Inner}
				);
			out.Flat.Record(std::move(node.Declared));
			for (Edit &edit : node.Body)
				out.Flat.Record(std::move(edit));
			if (!enabled) out.Flat.Record({.Kind = EditKind::Enable, .Name = name, .Enabled = false});
		}
		out.ResourceSources = std::move(flat.ResourceSources);
		for (std::vector<Edit> *rest : {&flat.Canvas, &flat.Boundary, &flat.Stated, &flat.Migrations})
			for (Edit &edit : *rest)
				out.Flat.Record(std::move(edit));
		for (const FlatFrame::Driven &driven : flat.Parameters)
			out.Flat.Record(
				{.Kind = EditKind::Parameter,
				 .Name = driven.Parameter,
				 .Target = nodeNames[driven.Node],
				 .Key = driven.Setting}
			);
		return Status::Ok;
	}

	std::string SourceText(const PipelineExpansion &expansion, core::Name flat) {
		for (const bool node : {true, false}) {
			const auto &sources = node ? expansion.NodeSources : expansion.ResourceSources;
			const auto found = sources.find(flat.Id());
			if (found == sources.end()) continue;
			const PipelineExpansion::Source &source = found->second;
			return std::string(node ? " (node " : " (resource ") + Quoted(source.Inner) + " of subgraph " +
				   Quoted(source.Graph) + ", placed by " + Quoted(source.Composite) + ')';
		}
		return {};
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
