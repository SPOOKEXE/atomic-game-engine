#pragma once

// arch-waiver public-header: forward studio API. Play-mode integrations use
// this complete local session contract.

// The client half of a Play run, in the editor's own process.
//
// **`RunMode::Play` has claimed since v0.7 to be "both halves in one process,
// the arrangement `HostRole::OfBoth` describes" - and until this it was one
// half wearing both hats.** The world ticked with `IsServer()` and `IsClient()`
// both true, which is what a single-player process looks like from a script; but
// there was no replica anywhere, so nothing a client would actually *see* was
// ever produced. A property that never crossed a wire looked identical to one
// that did, and the first place that shows is a game that works in the studio
// and not on a server.
//
// This is the other half: an `Authority` over the world being played and a
// `Replica` of it in a second world, with **nothing in between them**. No
// datagram, no header, no cipher, no window - the bytes the authority produced
// are the bytes the replica reads, in the order they were produced. That is
// `mono.unified_tests`'s arrangement exactly, and it is deliberately the
// same one: a second way to stand the two halves up in one process would be a
// second thing to keep in step with what replication means.
//
// ## Why a second world rather than a second view of one
//
// A viewport per world already exists, so the cheap-looking answer is to point
// the second viewport at the same world and call one of them "the client". That
// is a picture of the same rows drawn twice. **The whole value of this panel is
// the difference between the two** - a part that moved on the server and has not
// arrived, a colour that never crossed because nothing marked it dirty, a
// creation the client has not been told about. Two views of one store cannot
// show any of that, because there is only one answer in the process.
//
// So the replica is a real `world::World` holding real rows applied from real
// messages, and what the second viewport draws is what a connected client would
// have drawn.
//
// ## What it is not
//
// **Not a network test.** There is no loss, no reordering and no latency here
// beyond the one tick the pipeline costs; `mono.unified_tests` takes
// `--drop` for that and `mono.server`/`mono.client` over a socket is the real
// thing. What this catches is the class of bug that survives a perfect link:
// state that is never sent at all.
//
// **Not authored content.** The replica world is created when Play starts and
// destroyed when Stop does. It is never written to a game file, never renamed,
// never edited and never idle-closed - see `Editor::IsReplicaWorld`.
//
// @tier L12 · client

#include <engine/ecs/Entity.hpp>
#include <engine/game/Play.hpp>
#include <engine/net/Conditions.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/InputRepeats.hpp>
#include <engine/replication/LinkHistory.hpp>
#include <engine/replication/Prediction.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/CameraContinuation.hpp>
#include <engine/scene/characters/ToolActivation.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/script/ComputeBridgeFwd.hpp>
#include <engine/script/PortalTransfer.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/world/World.hpp>

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <studio/PlayWire.hpp>
#include <utility>
#include <vector>

namespace engine::world {
	class Universe;
}

namespace engine::script {
	struct NodeGraphHost;
	class Debugger;
	class Runtime;
}

namespace engine::gui {
	struct GuiEvent;
}

namespace studio {

	// Host-local lookup result. Neither handle is sent to the other world.
	struct PortalLinkArrival {
		// Stable identifier for world.
		engine::world::WorldId World;
		// Player entity associated with this record.
		engine::ecs::Entity Player;
	};

	// What the last step moved, for the panel that shows the two side by side.
	//
	// @since v0.7
	struct LinkReport {
		// The server tick the last publish described.
		uint64_t Tick = 0;

		// The last tick the replica holds in full.
		//
		// Behind `Tick` by one step in the ordinary case, because a message
		// produced this step is applied this step and acknowledged the next.
		//
		// **Zero is not "never joined", and reading it that way is a mistake
		// this file made first.** A run publishes before its world has ticked,
		// so the join snapshot is stamped tick 0 and a world that has not
		// changed since leaves this at zero for ever - which is correct, and is
		// what a scene with no systems in it looks like. `ClientEntities` is the
		// field that answers whether anything arrived; this one answers when.
		uint64_t Applied = 0;

		// Messages handed over on the last step.
		size_t Messages = 0;

		// What those messages weighed, in bytes.
		size_t Bytes = 0;

		// Rows the last publish held back because the tick's byte budget was spent.
		size_t Deferred = 0;

		// Component rows hashed for this link's last publication round.
		size_t SignedRows = 0;

