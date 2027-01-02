#include "RenderPipelineCanvas.hpp"

#include <engine/core/Chars.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/SubgraphAssets.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <queue>
#include <studio/RenderPipelineGraph.hpp>
#include <unordered_map>
#include <unordered_set>

namespace studio {

	namespace {
		using engine::core::Name;
		using namespace engine::graph;
		namespace ang = engine::ang;
		using namespace render_pipeline;

		constexpr size_t NONE = std::numeric_limits<size_t>::max();

		std::string Quote(std::string_view text) {
			return '"' + std::string(text) + '"';
		}

		const ang::Link *LinkTo(const ang::Graph &graph, const std::string &node, std::string_view port) {
			for (const ang::Link &link : graph.Links())
				if (link.ToNode == node && link.ToPort == port) return &link;
			return nullptr;
		}

		// A param as the document spells it. A number outside its range is clamped.
		std::string SettingText(const ang::ParamDef &param, const ang::Value &value) {
			if (param.Widget == "toggle") {
				const bool *flag = value.Get<bool>();
				return flag != nullptr && *flag ? "true" : "false";
			}
			if (param.Widget != "number") {
				const std::string *text = value.Get<std::string>();
				return text == nullptr ? std::string() : *text;
			}
			double number = value.AsNumber(std::numeric_limits<double>::quiet_NaN());
			if (!std::isfinite(number)) number = param.Default.AsNumber(0.0);
			if (param.Minimum < param.Maximum) number = std::clamp(number, param.Minimum, param.Maximum);
			std::array<char, 64> written{};
			const auto encoded = std::to_chars(written.data(), written.data() + written.size(), number);
			return std::string(written.data(), encoded.ptr);
		}

		// One save: the canvas, the document it came from, and the canvas that
		// document gives, which is what a change is measured against.
		class CanvasSave {
		  public:
			CanvasSave(
				const ang::Graph &canvas,
				const PipelineDocument &basis,
				const RenderPipelineCatalogue &catalogue,
				std::string &error
			)
				: Canvas(canvas), Basis(basis), Catalogue(catalogue), Error(error) {}

			bool Run(PipelineDocument &out, RenderPipelineNames *names) {
				if (!LoadRenderPipelineGraph(Basis, Before, Error, Catalogue)) return false;
				Resources = ResourceEdits(Basis, Catalogue.Library());
				PipelineDocumentError ignored;
				ExpandDocument(Basis, &Catalogue.Library(), BasisFlat, ignored);
				if (!ReadNodes() || !CheckLinks()) return false;
				NameNodes();
				ReadBasis();
				if (!NameResources() || !Arrange()) return false;
				ReadDescriptors();

				// Lines that reach inside a composite name its nodes as the new document
				// will spell them, so they are written once that is known.
				PipelineDocument outer = Emit(nullptr);
				if (ReachesInside) {
					const std::unordered_map<uint32_t, Name> inner = InnerNames(outer);
					outer = Emit(&inner);
				}
				const RenderPipelineBoundaryRenames renames = BoundaryChange(outer);
				const auto note = [&](EditKind kind, const char *side, const auto &changed) {
					std::vector<engine::graph::Renamed> renamed;
					for (const Edit &edit : Basis.Edits())
						if (edit.Kind == kind &&
							std::none_of(
								renamed.begin(), renamed.end(), [&](const engine::graph::Renamed &held) {
									return held.Was == edit.Name;
								}
							))
							renamed.push_back({edit.Name, changed.at(edit.Name.Id())});
					RecordRenames(outer, side, renamed);
				};
				note(EditKind::Input, "input", renames.Inputs);
				note(EditKind::Output, "output", renames.Outputs);
				note(EditKind::Parameter, "parameter", renames.Parameters);
				out = std::move(outer);
				if (names == nullptr) return true;
				*names = {};
				names->Boundary = renames;
				for (const size_t index : Order) {
					names->Nodes.emplace(Nodes[index].Held->Id, Nodes[index].Saved);
					names->Order.push_back(Nodes[index].Held->Id);
				}
				for (const auto &[at, output] : WrittenAt)
					names->Resources.emplace(
						std::pair{
							at.first == NONE ? std::string(RENDER_INPUTS) : Nodes[at.first].Held->Id,
							at.second
						},
						ResourceName.at(Root(output))
					);
				return true;
			}

		  private:
			struct Node {
				const ang::NodeInstance *Held = nullptr;
				// The same node as the document gave it. Null for one added since.
				const ang::NodeInstance *Was = nullptr;
				RenderPipelineNodeType Type{};
				Name Kind{};
				Name Saved{};
				Name Original{};
				// Its place among the document's nodes.
				size_t Authored = NONE;
				// Its `node` line, and the last line that belongs to it.
				size_t First = NONE;
				size_t Last = NONE;

				bool Composite() const {
					return Kind == Name(COMPOSITE_KIND);
				}
				// Put into a layer, which binds its picture and says when it runs.
				bool Effect() const {
					return Held->Params.contains(LAYER_PLACE);
				}
			};

			// One resource as it leaves an output port, or a subgraph's input.
			struct Output {
				// NONE for the boundary.
				size_t Node = NONE;
				std::string Port;
				// The resource it had in the document.
				Name Was;
				// Outputs of one resource share a root: passes that write in place.
				size_t Parent = 0;
				// The output whose image this one changes in place, or NONE.
				size_t Changes = NONE;
			};

			const ang::Graph &Canvas;
			const PipelineDocument &Basis;
			const RenderPipelineCatalogue &Catalogue;
			std::string &Error;

			ang::Graph Before;
			PipelineExpansion BasisFlat;
			std::unordered_map<uint32_t, Edit> Resources;
			std::vector<Node> Nodes;
			std::unordered_map<std::string, size_t> NodeAt;
			std::vector<RenderPipelineBoundaryPort> Inputs;
			std::vector<RenderPipelineBoundaryPort> Outputs;
			std::vector<Output> Written;
			std::map<std::pair<size_t, std::string>, size_t> WrittenAt;
			// By root.
			std::map<size_t, Name> ResourceName;
			// A document's resource to what it is called now.
			std::unordered_map<uint32_t, Name> Renamed;
			std::vector<size_t> Order;
			// Resources whose line has to change or appear, by their new name.
			std::unordered_map<uint32_t, Edit> Described;
			// The `node` line of each of the document's nodes, also of those that are gone.
			std::vector<size_t> LineOf;
			// For each basis edit, the node whose block it is in, or NONE.
			std::vector<size_t> Owner;
			// The last edit that sets one thing, so only that one carries a change.
			std::map<std::tuple<EditKind, uint32_t, uint32_t>, size_t> LastLine;
			bool ReachesInside = false;

			const ang::NodeInstance *Boundary(const ang::Graph &graph, const char *id) const {
				const ang::NodeInstance *node = graph.FindNode(id);
				return node != nullptr && node->Def == id ? node : nullptr;
			}

			bool IsSubgraphCanvas() const {
				return Boundary(Canvas, RENDER_INPUTS) != nullptr;
			}

