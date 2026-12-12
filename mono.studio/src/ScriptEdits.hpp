#pragma once

// Plugin script writes, turned into the commands Studio's undo stack replays.
//
// A script edits the scene through the engine's own bindings, which write the
// store and know nothing of `CommandLog`. So this photographs the authored
// state of the scene a script edits: each instance's parent, its writable saved
// properties, its attributes, its `CollectionService` tags and its saved script
// components. At the moments below it compares the scene with the photograph
// and records the difference as ordinary commands (`Create`, `Reparent`,
// `Property`, `Attribute`, `UiComponent`), then photographs again. A destroy
// cannot be compared afterwards, so the store tells the capture first
// (`Store::OnDestroyingInstance`) and it records a `Destroy` while the subtree
// is still whole.
//
// ## When it records
//
// - From a script's `ChangeHistoryService:TryBeginRecording` until that
//   recording finishes. Every write the scene's scripts make in between belongs
//   to the recording, Roblox's rule. `FinishRecording` records what is left
//   first, so Commit keeps one waypoint, Append folds it into the step before
//   and Cancel reverts it.
// - After a script's first `SetWaypoint`, for as long as plugins stay loaded.
//   Writes outside a recording become commands, and the next `SetWaypoint`
//   merges them into one step, Roblox's legacy shape. Writes made before a
//   plugin session's first `SetWaypoint` are not recorded.
// - Around each line the command bar runs.
//
// Otherwise it is idle and a plugin write is not undoable.
//
// ## Windows
//
// Studio runs plugin code in short windows: a heartbeat, a click handler, a
// resumed call (`ScriptEditWindow`). While armed, the end of a window records
// what changed during it, and the start of one retakes the photograph when the
// scene changed in between. An edit the Properties panel made between windows
// records its own command and must not be recorded twice.
//
// ## What it leaves out
//
// Instances that are not saved: viewer-local ones and anything under a
// non-archivable instance, such as a plugin's own tree. Worlds that are
// running, whose edits Stop discards. Computed properties, which another
// property already carries. A destroyed subtree comes back as it was when it
// was destroyed.
//
// @tier L13 · client

#include <engine/core/Name.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/ComponentId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/game/Values.hpp>
#include <engine/world/World.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace engine::world {
	class Universe;
}

namespace studio {

	class CommandLog;
	class Editor;

	// The photograph of one world and the rules for turning its changes into
	// commands. One per editor; it watches one world at a time.
	class ScriptEditCapture {
	  public:
		ScriptEditCapture();
		~ScriptEditCapture();

		ScriptEditCapture(const ScriptEditCapture &) = delete;
		ScriptEditCapture &operator=(const ScriptEditCapture &) = delete;
		ScriptEditCapture(ScriptEditCapture &&) = delete;
		ScriptEditCapture &operator=(ScriptEditCapture &&) = delete;

		// Records writes until the recording `identifier` names finishes. Call
		// it after `CommandLog::TryBeginRecording` succeeded. Watching another
		// world first lets that one go.
		//
		// @param universe    The universe holding both worlds.
		// @param store       The world's store.
		// @param world       The world scripts are editing.
		// @param log         The editor's history.
		// @param identifier  What `TryBeginRecording` returned.
		// @param description What each recorded command is called.
		void BeginRecording(
			engine::world::Universe &universe,
			engine::ecs::Store &store,
			engine::world::WorldId world,
			CommandLog &log,
			std::string identifier,
			std::string description
		);

		// Records writes for `SetWaypoint` to merge, until `Release`. Call it
		// after the waypoint was set.
		//
		// @param universe The universe holding both worlds.
		// @param store    The world's store.
		// @param world    The world scripts are editing.
		// @param log      The editor's history.
		void BeginWaypoints(
			engine::world::Universe &universe,
			engine::ecs::Store &store,
			engine::world::WorldId world,
			CommandLog &log
		);

		// Stops recording for the recording `BeginRecording` named. Keeps
		// watching for `SetWaypoint` when that was armed too.
		//
		// @param store The watched world's store. Another store is ignored.
		// @param log   The editor's history.
		void EndRecording(engine::ecs::Store &store, CommandLog &log);

		// Records every change since the photograph, then photographs again.
		// Does nothing unless armed on `store`.
		//
		// @param store The watched world's store.
		// @param log   The editor's history.
		void Flush(engine::ecs::Store &store, CommandLog &log);

		// Photographs again and forgets what was not recorded. For after the
		// log replayed an undo, a redo or a cancel into the watched world.
		//
		// @param store The watched world's store.
		// @param log   The editor's history.
		void Retake(engine::ecs::Store &store, CommandLog &log);

