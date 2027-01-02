#pragma once

// What `:Connect` returns, and the ordering rules both VMs obey.
//
// **The list is shared and the callables are not.** A Luau connection holds a
// registry ref and a JavaScript one holds a `JSValue`; neither type can appear
// here, because `script/AGENTS.md` keeps every VM type inside its own source
// file. What *can* be shared - and has to be - is everything about ordering:
// which connection fires first, what a `:Disconnect` during a fire does, and
// what a connection id is. Those are the rules a recording depends on, and two
// hand-written copies of them would agree until the first time one was fixed.
//
// So a callable crosses this interface as an opaque `CallbackRef`. Each VM
// decides what the integer means and hands it back untouched.
//
// **Ordering is insertion order and nothing else.** Not a priority, not a
// per-instance bucket walked in hash order: a hash map's iteration order is
// exactly the trap `docs/retired/SCRIPT_CONCURRENCY.md` §3 names for the codec, and it
// is the same trap here. Two runs of one script must call the same functions in
// the same sequence.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	enum class SoundEventKind : uint8_t;
	enum class StreamingEventKind : uint8_t;
}

namespace engine::gui {
	enum class VideoEventKind : uint8_t;
}

namespace engine::script {

	// Which signal a connection sits on.
	//
	// @since v0.6
	enum class SignalKind : uint8_t {
		// `RunService.Heartbeat`. One per world, no subject.
		Heartbeat,

		// `instance.Changed`. The subject is the instance being watched.
		Changed,

		// `instance:GetPropertyChangedSignal(name)`. The subject is the
		// instance; which property is carried by the connection rather than by
		// the key, because a per-property key would mean a map entry per
		// property per instance for a surface most scripts never touch.
		PropertyChanged,

		// `RemoteEvent.OnServerEvent`. The subject is the event instance.
		RemoteEvent,

		// `RemoteEvent.OnClientEvent`. The subject is the event instance.
		RemoteClientEvent,

		// `BindableEvent.Event`. The subject is the event instance. Fired inside
		// `Fire` and never queued.
		BindableEvent,

		// `UserInputService` events. One per world and filtered by their public
		// signal name. Separate from `PropertyChanged` because controller state is
		// a resource change, not an instance property event, and the generic change
		// pump supplies a different argument shape.
		Input,

		// `instance.ChildAdded` and `instance.ChildRemoved`. The subject is the
		// parent, and the handler is called with the child.
		ChildAdded,
		ChildRemoved,

		// `instance.DescendantAdded`. The subject is any ancestor of what
		// arrived, and the handler is called with it.
		//
		DescendantAdded,

		// `instance.DescendantRemoving`. The subject is the ancestor about to
		// lose it, and the handler is called with what is leaving.
		//
		// **The one signal here that is not queued, and the only one that
		// cannot be.** Everything else on this list is recorded and delivered
		// at the next barrier - `Changes.hpp` sets out why a signal must not
		// fire from inside a write. This one's whole contract is that the
		// handler is called *while the thing is still there*, which a queue
		// drained a tick later cannot offer, because by then it has gone.
		//
		// So it is dispatched synchronously from `Store::OnDescendantRemoving`,
		// at the top of the operation and before a single link moves. That is a
		// different position from the one `Changes.hpp` rules out: nothing is
		// half-written, because nothing has been written.
		DescendantRemoving,

		// `instance.AncestryChanged`. The subject is the instance whose chain
		// of parents changed, which is what moved *and everything under it*,
		// and the handler is called with the instance and its new parent.
		AncestryChanged,

		// `Players.PlayerAdded` and `Players.PlayerRemoving`. The subject is
		// the `Players` service, and the handler is called with the player.
		//
		// **These are the tree's signals wearing the name a game expects.** A
		// `Player` is an instance parented under `Players`, so arriving and
		// leaving are already a `ChildAdded` and a removal - what these add is
		// the filter, which is not cosmetic: `Players` may hold something that
		// is not a player, and a handler that had to test the class itself is a
		// handler every game writes and one of them forgets.
		//
		// **They are two different mechanisms, matching the pair they wrap.**
		// `PlayerAdded` is recorded and delivered at the barrier like every
		// other tree change. `PlayerRemoving` is dispatched synchronously from
		// `Store::OnDescendantRemoving`, before anything is unlinked, for the
		// reason `DescendantRemoving` is: the whole point of the signal is that
		// the player is still there when the handler runs - a game saving
		// somebody's progress on the way out has nothing to save otherwise.
		PlayerAdded,
		PlayerRemoving,