			bool ReadNodes() {
				for (const ang::NodeInstance &held : Canvas.Nodes()) {
					if (IsRenderBoundary(held.Def)) {
						(held.Def == RENDER_INPUTS ? Inputs : Outputs) = RenderBoundaryPorts(held);
						continue;
					}
					Node node{.Held = &held, .Type = Catalogue.TypeOf(held)};
					const bool composite = std::string_view(held.Def).starts_with(RENDER_COMPOSITE_PREFIX);
					if (composite) {
						node.Kind = Name(COMPOSITE_KIND);
					} else if (held.Def.starts_with(RENDER_PASS_PREFIX)) {
						node.Kind = Name(std::string_view(held.Def).substr(RENDER_PASS_PREFIX.size()));
					} else {
						Error = "the canvas contains a non-render node";
						return false;
					}
					const ang::NodeInstance *was = Before.FindNode(held.Id);
					if (was != nullptr && was->Def == held.Def && held.Params.contains(ORIGINAL_NAME) &&
						TextOf(*was, ORIGINAL_NAME) == TextOf(held, ORIGINAL_NAME)) {
						node.Was = was;
						node.Original = Name(TextOf(*was, ORIGINAL_NAME));
						node.Authored = static_cast<size_t>(was - Before.Nodes().data());
					} else if (composite ? node.Type.Subgraph == nullptr : node.Type.Pass == nullptr) {
						Error = composite
									? "no subgraph is called " + Quote(RenderCompositeGraph(held.Def).Text())
									: "no pass is called " + Quote(node.Kind.Text());
						return false;
					}
					NodeAt.emplace(held.Id, Nodes.size());
					Nodes.push_back(std::move(node));
				}
				return true;
			}

			RenderPipelineNodeType TypeNamed(const std::string &id) const {
				const ang::NodeInstance *node = Canvas.FindNode(id);
				return node == nullptr ? RenderPipelineNodeType{} : Catalogue.TypeOf(*node);
			}

			bool CheckLinks() {
				for (const ang::Link &link : Canvas.Links()) {
					const RenderPipelineNodeType from = TypeNamed(link.FromNode);
					const RenderPipelineNodeType to = TypeNamed(link.ToNode);
					const PortSpec *output = from.Output(link.FromPort);
					const PortSpec *input = to.Input(link.ToPort);
					if (output == nullptr || input == nullptr) {
						Error =
							output == nullptr
								? Quote(link.FromNode) + " no longer has an output " + Quote(link.FromPort)
								: Quote(link.ToNode) + " no longer has an input " + Quote(link.ToPort);
						return false;
					}
					// Inputs are reads. A raster pass can sample a compute-written colour
					// image without changing its storage descriptor or attachment role.
					const bool computeColourRead =
						output->Kind == ResourceKind::Storage && input->Kind == ResourceKind::Colour;
					// A pass that draws in place over a compute-written image hands that
					// image out, and the boundary knows it by how it was made.
					const ang::NodeInstance *held = Canvas.FindNode(link.ToNode);
					const bool drawnInPlace = held != nullptr && IsRenderBoundary(held->Def) &&
											  output->Kind == ResourceKind::Colour &&
											  input->Kind == ResourceKind::Storage;
					if (!PortsCompatible(output->Kind, input->Kind) && !computeColourRead && !drawnInPlace) {
						Error = std::string(WhyIncompatible(output->Kind, input->Kind));
						return false;
					}
				}
				return true;
			}

			void NameNodes() {
				std::unordered_set<uint32_t> taken;
				for (Node &node : Nodes)
					if (node.Was != nullptr && RenderPipelineLabel(*node.Held) == node.Original.Text()) {
						node.Saved = node.Original;
						taken.insert(node.Saved.Id());
					}
				// A name nobody typed also stays clear of the nodes inside composites, so
				// adding a pass never renames one of those.
				std::unordered_set<uint32_t> inner;
				for (const auto &[flat, source] : BasisFlat.NodeSources)
					inner.insert(flat);
				for (Node &node : Nodes) {
					if (node.Saved.IsValid()) continue;
					const bool typed = !TextOf(*node.Held, RENDER_PIPELINE_LABEL).empty();
					const std::string base = RenderPipelineLabel(*node.Held);
					Name candidate(base);
					for (uint32_t suffix = 2;
						 taken.contains(candidate.Id()) || (!typed && inner.contains(candidate.Id()));
						 suffix++)
						candidate = Name(base + "." + std::to_string(suffix));
					taken.insert(candidate.Id());
					node.Saved = candidate;
				}
			}

			void ReadBasis() {
				const std::span<const Edit> edits = Basis.Edits();
				Owner.assign(edits.size(), NONE);
				std::unordered_map<size_t, size_t> byAuthored;
				for (size_t index = 0; index < Nodes.size(); index++)
					if (Nodes[index].Authored != NONE) byAuthored[Nodes[index].Authored] = index;

				size_t authored = NONE;
				size_t open = NONE;
				Name openName;
				for (size_t index = 0; index < edits.size(); index++) {
					const Edit &edit = edits[index];
					Name target = edit.Name;
					uint32_t key = 0;
					if (edit.Kind == EditKind::AddNode) {
						authored = authored == NONE ? 0 : authored + 1;
						LineOf.push_back(index);
						const auto found = byAuthored.find(authored);
						open = found == byAuthored.end() ? GONE : found->second;
						openName = edit.Name;
						Owner[index] = open;
						if (open != GONE) Nodes[open].First = Nodes[open].Last = index;
					} else if (edit.Kind == EditKind::AddResource || edit.Kind == EditKind::Enable ||
							   edit.Kind == EditKind::Layer) {
						open = NONE;
					} else if (open != NONE && (edit.Kind == EditKind::Reads ||
												edit.Kind == EditKind::Writes || edit.Kind == EditKind::At ||
												(edit.Kind == EditKind::Set &&
												 (!edit.Name.IsValid() || edit.Name == openName)))) {
						Owner[index] = open;
						if (open != GONE) Nodes[open].Last = index;
						target = openName;
					}
					if (edit.Kind == EditKind::Set) key = edit.Key.Id();
					if (edit.Kind == EditKind::Group) target = edit.Target;
					if (edit.Kind == EditKind::Reads || edit.Kind == EditKind::Writes) continue;
					LastLine[{edit.Kind, target.Id(), key}] = index;
				}
			}

			// Stands in `Owner` for a node the canvas no longer has.
			static constexpr size_t GONE = NONE - 1;

			size_t Root(size_t output) {
				while (Written[output].Parent != output)
					output = Written[output].Parent = Written[Written[output].Parent].Parent;
				return output;
			}

			// The earlier output stays the root, so a chain keeps its first name.
			void Join(size_t left, size_t right) {
				left = Root(left);
				right = Root(right);
				if (left == right) return;
				Written[std::max(left, right)].Parent = std::min(left, right);
			}

			size_t FindOutput(const std::string &node, const std::string &port) const {
				const ang::NodeInstance *held = Canvas.FindNode(node);
				const size_t at = held != nullptr && held->Def == RENDER_INPUTS ? NONE : NodeAt.at(node);
				const auto found = WrittenAt.find({at, port});
				return found == WrittenAt.end() ? NONE : found->second;
			}

			size_t AddOutput(size_t node, std::string port, Name was) {
				const auto [at, fresh] = WrittenAt.emplace(std::pair{node, port}, Written.size());
				if (fresh)
					Written.push_back(
						{.Node = node, .Port = std::move(port), .Was = was, .Parent = Written.size()}
					);
				return at->second;
			}

			// What an input read in a canvas: the resource of its link, or the name kept
			// on the node.
			static Name
			LoadedRead(const ang::Graph &graph, const ang::NodeInstance &node, const std::string &port) {
				const ang::Link *link = LinkTo(graph, node.Id, port);
				if (link == nullptr) return Name(TextOf(node, NAMED_READ + port));
				if (link->FromNode == RENDER_INPUTS) return Name(link->FromPort);
				return Name(TextOf(*graph.FindNode(link->FromNode), WRITTEN_RESOURCE + link->FromPort));
			}

			// The input a pass changes in place through this output, or empty.
			std::string InPlaceInput(const Node &node, const std::string &output) const {
				if (node.Composite()) return node.Type.Input(output) == nullptr ? std::string() : output;
				if (node.Was == nullptr) return {};
				const Name written(TextOf(*node.Was, WRITTEN_RESOURCE + output));
				if (!written.IsValid()) return {};
				for (const PortSpec &input : node.Type.Inputs) {
					const std::string port(input.Name.Text());
					if (LoadedRead(Before, *node.Was, port) == written) return port;
				}
				return {};
			}

