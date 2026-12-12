#pragma once

// What a router remembers about the NodeCanvases it drives between presses:
// which nodes are selected, which canvas has the keyboard, the undo history,
// the clipboard and the press in flight.
//
// All of it is viewer state, like the hover. The graph itself stays the
// entities: every edit here writes element positions, node instances and link
// instances, and a record of an edit names nodes by their `NodeId` so undo
// still finds them after a node was deleted and brought back as a new entity.

#include "NodeCanvasGesture.hpp"

#include <engine/gui/Event.hpp>
#include <engine/gui/Input.hpp>

#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::gui::detail {

	// A wire as an edit keeps it: its link row, its look and its waypoints,
	// so one brought back by undo or a paste is the same wire.
	// arch-waiver ecs-copy: an undo record and the clipboard hold wires
	// detached from every canvas until they are written back as new rows.
	struct EditedWire {
		NodeCanvasLink Link;
		NodeCanvasLinkStyle Style;
		std::vector<NodeCanvasWaypoint> Waypoints;
	};

	class NodeCanvasEditor {
	  public:
		NodeCanvasEditor();
		// Marks this editor's backups for release. They live in a store this
		// object cannot reach once it is gone, so the next editor to touch that
		// store destroys them (see `Prune`).
		~NodeCanvasEditor();
		NodeCanvasEditor(const NodeCanvasEditor &) = delete;
		NodeCanvasEditor &operator=(const NodeCanvasEditor &) = delete;

		// --- pointer ---------------------------------------------------------

		// A press landed on `canvas` at logical `point`. The canvas takes the keyboard.
		void Press(
			ecs::Store &store, ecs::Entity canvas, core::Vector2 point, const Pointer &pointer, bool secondary
		);
		// A primary press landed outside every canvas: none keeps the keyboard.
		void PressedElsewhere();
		// Removes one wire as an undoable edit, for Control and a press on it.
		void CutLink(ecs::Store &store, ecs::Entity canvas, ecs::Entity link);
		// Follows a held pointer. True once the gesture owns it.
		bool Move(ecs::Store &store, core::Vector2 point);
		// Finishes the press. A click selects, a drag commits one undo record,
		// and an insert request becomes a `NodeInsertRequested` event.
		void
		Release(ecs::Store &store, core::Vector2 point, core::Vector2 screen, std::vector<GuiEvent> &events);
		// Puts back what the press moved and ends it.
		void Cancel(ecs::Store &store);
		// Ends the press without touching the store, for `Router::Forget`.
		void Drop();
		// Remembers where the pointer is over a canvas, for Paste and Insert.
		void Track(const ecs::Store &store, ecs::Entity canvas, core::Vector2 point, core::Vector2 screen);

		bool Pressing() const {
			return Gesture != nullptr || Item.has_value();
		}
		bool Holding() const {
			return (Gesture != nullptr && Gesture->Active()) || (Item.has_value() && Item->Claimed);
		}
		ecs::Entity GestureCanvas() const {
			return Gesture != nullptr ? Gesture->Canvas()
				   : Item.has_value() ? Item->Canvas
									  : ecs::NULL_ENTITY;
		}
		bool SecondaryPress() const {
			return Gesture != nullptr && Gesture->Secondary();
		}
		NodeCanvasWire Wire() const {
			return Gesture != nullptr ? Gesture->Wire() : NodeCanvasWire{};
		}
		NodeCanvasDrag Drag() const {
			return Gesture != nullptr ? Gesture->Drag() : NodeCanvasDrag{};
		}
		uint64_t Digest() const {
			uint64_t digest = Gesture != nullptr ? Gesture->Digest() : 0;
			if (Item.has_value()) {
				digest = digest * 1099511628211ull + Item->Item.Id + static_cast<uint64_t>(Item->Kind) + 1;
			}
			return digest;
		}

		// --- items: waypoints, insert buttons, widgets and menus -------------

		// A press inside `canvas` on something that is not the graph itself: a
		// waypoint to drag, a wire's `+`, a slider, toggle or dropdown, or a row
		// of an open dropdown. True when the press was taken. A number widget
		// is taken too, so a drag scrubs it, and still takes the keyboard as a
		// text box. Any press closes an open dropdown it does not land in.
		bool PressItem(
			ecs::Store &store,
			ecs::Entity canvas,
			ecs::Entity found,
			std::string_view key,
			core::Vector2 point,
			const Pointer &pointer
		);
		// A new waypoint on `link`, put in route order where the route passes
		// nearest `point`. Null when `link` is not a wire of `canvas`.
		ecs::Entity AddWaypoint(ecs::Store &store, ecs::Entity canvas, ecs::Entity link, core::Vector2 point);
		// Whether the press in hand took `widget` for itself, so the press
		// must not also give it the keyboard. A number keeps the keyboard.
		bool TookWidget(ecs::Entity widget) const {
			return Item.has_value() && Item->Item == widget && Item->Kind != ItemKind::Number;
		}
		// Takes a waypoint off its wire as an undoable edit.
		bool RemoveWaypoint(ecs::Store &store, ecs::Entity canvas, ecs::Entity waypoint);
		// The open dropdown, for `CompileRequest::Menu`.
		NodeCanvasMenu Menu() const {
			return OpenMenu;
		}
		// Follows the pointer over an open dropdown's rows.
		void TrackMenu(const ecs::Store &store, core::Vector2 point);
		void CloseMenu() {
			OpenMenu = {};
		}

		// --- keyboard --------------------------------------------------------

		bool Apply(ecs::Store &store, NodeCanvasAction action, std::vector<GuiEvent> &events);
		ecs::Entity Focused() const {
			return Keyboard;
		}

		// --- selection -------------------------------------------------------

		std::span<const ecs::Entity> Selection() const {
			return Flat;
		}
		void Select(const ecs::Store &store, ecs::Entity canvas, std::vector<ecs::Entity> nodes);
		// Drops selected nodes that were destroyed or moved off their canvas,
		// releases the history of a canvas that was destroyed, and destroys the
		// backups an editor that no longer exists left in this store.
		void Prune(ecs::Store &store);

	  private:
		// A node's or group's place: what it is under and its rectangle.
		struct Shape {
			ecs::Entity Parent;
			core::UDim2 Position;
			core::UDim2 Size;
			friend bool operator==(const Shape &, const Shape &) = default;
		};

		// One node or group an edit touched, by id. A node with no `Before` was
		// added and one with no `After` was removed; `Backup` is a detached,
		// client-local copy that brings it back.
		struct Change {
			core::Name Id;
			bool Group = false;
			std::optional<Shape> Before;
			std::optional<Shape> After;
			ecs::Entity Backup;
		};

		// One undoable edit.
		struct Record {
			std::vector<Change> Nodes;
			std::vector<EditedWire> Removed;
			std::vector<EditedWire> Added;
			std::vector<core::Name> SelectedBefore;
			std::vector<core::Name> SelectedAfter;
		};

		struct Snapshot {
			std::unordered_map<core::Name, std::pair<ecs::Entity, Shape>> Nodes;
			std::unordered_map<core::Name, std::pair<ecs::Entity, Shape>> Groups;
			std::vector<EditedWire> Links;
		};

		struct Session {
			ecs::Entity Canvas;
			std::vector<ecs::Entity> Selected;
			std::deque<Record> Undo;
			std::vector<Record> Redo;
			core::Vector2 Pointer;
			bool PointerKnown = false;
		};

		Session &SessionOf(ecs::Entity canvas);
		Session *Find(ecs::Entity canvas);
		void Flatten();

		Snapshot Capture(const ecs::Store &store, ecs::Entity canvas) const;
		std::vector<core::Name> SelectedIds(const ecs::Store &store, const Session &session) const;
		// Records the difference between `before` and the canvas now, with
		// backups for nodes the edit removed (taken by the edit) or added.
		void Commit(
			ecs::Store &store,
			Session &session,
			const Snapshot &before,
			std::vector<core::Name> selectedBefore,
			std::unordered_map<core::Name, ecs::Entity> removedBackups = {}
		);
		void Forget(ecs::Store &store, Record &record);
		// A detached client-local copy of `node` under this editor's holder.
		ecs::Entity Backup(ecs::Store &store, ecs::Entity node);
		// Drops the oldest undo records until the backups fit their budget.
		void Bound(ecs::Store &store, Session &session);
		void Restore(ecs::Store &store, Session &session, const Record &record, bool forward);

		void Delete(ecs::Store &store, Session &session);
		// Clones `nodes` under the canvas with fresh ids, shifted by `offset`, with
		// the wires among them, and selects the copies.
		void
		Place(ecs::Store &store, Session &session, std::span<const ecs::Entity> nodes, core::Vector2 offset);
		void Frame(ecs::Store &store, Session &session);
		void CopySelection(ecs::Store &store, Session &session);

		// A press on a waypoint, a wire's `+` or a widget, from press to release.
		enum class ItemKind : uint8_t { Waypoint, Insert, Slider, Toggle, Dropdown, Number };
		struct ItemPress {
			ItemKind Kind = ItemKind::Waypoint;
			ecs::Entity Canvas;
			ecs::Entity Item;
			core::Vector2 Start;
			// Whether it owns the pointer: a dragged waypoint or a slider.
			bool Claimed = false;
			// Whether the pointer left the press, which makes it not a click.
			bool Travelled = false;
			// A number's value at the press, which a drag scrubs from.
			double StartValue = 0.0;
		};
		bool MoveItem(ecs::Store &store, core::Vector2 point);
		void ReleaseItem(
			ecs::Store &store, core::Vector2 point, core::Vector2 screen, std::vector<GuiEvent> &events
		);
		void SetSlider(ecs::Store &store, ecs::Entity widget, core::Vector2 layout);

		std::unique_ptr<NodeCanvasGesture> Gesture;
		std::optional<ItemPress> Item;
		NodeCanvasMenu OpenMenu;
		// What the canvas looked like at the press, for the drag's undo record.
		std::optional<Snapshot> PressSnapshot;
		std::vector<core::Name> PressSelection;
		angview::Modifiers PressKeys;

		std::vector<Session> Sessions;
		std::vector<ecs::Entity> Flat;
		ecs::Entity Keyboard;

		// This editor's name in the live-editor registry, and the root instance
		// per store that its backups are parented under, so they are found and
		// released together.
		uint64_t Token = 0;
		std::unordered_map<uint64_t, ecs::Entity> Holders;
		// The registry generation this editor last swept each store at.
		std::unordered_map<uint64_t, uint64_t> Swept;

		// Detached client-local copies, their store and the canvas they came from.
		std::vector<ecs::Entity> Clipboard;
		// The copied wires among the copied nodes.
		std::vector<EditedWire> ClipboardLinks;
		uint64_t ClipboardStore = 0;
		int32_t PasteCount = 0;
	};
}