		// `player.CharacterAdded` and `player.CharacterRemoving`. The subject is
		// the `Player`, and the handler is called with the character model.
		//
		// **Not the tree's, unlike the pair above them.** A player arriving *is*
		// a reparent, so `PlayerAdded` is `ChildAdded` with a filter; a character
		// is a `Model` under `Workspace` and the link to its player is a
		// component, so nothing in the tree changes shape when somebody
		// respawns. What records it is `scene::SetActiveCharacter` - the one
		// door every possession goes through - and `scene::TakeCharacterChanges`
		// is what both pumps read. Both fire for the *active* character only.
		//
		// **Two different mechanisms, matching the pair above them.**
		// `CharacterAdded` is recorded by `scene::SetActiveCharacter` and
		// delivered at the barrier like every other arrival. `CharacterRemoving`
		// rides `Store::OnDescendantRemoving` instead, for the reason
		// `PlayerRemoving` does: dying in this engine *is* the model being
		// destroyed, so a queue drained a tick later would hand a handler an
		// instance it cannot read a single property off.
		//
		// The queue still records removals, and the pump fires only the ones
		// whose model is **still alive** - which is exactly the case the hook did
		// not cover: `player.Character = nil` releases a body without destroying
		// it. The two are disjoint, so nothing fires twice.
		//
		// @since v0.17
		CharacterAdded,
		CharacterRemoving,

		// --- the 2D tree's input, from `gui::Router` ------------------------
		//
		// **The gui signals below are one mechanism and not the tree's.** Every
		// signal above is recorded by the store and fanned out at the barrier;
		// these arrive from outside the world entirely - a host polls a pointer,
		// `gui::Router` decides what that means, and the events are handed to
		// `Runtime::DeliverGuiEvents`. Nothing in `ecs` knows they happened.
		//
		// They are still *queued* rather than fired on arrival, and that is the
		// same decision `Changes.hpp` argues for one door along: a handler may
		// destroy the instance it was called about, and the router is mid-walk
		// of a compiled draw list that names it. Delivering at the next
		// heartbeat puts them where every other resume happens, which is what
		// `docs/retired/SCRIPT_CONCURRENCY.md` §1 permits and what keeps two runs of one
		// recording in step.
		//
		// The subject is the element, for all six.

		// `guiObject.Activated` - pressed and released on the same element.
		// The one nearly every script connects to.
		//
		// `tool.Activated` is this kind too, because a member name means one
		// kind on every instance. Its subject is the tool, and it comes from
		// `scene::TakeToolActivations` rather than from the router.
		GuiActivated,

		// `guiObject.InputBegan` - the button went down over it.
		GuiInputBegan,

		// `guiObject.InputEnded` - the button came up. Fired on the element the
		// press *began* on, which is `gui::Router`'s rule and is what makes a
		// drag off a button and back one interaction rather than two.
		GuiInputEnded,

		// `guiObject.InputChanged` - the pointer moved or the wheel turned over
		// it. All three carry an `InputObject` built by `GuiReport`.
		//
		// @since v0.27
		GuiInputChanged,

		// The explicit primary-button edges. Both the pointer router and the
		// virtual controls fire these beside the generic input pair.
		//@{
		GuiMouseButton1Down,
		GuiMouseButton1Up,
		GuiMouseButton1Changed,
		//@}

		// The secondary-button route. Interactive adornments and virtual controls
		// both produce these beside their respective capture paths.
		//@{
		GuiMouseButton2Click,
		GuiMouseButton2Down,
		GuiMouseButton2Up,
		GuiMouseButton2Changed,
		//@}

		// `guiObject.MouseEnter` - the pointer entered its rectangle.
		GuiMouseEnter,

		// `guiObject.MouseLeave` - it left. Fired before the matching
		// `MouseEnter` on whatever it moved onto, so a handler that puts
		// something back on leave runs before the one reacting to the arrival.
		GuiMouseLeave,