			// Whether an input still takes a resource by its name in the document.
			bool ReadByName(Name resource) const {
				for (const Node &node : Nodes)
					for (const auto &[key, value] : node.Held->Params)
						if (key.starts_with(NAMED_READ) && TextOf(*node.Held, key) == resource.Text() &&
							LinkTo(Canvas, node.Held->Id, key.substr(std::string_view(NAMED_READ).size())) ==
								nullptr)
							return true;
				return false;
			}

			// Where a node stands among the document's: its own place, or the one a
			// subsystem took over from the passes it holds. Nothing for any other new node.
			static std::optional<double> PlaceOf(const Node &node) {
				if (node.Authored != NONE) return static_cast<double>(node.Authored);
				const auto place = node.Held->Params.find(PLACE_HINT);
				if (place == node.Held->Params.end()) return std::nullopt;
				return place->second.AsNumber(0.0);
			}

			bool NameResources() {
				for (const RenderPipelineBoundaryPort &port : Inputs)
					AddOutput(NONE, std::string(port.Name.Text()), port.Loaded);
				std::vector<size_t> documentOrder(Nodes.size());
				for (size_t index = 0; index < Nodes.size(); index++)
					documentOrder[index] = index;
				std::stable_sort(documentOrder.begin(), documentOrder.end(), [&](size_t left, size_t right) {
					// Writers of one image run in this order, so a new subsystem has to be
					// where its passes were and not behind those that follow them.
					constexpr double last = std::numeric_limits<double>::infinity();
					return PlaceOf(Nodes[left]).value_or(last) < PlaceOf(Nodes[right]).value_or(last);
				});
				for (const size_t index : documentOrder) {
					const Node &node = Nodes[index];
					for (const PortSpec &output : node.Type.Outputs) {
						const std::string port(output.Name.Text());
						const bool linked = std::any_of(
							Canvas.Links().begin(), Canvas.Links().end(), [&](const ang::Link &link) {
								return link.FromNode == node.Held->Id && link.FromPort == port;
							}
						);
						const Name was(
							node.Was == nullptr ? TextOf(*node.Held, KEPT_RESOURCE + port)
												: TextOf(*node.Was, WRITTEN_RESOURCE + port)
						);
						// A pass that was just added writes all of its outputs. A composite
						// writes what somebody takes.
						if (linked || was.IsValid() ||
							(node.Was == nullptr && !node.Composite() && !node.Effect()))
							AddOutput(index, port, was);
					}
				}

				std::unordered_map<uint32_t, size_t> firstOf;
				for (size_t output = 0; output < Written.size(); output++) {
					const Output &written = Written[output];
					if (written.Node != NONE) {
						const Node &node = Nodes[written.Node];
						const std::string input = InPlaceInput(node, written.Port);
						if (!input.empty())
							if (const ang::Link *link = LinkTo(Canvas, node.Held->Id, input)) {
								Written[output].Changes = FindOutput(link->FromNode, link->FromPort);
								Join(output, Written[output].Changes);
								continue;
							}
					}
					if (!written.Was.IsValid()) continue;
					const auto [first, fresh] = firstOf.emplace(written.Was.Id(), output);
					if (!fresh) Join(first->second, output);
				}

				// A boundary port is the name of its resource, so it decides first.
				std::unordered_set<uint32_t> used;
				const auto force = [&](size_t output, Name name) {
					if (Written[output].Was != name && ReadByName(name)) {
						Error = Quote(name.Text()) + " is already the name of a resource in this subgraph";
						return false;
					}
					const auto [held, fresh] = ResourceName.emplace(Root(output), name);
					used.insert(name.Id());
					if (fresh || held->second == name) return true;
					Error = "one resource cannot be both " + Quote(held->second.Text()) + " and " +
							Quote(name.Text()) +
							" on this subgraph's boundary; give the two ports one name or "
							"copy the image with a `blit`";
					return false;
				};
				for (const RenderPipelineBoundaryPort &port : Inputs)
					if (!force(FindOutput(RENDER_INPUTS, std::string(port.Name.Text())), port.Name))
						return false;
				for (const RenderPipelineBoundaryPort &port : Outputs) {
					const ang::Link *link = LinkTo(Canvas, RENDER_OUTPUTS, port.Name.Text());
					if (link != nullptr && !force(FindOutput(link->FromNode, link->FromPort), port.Name))
						return false;
					used.insert(port.Name.Id());
				}

				for (size_t output = 0; output < Written.size(); output++) {
					const size_t root = Root(output);
					if (ResourceName.contains(root) || !Written[output].Was.IsValid()) continue;
					if (used.insert(Written[output].Was.Id()).second)
						ResourceName[root] = Written[output].Was;
				}
				for (const auto &[name, edit] : Resources)
					used.insert(name);
				for (size_t output = 0; output < Written.size(); output++) {
					const size_t root = Root(output);
					if (ResourceName.contains(root)) continue;
					const std::string base =
						std::string(Nodes[Written[root].Node].Saved.Text()) + "." + Written[root].Port;
					Name name(base);
					for (uint32_t suffix = 2; !used.insert(name.Id()).second; suffix++)
						name = Name(base + "." + std::to_string(suffix));
					ResourceName[root] = name;
				}
				for (size_t output = 0; output < Written.size(); output++)
					if (Written[output].Was.IsValid())
						Renamed.emplace(Written[output].Was.Id(), ResourceName.at(Root(output)));
				return true;
			}

			Name Now(Name resource) const {
				const auto found = Renamed.find(resource.Id());
				return found == Renamed.end() ? resource : found->second;
			}

			// The resource an input of a node reads now.
			Name ReadOf(const Node &node, const std::string &port) {
				if (const ang::Link *link = LinkTo(Canvas, node.Held->Id, port))
					return ResourceName.at(Root(FindOutput(link->FromNode, link->FromPort)));
				return Now(Name(TextOf(*node.Held, NAMED_READ + port)));
			}

			Name WrittenBy(size_t node, const std::string &port) {
				const auto found = WrittenAt.find({node, port});
				return found == WrittenAt.end() ? Name{} : ResourceName.at(Root(found->second));
			}

			bool SharedScope(const Node &node) const {
				return ScopeOf(node) != NodeScope::View;
			}

			// The new spelling of the node an effect stands beside. False when it is gone,
			// or not known yet.
			bool Beside(
				EffectPlace &place,
				const std::unordered_map<uint32_t, size_t> &byOriginal,
				const std::unordered_map<uint32_t, Name> *inner
			) {
				if (const auto own = byOriginal.find(place.Anchor.Id()); own != byOriginal.end()) {
					place.Anchor = Nodes[own->second].Saved;
					return true;
				}
				if (!BasisFlat.NodeSources.contains(place.Anchor.Id())) return false;
				ReachesInside = true;
				if (inner == nullptr) return false;
				const auto found = inner->find(place.Anchor.Id());
				if (found == inner->end() || !found->second.IsValid()) return false;
				place.Anchor = found->second;
				return true;
			}

			// The `at` line of an effect. One whose neighbour was removed goes to the end of
			// its layer, which is a place it always has.
			Edit PlaceRow(
				const Node &node,
				const std::unordered_map<uint32_t, size_t> &byOriginal,
				const std::unordered_map<uint32_t, Name> *inner
			) {
				EffectPlace place;
				ReadPlace(*node.Held, place);
				const bool beside = place.Point == LayerPoint::Before || place.Point == LayerPoint::After;
				if (beside && !Beside(place, byOriginal, inner)) place.Point = LayerPoint::End;
				return {
					.Kind = EditKind::At,
					.Target = place.Layer,
					.Key = Name(Describe(place.Point)),
					.Value = beside && place.Point != LayerPoint::End ? std::string(place.Anchor.Text())
																	  : std::string()
				};
			}