		// Source or encoded bytes hashed for that publication round.
		size_t SignedBytes = 0;

		// The largest single message, which is the number that says whether a
		// tick would have crossed a real link. `net` adds a header and a tag to
		// each of these, so a figure near the message limit is already one that
		// would not fit.
		size_t LargestMessage = 0;

		// Messages since the run started.
		uint64_t TotalMessages = 0;

		// What all of them weighed, in bytes.
		uint64_t TotalBytes = 0;

		// Entities carrying a `scene::Transform` on each side.
		//
		// **The first place a divergence shows, and the cheapest.** Equal counts
		// with a blank client view is a drawing problem; unequal counts is a
		// replication one, and the two have nothing to do with each other.
		size_t ServerEntities = 0;

		// The replica's side of that comparison.
		size_t ClientEntities = 0;

		// Every message delivered over the run, by kind: server to replica
		// (weather clock anchors count as unnamed) and the replica's
		// acknowledgements back. Cumulative, like `TotalBytes`.
		engine::replication::TrafficBreakdown Downstream;
		engine::replication::TrafficBreakdown Upstream;
	};

	// An authority over one world and a replica of it in another.
	//
	// Built by `Editor::BeginRun` for `RunMode::Play`, stepped once per tick
	// after the universe has ticked, and torn down by `Editor::EndRun`.
	//
	// @since v0.7
	class PlayLink {
	  public:
		// A host lookup borrowed only during Step, inside the authority's world scope.
		using RuntimeLookup = std::function<engine::script::Runtime *(engine::world::WorldId)>;
		PlayLink();
		~PlayLink() = default;

		PlayLink(const PlayLink &) = delete;
		PlayLink &operator=(const PlayLink &) = delete;

		// Binds renderer compute factories before starting a replica runtime.
		void SetComputeHost(engine::script::ComputeWorldBridgeFactory factory) {
			ComputeHost = std::move(factory);
		}

		// Engine graphs the replica's scripts can open.
		void SetNodeGraphHost(std::shared_ptr<const engine::script::NodeGraphHost> host) {
			NodeGraphs = std::move(host);
		}

		// Sets the breakpoints the client's runtime starts with. Its scripts
		// arrive after `Start`, so none runs before they are in place.
		//
		// @param list Borrowed for the life of this link, or null.
		// @since v0.28
		void SetBreakpoints(const engine::script::Debugger *list) {
			Breakpoints = list;
		}

		// Whether the client's scripts are sampled by source line, from their first
		// line on when set before `Start`. A portal arrival keeps the setting.
		//
		// @since v0.28
		void SetScriptProfiling(bool enabled);

		// The runtime of the client's own scripts, or null when none runs.
		//
		// @since v0.28
		std::shared_ptr<engine::script::Runtime> ReplicaRuntime() const {
			return ReplicaRuntime_.lock();
		}

		// Creates the replica world beside `authority` and admits a client.
		//
		// The new world takes the authority's name with a suffix, is marked as a
		// replica in both of the ways v0.6 settled - `world::Replica` for the
		// buses and `Store::SetAdoptOnly` for the storage - and gets the
		// client's presentation seam so that it has a draw list to publish.
		//
		// @param universe  The editor's universe. Gains one world.
		// @param authority The world being played.
		// @param tickRate  The authority's rate, which is what the replica's
		//        interpolation delay is measured against. **Not the frame rate**:
		//        a delay in ticks against a frame rate is a delay that changes
		//        when the display does.
		// @param error     Filled when this returns false.
		// @param label     What to call this client, appended to the authority's
		//        name. **A world's name is its identity to the whole universe**
		//        - rule 4 - so two clients that took one name would be two
		//        worlds nothing could tell apart, in a panel or in a recording.
		// @return `false` when the replica world could not be created.
		// @param adopt     A `Player` already in `authority` to take over rather
		//        than admitting a new one. **What makes a teleport followable**:
		//        the destination world has already rebuilt the player from the
		//        arriving payload, and a link that admitted a second one would
		//        put the same person in the world twice.
		bool Start(
			engine::world::Universe &universe,
			engine::world::WorldId authority,
			double tickRate,
			std::string &error,
			std::string_view label = "client",
			engine::ecs::Entity adopt = engine::ecs::Entity{}
		);