		// `guiObject.MouseMoved` - it moved while over the element.
		GuiMouseMoved,

		// `uiDragDetector.DragStart`, `.DragContinue` and `.DragEnd`.
		//
		// **The subject is the *detector* and not the element it moves**, which
		// is Roblox's arrangement and is what lets two detectors on one panel
		// mean two gestures. A script connects to the modifier it authored, and
		// the element it drags is that modifier's parent.
		//
		// @since v0.18
		GuiDragBegan,
		GuiDragContinue,
		GuiDragEnded,

		// `nodeCanvas.InsertRequested(x, y, screenX, screenY, port, link)` - the
		// canvas asks for an insert menu: a wire was dropped on empty canvas,
		// the secondary button clicked there, the insert command was given, or a
		// wire's `+` was pressed. `(x, y)` is where the new node goes in the
		// canvas's node coordinates, `(screenX, screenY)` is the pointer, `port`
		// is the port a dropped wire came from or nil, and `link` the wire whose
		// `+` was pressed or nil.
		//
		// @since v0.26
		GuiNodeInsertRequested,

		// `textBox.Focused` - a press landed on it and the keyboard is now its.
		//
		// **The only pair here that is about the keyboard rather than the
		// pointer, and it still arrives from the router**, because a press is
		// what decides where typing goes. `gui::EventKind::Focused` is the
		// event; `GuiServiceState::FocusedTextBox` is where the fact rests, and
		// `UserInputService:GetFocusedTextBox` reads it there rather than
		// counting these.
		//
		// @since v0.15
		GuiFocused,

		// `textBox.FocusLost` - a press landed somewhere else.
		//
		// **The handler is called with `enterPressed` and nothing after it.**
		// Roblox passes a second argument, the `InputObject` that took the focus
		// away, and this engine has no such object to pass: the router deals in
		// `gui::GuiEvent` and `script::InputReport` is built by the *input* pump
		// from a different frame's state, so anything handed over here would be
		// a value made up at the call site.
		//
		// **`enterPressed` is `GuiEvent::Entered`, and the two producers are what
		// make it worth an argument.** A press landing elsewhere releases a box
		// through `gui::Router` and answers false; Return releases one through
		// `gui::Type` and answers true, which is how a script tells a submitted
		// field from an abandoned one.
		//
		// @since v0.15
		GuiFocusLost,

		// `CrossWorldService:OpenChannel(name)` - a payload another world in this
		// universe addressed to that channel on this one.
		//
		// **No subject, like `Heartbeat` and unlike everything between them.** A
		// channel message arrives at the world rather than at any instance in it,
		// so the subject is `NULL_ENTITY`.
		//
		// **The channel is the connection's `Property`**, which is what makes one
		// kind serve every channel a world opens. It is
		// `GetPropertyChangedSignal`'s mechanism used for a name the engine never
		// declared, exactly as `GetAttributeChangedSignal` uses it - and it is why
		// there is no signal *field* on the service: a field is one list, and two
		// subsystems in one world listening on two channels need two.
		//
		// **Fired at the deliveries barrier**, which is the first of the four
		// stages `LuauRuntime::Heartbeat` runs - a message the barrier applied
		// belongs to the tick that is starting, so a handler sees it before
		// anything that beat moves.
		//
		// @since v0.15
		CrossWorldMessage,

		// `TeleportService.TeleportResult` - an authority's answer to a client
		// request. The client matches the request id before this queue sees it,
		// so a signal handler never observes an unsolicited network message.
		//
		// @since v0.23
		TeleportResult,

		// `SettingsService:SetMenuAction(name, label)` - the named row was
		// activated in the client's ESC menu. The action name is the connection's
		// `Property`, so independently-authored rows share one signal kind without
		// hearing each other.
		//
		// No subject, because the menu belongs to the client presentation rather
		// than to an instance in the world.
		//
		// @since v0.21
		SettingsMenuAction,