			NodeScope ScopeOf(const Node &node) const {
				if (node.Composite()) {
					if (node.Type.Subgraph != nullptr && node.Type.Subgraph->Error.empty())
						return node.Type.Subgraph->Scope;
					return node.First == NONE ? NodeScope::View : Basis.Edits()[node.First].Scope;
				}
				const std::string held = TextOf(*node.Held, "scope");
				if (held == Describe(NodeScope::World)) return NodeScope::World;
				if (held == Describe(NodeScope::Frame)) return NodeScope::Frame;
				if (held == Describe(NodeScope::View) || node.Type.Pass == nullptr) return NodeScope::View;
				return node.Type.Pass->Scope;
			}

			// Puts the nodes in an order the frame can run. Nodes of the document keep
			// theirs unless a wire says otherwise.
			bool Arrange() {
				const size_t count = Nodes.size();
				std::vector<std::unordered_set<size_t>> after(count);
				const auto precede = [&](size_t first, size_t second, bool known) {
					if (first == second || first == NONE || second == NONE) return;
					// A relation the document already had is kept the way it had it: a read
					// of last frame's image stays before the write.
					if (known && Nodes[first].Authored > Nodes[second].Authored) std::swap(first, second);
					after[first].insert(second);
				};
				const auto nodeAt = [&](const std::string &id) {
					const auto found = NodeAt.find(id);
					return found == NodeAt.end() ? NONE : found->second;
				};
				const std::span<const ang::Link> before = Before.Links();
				const auto wasLinked = [&](const ang::Link &link) {
					return std::find(before.begin(), before.end(), link) != before.end();
				};

				for (const ang::Link &link : Canvas.Links())
					precede(nodeAt(link.FromNode), nodeAt(link.ToNode), wasLinked(link));

				// Writers of one resource run in turn, and a reader of one write runs
				// before the next. A wire decides the turn before the document does: a node
				// just added in front of a pass that draws in place writes first.
				std::map<size_t, std::vector<size_t>> chains;
				std::vector<bool> placed(Written.size(), false);
				std::vector<size_t> back;
				for (size_t output = 0; output < Written.size(); output++) {
					back.clear();
					for (size_t at = output; at != NONE && !placed[at]; at = Written[at].Changes) {
						placed[at] = true;
						back.push_back(at);
					}
					std::vector<size_t> &chain = chains[Root(output)];
					chain.insert(chain.end(), back.rbegin(), back.rend());
				}
				for (const auto &[root, chain] : chains)
					for (size_t place = 0; place + 1 < chain.size(); place++) {
						const Output &write = Written[chain[place]];
						const size_t next = Written[chain[place + 1]].Node;
						precede(write.Node, next, false);
						const std::string from =
							write.Node == NONE ? std::string(RENDER_INPUTS) : Nodes[write.Node].Held->Id;
						for (const ang::Link &link : Canvas.Links())
							if (link.FromNode == from && link.FromPort == write.Port)
								precede(nodeAt(link.ToNode), next, wasLinked(link));
					}

				std::vector<std::pair<int, double>> key(count);
				RankNodes(after, key);
				const auto sort = [&](std::vector<size_t> &order) {
					std::vector<size_t> waiting(count, 0);
					for (const auto &followers : after)
						for (const size_t follower : followers)
							waiting[follower]++;
					using Entry = std::pair<std::pair<int, double>, size_t>;
					std::priority_queue<Entry, std::vector<Entry>, std::greater<>> ready;
					for (size_t index = 0; index < count; index++)
						if (waiting[index] == 0) ready.push({key[index], index});
					order.clear();
					while (!ready.empty()) {
						const size_t index = ready.top().second;
						ready.pop();
						order.push_back(index);
						for (const size_t follower : after[index])
							if (--waiting[follower] == 0) ready.push({key[follower], follower});
					}
					return order.size() == count;
				};

				if (!sort(Order)) {
					std::string stuck;
					for (size_t index = 0; index < count && stuck.empty(); index++)
						if (std::find(Order.begin(), Order.end(), index) == Order.end())
							stuck = Quote(Nodes[index].Saved.Text());
					Error = stuck +
							" reads an image that a pass before it changes in place, so no order runs "
							"both; read the changed image instead";
					return false;
				}
				// Passes shared by every view run before the views or after them, so a
				// change that leaves one between two views is sorted again by that.
				bool moved = false;
				size_t last = 0;
				for (const size_t index : Order) {
					moved = moved || Nodes[index].Authored == NONE || Nodes[index].Authored < last;
					last = Nodes[index].Authored == NONE ? last : Nodes[index].Authored;
				}
				if (moved && BetweenViews(Order)) {
					ZoneNodes(after, key);
					if (std::vector<size_t> zoned; sort(zoned)) Order = std::move(zoned);
				}
				return true;
			}

			bool BetweenViews(const std::vector<size_t> &order) const {
				bool seen = false;
				bool shared = false;
				for (const size_t index : order) {
					// An effect runs where its layer says, wherever its line stands.
					if (Nodes[index].Effect()) continue;
					if (SharedScope(Nodes[index]))
						shared = seen;
					else if (shared)
						return true;
					else
						seen = true;
				}
				return false;
			}

			// A document node ranks by its place. A new one ranks just before what
			// follows it, so a composite already there keeps the names inside it; else
			// just after what it follows, or where its scope runs.
			void RankNodes(
				const std::vector<std::unordered_set<size_t>> &after, std::vector<std::pair<int, double>> &key
			) const {
				const double end = static_cast<double>(Basis.Count() + Nodes.size() + 1);
				double firstView = end;
				double lastView = -1.0;
				for (size_t index = 0; index < Nodes.size(); index++) {
					key[index] = {0, -1.0};
					if (Nodes[index].Authored == NONE) continue;
					key[index].second = static_cast<double>(Nodes[index].Authored);
					if (SharedScope(Nodes[index]) || Nodes[index].Effect()) continue;
					firstView = std::min(firstView, key[index].second);
					lastView = std::max(lastView, key[index].second);
				}
				std::vector<bool> ranked(Nodes.size());
				for (size_t index = 0; index < Nodes.size(); index++) {
					const std::optional<double> place = PlaceOf(Nodes[index]);
					ranked[index] = place.has_value();
					if (place) key[index].second = *place;
				}
				const auto settle = [&](bool before) {
					const std::vector<bool> fixed = ranked;
					for (bool changed = true; changed;) {
						changed = false;
						for (size_t from = 0; from < Nodes.size(); from++)
							for (const size_t to : after[from]) {
								const size_t known = before ? to : from;
								const size_t unknown = before ? from : to;
								if (!ranked[known] || fixed[unknown]) continue;
								const double wanted = key[known].second + (before ? -0.001 : 0.001);
								double &held = key[unknown].second;
								if (ranked[unknown] && (before ? wanted >= held : wanted <= held)) continue;
								ranked[unknown] = true;
								held = wanted;
								changed = true;
							}
					}
				};
				settle(true);
				settle(false);
				for (size_t index = 0; index < Nodes.size(); index++) {
					if (ranked[index]) continue;
					const NodeScope scope = ScopeOf(Nodes[index]);
					key[index].second = scope == NodeScope::World ? std::min(firstView, end) - 0.5
										: scope == NodeScope::View && lastView >= 0.0 ? lastView + 0.5
																					  : end;
				}
			}