		// Observe before replacing the replica's departing body. A portal receipt
		// remains authoritative while the destination finishes its commit.
		void ObservePortalTransfer(engine::world::Universe &universe);
		// Borrows the latest authoritative portal receipt while arrival is in progress.
		const std::optional<engine::script::PortalTransferReceipt> &PortalTransfer() const {
			return PortalTransfer_;
		}
		// Finds the local replica arrival associated with the retained portal receipt.
		std::optional<PortalLinkArrival> FindPortalArrival(engine::world::Universe &universe) const;
		// Resolves the exact receipt and carries the viewer's camera to the new rig.
		// Failure leaves the departing link running and creates no replacement body.
		bool StartAfterPortal(
			engine::world::Universe &universe, const PlayLink &departing, double tickRate, std::string &error
		);
		// Keeps the departing view alive while the new replica receives its initial
		// snapshot. Returns ownership only after its camera can follow the new rig.
		std::unique_ptr<PlayLink>
		AdvancePortalArrival(engine::world::Universe &universe, double tickRate, std::string &error);

		// How many frames this client's player has been missing for.
		//
		// **A teleport is not instant and cannot be**, which is what this
		// counts. The departure destroys the player during a tick; the envelope
		// is routed at that tick's barrier; the destination admits the arrival
		// when *its* script heartbeat next pumps its inbox - so there is a
		// window, at least one tick wide, where the player is in neither world.
		// An editor that declared the client lost on the first frame of that
		// window would kill every teleport it followed, which is exactly what it
		// did before this existed.
		//
		// Reset by arriving. Read by `Editor::FollowTeleports`.
		int &Missing() {
			return Missing_;
		}

		// What this client's player is called.
		//
		// Used for display and legacy teleport matching. Portal arrivals use
		// the exact transfer receipt, since unrelated players can share a label.
		const std::string &PlayerName() const {
			return PlayerName_;
		}

		// Publishes this tick, hands the messages over, and acknowledges.
		//
		// **Called after `Universe::Tick` and before the next one**, which is the
		// only window where the dirty bits describe the tick that just ran - a
		// world clears them at the *start* of a tick, so reading them later is
		// how a tick's worth of movement goes missing. `mono.server` says the
		// same thing at its own publish and for the same reason.
		//
		// Does nothing when the link was never started.
		//
		// @param universe The editor's universe.
		// @param runtimeOf Scoped authority runtime lookup for copied client events.
		void Step(engine::world::Universe &universe, const RuntimeLookup &runtimeOf = {});
		// Delivers final suspension anchors and unfinished joins without running inputs,
		// respawns or scripts. Direct in-process delivery has zero transport RTT.
		bool FlushPausedState(engine::world::Universe &universe);

		// Publishes paused links in one explicit round without running simulation.
		// @param universe The editor's universe.
		// @param links Paused links to publish and deliver together.
		// @return The number of links that delivered messages or clock anchors.
		static size_t FlushPausedMany(engine::world::Universe &universe, std::span<PlayLink *const> links);

		// Steps independent in-process clients together. Their authority signing
		// work is submitted as one engine batch across all served scenes.
		static void StepMany(
			engine::world::Universe &universe,
			std::span<PlayLink *const> links,
			const RuntimeLookup &runtimeOf = {}
		);

		// Tells each authority where its clients look from, so that its origin follows an
		// eye that flies without a body. Once a frame, before the universe ticks.
		static void TellEyes(engine::world::Universe &universe, std::span<PlayLink *const> links);

		// Moves each replica to its authority's origin. A panel draws the authority's
		// ground through the replica's eye, and a tick that moved the origin would leave the
		// two whole steps apart until the next message. Once a frame, after the universe ticked.
		static void AlignOrigins(engine::world::Universe &universe, std::span<PlayLink *const> links);

		// Puts this client on a simulated network, or takes it off one.
		//
		// The first profile that does anything stands a `PlayWire` up, and the
		// link stays on it until it stops: going back to handing messages across
		// would let a new one pass those still on the way.
		//
		// Called again with other conditions, it changes them on the spot. Before
		// `Start` it is remembered and applied there.
		// @since v0.28
		void SetNetwork(const engine::net::NetworkSetup &network);

		// Loses everything both ways for this long. Does nothing on a direct
		// link.
		//
		// @since v0.28
		void InterruptNetwork(double seconds);