		// `tween.Completed` - a tween reached the end of its last pass.
		//
		// **The subject is the tween's own entity, which is what a tween is.**
		// `Tweens.hpp` argues that at length; what this list needs from it is
		// that the subject is not the instance being animated - two tweens
		// driving one part are two signals, and a subject shared between them
		// would be one.
		//
		// **Fired at the tween barrier rather than inside the step.** A handler
		// may cancel the tween it was called about or start another, and
		// `TweenTable::Advance` is mid-walk of the list that names it - the same
		// argument `Changes.hpp` makes for not firing from inside a write.
		//
		// **The handler is called with nothing.** Roblox passes a
		// `PlaybackState`, this engine has no such enum, and an argument
		// invented here would have to change the day one arrives - the same
		// trade `GuiActivated` is on a few lines up.
		//
		// @since v0.16
		TweenCompleted,

		// `field.OnParticleCollision`. The subject is the
		// `PhysicalParticleField`, and the handler is called with one table
		// describing the hit (`ParticleEvents.hpp`). Server and client each
		// fire their own from the same deterministic particles.
		//
		// @since v0.26
		ParticleCollision,

		// `TeleportService.TeleportInitFailed` - a teleport did not happen: the
		// destination does not exist, refused or never answered. Called with the
		// player, the `TeleportResult`, why, the place and the `TeleportOptions`
		// the call was given. The player is still here.
		//
		// @since v0.26
		TeleportInitFailed,

		// An event a host declared on a class, such as a plugin button's
		// `Click`. The subject is the instance and the filter is the event's
		// name. See `HostSurface` and `Runtime::FireHostEvent`.
		//
		// @since v0.26
		HostEvent,

		// `RunService.RenderStepped`. One per world, no subject, called with the
		// frame's wall seconds. Fired once per presented frame on a client
		// world, before the camera is placed, so a script can move what the
		// frame draws at frame rate rather than tick rate.
		//
		// @since v0.26
		RenderStepped,

		// `part.Touched(other)` - two parts began to touch, or a part entered
		// a trigger. Fired for both sides, at the barrier after the step
		// published it.
		//
		// A `SkinContact` fires it too, called with the contactor that began
		// pressing it, as the presenting side's readback reports it (a few
		// frames after the GPU saw it). Client-only: a host with no renderer
		// reads nothing back.
		//
		// @since v0.26
		Touched,

		// `part.TouchEnded(other)` - the end of what `Touched` told. Fired
		// exactly once per `Touched`, whatever ended it: the parts separating,
		// one of them being destroyed, or a filter change. The other part may
		// no longer exist.
		//
		// @since v0.27
		TouchEnded,

		// `PhysicsService.ContactBegan` and its three siblings. No subject; the
		// connection carries the signal's name. Called with one record
		// (`ContactSignals.hpp`).
		//
		// @since v0.27
		PhysicsContact,

		// `part.Interacted` - `AffordanceService:Interact` accepted an
		// interaction with the part's Interactable affordance. The subject is
		// the part, and the handler is called with `{ Id, Character }`
		// (`AffordanceService.hpp`). Fired at the barrier after the call.
		//
		// @since v0.26
		AffordanceInteracted,

		// `VegetationService.PlantsCleared` and its two siblings. No subject; the
		// connection carries the signal's name. Called with one table
		// (`VegetationService.hpp`).
		//
		// @since v0.28
		Vegetation,

		// `ChatService.MessageReceived` - a chat message this world logged:
		// delivered, accepted, or a refusal of this host's own send. Fired on
		// the `ChatService` instance with the `TextChatService.hpp` message table.
		//
		// @since v0.26
		TextChatMessageReceived,

		// `ChatService.SendingMessage` - this host's own `SendAsync` was
		// queued. Called with the same table, `Status` "Sending".
		//
		// @since v0.26
		TextChatSendingMessage,

		// `track:GetMarkerReachedSignal(name)` - the track clock crossed a
		// marker. The subject is the track, the connection carries the marker
		// name, and the handler is called with that name. Fired at the barrier
		// from `scene::AnimationEvents`.
		//
		// @since v0.26
		AnimationMarkerReached,

		// `track.DidLoop` - the track's play head wrapped. No arguments.
		//
		// @since v0.26
		AnimationDidLoop,

		// `track.Stopped` - the track finished, or faded to zero after `Stop`.
		// No arguments.
		//
		// @since v0.26
		AnimationStopped,