			// Shared passes that need a view go last, the others go first.
			void ZoneNodes(
				const std::vector<std::unordered_set<size_t>> &after, std::vector<std::pair<int, double>> &key
			) const {
				size_t lastView = 0;
				for (const Node &node : Nodes)
					if (node.Authored != NONE && !SharedScope(node) && !node.Effect())
						lastView = std::max(lastView, node.Authored);
				for (size_t index = 0; index < Nodes.size(); index++) {
					const Node &node = Nodes[index];
					const bool late =
						node.Authored != NONE ? node.Authored > lastView : ScopeOf(node) == NodeScope::Frame;
					key[index].first = node.Effect() ? 2 : !SharedScope(node) ? 1 : late ? 2 : 0;
				}
				for (bool changed = true; changed;) {
					changed = false;
					for (size_t from = 0; from < Nodes.size(); from++)
						for (const size_t to : after[from])
							if (SharedScope(Nodes[to]) && key[from].first > 0 && key[to].first != 2) {
								key[to].first = 2;
								changed = true;
							}
				}
			}

			const ang::Value &ParamOf(const ang::NodeInstance *node, const ang::ParamDef &param) const {
				if (node == nullptr) return param.Default;
				const auto held = node->Params.find(param.Name);
				return held == node->Params.end() ? param.Default : held->second;
			}

			// Resource settings live on the port that writes the resource, so a change
			// on a node becomes a change to a `resource` line.
			void ReadDescriptors() {
				for (const size_t index : Order) {
					const Node &node = Nodes[index];
					if (node.Type.Pass == nullptr) continue;
					const auto type = RenderPipelineTypes().FindNode(node.Held->Def);
					for (const PortSpec &output : node.Type.Outputs) {
						const std::string port(output.Name.Text());
						const Name resource = WrittenBy(index, port);
						if (!resource.IsValid()) continue;
						const auto changed = [&](const std::string &name) -> const ang::Value * {
							const ang::ParamDef *param = type->FindParam(name);
							if (param == nullptr) return nullptr;
							const ang::Value &now = ParamOf(node.Held, *param);
							return now == ParamOf(node.Was, *param) ? nullptr : &now;
						};
						const auto describe = [&]() -> Edit & {
							const auto [held, fresh] = Described.try_emplace(resource.Id());
							if (!fresh) return held->second;
							const Output &written = Written[WrittenAt.at({index, port})];
							const auto was = Resources.find(written.Was.Id());
							held->second = was != Resources.end()
											   ? was->second
											   : ImpliedResource(node.Kind, output.Name, resource);
							held->second.Name = resource;
							return held->second;
						};
						if (const ang::Value *lifetime = changed(ResourceParam(port, "lifetime"))) {
							Edit &edit = describe();
							edit.External = *lifetime == ang::Value("external");
							edit.Lifetime =
								edit.External ? ResourceLifetime::External : ResourceLifetime::Transient;
						}
						const ang::Value *resolution = changed(ResourceParam(port, "resolution"));
						const ang::Value *width = changed(ResourceParam(port, "width"));
						const ang::Value *height = changed(ResourceParam(port, "height"));
						if (resolution != nullptr || width != nullptr || height != nullptr) {
							const auto number = [&](const char *setting) {
								const ang::ParamDef *param = type->FindParam(ResourceParam(port, setting));
								const double held = ParamOf(node.Held, *param).AsNumber(1.0);
								return static_cast<uint32_t>(
									std::clamp(std::isfinite(held) ? held : 1.0, 1.0, 65536.0)
								);
							};
							const ang::Value &size =
								ParamOf(node.Held, *type->FindParam(ResourceParam(port, "resolution")));
							const std::string *word = size.Get<std::string>();
							const std::string chosen = word == nullptr ? "full" : *word;
							if (chosen == "fixed") {
								Edit &edit = describe();
								edit.Width = number("width");
								edit.Height = number("height");
							} else if (resolution != nullptr) {
								Edit &edit = describe();
								edit.Width = edit.Height = 0;
								edit.Divisor = chosen == "eighth"	 ? 8
											   : chosen == "quarter" ? 4
											   : chosen == "half"	 ? 2
																	 : 1;
							}
						}
						if (node.Kind == Name("blit"))
							if (const ang::Value *format = changed("format")) {
								const std::string *word = format->Get<std::string>();
								ResourceFormat chosen = ResourceFormat::RGBA16F;
								if (word != nullptr && ParseResourceFormat(*word, chosen))
									describe().Format = chosen;
							}
					}
				}
				for (const RenderPipelineBoundaryPort &port : Inputs) {
					const auto was = Resources.find(port.Loaded.Id());
					if (was != Resources.end() && was->second.Resource == port.Kind &&
						was->second.Format == port.Format)
						continue;
					Edit edit = was == Resources.end() ? Edit{.Kind = EditKind::AddResource} : was->second;
					edit.Name = port.Name;
					edit.Resource = port.Kind;
					edit.Format = port.Format;
					Described.insert_or_assign(port.Name.Id(), edit);
				}
			}