		// Moves the link's clock on. Once a frame, before `StepMany` or
		// `FlushPausedMany`.
		//
		// @since v0.28
		void AdvanceNetwork(double seconds);

		// What this client's connection did over the last minute. A direct link
		// has no datagrams, so its bytes are those of the messages and its other
		// link counters are zero.
		//
		// @since v0.28
		const engine::replication::LinkHistory &History() const {
			return History_;
		}

		// Copies viewport input into this replica's local script queue.
		// The replica scheduler owns the runtime; this link never prolongs its lifetime.
		//
		// @param events Events from this replica's compiled GUI.
		// @return Whether a live replica runtime accepted the events.
		bool DeliverGuiEvents(std::span<const engine::gui::GuiEvent> events);

		// Destroys the replica world and forgets the client.
		//
		// @param universe The editor's universe.
		void Stop(engine::world::Universe &universe);

		// The replica world, or an invalid handle when there is none.
		engine::world::WorldId ReplicaWorld() const {
			return Replica_;
		}

		// Process-local incarnation of the last replica store, or zero before starting.
		uint64_t ReplicaIdentity() const {
			return ReplicaIdentity_;
		}

		// Incarnation of the live replica runtime, or zero if none is active.
		uint64_t ReplicaRuntimeIdentity() const;

		// The world this client is a client *of*.
		//
		// **Not the same as the run's world once a teleport has been followed**,
		// and that difference is a bug this accessor exists to have prevented: a
		// link that moved to another scene still belongs to the run that started
		// it, so asking the run's world whether this client's player is alive
		// answers "no" for ever and follows the same teleport every frame.
		engine::world::WorldId AuthorityWorld() const {
			return Authority_;
		}

		// Whether this link is running.
		bool IsRunning() const {
			return Replica_.IsValid();
		}

		// The `Player` this client is, in the *authority's* world.
		//
		// **The authority's handle, and a replica's handle for the same thing.**
		// A replica applies structure with the entity ids it was sent, so the
		// two ends agree on numbering by construction - `game::JoinNotice` says
		// the same about a real wire, and it is what lets one handle be looked
		// up in either store.
		//
		// Null for a world with no `Players` service, which is every scene
		// nobody furnished.
		engine::ecs::Entity Player() const {
			return Player_;
		}

		// What the last step moved.
		const LinkReport &Report() const {
			return Last;
		}

	  private:
		engine::script::ComputeWorldBridgeFactory ComputeHost{};
		std::shared_ptr<const engine::script::NodeGraphHost> NodeGraphs{};
		const engine::script::Debugger *Breakpoints = nullptr;
		bool ProfileSources = false;
		engine::world::WorldId Authority_;
		engine::world::WorldId Replica_;
		uint64_t ReplicaIdentity_ = 0;

		engine::replication::Authority Server;
		engine::replication::Replica Client;
		engine::replication::ClientId Handle;
		// Last copied weather publication admitted by this link, independent of simulation tick acks.
		uint64_t WeatherPublication_ = 0;
		std::weak_ptr<engine::script::Runtime> ReplicaRuntime_;

		// RemoteEvent envelopes on the way to the authority, copied out of the
		// replica and accepted there within the same step.
		std::vector<std::vector<std::byte>> RemoteRequests_;

		// What the authority has for this player alone, in order: RemoteEvents,
		// chat and teleport messages. Sent after a publish, to be heard after it.
		std::deque<std::vector<std::byte>> Pushes_;
		// Those the replica may hear now.
		std::vector<std::vector<std::byte>> Heard_;

		// Chat crossing this link: the replica's queued sends, submitted at the
		// authority as `Player_`. Copies, never handles.
		std::vector<engine::script::TextChatSendRequest> ChatSends_;

		// The locale the replica shows, told to the authority as `Player_`'s.
		std::string Locale_;

		// The replica's queued uses of the held tool, offered to the authority
		// as `Player_`.
		std::vector<engine::scene::ToolActivationRequest> ToolUses_;

		// The replica's teleport requests, framed by `game/TeleportFollow.hpp` as a
		// socket would carry them.
		std::vector<std::vector<std::byte>> TeleportRequests_;
		// How far into the authority's teleport log this client has been told.
		uint64_t TeleportCursor_ = 1;