		// `player.CharacterRosterChanged` - the player's roster gained or lost a
		// character. The subject is the `Player`; no arguments, a handler reads
		// `GetCharacters()`. Recorded by the roster functions and drained with
		// `CharacterAdded` at the barrier.
		//
		// @since v0.26
		CharacterRosterChanged,

		// `humanoid.StateChanged(old, new)` - the character step committed a
		// new `CharacterState`. Fired on the `Humanoid` at the barrier from
		// `scene::CharacterStateEvents`, with the two state names.
		//
		// @since v0.26
		HumanoidStateChanged,

		// `humanoid.Died` - the committed state became `Dead`. No arguments.
		//
		// @since v0.26
		HumanoidDied,

		// `humanoid.Jumping(active)` - `Jumping` was entered (true) or left
		// (false).
		//
		// @since v0.26
		HumanoidJumping,

		// `humanoid.FreeFalling(active)` - `Freefall` was entered or left.
		//
		// @since v0.26
		HumanoidFreeFalling,

		// `humanoid.PlatformStanding(active)` - `PlatformStanding` was entered or
		// left.
		//
		// @since v0.27
		HumanoidPlatformStanding,

		// `humanoid.Running(speed)` - `Running` was entered, with the
		// horizontal speed, or `Idle` was entered from it, with zero.
		//
		// @since v0.26
		HumanoidRunning,

		// `CollectionService:GetInstanceAddedSignal(tag)` - an instance gained
		// the tag. No subject; the connection carries the tag name and the
		// handler is called with the instance. Fired at the barrier from
		// `scene::TagTable::Changes`.
		//
		// @since v0.26
		CollectionInstanceAdded,

		// `CollectionService:GetInstanceRemovedSignal(tag)` - an instance lost
		// the tag. Shaped as `CollectionInstanceAdded`. Not fired for an
		// instance destroyed before the barrier.
		//
		// @since v0.26
		CollectionInstanceRemoved,

		// `CollectionService.TagAdded(tag)` - a name took a slot in the
		// world's tag table.
		//
		// @since v0.26
		CollectionTagAdded,

		// `CollectionService.TagRemoved(tag)` - a name nothing used gave its
		// slot back.
		//
		// @since v0.26
		CollectionTagRemoved,

		// `tool.Deactivated` - the use that `tool.Activated` began ended. The
		// subject is the tool, and the handler is called with nothing.
		ToolDeactivated,

		// `player.OnTeleport` - one step of that player's teleport, as the state,
		// the place and the spawn name. Fired on the server and on that player's
		// own client.
		//
		// @since v0.27
		PlayerTeleport,

		// `MaskService:GetMaskChangedSignal(mask)` - paint of that mask changed on
		// an instance. No subject; the connection carries the mask's name. The
		// handler gets the instance, or nil when it was destroyed or left
		// Workspace. Fired at the barrier, once however many strokes there were.
		SurfaceMaskChanged,

		// `TeleportService.LocalPlayerArrivedFromTeleport` - this client's player
		// got here by teleport. Called once with the arriving gui and the data,
		// at the first barrier that has both a handler and the arrived player, so
		// a script that connects late still hears it.
		//
		// @since v0.27
		LocalPlayerArrivedFromTeleport,

		// A `VideoFrame`'s five, each called with the `Video` it is about and
		// fired at the barrier from `gui::VideoEvents`. Only a machine that plays
		// videos writes that log, so a server never hears one.
		//
		// @since v0.27
		//@{
		VideoLoaded,
		VideoPlayed,
		VideoPaused,
		VideoDidLoop,
		VideoEnded,
		//@}

		// `WorldStreamingService`'s, fired on the service. `OriginMoved` takes what to
		// add to a position a script kept, and comes before anything else a script
		// hears or runs after the move (`Runtime::DeliverOriginMove`), to resting
		// scripts too. The rest are fired at the barrier from
		// `scene::StreamingEvents`. The first two take the cell's name and its
		// revision, `CellFailed` its name and why, `CellSuspended` its name,
		// `CellResumed` its name and the seconds an `OfflineAdvance` cell is owed, and
		// `BudgetPressureChanged` whether a budget keeps wanted cells out. The two
		// about a player take the player and the `StreamingRegion`, the two about a
		// region the region. A region that is gone by then is nil.
		//@{
		CellActivated,
		CellDeactivated,
		CellFailed,
		BudgetPressureChanged,
		CellSuspended,
		CellResumed,
		OriginMoved,
		PlayerEnteredRegion,
		PlayerLeftRegion,
		RegionReady,
		RegionLeaving,
		//@}