			// Writes the document. `inner` gives the new names of nodes inside
			// composites; without it, lines that name one are left out.
			PipelineDocument Emit(const std::unordered_map<uint32_t, Name> *inner) {
				const std::span<const Edit> edits = Basis.Edits();
				PipelineDocument out;
				std::vector<bool> written(edits.size(), false);
				std::unordered_set<size_t> placed;
				std::unordered_set<uint32_t> declared;
				std::unordered_set<uint32_t> used = UsedResources();
				std::unordered_map<uint32_t, size_t> byOriginal;
				std::unordered_set<uint32_t> documentNames;
				for (const Edit &edit : edits)
					if (edit.Kind == EditKind::AddNode) documentNames.insert(edit.Name.Id());
				for (size_t index = 0; index < Nodes.size(); index++)
					if (Nodes[index].Was != nullptr) byOriginal.emplace(Nodes[index].Original.Id(), index);
				size_t lastInput = NONE;
				size_t lastOutput = NONE;
				size_t firstNode = NONE;
				for (size_t index = 0; index < edits.size(); index++) {
					if (edits[index].Kind == EditKind::Input) lastInput = index;
					if (edits[index].Kind == EditKind::Output) lastOutput = index;
					if (edits[index].Kind == EditKind::AddNode && firstNode == NONE) firstNode = index;
				}

				const auto declare = [&](Edit edit) {
					if (!declared.insert(edit.Name.Id()).second) return;
					if (const auto changed = Described.find(edit.Name.Id()); changed != Described.end()) {
						const Name name = edit.Name;
						edit = changed->second;
						edit.Name = name;
					}
					out.Record(std::move(edit));
				};
				const auto newPorts = [&](EditKind kind) {
					for (const RenderPipelineBoundaryPort &port : kind == EditKind::Input ? Inputs : Outputs)
						if (!port.Loaded.IsValid())
							out.Record({.Kind = kind, .Name = port.Name, .Optional = port.Optional});
				};
				// A port added to a subgraph with no line of its side goes before the
				// first node.
				bool opened = false;
				const auto open = [&] {
					if (std::exchange(opened, true)) return;
					for (const RenderPipelineBoundaryPort &port : Inputs)
						if (!port.Loaded.IsValid())
							if (const auto made = Described.find(port.Name.Id()); made != Described.end())
								declare(made->second);
					if (lastInput == NONE) newPorts(EditKind::Input);
					if (lastOutput == NONE) newPorts(EditKind::Output);
				};

				// A line that belongs to no node. False when it has to wait for one.
				const auto loose = [&](size_t index) {
					Edit edit = edits[index];
					const auto isLast = [&](uint32_t target, uint32_t key = 0) {
						return LastLine.at({edit.Kind, target, key}) == index;
					};
					// The node a line names, or nothing to write when that is gone.
					enum class Reach { Node, Inner, Gone, Wait };
					const auto reach = [&](Name &name, size_t &node) {
						if (const auto found = byOriginal.find(name.Id()); found != byOriginal.end()) {
							node = found->second;
							name = Nodes[node].Saved;
							return placed.contains(node) ? Reach::Node : Reach::Wait;
						}
						if (documentNames.contains(name.Id())) return Reach::Gone;
						ReachesInside = true;
						if (inner == nullptr) return Reach::Gone;
						const auto found = inner->find(name.Id());
						if (found == inner->end()) return Reach::Inner;
						name = found->second;
						return name.IsValid() ? Reach::Inner : Reach::Gone;
					};
					const uint32_t target = edit.Kind == EditKind::Group ? edit.Target.Id() : edit.Name.Id();
					size_t node = NONE;
					switch (edit.Kind) {
					case EditKind::AddResource:
						edit.Name = Now(edit.Name);
						if (used.contains(edit.Name.Id()) || !BasisUses(edits[index].Name)) declare(edit);
						return true;
					case EditKind::Enable: {
						const Reach found = reach(edit.Name, node);
						if (found == Reach::Wait) return false;
						if (found == Reach::Node && isLast(target))
							edit.Enabled = EnabledNow(Nodes[node], edit);
						if (found != Reach::Gone) out.Record(std::move(edit));
						return true;
					}
					case EditKind::Set: {
						if (!edit.Name.IsValid()) break;
						const Reach found = reach(edit.Name, node);
						if (found == Reach::Wait) return false;
						if (found == Reach::Node && isLast(target, edit.Key.Id()))
							edit.Value = SettingNow(Nodes[node], edit);
						if (found != Reach::Gone) out.Record(std::move(edit));
						return true;
					}
					case EditKind::Parameter: {
						const Reach found = reach(edit.Target, node);
						if (found == Reach::Wait) return false;
						if (found != Reach::Gone) out.Record(std::move(edit));
						return true;
					}
					case EditKind::Move: {
						const Reach found = reach(edit.Name, node);
						if (found == Reach::Wait) return false;
						if (found == Reach::Node && isLast(target) && Moved(Nodes[node])) {
							edit.X = Nodes[node].Held->Position.X;
							edit.Y = Nodes[node].Held->Position.Y;
						}
						if (found != Reach::Gone) out.Record(std::move(edit));
						return true;
					}
					case EditKind::Group: {
						const Reach found = reach(edit.Target, node);
						if (found == Reach::Gone) return true;
						if (node != NONE &&
							GroupTitle(Canvas, *Nodes[node].Held) != GroupTitle(Before, *Nodes[node].Was)) {
							const Name title = GroupTitle(Canvas, *Nodes[node].Held);
							if (!isLast(target) || !title.IsValid()) return true;
							edit.Name = title;
						}
						out.Record(std::move(edit));
						return true;
					}
					case EditKind::Comment:
					case EditKind::Mute: {
						const Reach found = reach(edit.Name, node);
						if (found == Reach::Gone) return true;
						if (node != NONE) {
							const char *key =
								edit.Kind == EditKind::Mute ? AUTHORING_MUTED : AUTHORING_COMMENT;
							const auto now = Nodes[node].Held->Params.find(key);
							if (now == Nodes[node].Held->Params.end()) return true;
							if (isLast(target) && now->second != Nodes[node].Was->Params.at(key)) {
								if (const bool *flag = now->second.Get<bool>()) edit.Enabled = *flag;
								if (const std::string *text = now->second.Get<std::string>())
									edit.Value = *text;
							}
						}
						out.Record(std::move(edit));
						return true;
					}
					case EditKind::Layer:
						// A subsystem made from part of a frame is no frame.
						if (IsSubgraphCanvas()) return true;
						if (edit.Key.IsValid()) edit.Key = Now(edit.Key);
						if (edit.Target.IsValid()) edit.Target = Now(edit.Target);
						out.Record(std::move(edit));
						return true;
					case EditKind::Preview: {
						// Gone with the node that writes it, or when that one was told so.
						for (const ang::NodeInstance &was : Before.Nodes()) {
							if (Previewed(was) != edit.Target) continue;
							const auto now = NodeAt.find(was.Id);
							if (now == NodeAt.end() || Nodes[now->second].Was == nullptr ||
								!Previewed(*Nodes[now->second].Held).IsValid())
								return true;
						}
						edit.Target = Now(edit.Target);
						out.Record(std::move(edit));
						return true;
					}
					case EditKind::Input:
					case EditKind::Output: {
						const auto &ports = edit.Kind == EditKind::Input ? Inputs : Outputs;
						for (const RenderPipelineBoundaryPort &port : ports)
							if (port.Loaded == edit.Name) {
								Edit kept = edit;
								kept.Name = port.Name;
								kept.Optional = port.Optional;
								out.Record(std::move(kept));
								break;
							}
						if (index == (edit.Kind == EditKind::Input ? lastInput : lastOutput))
							newPorts(edit.Kind);
						return true;
					}
					default:
						break;
					}
					out.Record(std::move(edit));
					return true;
				};
				const auto flush = [&](size_t end) {
					for (size_t index = 0; index < end; index++)
						if (!written[index] && Owner[index] == NONE) written[index] = loose(index);
				};
				// A resource line the new order would leave after the node that needs it.
				const auto prepare = [&](size_t node) {
					const auto need = [&](Name resource) {
						if (!resource.IsValid() || declared.contains(resource.Id())) return;
						for (size_t index = 0; index < edits.size(); index++)
							if (!written[index] && edits[index].Kind == EditKind::AddResource &&
								Now(edits[index].Name) == resource) {
								written[index] = true;
								declare([&] {
									Edit edit = edits[index];
									edit.Name = resource;
									return edit;
								}());
								return;
							}
						if (const auto made = Described.find(resource.Id()); made != Described.end())
							declare(made->second);
					};
					for (const PortSpec &port : Nodes[node].Type.Inputs)
						need(ReadOf(Nodes[node], std::string(port.Name.Text())));
					for (const PortSpec &port : Nodes[node].Type.Outputs)
						need(WrittenBy(node, std::string(port.Name.Text())));
				};

				for (const size_t index : Order) {
					if (firstNode != NONE) flush(firstNode);
					open();
					Node &node = Nodes[index];
					if (node.First != NONE)
						flush(node.First);
					else if (const std::optional<double> place = PlaceOf(node);
							 place && *place >= 0.0 && *place < static_cast<double>(LineOf.size()))
						// A subsystem stands below the lines its passes stood below, so it opens
						// the layer they opened.
						flush(LineOf[static_cast<size_t>(*place)]);
					prepare(index);
					if (node.First == NONE) {
						EmitNew(index, out);
						if (node.Effect()) out.Record(PlaceRow(node, byOriginal, inner));
						placed.insert(index);
						continue;
					}
					placed.insert(index);
					EmitBlock(
						index,
						out,
						[&](size_t at) {
							if (!written[at]) written[at] = loose(at);
						},
						[&] { return PlaceRow(node, byOriginal, inner); }
					);
				}
				flush(edits.size());
				open();
				EmitCanvasState(out);
				return out;
			}

			// Whether the document read, wrote or previewed a resource at all. One it
			// declared for nobody is the author's and stays.
			bool BasisUses(Name resource) const {
				return std::any_of(Basis.Edits().begin(), Basis.Edits().end(), [&](const Edit &edit) {
					return ((edit.Kind == EditKind::Reads || edit.Kind == EditKind::Writes ||
							 edit.Kind == EditKind::Preview) &&
							edit.Target == resource) ||
						   ((edit.Kind == EditKind::Input || edit.Kind == EditKind::Output) &&
							edit.Name == resource);
				});
			}

