#include "NodeCanvasGesture.hpp"

#include <engine/gui/NodeCanvas.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace engine::gui::detail {

	namespace {
		using ecs::Entity;

		// Pointer travel before a press stops being a click.
		constexpr float CLAIM_DISTANCE = 3.0f;

		std::string TypeText(const core::Name &type) {
			return type.IsValid() ? std::string(type.Text()) : std::string(ang::ANY_TYPE);
		}

		std::string DefinitionOf(std::string_view node) {
			return "gui.node/" + std::string(node);
		}

		ang::Direction DirectionOf(NodePortDirection direction) {
			return direction == NodePortDirection::Input ? ang::Direction::Input : ang::Direction::Output;
		}

		core::Vector2 Centre(const Resolved &resolved) {
			return {
				resolved.AbsolutePosition.X + resolved.AbsoluteSize.X * 0.5f,
				resolved.AbsolutePosition.Y + resolved.AbsoluteSize.Y * 0.5f,
			};
		}
	}

	bool PortTypesConnect(std::string_view output, std::string_view input) {
		ang::Registry types;
		for (const std::string_view type : {output, input}) {
			if (type != ang::ANY_TYPE && types.FindType(type) == nullptr) {
				types.DefineType({.Id = ang::TypeId(type)});
			}
		}
		return types.CheckLink(output, input).Ok;
	}

	void MirrorNodes(const ecs::Store &store, Entity canvas, CanvasGraph &mirror) {
		const Resolved *frame = store.Get<Resolved>(canvas);
		const core::Vector2 origin = frame != nullptr ? frame->AbsolutePosition : core::Vector2{};
		// Tree order, without descending into a node: its ports and labels are
		// never nodes, and a large graph has many more of them than nodes.
		std::vector<Entity> pending;
		store.EachChild(canvas, [&](Entity child) { pending.push_back(child); });
		std::reverse(pending.begin(), pending.end());
		while (!pending.empty()) {
			const Entity entity = pending.back();
			pending.pop_back();
			const NodeCanvasNode *node = store.Get<NodeCanvasNode>(entity);
			if (node == nullptr) {
				if (store.Get<NodeCanvasLink>(entity) == nullptr) {
					const size_t mark = pending.size();
					store.EachChild(entity, [&](Entity child) { pending.push_back(child); });
					std::reverse(pending.begin() + static_cast<std::ptrdiff_t>(mark), pending.end());
				}
				continue;
			}
			if (!node->Id.IsValid()) {
				continue;
			}
			const std::string id(node->Id.Text());
			// A repeated id is ambiguous to every link; the first one wins here as
			// it does in ConnectNodePorts' uniqueness check.
			if (mirror.Nodes.contains(id)) {
				continue;
			}
			const Resolved *placed = store.Get<Resolved>(entity);
			const core::Vector2 position =
				placed != nullptr ? placed->AbsolutePosition - origin : core::Vector2{};
			mirror.Document.Apply(
				ang::edit::AddNode{{.Id = id, .Def = DefinitionOf(id), .Position = position}}
			);
			mirror.Nodes.emplace(id, entity);
		}
	}

	void MirrorTypesAndLinks(const ecs::Store &store, Entity canvas, CanvasGraph &mirror) {
		for (const auto &[id, entity] : mirror.Nodes) {
			const NodeCanvasNode *node = store.Get<NodeCanvasNode>(entity);
			ang::NodeDef def{.Id = DefinitionOf(id), .Label = node != nullptr ? node->Title : std::string{}};
			store.EachChild(entity, [&](Entity child) {
				const NodeCanvasPort *port = store.Get<NodeCanvasPort>(child);
				if (port == nullptr || !port->Id.IsValid()) {
					return;
				}
				const std::string type = TypeText(port->ValueType);
				if (type != ang::ANY_TYPE && mirror.Types.FindType(type) == nullptr) {
					mirror.Types.DefineType({.Id = type});
				}
				const int32_t limit = port->MaxConnections < 0 ? 1 : port->MaxConnections;
				ang::PortDef entry{
					.Name = std::string(port->Id.Text()),
					.Type = type,
					.Optional = true,
					.MaximumLinks =
						static_cast<uint16_t>(std::min<int32_t>(limit, std::numeric_limits<uint16_t>::max())),
				};
				auto &ports = port->Direction == NodePortDirection::Input ? def.Inputs : def.Outputs;
				const bool repeated =
					std::any_of(ports.begin(), ports.end(), [&](const ang::PortDef &existing) {
						return existing.Name == entry.Name;
					});
				if (!repeated) {
					ports.push_back(std::move(entry));
				}
			});
			(void)mirror.Types.DefineNode(std::move(def));
		}
		store.EachChild(canvas, [&](Entity child) {
			const NodeCanvasLink *link = store.Get<NodeCanvasLink>(child);
			if (link == nullptr || !link->FromNode.IsValid() || !link->ToNode.IsValid() ||
				!link->FromPort.IsValid() || !link->ToPort.IsValid()) {
				return;
			}
			mirror.Document.Apply(
				ang::edit::AddLink{
					{std::string(link->FromNode.Text()),
					 std::string(link->FromPort.Text()),
					 std::string(link->ToNode.Text()),
					 std::string(link->ToPort.Text())}
				}
			);
		});
	}

	CanvasGraph MirrorCanvas(const ecs::Store &store, Entity canvas) {
		CanvasGraph mirror;
		MirrorNodes(store, canvas, mirror);
		MirrorTypesAndLinks(store, canvas, mirror);
		return mirror;
	}

	namespace {
		// The key a port entity is found by from an angview hit.
		std::string PortKey(std::string_view node, std::string_view port, ang::Direction direction) {
			std::string key(node);
			key += '\x1f';
			key += port;
			key += direction == ang::Direction::Input ? "\x1fi" : "\x1fo";
			return key;
		}

		// How close to the canvas edge a held drag starts scrolling it, and
		// how far one update scrolls at the very edge, in screen pixels.
		constexpr float EDGE = 24.0f;
		constexpr float EDGE_STEP = 10.0f;
		// The bottom-right corner area that resizes a node, in screen pixels.
		constexpr float GRIP = 10.0f;

		bool OffsetOnly(const core::UDim2 &value) {
			return value.X.Scale == 0.0f && value.Y.Scale == 0.0f;
		}
	}

	NodeCanvasGesture::NodeCanvasGesture(
		ecs::Store &store,
		Entity canvas,
		core::Vector2 point,
		angview::Modifiers modifiers,
		bool secondary,
		const std::vector<std::string> &selection
	)
		: Target(canvas), Keys(modifiers), SecondaryButton(secondary), Start(point), Pointer(point) {
		// Nodes only: their types and the wires are mirrored when a wire is
		// pulled, which is the one gesture that asks ang about them.
		MirrorNodes(store, canvas, Mirror);
		const Resolved *frame = store.Get<Resolved>(canvas);
		const NodeCanvas *state = store.Get<NodeCanvas>(canvas);
		Origin = frame != nullptr ? frame->AbsolutePosition : core::Vector2{};
		CanvasSize = frame != nullptr ? frame->AbsoluteSize : core::Vector2{};
		Interaction = std::make_unique<angview::View>(Mirror.Document, Mirror.Types);
		// A plain drag on empty canvas pans; with Shift or Control it box-selects,
		// Shift adding to the selection.
		Interaction->EmptyDragPans = !(modifiers.Shift || modifiers.Control);
		Interaction->SetViewport(CanvasSize);
		if (state != nullptr && state->Zoom > 0.0f) {
			Zoom = state->Zoom;
			StartPan = state->Pan;
			Interaction->SetPanZoom({-state->Pan.X * state->Zoom, -state->Pan.Y * state->Zoom}, state->Zoom);
		}
		// The gui laid these nodes out already; the view hit-tests their real
		// shapes, taken once at the press so a drag does not chase itself. They
		// go in paint order, so the node drawn on top is the one a press finds.
		std::vector<std::pair<int32_t, angview::NodeLayout>> ordered;
		for (const auto &[id, entity] : Mirror.Nodes) {
			const Resolved *placed = store.Get<Resolved>(entity);
			if (placed == nullptr) {
				continue;
			}
			angview::NodeLayout layout{
				.Id = id,
				.Bounds = {
					placed->AbsolutePosition - Origin,
					placed->AbsolutePosition + placed->AbsoluteSize - Origin
				},
			};
			// A disabled node keeps its place and can be selected and moved, but
			// its ports are left out of the hit shapes, so no wire starts or ends
			// on it and it cannot be resized until it is enabled again.
			const NodeCanvasNode *policy = store.Get<NodeCanvasNode>(entity);
			const bool enabled = policy == nullptr || policy->Enabled;
			store.EachChild(entity, [&](Entity child) {
				const NodeCanvasPort *port = store.Get<NodeCanvasPort>(child);
				const Resolved *where = store.Get<Resolved>(child);
				if (!enabled || port == nullptr || where == nullptr || !port->Id.IsValid()) {
					return;
				}
				angview::PortLayout entry{
					std::string(port->Id.Text()),
					TypeText(port->ValueType),
					DirectionOf(port->Direction),
					Centre(*where) - Origin
				};
				PortEntities.emplace(PortKey(id, entry.Name, entry.Dir), child);
				PortCentres.emplace(PortKey(id, entry.Name, entry.Dir), entry.Centre);
				(port->Direction == NodePortDirection::Input ? layout.Inputs : layout.Outputs)
					.push_back(std::move(entry));
			});
			if (const Element *element = store.Get<Element>(entity)) {
				StartPositions.emplace(id, element->Position);
			}
			ordered.emplace_back(placed->Order, std::move(layout));
		}
		std::stable_sort(ordered.begin(), ordered.end(), [](const auto &left, const auto &right) {
			return left.first < right.first;
		});
		angview::Layout shapes;
		for (auto &[order, layout] : ordered) {
			shapes.Add(std::move(layout));
		}
		Interaction->SetGeometry(std::move(shapes));
		Interaction->Select(selection);

		if (secondary) {
			Kind = Mode::Pan;
			return;
		}
		// A press on a resizable node's bottom-right corner resizes it; one on a
		// group's background, clear of its nodes, moves the group. Both are
		// decided here because the angview mirror knows neither.
		const angview::Hit hit = Interaction->HitTest(point - Origin);
		if (hit.Kind == angview::HitKind::Node) {
			const Entity node = NodeEntity(hit.Node);
			const NodeCanvasNode *authored = store.Get<NodeCanvasNode>(node);
			const Resolved *placed = store.Get<Resolved>(node);
			const Element *element = store.Get<Element>(node);
			const float grip = GRIP / Zoom;
			const core::Vector2 layoutPoint = (point - Origin) / Zoom + StartPan;
			if (authored != nullptr && authored->Enabled && authored->Resizable && placed != nullptr &&
				element != nullptr && OffsetOnly(element->Size)) {
				const core::Vector2 corner = placed->AbsolutePosition - Origin + placed->AbsoluteSize;
				if (layoutPoint.X >= corner.X - grip && layoutPoint.Y >= corner.Y - grip) {
					Kind = Mode::Resize;
					Held = node;
					HeldSize = element->Size;
					HeldMinimum = authored->MinimumSize;
				}
			}
		} else if (hit.Kind == angview::HitKind::None) {
			const core::Vector2 layoutPoint = Origin + (point - Origin) / Zoom + StartPan;
			Entity group = ecs::NULL_ENTITY;
			int32_t order = 0;
			store.EachDescendant(canvas, [&](Entity entity) {
				const Resolved *placed = store.Get<Resolved>(entity);
				if (store.Get<NodeCanvasGroup>(entity) == nullptr || placed == nullptr || !placed->Rendered) {
					return;
				}
				const core::Rect bounds{
					placed->AbsolutePosition, placed->AbsolutePosition + placed->AbsoluteSize
				};
				if (bounds.Contains(layoutPoint) && (group == ecs::NULL_ENTITY || placed->Order >= order)) {
					group = entity;
					order = placed->Order;
				}
			});
			if (const Element *element = store.Get<Element>(group);
				element != nullptr && !Keys.Shift && !Keys.Control) {
				Kind = Mode::Group;
				Held = group;
				HeldPosition = element->Position;
			}
		}
	}

	Entity NodeCanvasGesture::NodeEntity(const std::string &id) const {
		const auto found = Mirror.Nodes.find(id);
		return found != Mirror.Nodes.end() ? found->second : ecs::NULL_ENTITY;
	}

	angview::Hit NodeCanvasGesture::ClickHit() {
		return Interaction->HitTest(Start - Origin);
	}

	bool NodeCanvasGesture::Move(ecs::Store &store, core::Vector2 point) {
		Pointer = point;
		if (!Claimed) {
			const core::Vector2 travel = point - Start;
			if (std::sqrt(travel.Dot(travel)) <= CLAIM_DISTANCE) {
				return false;
			}
			Claimed = true;
			if (Kind == Mode::View) {
				if (Interaction->HitTest(Start - Origin).Kind == angview::HitKind::Port) {
					MirrorTypesAndLinks(store, Target, Mirror);
					Interaction->GraphChanged();
				}
				Interaction->PointerDown(angview::PointerButton::Left, Start - Origin, Keys);
			}
		}
		const bool scrolls = Kind == Mode::Resize ||
							 (Kind == Mode::View && Interaction->Dragging() != angview::DragKind::Pan &&
							  Interaction->Dragging() != angview::DragKind::None);
		if (scrolls) {
			AutoPan(store, point);
		}
		if (Kind == Mode::View) {
			Interaction->PointerMove(point - Origin, Keys);
		}
		WriteBack(store);
		return true;
	}

	void NodeCanvasGesture::AutoPan(ecs::Store &store, core::Vector2 point) {
		NodeCanvas *state = store.GetMutable<NodeCanvas>(Target);
		if (state == nullptr || !(state->Zoom > 0.0f)) {
			return;
		}
		const auto push = [](float near, float far) {
			if (near < EDGE) {
				return -EDGE_STEP * (EDGE - std::max(near, 0.0f)) / EDGE;
			}
			if (far < EDGE) {
				return EDGE_STEP * (EDGE - std::max(far, 0.0f)) / EDGE;
			}
			return 0.0f;
		};
		const core::Vector2 local = point - Origin;
		const core::Vector2 step{
			push(local.X, CanvasSize.X - local.X), push(local.Y, CanvasSize.Y - local.Y)
		};
		if (step.X == 0.0f && step.Y == 0.0f) {
			return;
		}
		const core::Vector2 layout = step / state->Zoom;
		state->Pan = state->Pan + layout;
		AutoPanned = AutoPanned + layout;
		Interaction->SetPanZoom({-state->Pan.X * state->Zoom, -state->Pan.Y * state->Zoom}, state->Zoom);
	}

	core::Vector2
	NodeCanvasGesture::SnapOffset(const ecs::Store &store, core::UDim2 start, core::Vector2 raw) const {
		const core::Vector2 from{start.X.Offset, start.Y.Offset};
		return Snap(store, from + raw) - from;
	}

	void NodeCanvasGesture::Place(ecs::Store &store) {
		for (const Entity entity : Moving) {
			const NodeCanvasNode *node = store.Get<NodeCanvasNode>(entity);
			const auto start =
				node != nullptr ? StartPositions.find(std::string(node->Id.Text())) : StartPositions.end();
			const core::UDim2 from = start != StartPositions.end() ? start->second
									 : entity == Held			   ? HeldPosition
																   : core::UDim2{};
			if (Element *element = store.GetMutable<Element>(entity)) {
				element->Position.X.Offset = from.X.Offset + Offset.X;
				element->Position.Y.Offset = from.Y.Offset + Offset.Y;
			}
		}
		Moving.clear();
	}

	core::Vector2 NodeCanvasGesture::Snap(const ecs::Store &store, core::Vector2 offset) const {
		const NodeCanvas *state = store.Get<NodeCanvas>(Target);
		if (state == nullptr || !state->SnapToGrid || !(state->GridSize > 0.0f) ||
			!std::isfinite(state->GridSize)) {
			return offset;
		}
		return {
			std::round(offset.X / state->GridSize) * state->GridSize,
			std::round(offset.Y / state->GridSize) * state->GridSize,
		};
	}

	void NodeCanvasGesture::WriteBack(ecs::Store &store) {
		const core::Vector2 travel = (Pointer - Start) / Zoom + AutoPanned;
		switch (Kind) {
		case Mode::Pan:
			if (NodeCanvas *state = store.GetMutable<NodeCanvas>(Target)) {
				state->Pan = StartPan - (Pointer - Start) / Zoom;
			}
			return;
		case Mode::Resize:
			if (Element *element = store.GetMutable<Element>(Held)) {
				const core::Vector2 size =
					Snap(store, {HeldSize.X.Offset + travel.X, HeldSize.Y.Offset + travel.Y});
				element->Size.X.Offset = std::max(size.X, HeldMinimum.X);
				element->Size.Y.Offset = std::max(size.Y, HeldMinimum.Y);
			}
			return;
		case Mode::Group:
			Moving = {Held};
			Offset = SnapOffset(store, HeldPosition, travel);
			return;
		case Mode::View:
			break;
		}
		switch (Interaction->Dragging()) {
		case angview::DragKind::Nodes: {
			// The compile draws the nodes at the offset until release, so a drag
			// redraws rather than lays the whole interface out again. The view's
			// own release-time move edit is ignored: `Place` writes the elements.
			if (Anchor.empty()) {
				const angview::Hit hit = Interaction->HitTest(Start - Origin);
				Anchor = hit.Kind == angview::HitKind::Node ? hit.Node : std::string{};
			}
			Moving.clear();
			for (const std::string &id : Interaction->DraggedNodes()) {
				if (const Entity node = NodeEntity(id); node != ecs::NULL_ENTITY) {
					Moving.push_back(node);
				}
			}
			const auto anchor = StartPositions.find(Anchor);
			Offset = SnapOffset(
				store,
				anchor != StartPositions.end() ? anchor->second : core::UDim2{},
				Interaction->DragDelta() + AutoPanned
			);
			break;
		}
		case angview::DragKind::Pan:
			if (NodeCanvas *state = store.GetMutable<NodeCanvas>(Target);
				state != nullptr && state->Zoom > 0.0f) {
				const core::Vector2 pan = Interaction->Pan();
				state->Pan = {-pan.X / state->Zoom, -pan.Y / state->Zoom};
			}
			break;
		case angview::DragKind::Wire:
			if (!CompatibleKnown) {
				ComputeCompatible(store);
			}
			break;
		default:
			break;
		}
	}

	void NodeCanvasGesture::ComputeCompatible(const ecs::Store &store) {
		CompatibleKnown = true;
		const auto &pulled = Interaction->Wire();
		if (!pulled) {
			return;
		}
		// Types only, memoised by pair: the cycle and limit checks run against
		// the one port under the pointer, never against all of them.
		std::unordered_map<std::string, bool> verdicts;
		const bool fromOutput = pulled->Dir == ang::Direction::Output;
		for (const auto &[key, entity] : PortEntities) {
			const NodeCanvasPort *port = store.Get<NodeCanvasPort>(entity);
			if (port == nullptr || (port->Direction == NodePortDirection::Output) == fromOutput ||
				store.ParentOf(entity) == NodeEntity(pulled->Node)) {
				continue;
			}
			const std::string type = TypeText(port->ValueType);
			const auto [found, fresh] = verdicts.try_emplace(type, false);
			if (fresh) {
				found->second =
					fromOutput ? PortTypesConnect(pulled->Type, type) : PortTypesConnect(type, pulled->Type);
			}
			if (found->second) {
				Compatible.push_back(entity);
			}
		}
		std::sort(Compatible.begin(), Compatible.end(), [](Entity left, Entity right) {
			return left.Id < right.Id;
		});
	}

	std::optional<NodeInsertRequest> NodeCanvasGesture::Release(ecs::Store &store, core::Vector2 point) {
		if (!Claimed) {
			return std::nullopt;
		}
		Pointer = point;
		if (Kind != Mode::View) {
			WriteBack(store);
			Place(store);
			return std::nullopt;
		}
		Interaction->PointerMove(point - Origin, Keys);
		WriteBack(store);
		Place(store);
		Interaction->PointerUp(angview::PointerButton::Left, point - Origin, Keys);
		for (const ang::EditRecord &record : Interaction->TakeEdits()) {
			// A wire drop arrives as link edits; moves and pans were already written.
			for (const ang::Edit &change : record.Applied) {
				if (const auto *removed = std::get_if<ang::edit::RemoveLink>(&change)) {
					store.EachChild(Target, [&](Entity child) {
						const NodeCanvasLink *link = store.Get<NodeCanvasLink>(child);
						if (link != nullptr && link->FromNode.Text() == removed->Wire.FromNode &&
							link->FromPort.Text() == removed->Wire.FromPort &&
							link->ToNode.Text() == removed->Wire.ToNode &&
							link->ToPort.Text() == removed->Wire.ToPort) {
							store.DestroyInstance(child);
						}
					});
				}
				if (const auto *added = std::get_if<ang::edit::AddLink>(&change)) {
					const auto from = PortEntities.find(
						PortKey(added->Wire.FromNode, added->Wire.FromPort, ang::Direction::Output)
					);
					const auto to = PortEntities.find(
						PortKey(added->Wire.ToNode, added->Wire.ToPort, ang::Direction::Input)
					);
					if (from == PortEntities.end() || to == PortEntities.end()) {
						continue;
					}
					Entity made = ecs::NULL_ENTITY;
					ConnectNodePorts(store, Target, from->second, to->second, made);
				}
			}
		}
		// A wire dropped on empty canvas opened angview's palette with the wire
		// attached. The gui has no palette of its own: it asks the canvas's
		// scripts instead, naming where the node goes and where the wire came from.
		const angview::Palette &palette = Interaction->AddPalette();
		if (palette.Open && palette.Wire) {
			// Graph space is the canvas's node coordinates: both are offsets from
			// the canvas's top-left corner.
			const auto port =
				PortEntities.find(PortKey(palette.Wire->Node, palette.Wire->Port, palette.Wire->Dir));
			return NodeInsertRequest{
				palette.Position,
				port != PortEntities.end() ? port->second : ecs::NULL_ENTITY,
			};
		}
		return std::nullopt;
	}

	void NodeCanvasGesture::Cancel(ecs::Store &store) {
		if (!Claimed) {
			return;
		}
		if (NodeCanvas *state = store.GetMutable<NodeCanvas>(Target)) {
			state->Pan = StartPan;
		}
		switch (Kind) {
		case Mode::Resize:
			if (Element *element = store.GetMutable<Element>(Held)) {
				element->Size = HeldSize;
			}
			break;
		case Mode::Group:
		case Mode::View:
		case Mode::Pan:
			// A drag in progress has written nothing yet.
			break;
		}
		Moving.clear();
		Claimed = false;
	}

	NodeCanvasWire NodeCanvasGesture::Wire() const {
		if (!Claimed || Kind != Mode::View) {
			return {};
		}
		const auto &pulled = Interaction->Wire();
		if (!pulled) {
			return {};
		}
		const auto centre = PortCentres.find(PortKey(pulled->Node, pulled->Port, pulled->Dir));
		if (centre == PortCentres.end()) {
			return {};
		}
		const core::Vector2 anchor = Origin + centre->second;
		const core::Vector2 pointer = Origin + Interaction->ToGraph(pulled->Pointer);
		const bool fromOutput = pulled->Dir == ang::Direction::Output;
		NodeCanvasWire wire;
		wire.Canvas = Target;
		wire.From = fromOutput ? anchor : pointer;
		wire.To = fromOutput ? pointer : anchor;
		wire.PulledFromOutput = fromOutput;
		wire.OverPort = pulled->Target.has_value();
		wire.Accepts = pulled->TargetAccepts;
		if (pulled->Target) {
			const auto target =
				PortEntities.find(PortKey(pulled->Target->Node, pulled->Target->Port, pulled->Target->Dir));
			wire.Target = target != PortEntities.end() ? target->second : ecs::NULL_ENTITY;
			if (!pulled->TargetAccepts) {
				wire.Reason = pulled->Reason;
			}
		}
		wire.Compatible = Compatible;
		return wire;
	}

	NodeCanvasDrag NodeCanvasGesture::Drag() const {
		NodeCanvasDrag drag;
		if (!Claimed || Kind != Mode::View) {
			if (Claimed && !Moving.empty()) {
				drag.Canvas = Target;
				drag.Moving = Moving;
				drag.Offset = Offset;
			}
			return drag;
		}
		if (const auto box = Interaction->BoxSelection()) {
			drag.Canvas = Target;
			drag.Boxing = true;
			drag.Box =
				core::Rect{Origin + Interaction->ToGraph(box->Min), Origin + Interaction->ToGraph(box->Max)};
			return drag;
		}
		if (!Moving.empty()) {
			drag.Canvas = Target;
			drag.Moving = Moving;
			drag.Offset = Offset;
		}
		return drag;
	}

	uint64_t NodeCanvasGesture::Digest() const {
		uint64_t hash = ang::HashMix(ang::HASH_SEED, Claimed ? 1 : 0);
		hash = ang::HashMix(hash, static_cast<uint64_t>(Interaction->Dragging()));
		hash = ang::HashMix(hash, static_cast<uint64_t>(Kind));
		for (const float part : {Start.X, Start.Y, Pointer.X, Pointer.Y}) {
			hash = ang::HashMix(hash, std::bit_cast<uint32_t>(part));
		}
		return hash;
	}
}