		// A `Sound`'s seven, fired at the barrier from `scene::SoundEvents`, each
		// called with its `SoundId`. `SoundDidLoop` adds how many times it has
		// looped since `Play`.
		//@{
		SoundLoaded,
		SoundPlayed,
		SoundPaused,
		SoundResumed,
		SoundStopped,
		SoundDidLoop,
		SoundEnded,

		// `VirtualDeviceService.OnDeviceConnected(device, metadata)` - a virtual
		// device took its first valid sample, or its first after a cancellation.
		// Fired by `PumpVirtualDevices` at the head of the beat.
		//
		// @since v0.28
		VirtualDeviceConnected,
		// `VirtualDeviceService.OnDeviceDisconnected(device, reason, metadata)`.
		VirtualDeviceDisconnected,
		// `device.OnDataReceived(sample, metadata)`. The subject is the device.
		VirtualDeviceData,
		// `device.OnValueChanged(field, now, before, metadata)`.
		VirtualDeviceValue,
		// `device.OnStatusChanged(status, reason, metadata)`.
		VirtualDeviceStatusChanged,
		// `device.OnError(info)`.
		VirtualDeviceError,

		// Everything `InputActionService` tells, told apart by the property: an
		// event's name, or `Performed:Jump` for one action. Fired by the beat right
		// after the raw input it was made of.
		//
		// @since v0.28
		InputAction,
		//@}

		// `AutomationService.OnStopped(reason)` - the host let go of everything scripts
		// held and forgot what waited. Fired by `PumpAutomation`.
		//
		// @since v0.28
		AutomationStopped,

		// A `WebSocket`'s four and a `WebSocketServer`'s one, fired at the barrier
		// in the order things happened to the sockets. `Opened` takes nothing,
		// `MessageReceived` the message and whether it was binary, `Closed` the
		// code, the reason and whether both sides agreed to it, `Error` what went
		// wrong, and `ClientConnected` the new `WebSocket`.
		//
		// @since v0.28
		//@{
		WebSocketOpened,
		WebSocketMessageReceived,
		WebSocketClosed,
		WebSocketError,
		WebSocketClientConnected,
		//@}

		// `Terrain.RegionChanged(key)` - a brush or a script edited a region of the ground
		// or of painted water, or took its edits away. Fired at the barrier, once a region.
		// `WriteRegion` is not among them, and a client hears none.
		//
		// @since v0.28
		TerrainRegionChanged,
	};

	// The signal a `VideoFrame` member name means, or nothing.
	//
	// Asked of a `VideoFrame` before its properties and the signals every
	// instance answers. These names cannot go among those: `DidLoop` is also a
	// track's, and `Paused` is another class's property.
	//
	// @since v0.27
	std::optional<SignalKind> VideoSignalNamed(std::string_view name);

	// The signal that reports a player's event.
	//
	// @since v0.27
	SignalKind VideoSignalOf(gui::VideoEventKind kind);

	// `VideoSignalNamed` and `VideoSignalOf` for a `Sound`.
	//@{
	std::optional<SignalKind> SoundSignalNamed(std::string_view name);
	SignalKind SoundSignalOf(scene::SoundEventKind kind);
	//@}

	// The signal of what happened to a `StreamingRegion`, or nothing for an event
	// about a cell.
	std::optional<SignalKind> RegionSignalOf(scene::StreamingEventKind kind);

	// Whether a tree change is a player arriving in or leaving the `Players`
	// service.
	//
	// **The filter behind `PlayerAdded` and `PlayerRemoving`, shared by both
	// languages and by both mechanisms.** `Players` is an ordinary container
	// and may hold something that is not a player, so the test is on both ends:
	// the container is that service, and the thing moving is a `Player`. A
	// handler that had to check the class itself is a check every game writes
	// and one of them forgets.
	//
	// By class rather than by `scene::PlayersOf`, which is a scan of every root
	// in the world - this runs once per tree change.
	//
	// @param store    The world.
	// @param container The parent gaining or losing the instance.
	// @param instance The instance that moved.
	// @return `true` when a player joined or left.
	// @since v0.13
	bool IsPlayerOfService(const ecs::Store &store, ecs::Entity container, ecs::Entity instance);