			std::unordered_set<uint32_t> UsedResources() {
				std::unordered_set<uint32_t> used;
				for (const Node &node : Nodes)
					for (const auto &[key, value] : node.Held->Params)
						if (key.starts_with(NAMED_READ)) used.insert(Now(Name(TextOf(*node.Held, key))).Id());
				for (size_t output = 0; output < Written.size(); output++)
					used.insert(ResourceName.at(Root(output)).Id());
				for (const auto *ports : {&Inputs, &Outputs})
					for (const RenderPipelineBoundaryPort &port : *ports)
						used.insert(port.Name.Id());
				// Rows of a node whose type is unknown name resources no port shows.
				for (const Node &node : Nodes)
					for (size_t index = node.First; index != NONE && index <= node.Last; index++)
						if (const Edit &edit = Basis.Edits()[index];
							(edit.Kind == EditKind::Reads &&
							 node.Type.Input(RowPort(node, index)) == nullptr) ||
							(edit.Kind == EditKind::Writes &&
							 node.Type.Output(RowPort(node, index)) == nullptr))
							used.insert(Now(edit.Target).Id());
				return used;
			}

			bool EnabledNow(const Node &node, const Edit &line) const {
				const ang::Value now = RenderPipelineParam(*node.Held, "enabled");
				if (now == RenderPipelineParam(*node.Was, "enabled")) return line.Enabled;
				return now == ang::Value(true);
			}

			static bool Moved(const Node &node) {
				return node.Was == nullptr || node.Held->Position.X != node.Was->Position.X ||
					   node.Held->Position.Y != node.Was->Position.Y;
			}

			Name GroupTitle(const ang::Graph &graph, const ang::NodeInstance &node) const {
				const ang::Group *group = node.Group.empty() ? nullptr : graph.FindGroup(node.Group);
				return group == nullptr ? Name{} : Name(group->Label.empty() ? group->Id : group->Label);
			}

			// The resource of the output a node was asked to preview, as loaded.
			static Name Previewed(const ang::NodeInstance &state) {
				const auto flag = state.Params.find(AUTHORING_PREVIEW);
				if (flag == state.Params.end() || flag->second != ang::Value(true)) return {};
				return Name(TextOf(state, WRITTEN_RESOURCE + TextOf(state, AUTHORING_PREVIEW_PORT)));
			}

			// The value of a `set` line now.
			std::string SettingNow(const Node &node, const Edit &line) const {
				const std::string key(line.Key.Text());
				const auto type = Catalogue.Types().FindNode(node.Held->Def);
				const ang::ParamDef *param = type == nullptr ? nullptr : type->FindParam(key);
				if (param == nullptr) {
					const auto now = node.Held->Params.find(UNKNOWN_PARAMETER + key);
					return now == node.Held->Params.end() || now->second == node.Was->Params.at(now->first)
							   ? line.Value
							   : TextOf(*node.Held, now->first);
				}
				const ang::Value &now = ParamOf(node.Held, *param);
				return now == ParamOf(node.Was, *param) ? line.Value : SettingText(*param, now);
			}

			// The port a row of a document node binds.
			std::string RowPort(const Node &node, size_t index) const {
				const Edit &row = Basis.Edits()[index];
				size_t slot = 0;
				for (size_t earlier = node.First; earlier < index; earlier++)
					slot += Basis.Edits()[earlier].Kind == row.Kind ? 1 : 0;
				return BoundPort(
					node.Kind,
					row.Kind == EditKind::Reads ? PortDirection::Input : PortDirection::Output,
					row.Key,
					row.Target,
					slot
				);
			}

			static Edit Row(const Node &node, EditKind kind, Name port, Name resource) {
				// A composite's port is its resource's name unless the line says so.
				const bool implied = node.Composite() && port == resource;
				return {.Kind = kind, .Target = resource, .Key = implied ? Name{} : port};
			}

			// The settings a node has beyond its type's defaults, or beyond the document
			// when it came from one.
			std::vector<Edit>
			ChangedSettings(const Node &node, const std::unordered_set<uint32_t> &said) const {
				std::vector<Edit> settings;
				const auto type = Catalogue.Types().FindNode(node.Held->Def);
				for (const auto &[key, value] : node.Held->Params) {
					if (!key.starts_with(UNKNOWN_PARAMETER)) continue;
					const Name setting(
						std::string_view(key).substr(std::string_view(UNKNOWN_PARAMETER).size())
					);
					if (node.Was == nullptr || !said.contains(setting.Id()))
						settings.push_back(
							{.Kind = EditKind::Set, .Key = setting, .Value = TextOf(*node.Held, key)}
						);
				}
				if (type == nullptr) return settings;
				for (const ang::ParamDef &param : type->Params) {
					const Name setting(param.Name);
					if (param.Name == "enabled" || param.Name == "scope" ||
						param.Name.starts_with("resource.") || said.contains(setting.Id()))
						continue;
					const ang::Value &now = ParamOf(node.Held, param);
					if (now != ParamOf(node.Was, param))
						settings.push_back(
							{.Kind = EditKind::Set, .Key = setting, .Value = SettingText(param, now)}
						);
				}
				return settings;
			}

			void EmitNew(size_t index, PipelineDocument &out) {
				const Node &node = Nodes[index];
				out.Record(
					{.Kind = EditKind::AddNode,
					 .Name = node.Saved,
					 .NodeKind = node.Kind,
					 .Scope = ScopeOf(node)}
				);
				if (node.Composite())
					out.Record(
						{.Kind = EditKind::Set,
						 .Key = Name(COMPOSITE_GRAPH_SETTING),
						 .Value = std::string(node.Type.Subgraph->Graph.Text())}
					);
				// Kept, so a later version of the subgraph can still bind it.
				if (node.Composite() && node.Type.Subgraph->StatesVersion &&
					!node.Held->Params.contains(UNKNOWN_PARAMETER + std::string(COMPOSITE_VERSION_SETTING)))
					out.Record(
						{.Kind = EditKind::Set,
						 .Key = Name(COMPOSITE_VERSION_SETTING),
						 .Value = std::to_string(node.Type.Subgraph->Version)}
					);
				for (const PortSpec &port : node.Type.Inputs)
					if (const Name resource = ReadOf(node, std::string(port.Name.Text())); resource.IsValid())
						out.Record(Row(node, EditKind::Reads, port.Name, resource));
				for (const PortSpec &port : node.Type.Outputs)
					if (const Name resource = WrittenBy(index, std::string(port.Name.Text()));
						resource.IsValid())
						out.Record(Row(node, EditKind::Writes, port.Name, resource));
				for (Edit &setting : ChangedSettings(node, {}))
					out.Record(std::move(setting));
			}