		// Stops watching and forgets the photograph.
		//
		// @param universe The universe holding the watched world, or null when
		//                 it is gone with its stores.
		void Release(engine::world::Universe *universe);

		// Whether a world is being watched.
		//
		// @return `true` while armed.
		bool Armed() const {
			return Store_ != nullptr;
		}

		// The watched world.
		//
		// @return It, or an invalid id when idle.
		engine::world::WorldId World() const {
			return World_;
		}

		// Notes that plugin code started running. The outermost start retakes
		// the photograph when the scene changed since the last one.
		//
		// @return `true` for the outermost window.
		bool EnterWindow() {
			return WindowDepth++ == 0;
		}

		// Notes that plugin code stopped running.
		//
		// @return `true` when the outermost window closed.
		bool LeaveWindow() {
			return WindowDepth != 0 && --WindowDepth == 0;
		}

		// Called for the outermost window's start, inside the watched world.
		void WindowOpened(engine::ecs::Store &store, CommandLog &log);

		// Called for the outermost window's end, inside the watched world.
		void WindowClosed(engine::ecs::Store &store, CommandLog &log);

	  private:
		// One instance as it was photographed.
		struct Row {
			engine::ecs::Entity Parent;
			engine::ecs::ClassId Class;
			// Parallel to `PropertiesOf(Class)`. `Opaque` when unreadable.
			std::vector<engine::game::PropertyValue> Values;
			// Sorted by name.
			std::vector<std::pair<engine::core::Name, engine::game::PropertyValue>> Attributes;
			// Tags and saved script components, sorted by id, in their
			// registered serialization.
			std::vector<std::pair<engine::ecs::ComponentId, std::vector<std::byte>>> Components;
		};

		// The properties a class's rows carry, as indices into the class's
		// descriptors, and whether any is a world resource, which no component
		// version moves for.
		struct ClassProperties {
			std::vector<uint32_t> Captured;
			bool HoldsResources = false;
		};

		// What the scene looked like when last compared, cheap to take. Equal
		// fingerprints mean nothing a row reads has changed.
		struct Fingerprint {
			const engine::ecs::Store *Store = nullptr;
			uint64_t Layout = 0;
			uint64_t Components = 0;
			uint64_t Attributes = 0;
			uint64_t History = 0;
			size_t Resources = 0;

			bool operator==(const Fingerprint &other) const = default;
		};

		void Arm(engine::world::Universe &universe, engine::ecs::Store &store, engine::world::WorldId world);
		bool Live(CommandLog &log);
		// Takes the destroy observer off the watched store and goes idle.
		void Stop(engine::ecs::Store &store);
		const ClassProperties &PropertiesOf(engine::ecs::ClassId klass);
		Row ReadRow(const engine::ecs::Store &store, engine::ecs::Entity instance);
		void Keep(engine::ecs::Entity instance, Row row);
		void Forget(engine::ecs::Entity instance);
		Fingerprint Take(const engine::ecs::Store &store, const CommandLog &log);
		void Record(
			engine::ecs::Store &store,
			CommandLog &log,
			const std::unordered_set<engine::ecs::Entity> *valuesOf
		);
		void RecordValues(CommandLog &log, engine::ecs::Entity instance, const Row &before, const Row &after);
		void Destroying(engine::ecs::Store &store, engine::ecs::Entity doomed);
		std::string Description() const;

		engine::ecs::Store *Store_ = nullptr;
		engine::world::WorldId World_;
		// The log the destroy observer records into, set while armed.
		CommandLog *Log = nullptr;
		// The open recording this records into, or empty.
		std::string RecordingIdentifier;
		std::string RecordingDescription;
		bool Waypoints = false;
		size_t WindowDepth = 0;

		std::unordered_map<engine::ecs::Entity, Row> Rows;
		// Rows whose class has a resource property, read into the fingerprint.
		std::unordered_set<engine::ecs::Entity> ResourceRows;
		std::unordered_map<uint32_t, ClassProperties> ClassCache;
		Fingerprint Last;

		// Expires with this object, so a store's observer that outlives it
		// does nothing.
		std::shared_ptr<int> Token;
	};

	// Marks plugin code running, for `ScriptEditCapture`'s windows. Opened
	// around each place Studio enters a plugin's runtime.
	class ScriptEditWindow {
	  public:
		explicit ScriptEditWindow(Editor &editor);
		~ScriptEditWindow();

		ScriptEditWindow(const ScriptEditWindow &) = delete;
		ScriptEditWindow &operator=(const ScriptEditWindow &) = delete;

	  private:
		Editor &Owner;
	};
}