		// The player this client was given, in the authority's world.
		engine::ecs::Entity Player_;

		// The simulated network, once one was chosen, and what this link keeps to
		// use it: the setup, the move messages that arrived and wait for the
		// authority, the tick the last of them was applied on, and the locale the
		// authority was last told.
		//@{
		engine::net::NetworkSetup Network_;
		std::unique_ptr<PlayWire> Wire_;
		std::vector<PlayWire::Message> MovesArrived_;
		uint64_t MovesArrivedAt_ = 0;
		std::string LocaleSent_;
		std::vector<std::byte> AcknowledgementSent_;
		double TickRate_ = 0.0;
		//@}

		// The link's own clock, and its record. A direct link counts replication
		// messages alone, and a simulated one everything it carries.
		//@{
		double NetworkSeconds_ = 0.0;
		engine::replication::LinkHistory History_;
		engine::replication::TrafficBreakdown Up_;
		engine::replication::TrafficBreakdown Down_;
		//@}

		// Queues one message for the authority on the simulated network.
		void SendUp(std::span<const std::byte> message);

		// Sends what the replica produced, and sorts what reached the authority
		// into the same lists a direct link fills. Does nothing on a direct link.
		void CrossUp();

		// Applies the moves that arrived over a simulated network.
		void ApplyArrivedMoves(engine::ecs::Store &authority);

		// Sends `Pushes_` as far as the authority lets it, each to be heard after
		// the publish that was just made. The rest goes with a later one.
		void Push();

		// Holds one message for this player until the replica has the world it goes
		// after, or puts it in `Heard_`.
		void Await(engine::replication::User &&message);

		// Moves the messages whose world is there to `Heard_`.
		void TakeReady();

		// Sends one publish and what was addressed to this player alone, and
		// takes in what reached the replica. Messages to this player come back in
		// `Heard_` once their world is there, whatever they are.
		//
		// @return The replication messages that arrived, for the replica to apply.
		std::vector<PlayWire::Message> CrossDown(std::vector<std::vector<std::byte>> &clockAnchors);

		// Applies replication messages and whatever else came for this player.
		void
		Deliver(engine::ecs::Store &replica, std::span<const PlayWire::Message> messages, LinkReport &report);

		// Tells the authority what the replica holds.
		void Acknowledge(LinkReport &report);

		// How far the client may walk ahead of the authority's last word.
		size_t PredictedMoves() const;

		// Adds to the record when it is due.
		void Record(const engine::ecs::Store &replica);

		// The owning client's moves the authority has not simulated yet. The
		// replica draws its own character from `client::LocalPlayerPrediction`,
		// and every snapshot resets that prediction to the authority's pose and
		// replays these, so the authority only corrects what the client drew.
		engine::replication::Prediction Moves_;
		// Number of the newest move, which counts replica ticks.
		uint64_t MoveSequence_ = 0;
		// What a simulated network carries of them twice.
		engine::replication::InputRepeats Repeats_;
		// Replica tick the newest move was read on.
		uint64_t MoveReadTick_ = 0;
		// Each move applied to the authority and the authority tick it was
		// applied on, oldest first. A snapshot of a later tick has simulated it.
		std::vector<std::pair<uint64_t, uint64_t>> MovesApplied_;
		// The replica's visibility answer, reused while the tree holds still.
		engine::scene::ClientVisibilityCache Visibility_;
		// Authority entities tagged `TransientComponent`, ascending by id. Filled on
		// the owner thread before each publish by `GatherTransient`, because the
		// interest selector runs on a worker and cannot walk a column.
		std::vector<engine::ecs::Entity> Transient_;
		void GatherTransient(engine::ecs::Store &store);
		// What of a planet's dug ground its player is near, settled beside it.
		engine::scene::TerrainInterest TerrainEdits_;

		// Display label used by legacy teleport following.
		std::string PlayerName_;
		std::optional<engine::script::PortalTransferReceipt> PortalTransfer_;
		std::optional<engine::scene::CameraContinuation> DepartingCamera_;
		std::optional<engine::scene::CameraContinuation> ArrivingCamera_;
		std::unique_ptr<PlayLink> PortalSuccessor_;

		// Frames since this client's player stopped being anywhere.
		int Missing_ = 0;

		LinkReport Last;
	};
}