	// The same for the two signals. In a world split into shards a player who changes
	// shard leaves this store or comes to it and has neither left nor joined.
	//@{
	bool HasPlayerJoined(const ecs::Store &store, ecs::Entity container, ecs::Entity instance);
	bool IsPlayerLeaving(const ecs::Store &store, ecs::Entity container, ecs::Entity instance);
	//@}

	// Which player is about to lose the body being removed, or a null entity.
	//
	// **`IsPlayerOfService`'s shape for the other synchronous signal**, and the
	// gate on `container` is what makes it fire once. `OnDescendantRemoving`
	// announces a leaving instance to *every* ancestor above it, so a test that
	// only asked "is this somebody's character" would fire `CharacterRemoving`
	// once per level of the tree above `Workspace`.
	//
	// **Null for an NPC and for a body already released**, both through
	// `scene::PlayerOf`, which reads `Character::Owner` and checks it is alive.
	// The second is what keeps this disjoint from the queued half: a release
	// clears the owner, so a model destroyed after being released is nobody's
	// here and its removal was already reported at the barrier.
	//
	// @param store     The world.
	// @param container The ancestor being told.
	// @param instance  The instance leaving.
	// @return The `Player`, or `ecs::NULL_ENTITY`.
	// @since v0.17
	ecs::Entity PlayerLosingCharacter(const ecs::Store &store, ecs::Entity container, ecs::Entity instance);

	// A callable, as the VM that owns it names one.
	//
	// Opaque here. Luau puts a registry ref in it and JavaScript an index into
	// its own vector of values; nothing in this file may interpret one.
	using CallbackRef = int32_t;

	// What `:Connect` handed back, and what `:Disconnect` names.
	//
	// Monotonic and never reused, so a stale handle disconnects nothing rather
	// than disconnecting whatever took its slot. Reuse would make a
	// double-`:Disconnect` - which is ordinary in real code, because a cleanup
	// path runs whether or not something else already ran - silently kill an
	// unrelated connection.
	using ConnectionId = uint64_t;

	// A connection that never existed.
	inline constexpr ConnectionId NULL_CONNECTION = 0;

	// One live connection.
	//
	// @since v0.6
	struct Connection {
		// The handle `:Connect` returned.
		ConnectionId Id = NULL_CONNECTION;

		// The VM's name for the callable.
		CallbackRef Callback = 0;

		// The property this connection filters on, for `PropertyChanged`.
		// Invalid for every other kind.
		core::Name Property;

		// Whether it is still connected.
		//
		// A flag rather than an erase, because a `:Disconnect` from inside a
		// fire would otherwise move the vector under the loop walking it. The
		// dead entries are compacted once the fire finishes.
		bool Live = true;

		// Whether it retires after one call - `:Once`.
		//
		// A flag here rather than a wrapper closure in each VM. A wrapper would
		// have to disconnect itself from inside its own call, which is the one
		// shape a Luau author reliably gets wrong and the reason `:Once` is
		// worth binding at all.
		bool Once = false;
	};

	// Every connection in one VM, grouped by what it listens to.
	//
	// @since v0.6
	class SignalTable {
	  public:
		// Registers a VM callback for one signal subject and returns its monotonic handle.
		//
		// @param kind     Which signal.
		// @param subject  The instance, or `NULL_ENTITY` for a world signal.
		// @param callback The VM's name for the callable.
		// @param property The property to filter on, for `PropertyChanged`.
		// @return The handle a script disconnects with.
		ConnectionId
		Connect(SignalKind kind, ecs::Entity subject, CallbackRef callback, core::Name property = {});

		// Marks a connection dead and reports what to release.
		//
		// The callable is **not** released here: only the VM knows how, and a
		// disconnect can arrive from inside a fire, where the value may still be
		// on the stack. The caller releases what this hands back.
		//
		// @param id       The handle `:Connect` returned.
		// @param released Filled in with the callable to release.
		// @return `false` when the handle names nothing live.
		bool Disconnect(ConnectionId id, CallbackRef &released);

