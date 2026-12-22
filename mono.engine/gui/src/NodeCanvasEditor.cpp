#include "NodeCanvasEditor.hpp"

#include "NodeCanvasChrome.hpp"
#include "NodeCanvasPaint.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/gui/NodeCanvas.hpp>
#include <engine/gui/Registration.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <mutex>
#include <string>
#include <unordered_set>

namespace engine::gui::detail {

	namespace {
		using core::Name;
		using core::Rect;
		using core::Vector2;
		using ecs::Entity;

		// How many edits a canvas can undo, and how many node copies its
		// history may hold for them; the oldest edits go first past either.
		constexpr size_t HISTORY = 100;
		constexpr size_t MAXIMUM_BACKUPS = 256;
		// The name a backup holder carries, followed by its editor's token.
		constexpr std::string_view HOLDER = "NodeCanvasEditor:";

		// Editors that exist, so a store's backups can be told from ones an
		// editor left behind. The generation moves when one goes away.
		std::mutex &RegistryLock() {
			static std::mutex lock;
			return lock;
		}
		// Never destroyed, since an editor in a static router outlives statics
		// made after it and still takes itself out.
		std::unordered_set<uint64_t> &LiveEditors() {
			static auto &live = *new std::unordered_set<uint64_t>;
			return live;
		}
		std::atomic<uint64_t> NextToken{1};
		std::atomic<uint64_t> DeadGeneration{0};
		// How far Duplicate and a blind Paste shift the copies, in node coordinates.
		constexpr float COPY_OFFSET = 24.0f;
		// Room left around the nodes Frame fits, in screen pixels.
		constexpr float FRAME_MARGIN = 40.0f;

		// A wire as the edit history keeps it.
		EditedWire CaptureWire(const ecs::Store &store, Entity link) {
			EditedWire wire;
			wire.Link = *store.Get<NodeCanvasLink>(link);
			if (const NodeCanvasLinkStyle *style = store.Get<NodeCanvasLinkStyle>(link)) {
				wire.Style = *style;
			}
			store.EachChild(link, [&](Entity child) {
				if (const NodeCanvasWaypoint *point = store.Get<NodeCanvasWaypoint>(child)) {
					wire.Waypoints.push_back(*point);
				}
			});
			return wire;
		}

		// The same wire through the same points: what makes an edit history
		// see a moved, added or removed waypoint as a change to the wire.
		bool SameRoute(const EditedWire &left, const EditedWire &right) {
			if (left.Waypoints.size() != right.Waypoints.size()) {
				return false;
			}
			for (size_t index = 0; index < left.Waypoints.size(); index++) {
				if (!(left.Waypoints[index].Position == right.Waypoints[index].Position) ||
					left.Waypoints[index].ShowValue != right.Waypoints[index].ShowValue) {
					return false;
				}
			}
			return true;
		}

		bool SameLink(const NodeCanvasLink &left, const NodeCanvasLink &right) {
			return left.FromNode == right.FromNode && left.FromPort == right.FromPort &&
				   left.FromDirection == right.FromDirection && left.ToNode == right.ToNode &&
				   left.ToPort == right.ToPort && left.ToDirection == right.ToDirection;
		}

		bool Local(const ecs::Store &store, Entity canvas) {
			return ecs::IsClientLocalInstance(store, canvas);
		}

		// A copy of `source` for `canvas`, local exactly when the canvas is.
		Entity CloneFor(ecs::Store &store, Entity source, Entity canvas) {
			const bool local = Local(store, canvas);
			const Entity copy = local ? store.ClonePredictedInstance(source) : store.CloneInstance(source);
			if (copy == ecs::NULL_ENTITY) {
				return copy;
			}
			if (local) {
				store.Set(copy, ecs::ClientLocal{});
			} else if (store.Get<ecs::ClientLocal>(copy) != nullptr) {
				store.Remove<ecs::ClientLocal>(copy);
			}
			return copy;
		}

		// A link instance under `canvas` carrying `wire`, made the way
		// `ConnectNodePorts` makes one, with its look and waypoints.
		Entity MakeLink(
			ecs::Store &store,
			Entity canvas,
			const NodeCanvasLink &wire,
			const NodeCanvasLinkStyle &style,
			const std::vector<NodeCanvasWaypoint> &waypoints
		) {
			RegisterGuiClasses();
			const bool local = Local(store, canvas);
			const Entity link = local ? store.CreatePredictedInstance(GuiClass("NodeCanvasLink"), "Link")
									  : store.CreateInstance(GuiClass("NodeCanvasLink"), "Link");
			if (link == ecs::NULL_ENTITY) {
				return link;
			}
			if (local) {
				store.Set(link, ecs::ClientLocal{});
			}
			store.Set(link, wire);
			store.Set(link, style);
			if (!store.SetParent(link, canvas)) {
				store.DestroyInstance(link);
				return ecs::NULL_ENTITY;
			}
			for (const NodeCanvasWaypoint &point : waypoints) {
				const Entity made =
					local ? store.CreatePredictedInstance(GuiClass("NodeCanvasWaypoint"), "Waypoint")
						  : store.CreateInstance(GuiClass("NodeCanvasWaypoint"), "Waypoint");
				if (made == ecs::NULL_ENTITY) {
					continue;
				}
				if (local) {
					store.Set(made, ecs::ClientLocal{});
				}
				store.Set(made, point);
				if (!store.SetParent(made, link)) {
					store.DestroyInstance(made);
				}
			}
			return link;
		}