			template <typename Loose, typename Place>
			void EmitBlock(size_t index, PipelineDocument &out, const Loose &loose, const Place &place) {
				const std::span<const Edit> edits = Basis.Edits();
				const Node &node = Nodes[index];
				std::unordered_set<std::string> bound[2];
				std::unordered_set<uint32_t> said;
				size_t lastRow[2] = {NONE, NONE};
				for (size_t at = node.First; at <= node.Last; at++) {
					if (Owner[at] != index) continue;
					const EditKind kind = edits[at].Kind;
					if (kind != EditKind::Reads && kind != EditKind::Writes) continue;
					bound[kind == EditKind::Reads ? 0 : 1].insert(RowPort(node, at));
					lastRow[kind == EditKind::Reads ? 0 : 1] = at;
				}
				for (const auto &[line, at] : LastLine)
					if (std::get<0>(line) == EditKind::Set && std::get<1>(line) == node.Original.Id())
						said.insert(std::get<2>(line));
				const auto newReads = [&] {
					for (const PortSpec &port : node.Type.Inputs) {
						const std::string name(port.Name.Text());
						if (bound[0].contains(name)) continue;
						if (const Name resource = ReadOf(node, name); resource.IsValid())
							out.Record(Row(node, EditKind::Reads, port.Name, resource));
					}
				};
				const auto newWrites = [&] {
					for (const PortSpec &port : node.Type.Outputs) {
						const std::string name(port.Name.Text());
						if (bound[1].contains(name)) continue;
						if (const Name resource = WrittenBy(index, name); resource.IsValid())
							out.Record(Row(node, EditKind::Writes, port.Name, resource));
					}
				};

				bool firstWrite = true;
				for (size_t at = node.First; at <= node.Last; at++) {
					if (Owner[at] != index) {
						loose(at);
						continue;
					}
					Edit edit = edits[at];
					switch (edit.Kind) {
					case EditKind::AddNode:
						edit.Name = node.Saved;
						if (node.Composite() || TextOf(*node.Held, "scope") != TextOf(*node.Was, "scope"))
							edit.Scope = ScopeOf(node);
						break;
					case EditKind::Reads:
					case EditKind::Writes: {
						const bool read = edit.Kind == EditKind::Reads;
						if (!read && std::exchange(firstWrite, false) && lastRow[0] == NONE) newReads();
						const std::string port = RowPort(node, at);
						const PortSpec *known = read ? node.Type.Input(port) : node.Type.Output(port);
						const Name now = known == nullptr ? Now(edit.Target)
										 : read			  ? ReadOf(node, port)
														  : WrittenBy(index, port);
						if (now != edit.Target) {
							const Name key = edit.Key.IsValid() || !node.Composite() ? edit.Key : Name(port);
							edit.Target = now;
							edit.Key = key == now && node.Composite() ? Name{} : key;
						}
						break;
					}
					case EditKind::Set:
						if (LastLine.at({EditKind::Set, node.Original.Id(), edit.Key.Id()}) == at)
							edit.Value = SettingNow(node, edit);
						if (edit.Name.IsValid()) edit.Name = node.Saved;
						break;
					case EditKind::At:
						edit = place();
						break;
					default:
						break;
					}
					out.Record(std::move(edit));
					if (at == lastRow[0]) newReads();
					if (at == lastRow[1]) newWrites();
				}
				if (lastRow[0] == NONE && lastRow[1] == NONE) newReads();
				if (lastRow[1] == NONE) newWrites();
				for (Edit &setting : ChangedSettings(node, said))
					out.Record(std::move(setting));
			}

			// The ports and parameters of the document, by what they are called now. A
			// parameter goes with the last node it drove.
			RenderPipelineBoundaryRenames BoundaryChange(const PipelineDocument &saved) const {
				RenderPipelineBoundaryRenames renames;
				for (const Edit &edit : Basis.Edits()) {
					if (edit.Kind == EditKind::Input) renames.Inputs[edit.Name.Id()] = {};
					if (edit.Kind == EditKind::Output) renames.Outputs[edit.Name.Id()] = {};
					if (edit.Kind == EditKind::Parameter) renames.Parameters[edit.Name.Id()] = {};
				}
				for (const RenderPipelineBoundaryPort &port : Inputs)
					if (port.Loaded.IsValid()) renames.Inputs[port.Loaded.Id()] = port.Name;
				for (const RenderPipelineBoundaryPort &port : Outputs)
					if (port.Loaded.IsValid()) renames.Outputs[port.Loaded.Id()] = port.Name;
				for (const Edit &edit : saved.Edits())
					if (edit.Kind == EditKind::Parameter) renames.Parameters[edit.Name.Id()] = edit.Name;
				return renames;
			}

			// What the document had no line for: switches, places, groups and notes.
			void EmitCanvasState(PipelineDocument &out) const {
				const auto has = [&](EditKind kind, const Node &node) {
					return node.Was != nullptr && LastLine.contains({kind, node.Original.Id(), 0});
				};
				for (const Node &node : Nodes) {
					const bool enabled = RenderPipelineParam(*node.Held, "enabled") == ang::Value(true);
					const bool was =
						node.Was == nullptr || RenderPipelineParam(*node.Was, "enabled") == ang::Value(true);
					if (enabled != was && !has(EditKind::Enable, node))
						out.Record({.Kind = EditKind::Enable, .Name = node.Saved, .Enabled = enabled});
				}

				// Places the arrangement gave are written once the layout is the
				// author's: after that a reload must not shuffle what they saw.
				const auto linksOf = [](const ang::Graph &graph) {
					std::vector<std::string> links;
					for (const ang::Link &link : graph.Links())
						links.push_back(
							link.FromNode + '\n' + link.FromPort + '\n' + link.ToNode + '\n' + link.ToPort
						);
					std::sort(links.begin(), links.end());
					return links;
				};
				const bool arranged =
					Canvas.Nodes().size() != Before.Nodes().size() ||
					std::any_of(Nodes.begin(), Nodes.end(), [](const Node &node) { return Moved(node); }) ||
					linksOf(Canvas) != linksOf(Before);
				for (const Node &node : Nodes)
					if (arranged && !has(EditKind::Move, node))
						out.Record(
							{.Kind = EditKind::Move,
							 .Name = node.Saved,
							 .X = node.Held->Position.X,
							 .Y = node.Held->Position.Y}
						);

				for (const ang::Group &group : Canvas.Groups())
					for (const Node &node : Nodes)
						if (node.Held->Group == group.Id && !has(EditKind::Group, node))
							out.Record(
								{.Kind = EditKind::Group,
								 .Name = GroupTitle(Canvas, *node.Held),
								 .Target = node.Saved}
							);
				for (const Node &node : Nodes) {
					if (node.Held->Params.contains(AUTHORING_COMMENT) && !has(EditKind::Comment, node))
						out.Record(
							{.Kind = EditKind::Comment,
							 .Name = node.Saved,
							 .Value = TextOf(*node.Held, AUTHORING_COMMENT)}
						);
					if (const auto muted = node.Held->Params.find(AUTHORING_MUTED);
						muted != node.Held->Params.end() && !has(EditKind::Mute, node))
						out.Record(
							{.Kind = EditKind::Mute,
							 .Name = node.Saved,
							 .Enabled = muted->second == ang::Value(true)}
						);
					if (const Name shown = Previewed(*node.Held);
						shown.IsValid() && (node.Was == nullptr || Previewed(*node.Was) != shown))
						out.Record({.Kind = EditKind::Preview, .Target = Now(shown)});
				}
			}

			// The new flat name of every node inside a composite of the document, or an
			// invalid name when its composite is gone.
			std::unordered_map<uint32_t, Name> InnerNames(const PipelineDocument &saved) const {
				PipelineExpansion now;
				PipelineDocumentError ignored;
				ExpandDocument(saved, &Catalogue.Library(), now, ignored);
				const auto inside = [](const PipelineExpansion &expansion, Name composite) {
					std::vector<Name> names;
					const std::string prefix = std::string(composite.Text()) + '/';
					for (const Edit &edit : expansion.Flat.Edits()) {
						if (edit.Kind != EditKind::AddNode) continue;
						const Name path = expansion.CompositeOf(edit.Name);
						if (path.IsValid() && (path == composite || path.Text().starts_with(prefix)))
							names.push_back(edit.Name);
					}
					return names;
				};
				std::unordered_map<uint32_t, Name> names;
				for (const auto &[flat, source] : BasisFlat.NodeSources)
					names.emplace(flat, Name{});
				for (const Node &node : Nodes) {
					if (node.Was == nullptr || !node.Composite()) continue;
					const std::vector<Name> before = inside(BasisFlat, node.Original);
					const std::vector<Name> after = inside(now, node.Saved);
					for (size_t index = 0; index < before.size(); index++)
						names[before[index].Id()] = index < after.size() ? after[index] : before[index];
				}
				return names;
			}
		};
	}

	bool SaveRenderPipelineGraph(
		const ang::Graph &graph,
		const PipelineDocument &basis,
		PipelineDocument &document,
		std::string &error,
		const RenderPipelineCatalogue &catalogue,
		RenderPipelineNames *names
	) {
		document.Clear();
		error.clear();
		RegisterRenderNodeKinds();
		return CanvasSave(graph, basis, catalogue, error).Run(document, names);
	}
}