		// forget registrations when their source script stops; the VM releases the value.
		bool DropCallback(CallbackRef callback);

		// Reports whether a handle names a live connection.
		//
		// @param id The handle to test.
		// @return `true` when it is still connected.
		bool Connected(ConnectionId id) const;

		// Marks a connection as retiring after its first call.
		//
		// Separate from `Connect` rather than a parameter on it, so the common
		// case reads as one argument list and `:Once` is visibly the exception.
		//
		// @param id The handle to mark.
		// @return `false` when the handle names nothing live.
		bool MarkOnce(ConnectionId id);

		// Calls `body` for every live connection on one signal, in order.
		//
		// **Connections made during a fire do not fire this pass**, because the
		// count is snapshotted on entry. A callback that connects another one
		// would otherwise be able to extend its own iteration without bound, and
		// how far it got would depend on where the vector happened to reallocate.
		//
		// Disconnections during a fire take effect immediately: a connection
		// already marked dead is skipped even if the fire has not reached it.
		//
		// @param kind    Which signal.
		// @param subject The instance, or `NULL_ENTITY` for a world signal.
		// @param body    Called with each live callable.
		void Fire(SignalKind kind, ecs::Entity subject, const std::function<void(const Connection &)> &body);

		// Reports whether one signal holds any connection, live or awaiting
		// retirement. A pump skips building a fire's arguments when it holds none.
		//
		// @param kind    Which signal.
		// @param subject The instance, or `NULL_ENTITY` for a world signal.
		bool Connected(SignalKind kind, ecs::Entity subject) const;

		// Reports whether any subject holds a connection of a kind, so a pump can
		// skip copying a stream nobody listens to. May stay true for a while
		// after the last one disconnects.
		//
		// @param kind Which signal.
		bool Any(SignalKind kind) const;

		// Drops every connection on one instance and reports what to release.
		//
		// Called when an instance is destroyed: a `.Changed` connection on a row
		// that no longer exists would fire against a dead handle forever.
		//
		// @param subject  The instance being dropped.
		// @param released Appended with every callable to release.
		void DropSubject(ecs::Entity subject, std::vector<CallbackRef> &released);

		// The same for a subject that is a handle and not an instance.
		//
		// @param kinds Every signal the handle has.
		void DropSubject(
			ecs::Entity subject, std::span<const SignalKind> kinds, std::vector<CallbackRef> &released
		);

		// Empties the table and reports every callable to release.
		//
		// @param released Appended with every callable the table held.
		void Clear(std::vector<CallbackRef> &released);

		// Reports whether no live or deferred-retirement connections remain.
		bool Empty() const {
			return Owners.empty();
		}

		// How many live connections one signal has.
		//
		// @param kind    Which signal.
		// @param subject The instance, or `NULL_ENTITY` for a world signal.
		// @return The count of live connections.
		size_t Count(SignalKind kind, ecs::Entity subject) const;

	  private:
		// One signal's identity, packed so it can key a map.
		//
		// The kind in the top bits and the entity underneath. An entity id is
		// an index and a generation and never uses the top eight bits, so this
		// is a shift rather than a hash of a pair.
		static uint64_t KeyOf(SignalKind kind, ecs::Entity subject) {
			return (static_cast<uint64_t>(kind) << 56) | (subject.Id & 0x00FFFFFFFFFFFFFFull);
		}

		// Removes the dead entries from one list, once nothing is walking it.
		static void Compact(std::vector<Connection> &connections);

		std::unordered_map<uint64_t, std::vector<Connection>> Lists;

		// Which list a handle is in, so `Disconnect` needs no scan of every
		// signal in the world.
		std::unordered_map<ConnectionId, uint64_t> Owners;

		// The subjects that hold a connection, per kind. What `Any` asks.
		std::unordered_map<uint8_t, std::vector<ecs::Entity>> SubjectOrder;

		// How deep a fire is, so a nested one does not compact a list an outer
		// fire is still walking.
		int Firing = 0;

		ConnectionId NextId = 1;
	};
}