		// `base` with any `_N` suffix a previous copy gave it, so copies of copies
		// count up rather than growing `_2_2`.
		std::string Stem(std::string_view id) {
			const size_t underscore = id.rfind('_');
			if (underscore == std::string_view::npos || underscore + 1 == id.size()) {
				return std::string(id);
			}
			const std::string_view digits = id.substr(underscore + 1);
			const bool numeric =
				std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; });
			return std::string(numeric ? id.substr(0, underscore) : id);
		}

		Name UniqueId(std::unordered_set<Name> &taken, std::string_view id) {
			const std::string stem = Stem(id);
			for (int suffix = 2;; suffix++) {
				const Name candidate(stem + "_" + std::to_string(suffix));
				if (taken.insert(candidate).second) {
					return candidate;
				}
			}
		}

		core::Rect BoundsOf(const Resolved &resolved) {
			return core::Rect{resolved.AbsolutePosition, resolved.AbsolutePosition + resolved.AbsoluteSize};
		}

		angview::Modifiers KeysOf(const Pointer &pointer) {
			return {.Shift = pointer.Shift, .Control = pointer.Control, .Alt = pointer.Alt};
		}
	}

	// --- lifetime ------------------------------------------------------------------------------

	NodeCanvasEditor::NodeCanvasEditor() : Token(NextToken++) {
		const std::lock_guard lock(RegistryLock());
		LiveEditors().insert(Token);
	}

	NodeCanvasEditor::~NodeCanvasEditor() {
		const std::lock_guard lock(RegistryLock());
		LiveEditors().erase(Token);
		DeadGeneration++;
	}

	// A copy nothing replicates or draws, which an undo or a paste clones
	// from. It sits under a client-local root named for this editor, so the
	// copies are released as one when the editor goes.
	Entity NodeCanvasEditor::Backup(ecs::Store &store, Entity node) {
		Entity &holder = Holders[store.Identity()];
		if (!store.Alive(holder)) {
			RegisterGuiClasses();
			const ecs::ClassId folder = ecs::Classes::Find(Name("Folder"));
			holder = store.CreatePredictedInstance(
				folder.IsValid() ? folder : ecs::Classes::Find(Name("Instance")),
				std::string(HOLDER) + std::to_string(Token)
			);
			if (holder == ecs::NULL_ENTITY) {
				return ecs::NULL_ENTITY;
			}
			store.Set(holder, ecs::ClientLocal{});
			store.Set(holder, ecs::NotArchivable{});
		}
		const Entity copy = store.ClonePredictedInstance(node);
		if (copy != ecs::NULL_ENTITY) {
			store.Set(copy, ecs::ClientLocal{});
			store.SetParent(copy, holder);
		}
		return copy;
	}

	void NodeCanvasEditor::Bound(ecs::Store &store, Session &session) {
		const auto held = [](const Record &record) {
			return static_cast<size_t>(
				std::count_if(record.Nodes.begin(), record.Nodes.end(), [](const Change &change) {
					return change.Backup != ecs::NULL_ENTITY;
				})
			);
		};
		size_t total = 0;
		for (const Record &record : session.Undo) {
			total += held(record);
		}
		for (const Record &record : session.Redo) {
			total += held(record);
		}
		while (!session.Undo.empty() && (session.Undo.size() > HISTORY || total > MAXIMUM_BACKUPS)) {
			total -= held(session.Undo.front());
			Forget(store, session.Undo.front());
			session.Undo.pop_front();
		}
	}

	// --- sessions ------------------------------------------------------------------------------

	NodeCanvasEditor::Session *NodeCanvasEditor::Find(Entity canvas) {
		for (Session &session : Sessions) {
			if (session.Canvas == canvas) {
				return &session;
			}
		}
		return nullptr;
	}

	NodeCanvasEditor::Session &NodeCanvasEditor::SessionOf(Entity canvas) {
		if (Session *found = Find(canvas)) {
			return *found;
		}
		Session session;
		session.Canvas = canvas;
		Sessions.push_back(std::move(session));
		return Sessions.back();
	}

	void NodeCanvasEditor::Flatten() {
		Flat.clear();
		for (const Session &session : Sessions) {
			Flat.insert(Flat.end(), session.Selected.begin(), session.Selected.end());
		}
	}

	void NodeCanvasEditor::Select(const ecs::Store &store, Entity canvas, std::vector<Entity> nodes) {
		std::erase_if(nodes, [&](Entity node) {
			return store.Get<NodeCanvasNode>(node) == nullptr || !store.IsDescendantOf(node, canvas);
		});
		SessionOf(canvas).Selected = std::move(nodes);
		Flatten();
	}

	void NodeCanvasEditor::Prune(ecs::Store &store) {
		// Backups an editor left in this store when it went away. Only looked
		// for when an editor has gone since this one last looked here.
		const uint64_t generation = DeadGeneration.load();
		if (auto [swept, fresh] = Swept.try_emplace(store.Identity(), generation);
			fresh || swept->second != generation) {
			swept->second = generation;
			std::vector<Entity> orphans;
			{
				const std::lock_guard lock(RegistryLock());
				store.EachRoot([&](Entity root) {
					const std::string_view name = store.InstanceNameOf(root).Text();
					if (!name.starts_with(HOLDER)) {
						return;
					}
					const uint64_t owner =
						std::strtoull(std::string(name.substr(HOLDER.size())).c_str(), nullptr, 10);
					if (!LiveEditors().contains(owner)) {
						orphans.push_back(root);
					}
				});
			}
			for (const Entity orphan : orphans) {
				store.DestroyInstance(orphan);
			}
		}

		// A canvas that was destroyed takes its history with it.
		bool changed = false;
		for (auto session = Sessions.begin(); session != Sessions.end();) {
			if (store.Alive(session->Canvas)) {
				++session;
				continue;
			}
			for (Record &record : session->Undo) {
				Forget(store, record);
			}
			for (Record &record : session->Redo) {
				Forget(store, record);
			}
			if (Keyboard == session->Canvas) {
				Keyboard = ecs::NULL_ENTITY;
			}
			changed = changed || !session->Selected.empty();
			session = Sessions.erase(session);
		}
		for (Session &session : Sessions) {
			const size_t before = session.Selected.size();
			const bool alive = store.Alive(session.Canvas);
			std::erase_if(session.Selected, [&](Entity node) {
				return !alive || !store.Alive(node) || !store.IsDescendantOf(node, session.Canvas);
			});
			changed = changed || before != session.Selected.size();
		}
		if (Keyboard != ecs::NULL_ENTITY && !store.Alive(Keyboard)) {
			Keyboard = ecs::NULL_ENTITY;
		}
		if (changed) {
			Flatten();
		}
	}

	// --- snapshots and history -----------------------------------------------------------------

	NodeCanvasEditor::Snapshot NodeCanvasEditor::Capture(const ecs::Store &store, Entity canvas) const {
		Snapshot snapshot;
		std::vector<Entity> pending{canvas};
		while (!pending.empty()) {
			const Entity current = pending.back();
			pending.pop_back();
			store.EachChild(current, [&](Entity child) {
				const Element *element = store.Get<Element>(child);
				const Shape shape{
					current,
					element != nullptr ? element->Position : core::UDim2{},
					element != nullptr ? element->Size : core::UDim2{},
				};
				if (const NodeCanvasNode *node = store.Get<NodeCanvasNode>(child)) {
					if (node->Id.IsValid()) {
						snapshot.Nodes.try_emplace(node->Id, child, shape);
					}
					return;
				}
				if (store.Get<NodeCanvasLink>(child) != nullptr) {
					if (current == canvas) {
						snapshot.Links.push_back(CaptureWire(store, child));
					}
					return;
				}
				if (const NodeCanvasGroup *group = store.Get<NodeCanvasGroup>(child);
					group != nullptr && group->Id.IsValid()) {
					snapshot.Groups.try_emplace(group->Id, child, shape);
				}
				pending.push_back(child);
			});
		}
		return snapshot;
	}

	std::vector<Name> NodeCanvasEditor::SelectedIds(const ecs::Store &store, const Session &session) const {
		std::vector<Name> ids;
		for (const Entity node : session.Selected) {
			if (const NodeCanvasNode *state = store.Get<NodeCanvasNode>(node);
				state != nullptr && state->Id.IsValid()) {
				ids.push_back(state->Id);
			}
		}
		return ids;
	}

	void NodeCanvasEditor::Commit(
		ecs::Store &store,
		Session &session,
		const Snapshot &before,
		std::vector<Name> selectedBefore,
		std::unordered_map<Name, Entity> removedBackups
	) {
		const Snapshot after = Capture(store, session.Canvas);
		Record record;
		for (const auto &[id, was] : before.Nodes) {
			const auto now = after.Nodes.find(id);
			if (now == after.Nodes.end()) {
				const auto backup = removedBackups.find(id);
				Change change;
				change.Id = id;
				change.Before = was.second;
				change.Backup = backup != removedBackups.end() ? backup->second : Entity{};
				record.Nodes.push_back(std::move(change));
				if (backup != removedBackups.end()) {
					removedBackups.erase(backup);
				}
			} else if (!(now->second.second == was.second)) {
				Change change;
				change.Id = id;
				change.Before = was.second;
				change.After = now->second.second;
				record.Nodes.push_back(std::move(change));
			}
		}
		for (const auto &[id, now] : after.Nodes) {
			if (!before.Nodes.contains(id)) {
				Change change;
				change.Id = id;
				change.After = now.second;
				change.Backup = Backup(store, now.first);
				record.Nodes.push_back(std::move(change));
			}
		}
		for (const auto &[id, was] : before.Groups) {
			const auto now = after.Groups.find(id);
			if (now != after.Groups.end() && !(now->second.second == was.second)) {
				Change change;
				change.Id = id;
				change.Group = true;
				change.Before = was.second;
				change.After = now->second.second;
				record.Nodes.push_back(std::move(change));
			}
		}
		// Wires by value, as a multiset difference both ways.
		std::vector<EditedWire> remaining = after.Links;
		for (const EditedWire &wire : before.Links) {
			const auto match = std::find_if(remaining.begin(), remaining.end(), [&](const EditedWire &other) {
				return SameLink(wire.Link, other.Link) && SameRoute(wire, other);
			});
			if (match != remaining.end()) {
				remaining.erase(match);
			} else {
				record.Removed.push_back(wire);
			}
		}
		record.Added = std::move(remaining);
		// Backups the edit took for nodes that turned out not to go.
		for (const auto &[id, backup] : removedBackups) {
			store.DestroyInstance(backup);
		}
		if (record.Nodes.empty() && record.Removed.empty() && record.Added.empty()) {
			return;
		}
		record.SelectedBefore = std::move(selectedBefore);
		record.SelectedAfter = SelectedIds(store, session);
		for (Record &dropped : session.Redo) {
			Forget(store, dropped);
		}
		session.Redo.clear();
		session.Undo.push_back(std::move(record));
		Bound(store, session);
	}

	void NodeCanvasEditor::Forget(ecs::Store &store, Record &record) {
		for (Change &change : record.Nodes) {
			if (change.Backup != ecs::NULL_ENTITY && store.Alive(change.Backup)) {
				store.DestroyInstance(change.Backup);
			}
			change.Backup = ecs::NULL_ENTITY;
		}
	}

	void NodeCanvasEditor::Restore(ecs::Store &store, Session &session, const Record &record, bool forward) {
		const Snapshot now = Capture(store, session.Canvas);
		const auto place = [&](Entity entity, const Shape &shape) {
			if (store.ParentOf(entity) != shape.Parent && store.Alive(shape.Parent)) {
				store.SetParent(entity, shape.Parent);
			}
			if (Element *element = store.GetMutable<Element>(entity)) {
				element->Position = shape.Position;
				element->Size = shape.Size;
			}
		};
		for (const Change &change : record.Nodes) {
			const std::optional<Shape> &want = forward ? change.After : change.Before;
			const auto &existing = change.Group ? now.Groups : now.Nodes;
			const auto found = existing.find(change.Id);
			if (!want) {
				if (found != existing.end()) {
					store.DestroyInstance(found->second.first);
				}
			} else if (found != existing.end()) {
				place(found->second.first, *want);
			} else if (change.Backup != ecs::NULL_ENTITY && store.Alive(change.Backup) &&
					   store.Alive(want->Parent)) {
				const Entity revived = CloneFor(store, change.Backup, session.Canvas);
				if (revived != ecs::NULL_ENTITY) {
					store.SetParent(revived, want->Parent);
					place(revived, *want);
				}
			}
		}
		// Wires last, so the nodes they name are back.
		const auto &gone = forward ? record.Removed : record.Added;
		const auto &back = forward ? record.Added : record.Removed;
		for (const EditedWire &wire : gone) {
			Entity match = ecs::NULL_ENTITY;
			store.EachChild(session.Canvas, [&](Entity child) {
				const NodeCanvasLink *link = store.Get<NodeCanvasLink>(child);
				if (match == ecs::NULL_ENTITY && link != nullptr && SameLink(*link, wire.Link)) {
					match = child;
				}
			});
			if (match != ecs::NULL_ENTITY) {
				store.DestroyInstance(match);
			}
		}
		for (const EditedWire &wire : back) {
			MakeLink(store, session.Canvas, wire.Link, wire.Style, wire.Waypoints);
		}
		const Snapshot restored = Capture(store, session.Canvas);
		session.Selected.clear();
		for (const Name id : forward ? record.SelectedAfter : record.SelectedBefore) {
			if (const auto found = restored.Nodes.find(id); found != restored.Nodes.end()) {
				session.Selected.push_back(found->second.first);
			}
		}
		Flatten();
	}

	// --- pointer -------------------------------------------------------------------------------

	void NodeCanvasEditor::Press(
		ecs::Store &store, Entity canvas, Vector2 point, const Pointer &pointer, bool secondary
	) {
		Session &session = SessionOf(canvas);
		Keyboard = canvas;
		PressKeys = KeysOf(pointer);
		std::vector<std::string> selection;
		for (const Entity node : session.Selected) {
			if (const NodeCanvasNode *state = store.Get<NodeCanvasNode>(node);
				state != nullptr && state->Id.IsValid()) {
				selection.emplace_back(state->Id.Text());
			}
		}
		PressSnapshot = Capture(store, canvas);
		PressSelection = SelectedIds(store, session);
		Gesture = std::make_unique<NodeCanvasGesture>(store, canvas, point, PressKeys, secondary, selection);
	}

	void NodeCanvasEditor::PressedElsewhere() {
		Keyboard = ecs::NULL_ENTITY;
		OpenMenu = {};
	}

	void NodeCanvasEditor::CutLink(ecs::Store &store, Entity canvas, Entity link) {
		Session &session = SessionOf(canvas);
		Keyboard = canvas;
		const Snapshot before = Capture(store, canvas);
		store.DestroyInstance(link);
		Commit(store, session, before, SelectedIds(store, session));
	}

	bool NodeCanvasEditor::Move(ecs::Store &store, Vector2 point) {
		if (Item.has_value()) {
			return MoveItem(store, point);
		}
		if (Gesture == nullptr) {
			return false;
		}
		if (!store.Alive(Gesture->Canvas())) {
			Drop();
			return false;
		}
		return Gesture->Move(store, point);
	}

	void NodeCanvasEditor::Release(
		ecs::Store &store, Vector2 point, Vector2 screen, std::vector<GuiEvent> &events
	) {
		if (Item.has_value()) {
			ReleaseItem(store, point, screen, events);
			return;
		}
		if (Gesture == nullptr) {
			return;
		}
		std::unique_ptr<NodeCanvasGesture> gesture = std::move(Gesture);
		const Entity canvas = gesture->Canvas();
		if (!store.Alive(canvas)) {
			PressSnapshot.reset();
			return;
		}
		Session &session = SessionOf(canvas);
		const auto request = [&](Vector2 at, Entity port) {
			GuiEvent event;
			event.Kind = EventKind::NodeInsertRequested;
			event.Instance = canvas;
			event.Position = screen;
			event.Local = at;
			event.Port = port;
			events.push_back(std::move(event));
		};

		if (gesture->Active()) {
			const std::optional<NodeInsertRequest> insert = gesture->Release(store, point);
			if (!gesture->Secondary()) {
				// A box select or a press on an unselected node changed the selection.
				std::vector<Entity> chosen;
				for (const std::string &id : gesture->Selection()) {
					if (const Entity node = gesture->NodeEntity(id);
						node != ecs::NULL_ENTITY && store.Alive(node)) {
						chosen.push_back(node);
					}
				}
				session.Selected = std::move(chosen);
				Flatten();
			}
			if (PressSnapshot) {
				Commit(store, session, *PressSnapshot, PressSelection);
			}
			if (insert) {
				request(insert->Position, insert->Port);
			}
			PressSnapshot.reset();
			return;
		}

		// A press released in place is a click.
		const angview::Hit hit = gesture->ClickHit();
		const NodeCanvas *view = store.Get<NodeCanvas>(canvas);
		const Resolved *frame = store.Get<Resolved>(canvas);
		if (gesture->Secondary()) {
			if (hit.Kind == angview::HitKind::None && view != nullptr && frame != nullptr &&
				view->Zoom > 0.0f) {
				request((point - frame->AbsolutePosition) / view->Zoom + view->Pan, ecs::NULL_ENTITY);
			}
			PressSnapshot.reset();
			return;
		}
		const bool toggles = PressKeys.Shift || PressKeys.Control;
		switch (hit.Kind) {
		case angview::HitKind::Node: {
			const Entity node = gesture->NodeEntity(hit.Node);
			if (node == ecs::NULL_ENTITY) {
				break;
			}
			const auto found = std::find(session.Selected.begin(), session.Selected.end(), node);
			if (!toggles) {
				session.Selected = {node};
			} else if (found != session.Selected.end()) {
				session.Selected.erase(found);
			} else {
				session.Selected.push_back(node);
			}
			break;
		}
		case angview::HitKind::None:
		case angview::HitKind::Link:
		case angview::HitKind::Group:
			if (!toggles) {
				session.Selected.clear();
			}
			break;
		case angview::HitKind::Port:
			break;
		}
		Flatten();
		PressSnapshot.reset();
	}

	void NodeCanvasEditor::Cancel(ecs::Store &store) {
		if (Gesture != nullptr && store.Alive(Gesture->Canvas())) {
			Gesture->Cancel(store);
		}
		Drop();
	}

	void NodeCanvasEditor::Drop() {
		Gesture.reset();
		Item.reset();
		PressSnapshot.reset();
	}

	// --- items -----------------------------------------------------------------------------------

	namespace {
		// A logical point as the canvas's node coordinates and as the layout
		// space its children resolve in.
		bool
		CanvasPoints(const ecs::Store &store, Entity canvas, Vector2 point, Vector2 &nodes, Vector2 &layout) {
			const NodeCanvas *view = store.Get<NodeCanvas>(canvas);
			const Resolved *frame = store.Get<Resolved>(canvas);
			if (view == nullptr || frame == nullptr || !(view->Zoom > 0.0f)) {
				return false;
			}
			nodes = (point - frame->AbsolutePosition) / view->Zoom + view->Pan;
			layout = frame->AbsolutePosition + nodes;
			return true;
		}

		// `at` on the canvas's grid when the canvas snaps.
		Vector2 Snapped(const ecs::Store &store, Entity canvas, Vector2 at) {
			const NodeCanvas *view = store.Get<NodeCanvas>(canvas);
			if (view == nullptr || !view->SnapToGrid || !(view->GridSize > 0.0f)) {
				return at;
			}
			const float half = view->GridSize * 0.5f;
			return Vector2{std::round(at.X / half) * half, std::round(at.Y / half) * half};
		}

		float DistanceToSegment(Vector2 point, Vector2 a, Vector2 b) {
			const Vector2 along = b - a;
			const float length = along.X * along.X + along.Y * along.Y;
			float t = 0.0f;
			if (length > 0.0f) {
				t = std::clamp(((point.X - a.X) * along.X + (point.Y - a.Y) * along.Y) / length, 0.0f, 1.0f);
			}
			const Vector2 closest = a + along * t;
			const Vector2 gap = point - closest;
			return std::sqrt(gap.X * gap.X + gap.Y * gap.Y);
		}

		float Travel(Vector2 from, Vector2 to) {
			const Vector2 gap = to - from;
			return std::sqrt(gap.X * gap.X + gap.Y * gap.Y);
		}

		constexpr float CLICK_SLOP = 4.0f;
	}

	bool NodeCanvasEditor::PressItem(
		ecs::Store &store, Entity canvas, Entity found, std::string_view key, Vector2 point, const Pointer &
	) {
		Vector2 nodes;
		Vector2 layout;
		if (!CanvasPoints(store, canvas, point, nodes, layout)) {
			return false;
		}
		if (OpenMenu.Canvas != ecs::NULL_ENTITY) {
			const NodeCanvasMenu menu = OpenMenu;
			OpenMenu = {};
			const Resolved *where = store.Get<Resolved>(menu.Widget);
			if (menu.Canvas == canvas && where != nullptr &&
				store.Get<NodeCanvasWidget>(menu.Widget) != nullptr) {
				const NodeCanvasWidget &open = *store.Get<NodeCanvasWidget>(menu.Widget);
				const std::vector<std::string_view> options = NodeCanvasWidgetOptions(open);
				const size_t count = NodeCanvasMenuCount(open);
				for (size_t index = 0; index < count; index++) {
					if (NodeCanvasMenuRow(store, menu.Widget, index).Contains(layout)) {
						const bool palette = open.Kind == NodeWidgetKind::Color;
						const std::string chosen = palette ? std::string{} : std::string(options[index]);
						NodeCanvasWidget *widget = store.GetMutable<NodeCanvasWidget>(menu.Widget);
						if (palette) {
							widget->Color = NodeCanvasSwatch(index);
						} else {
							widget->Text = chosen;
						}
						Keyboard = canvas;
						return true;
					}
				}
			}
		}
		if (found == ecs::NULL_ENTITY || !store.Alive(found) || !store.IsDescendantOf(found, canvas)) {
			return false;
		}
		const auto take = [&](ItemKind kind, bool claimed) {
			Keyboard = canvas;
			Item = ItemPress{kind, canvas, found, point, claimed, false, 0.0};
			return true;
		};
		if (store.Get<NodeCanvasWaypoint>(found) != nullptr) {
			// A drag of it is one undoable edit.
			PressSnapshot = Capture(store, canvas);
			PressSelection = SelectedIds(store, SessionOf(canvas));
			return take(ItemKind::Waypoint, false);
		}
		if (store.Get<NodeCanvasLink>(found) != nullptr && key == NODE_CANVAS_INSERT_KEY) {
			return take(ItemKind::Insert, false);
		}
		if (const NodeCanvasWidget *widget = store.Get<NodeCanvasWidget>(found)) {
			switch (widget->Kind) {
			case NodeWidgetKind::Slider:
				take(ItemKind::Slider, true);
				SetSlider(store, found, layout);
				return true;
			case NodeWidgetKind::Toggle:
				return take(ItemKind::Toggle, false);
			case NodeWidgetKind::Dropdown:
				return take(ItemKind::Dropdown, false);
			case NodeWidgetKind::Number:
				take(ItemKind::Number, false);
				Item->StartValue = widget->Value;
				return true;
			case NodeWidgetKind::Color: {
				// The swatch opens the palette; the hex beside it is typed.
				const Resolved *where = store.Get<Resolved>(found);
				if (where != nullptr &&
					NodeCanvasSwatchRect(
						Rect{where->AbsolutePosition, where->AbsolutePosition + where->AbsoluteSize}
					)
						.Contains(layout)) {
					return take(ItemKind::Dropdown, false);
				}
				return false;
			}
			case NodeWidgetKind::Text:
			case NodeWidgetKind::Step:
			case NodeWidgetKind::Image:
				return false;
			}
		}
		return false;
	}

	void NodeCanvasEditor::SetSlider(ecs::Store &store, Entity entity, Vector2 layout) {
		const NodeCanvasWidget *widget = store.Get<NodeCanvasWidget>(entity);
		const Resolved *where = store.Get<Resolved>(entity);
		if (widget == nullptr || where == nullptr || !(widget->Maximum > widget->Minimum)) {
			return;
		}
		const Rect track = NodeCanvasSliderTrack(
			Rect{where->AbsolutePosition, where->AbsolutePosition + where->AbsoluteSize}
		);
		if (!(track.Width() > 0.0f)) {
			return;
		}
		const double amount =
			std::clamp(static_cast<double>((layout.X - track.Min.X) / track.Width()), 0.0, 1.0);
		const double value =
			FitNodeCanvasWidgetValue(*widget, widget->Minimum + amount * (widget->Maximum - widget->Minimum));
		if (value != widget->Value) {
			store.GetMutable<NodeCanvasWidget>(entity)->Value = value;
		}
	}

	bool NodeCanvasEditor::MoveItem(ecs::Store &store, Vector2 point) {
		ItemPress &press = *Item;
		if (!store.Alive(press.Canvas) || !store.Alive(press.Item)) {
			Item.reset();
			return false;
		}
		if (Travel(press.Start, point) > CLICK_SLOP) {
			press.Travelled = true;
		}
		Vector2 nodes;
		Vector2 layout;
		if (!CanvasPoints(store, press.Canvas, point, nodes, layout)) {
			return press.Claimed;
		}
		switch (press.Kind) {
		case ItemKind::Waypoint: {
			if (!press.Travelled) {
				return false;
			}
			press.Claimed = true;
			const Vector2 at = Snapped(store, press.Canvas, nodes);
			if (const NodeCanvasWaypoint *waypoint = store.Get<NodeCanvasWaypoint>(press.Item);
				waypoint != nullptr && !(waypoint->Position == at)) {
				store.GetMutable<NodeCanvasWaypoint>(press.Item)->Position = at;
			}
			return true;
		}
		case ItemKind::Slider:
			SetSlider(store, press.Item, layout);
			return true;
		case ItemKind::Number: {
			// Sideways travel scrubs: a step a pixel, or a two-hundredth of the
			// range, or a tenth. The label follows, so a commit when the field
			// lets go of the keyboard reads the scrubbed value.
			if (!press.Travelled) {
				return false;
			}
			press.Claimed = true;
			const NodeCanvasWidget *widget = store.Get<NodeCanvasWidget>(press.Item);
			const NodeCanvas *view = store.Get<NodeCanvas>(press.Canvas);
			if (widget == nullptr || view == nullptr || !(view->Zoom > 0.0f)) {
				return true;
			}
			const double each = widget->Step > 0.0 ? widget->Step
								: widget->Maximum > widget->Minimum
									? (widget->Maximum - widget->Minimum) / 200.0
									: 0.1;
			const double travel = static_cast<double>((point.X - press.Start.X) / view->Zoom);
			const double value =
				FitNodeCanvasWidgetValue(*widget, press.StartValue + std::round(travel) * each);
			if (value != widget->Value) {
				NodeCanvasWidget *scrubbed = store.GetMutable<NodeCanvasWidget>(press.Item);
				scrubbed->Value = value;
				if (Label *label = store.GetMutable<Label>(press.Item)) {
					label->Text = FormatNodeCanvasWidget(*scrubbed);
				}
			}
			return true;
		}
		case ItemKind::Insert:
		case ItemKind::Toggle:
		case ItemKind::Dropdown:
			return false;
		}
		return false;
	}

	void NodeCanvasEditor::ReleaseItem(
		ecs::Store &store, Vector2 point, Vector2 screen, std::vector<GuiEvent> &events
	) {
		const ItemPress press = *Item;
		Item.reset();
		if (press.Kind == ItemKind::Waypoint && press.Travelled && PressSnapshot &&
			store.Alive(press.Canvas)) {
			Commit(store, SessionOf(press.Canvas), *PressSnapshot, PressSelection);
		}
		PressSnapshot.reset();
		if (!store.Alive(press.Canvas) || !store.Alive(press.Item) || press.Travelled) {
			return;
		}
		switch (press.Kind) {
		case ItemKind::Insert: {
			Vector2 nodes;
			Vector2 layout;
			if (!CanvasPoints(store, press.Canvas, point, nodes, layout)) {
				return;
			}
			GuiEvent event;
			event.Kind = EventKind::NodeInsertRequested;
			event.Instance = press.Canvas;
			event.Position = screen;
			event.Local = nodes;
			event.Link = press.Item;
			events.push_back(std::move(event));
			return;
		}
		case ItemKind::Toggle: {
			NodeCanvasWidget *widget = store.GetMutable<NodeCanvasWidget>(press.Item);
			widget->Checked = !widget->Checked;
			return;
		}
		case ItemKind::Dropdown:
			OpenMenu = NodeCanvasMenu{press.Canvas, press.Item, -1};
			return;
		case ItemKind::Waypoint:
		case ItemKind::Slider:
		case ItemKind::Number:
			return;
		}
	}

	void NodeCanvasEditor::TrackMenu(const ecs::Store &store, Vector2 point) {
		if (OpenMenu.Canvas == ecs::NULL_ENTITY) {
			return;
		}
		const NodeCanvasWidget *widget = store.Get<NodeCanvasWidget>(OpenMenu.Widget);
		const Resolved *where = store.Get<Resolved>(OpenMenu.Widget);
		Vector2 nodes;
		Vector2 layout;
		if (widget == nullptr || where == nullptr || !store.Alive(OpenMenu.Canvas) ||
			!CanvasPoints(store, OpenMenu.Canvas, point, nodes, layout)) {
			OpenMenu = {};
			return;
		}
		const size_t count = NodeCanvasMenuCount(*widget);
		OpenMenu.Hovered = -1;
		for (size_t index = 0; index < count; index++) {
			if (NodeCanvasMenuRow(store, OpenMenu.Widget, index).Contains(layout)) {
				OpenMenu.Hovered = static_cast<int32_t>(index);
			}
		}
	}

	Entity NodeCanvasEditor::AddWaypoint(ecs::Store &store, Entity canvas, Entity link, Vector2 point) {
		const NodeCanvasLink *wire = store.Get<NodeCanvasLink>(link);
		const Resolved *frame = store.Get<Resolved>(canvas);
		Vector2 nodes;
		Vector2 layout;
		if (wire == nullptr || frame == nullptr || store.ParentOf(link) != canvas ||
			!CanvasPoints(store, canvas, point, nodes, layout)) {
			return ecs::NULL_ENTITY;
		}
		const NodeCanvasIndex index(store, canvas);
		const Resolved *from =
			store.Get<Resolved>(index.Port(wire->FromNode, wire->FromPort, wire->FromDirection));
		const Resolved *to = store.Get<Resolved>(index.Port(wire->ToNode, wire->ToPort, wire->ToDirection));
		if (from == nullptr || to == nullptr) {
			return ecs::NULL_ENTITY;
		}
		// The stops the route passes, in node coordinates, and the stretch
		// between two of them the press is nearest.
		std::vector<Entity> waypoints;
		std::vector<Vector2> stops{
			from->AbsolutePosition + from->AbsoluteSize * 0.5f - frame->AbsolutePosition
		};
		store.EachChild(link, [&](Entity child) {
			if (const NodeCanvasWaypoint *waypoint = store.Get<NodeCanvasWaypoint>(child)) {
				waypoints.push_back(child);
				stops.push_back(waypoint->Position);
			}
		});
		stops.push_back(to->AbsolutePosition + to->AbsoluteSize * 0.5f - frame->AbsolutePosition);
		size_t nearest = 0;
		float best = std::numeric_limits<float>::max();
		for (size_t stretch = 0; stretch + 1 < stops.size(); stretch++) {
			const float distance = DistanceToSegment(nodes, stops[stretch], stops[stretch + 1]);
			if (distance < best) {
				best = distance;
				nearest = stretch;
			}
		}

		const Snapshot before = Capture(store, canvas);
		RegisterGuiClasses();
		const bool local = Local(store, canvas);
		const Entity made = local ? store.CreatePredictedInstance(GuiClass("NodeCanvasWaypoint"), "Waypoint")
								  : store.CreateInstance(GuiClass("NodeCanvasWaypoint"), "Waypoint");
		if (made == ecs::NULL_ENTITY) {
			return ecs::NULL_ENTITY;
		}
		if (local) {
			store.Set(made, ecs::ClientLocal{});
		}
		if (!store.SetParent(made, link)) {
			store.DestroyInstance(made);
			return ecs::NULL_ENTITY;
		}
		// Children keep the order they were added in, so the new one is last;
		// the points after its place shift along one to put it in route order.
		waypoints.push_back(made);
		for (size_t at = waypoints.size() - 1; at > nearest; at--) {
			store.GetMutable<NodeCanvasWaypoint>(waypoints[at])->Position =
				store.Get<NodeCanvasWaypoint>(waypoints[at - 1])->Position;
		}
		store.GetMutable<NodeCanvasWaypoint>(waypoints[nearest])->Position = Snapped(store, canvas, nodes);
		Keyboard = canvas;
		Session &session = SessionOf(canvas);
		Commit(store, session, before, SelectedIds(store, session));
		return waypoints[nearest];
	}

	bool NodeCanvasEditor::RemoveWaypoint(ecs::Store &store, Entity canvas, Entity waypoint) {
		if (store.Get<NodeCanvasWaypoint>(waypoint) == nullptr || !store.IsDescendantOf(waypoint, canvas)) {
			return false;
		}
		Session &session = SessionOf(canvas);
		const Snapshot before = Capture(store, canvas);
		store.DestroyInstance(waypoint);
		Commit(store, session, before, SelectedIds(store, session));
		return true;
	}

	void NodeCanvasEditor::Track(const ecs::Store &store, Entity canvas, Vector2 point, Vector2) {
		const NodeCanvas *view = store.Get<NodeCanvas>(canvas);
		const Resolved *frame = store.Get<Resolved>(canvas);
		if (view == nullptr || frame == nullptr || !(view->Zoom > 0.0f)) {
			return;
		}
		Session &session = SessionOf(canvas);
		session.Pointer = (point - frame->AbsolutePosition) / view->Zoom + view->Pan;
		session.PointerKnown = true;
	}

	// --- commands ------------------------------------------------------------------------------

	void NodeCanvasEditor::Delete(ecs::Store &store, Session &session) {
		if (session.Selected.empty()) {
			return;
		}
		const Snapshot before = Capture(store, session.Canvas);
		const std::vector<Name> selectedBefore = SelectedIds(store, session);
		std::unordered_map<Name, Entity> backups;
		std::unordered_set<Name> doomed;
		for (const Entity node : session.Selected) {
			const NodeCanvasNode *state = store.Get<NodeCanvasNode>(node);
			if (state == nullptr || !state->Id.IsValid()) {
				continue;
			}
			doomed.insert(state->Id);
			backups.emplace(state->Id, Backup(store, node));
		}
		std::vector<Entity> wires;
		store.EachChild(session.Canvas, [&](Entity child) {
			const NodeCanvasLink *link = store.Get<NodeCanvasLink>(child);
			if (link != nullptr && (doomed.contains(link->FromNode) || doomed.contains(link->ToNode))) {
				wires.push_back(child);
			}
		});
		for (const Entity wire : wires) {
			store.DestroyInstance(wire);
		}
		for (const Entity node : session.Selected) {
			if (store.Alive(node)) {
				store.DestroyInstance(node);
			}
		}
		session.Selected.clear();
		Flatten();
		Commit(store, session, before, selectedBefore, std::move(backups));
	}

	void NodeCanvasEditor::Place(
		ecs::Store &store, Session &session, std::span<const Entity> nodes, Vector2 offset
	) {
		if (nodes.empty()) {
			return;
		}
		const Snapshot before = Capture(store, session.Canvas);
		const std::vector<Name> selectedBefore = SelectedIds(store, session);
		std::unordered_set<Name> taken;
		for (const auto &[id, node] : before.Nodes) {
			taken.insert(id);
		}
		std::unordered_map<Name, Name> renamed;
		std::vector<Entity> copies;
		for (const Entity source : nodes) {
			const NodeCanvasNode *state = store.Get<NodeCanvasNode>(source);
			if (state == nullptr || !state->Id.IsValid()) {
				continue;
			}
			const Name oldId = state->Id;
			const Entity copy = CloneFor(store, source, session.Canvas);
			if (copy == ecs::NULL_ENTITY) {
				continue;
			}
			const Name newId = UniqueId(taken, oldId.Text());
			renamed.emplace(oldId, newId);
			NodeCanvasNode copied = *store.Get<NodeCanvasNode>(copy);
			copied.Id = newId;
			store.Set(copy, copied);
			// A node named after its id, as a NodeGraph view names them, keeps that up.
			if (store.InstanceNameOf(copy) == oldId) {
				store.Set(copy, ecs::InstanceName{newId});
			}
			if (Element *element = store.GetMutable<Element>(copy)) {
				element->Position.X.Offset += offset.X;
				element->Position.Y.Offset += offset.Y;
			}
			// A copy of a live node joins its source's group; a pasted one joins the canvas.
			const Entity parent = store.ParentOf(source);
			const bool sameCanvas =
				parent != ecs::NULL_ENTITY &&
				(parent == session.Canvas || store.IsDescendantOf(parent, session.Canvas));
			store.SetParent(copy, sameCanvas ? parent : session.Canvas);
			copies.push_back(copy);
		}
		// The wires among the copies come too, waypoints shifted with them.
		const auto rewire = [&](const EditedWire &wire) {
			const auto from = renamed.find(wire.Link.FromNode);
			const auto to = renamed.find(wire.Link.ToNode);
			if (from == renamed.end() || to == renamed.end()) {
				return;
			}
			NodeCanvasLink copied = wire.Link;
			copied.FromNode = from->second;
			copied.ToNode = to->second;
			std::vector<NodeCanvasWaypoint> waypoints = wire.Waypoints;
			for (NodeCanvasWaypoint &point : waypoints) {
				point.Position = point.Position + offset;
			}
			MakeLink(store, session.Canvas, copied, wire.Style, waypoints);
		};
		const bool pasting = !nodes.empty() && !store.IsDescendantOf(nodes.front(), session.Canvas);
		if (pasting) {
			for (const EditedWire &wire : ClipboardLinks) {
				rewire(wire);
			}
		} else {
			for (const EditedWire &wire : before.Links) {
				rewire(wire);
			}
		}
		session.Selected = std::move(copies);
		Flatten();
		Commit(store, session, before, selectedBefore);
	}

	void NodeCanvasEditor::CopySelection(ecs::Store &store, Session &session) {
		for (const Entity held : Clipboard) {
			if (store.Alive(held)) {
				store.DestroyInstance(held);
			}
		}
		Clipboard.clear();
		ClipboardLinks.clear();
		std::unordered_set<Name> copied;
		for (const Entity node : session.Selected) {
			const NodeCanvasNode *state = store.Get<NodeCanvasNode>(node);
			if (state == nullptr || !state->Id.IsValid()) {
				continue;
			}
			if (const Entity copy = Backup(store, node); copy != ecs::NULL_ENTITY) {
				Clipboard.push_back(copy);
				copied.insert(state->Id);
			}
		}
		store.EachChild(session.Canvas, [&](Entity child) {
			const NodeCanvasLink *link = store.Get<NodeCanvasLink>(child);
			if (link != nullptr && copied.contains(link->FromNode) && copied.contains(link->ToNode)) {
				ClipboardLinks.push_back(CaptureWire(store, child));
			}
		});
		ClipboardStore = store.Identity();
		PasteCount = 0;
	}

	void NodeCanvasEditor::Frame(ecs::Store &store, Session &session) {
		NodeCanvas *view = store.GetMutable<NodeCanvas>(session.Canvas);
		const Resolved *frame = store.Get<Resolved>(session.Canvas);
		if (view == nullptr || frame == nullptr) {
			return;
		}
		std::vector<Entity> nodes = session.Selected;
		if (nodes.empty()) {
			for (const auto &[id, node] : Capture(store, session.Canvas).Nodes) {
				nodes.push_back(node.first);
			}
		}
		bool any = false;
		core::Rect bounds;
		for (const Entity node : nodes) {
			const Resolved *placed = store.Get<Resolved>(node);
			if (placed == nullptr) {
				continue;
			}
			const core::Rect box = BoundsOf(*placed);
			bounds = any ? core::Rect{
							   Vector2{std::min(bounds.Min.X, box.Min.X), std::min(bounds.Min.Y, box.Min.Y)},
							   Vector2{std::max(bounds.Max.X, box.Max.X), std::max(bounds.Max.Y, box.Max.Y)},
						   }
						 : box;
			any = true;
		}
		if (!any) {
			return;
		}
		const Vector2 room = frame->AbsoluteSize - Vector2{FRAME_MARGIN * 2.0f, FRAME_MARGIN * 2.0f};
		const float low = std::min(view->MinimumZoom, view->MaximumZoom);
		const float high = std::min(std::max(view->MinimumZoom, view->MaximumZoom), 1.0f);
		float zoom = high;
		if (bounds.Width() > 0.0f && room.X > 0.0f) {
			zoom = std::min(zoom, room.X / bounds.Width());
		}
		if (bounds.Height() > 0.0f && room.Y > 0.0f) {
			zoom = std::min(zoom, room.Y / bounds.Height());
		}
		zoom = std::max(zoom, low);
		if (!(zoom > 0.0f) || !std::isfinite(zoom)) {
			return;
		}
		const Vector2 centre = (bounds.Min + bounds.Max) * 0.5f;
		view->Zoom = zoom;
		view->Pan = centre - frame->AbsolutePosition - frame->AbsoluteSize / (2.0f * zoom);
	}

	bool NodeCanvasEditor::Apply(ecs::Store &store, NodeCanvasAction action, std::vector<GuiEvent> &events) {
		if (Keyboard == ecs::NULL_ENTITY || !store.Alive(Keyboard) ||
			store.Get<NodeCanvas>(Keyboard) == nullptr) {
			Keyboard = ecs::NULL_ENTITY;
			return false;
		}
		Prune(store);
		Session &session = SessionOf(Keyboard);
		// A held gesture owns the canvas: only Escape reaches it.
		if (Gesture != nullptr && Gesture->Active() && action != NodeCanvasAction::Cancel) {
			return true;
		}
		switch (action) {
		case NodeCanvasAction::Delete:
			Delete(store, session);
			return true;
		case NodeCanvasAction::Duplicate: {
			const std::vector<Entity> sources = session.Selected;
			Place(store, session, sources, Vector2{COPY_OFFSET, COPY_OFFSET});
			return true;
		}
		case NodeCanvasAction::SelectAll: {
			std::vector<Entity> all;
			for (const auto &[id, node] : Capture(store, session.Canvas).Nodes) {
				all.push_back(node.first);
			}
			std::sort(all.begin(), all.end(), [](Entity left, Entity right) { return left.Id < right.Id; });
			session.Selected = std::move(all);
			Flatten();
			return true;
		}
		case NodeCanvasAction::Frame:
			Frame(store, session);
			return true;
		case NodeCanvasAction::Undo:
			if (!session.Undo.empty()) {
				Record record = std::move(session.Undo.back());
				session.Undo.pop_back();
				Restore(store, session, record, false);
				session.Redo.push_back(std::move(record));
			}
			return true;
		case NodeCanvasAction::Redo:
			if (!session.Redo.empty()) {
				Record record = std::move(session.Redo.back());
				session.Redo.pop_back();
				Restore(store, session, record, true);
				session.Undo.push_back(std::move(record));
			}
			return true;
		case NodeCanvasAction::Copy:
			CopySelection(store, session);
			return true;
		case NodeCanvasAction::Cut:
			CopySelection(store, session);
			Delete(store, session);
			return true;
		case NodeCanvasAction::Paste: {
			if (Clipboard.empty() || ClipboardStore != store.Identity()) {
				return true;
			}
			// At the pointer when it is over the canvas, else a step from the originals.
			Vector2 offset{
				COPY_OFFSET * static_cast<float>(PasteCount + 1),
				COPY_OFFSET * static_cast<float>(PasteCount + 1)
			};
			if (session.PointerKnown) {
				Vector2 corner{std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
				for (const Entity held : Clipboard) {
					if (const Element *element = store.Get<Element>(held)) {
						corner.X = std::min(corner.X, element->Position.X.Offset);
						corner.Y = std::min(corner.Y, element->Position.Y.Offset);
					}
				}
				offset = session.Pointer - corner;
			}
			PasteCount++;
			const std::vector<Entity> sources = Clipboard;
			Place(store, session, sources, offset);
			return true;
		}
		case NodeCanvasAction::Cancel:
			OpenMenu = {};
			if (Gesture != nullptr) {
				Cancel(store);
			} else {
				session.Selected.clear();
				Flatten();
			}
			return true;
		case NodeCanvasAction::Insert: {
			const NodeCanvas *view = store.Get<NodeCanvas>(session.Canvas);
			const Resolved *frame = store.Get<Resolved>(session.Canvas);
			if (view == nullptr || frame == nullptr || !(view->Zoom > 0.0f)) {
				return true;
			}
			const Vector2 at = session.PointerKnown ? session.Pointer
													: view->Pan + frame->AbsoluteSize / (2.0f * view->Zoom);
			GuiEvent event;
			event.Kind = EventKind::NodeInsertRequested;
			event.Instance = session.Canvas;
			event.Position = frame->AbsolutePosition + (at - view->Pan) * view->Zoom;
			event.Local = at;
			events.push_back(std::move(event));
			return true;
		}
		}
		return false;
	}
}
