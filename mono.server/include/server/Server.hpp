#pragma once

// Headless server-owned tick, world set and shutdown path.

#include <engine/control/HookClient.hpp>
#include <engine/control/Server.hpp>
#include <engine/control/Surface.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/dashboard/Dashboard.hpp>
#include <engine/datastore/Backend.hpp>
#include <engine/datastore/Http.hpp>
#include <engine/datastore/Provider.hpp>
#include <engine/delivery/Source.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/game/ScriptNetwork.hpp>
#include <engine/net/Conditions.hpp>
#include <engine/net/Transport.hpp>
#include <engine/net/Wire.hpp>
#include <engine/net/quic/Certificate.hpp>
#include <engine/physics/OwnedState.hpp>
#include <engine/replication/LinkHistory.hpp>
#include <engine/replication/Listener.hpp>
#include <engine/replication/Observation.hpp>
#include <engine/scene/environment/UpscaleOptions.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/world/CellSpill.hpp>
#include <engine/world/Checkpoint.hpp>
#include <engine/world/DataFactory.hpp>
#include <engine/world/DataStore.hpp>
#include <engine/world/Driver.hpp>
#include <engine/world/HostLink.hpp>
#include <engine/world/Lifecycle.hpp>
#include <engine/world/PresentationPeer.hpp>
#include <engine/world/PresentationRelay.hpp>
#include <engine/world/PresentationStream.hpp>
#include <engine/world/Recording.hpp>
#include <engine/world/Universe.hpp>

#include <cstdint>
#include <deque>
#include <discord/Link.hpp>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <network/Advert.hpp>
#include <network/Presence.hpp>
#include <optional>
#include <server/PortalJournal.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The content attachment is held by pointer and named nowhere else in this
// header - see `Server::~Server`.
namespace cdn {
	class Origin;
	class Service;
}

namespace engine::assets {
	class GrantKey;
}

namespace engine::scene {
	class TerrainInterest;
	struct ClientVisibilitySurvey;
	struct CollisionShapes;
	struct PlanetMaps;
	struct RootMotionClips;
	struct SoundLengths;
}

namespace engine::game {
	class OpenedProject;
	struct ShardFollowMessage;
}

namespace engine::orchestration {
	class HostGate;
}

namespace server {
	class CellInterest;
	class ViewerRegion;
	class ContentRelay;
	struct ShardClients;
	class ObservationSink;
	class FrameProfiler;
	struct ContentRelayStatistics;
}

namespace server {

	// Which way this server gives its clients content.
	//
	// **A field rather than two server classes**, which is `cdn::CDNSettings`'
	// rule one layer up: the moment the mode is a *type*, moving between them is
	// a rebuild rather than a configuration change, and which way a server
	// serves content has to stay a deployment decision.
	//
	// @since v0.16
	enum class ContentMode : uint8_t {
		// This server holds the origin connection and streams content to its
		// clients over the game link they already have.
		//
		// **The default**, because it is the deployment that asks least of a
		// player's network: one port, already reached, already admitted. The
		// client has no authority in it - it may ask and it may ask again, and
		// `ContentRelay` decides how often.
		Relay,

		// This server tells clients where the origins are and they fetch for
		// themselves, presenting the grant it issued them.
		Redirect,
	};

	// Returns a stable, human-readable name for a content mode.
	//
	// @param mode The mode to name.
	// @return A view valid for the lifetime of the process.
	// @since v0.16
	const char *Describe(ContentMode mode);

	// Parses what `server.content-mode` was set to.
	//
	// @param text The setting's value.
	// @return The mode, or nothing when the text names neither.
	// @since v0.16
	std::optional<ContentMode> ContentModeOf(std::string_view text);

	// Command-line configuration copied into Server during Initialise.
	struct Options {
		// The loopback port the control surface listens on, or -1 for off.
		//
		// Unauthenticated world control; disabled by default.
		int ControlPort = -1;

		// The loopback port of the page with the profilers' graphs, or -1 for off. A host that
		// a driver started opens none: its driver has one, and both would want the same port.
		//
		// @since v0.28
		int DashboardPort = -1;

		// Starts with no compatibility world and exposes one MCP-owned world at a
		// time through the engine data-factory lifecycle service. This mode is
		// deliberately headless and isolated from game hosting and replication.
		bool DataFactory = false;

		// Ticks per second. A world ticks at its own rate; this is the rate the
		// one world this version hosts runs at.
		double TickRate = 30.0;

		// Physics steps per second, and snapshots published per second, for the
		// worlds this program creates itself. Zero follows `TickRate`.
		//
		// **Only for the worlds this program creates.** A `.agame` carries a
		// rate per world and those win, for the reason `TickRate` does not
		// overwrite them either: a scene authored to solve at 30 should solve
		// at 30 whoever hosts it. `world::WorldSettings` documents what the two
		// numbers mean.
		//@{
		double PhysicsTickRate = 0.0;
		double ReplicationTickRate = 0.0;
		//@}

		// How the clients are asked to upscale, as it was typed: what is named goes onto the
		// Lighting of every world this program starts, over what the world was saved with. The
		// game's scripts and each player may still say otherwise.
		engine::scene::UpscaleWords Upscale;

		// Cubes in the default Luau scene when no game file is supplied.
		uint32_t Entities = 4096;

		// -1 runs until stopped. A tick budget is what makes the server usable
		// from a test or a CI job. A world that faults ends the run early.
		int64_t MaximumTicks = -1;

		// Run for this long, then drain and exit. Zero means run until stopped.
		double Seconds = 0.0;

		// Run every tick back to back instead of pacing to TickRate. For
		// measuring the simulation rather than the sleep between ticks.
		bool Unpaced = false;

		// Pins real time to this Unix second, or negative for the live clock.
		// `--wall-clock`, which `just determinism` and `just replay-check` pass
		// so two runs agree on every date a script reads. See
		// `world::UniverseSettings::WallClockEpoch`.
		double WallClock = -1.0;

		// Seconds between renewals of a routed portal departure's lease request,
		// until its destination confirms adoption. Tests shorten it so they can
		// watch a renewal without waiting out the real period.
		double PortalLeaseRenewSeconds = 5.0;

		// Whether to manage world lifetime at all.
		//
		// **Off by default, and that is the whole reason this is a setting.**
		// `world::DecideLifecycle` holds the idle policy, so an editor and a
		// server cannot disagree about when a world closes. But suspension is a
		// behaviour change to the one program
		// whose output `just determinism` and `just replay-check` compare byte
		// for byte. Off by default makes those comparisons unaffected by
		// construction rather than by the runs happening to be short.
		//
		// The policy is not repeated here. What a host supplies is what only it
		// can know - whether a world is occupied - and for a server that is a
		// player standing in it.
		//
		// @since v0.13
		bool ManageWorldLifetime = false;

		// When an empty world stops ticking, once management is on.
		//
		// **`Never` is a real answer rather than a way of switching this off.**
		// A world can be empty of players and full of things that have to keep
		// happening - NPCs on a route, an economy, a countdown between rounds.
		// `world::IdleSleep` says why that is an enum instead of a very large
		// number.
		//
		// @since v0.13
		engine::world::IdleSleep IdleSleepMode = engine::world::IdleSleep::Timeout;

		// How long a world may sit empty under `IdleSleep::Timeout`.
		//
		// Clamped by the decision to `world::MAXIMUM_IDLE_LIMIT_SECONDS`.
		//
		// @since v0.13
		double IdleCloseSeconds = engine::world::DEFAULT_IDLE_LIMIT_SECONDS;

		// The scene to host. Empty loads the default Luau scene.
		//
		// Scene script loaded with the same path as the client.
		std::string GamePath;

		// Read assets from here instead of from beside the binary. Empty means
		// the default location. Set once during Initialise, before anything has
		// resolved a path through it.
		std::filesystem::path AssetsDirectory;

		// Root holding isolated mock and live files in the selected backend.
		// Empty keeps the process-local store used before persistence existed.
		std::filesystem::path DataStoreRoot;

		// The adapter assigned to the default logical datastore.
		engine::datastore::Provider DataStoreProvider = engine::datastore::Provider::File;

		// The local provider's durable file format. Ignored by HTTP.
		engine::datastore::Backend DataStoreBackend = engine::datastore::Backend::Binary;

		// Whether an operator or embedding API chose any DataStore field. A
		// universe manifest fills the defaults only when this is false.
		bool DataStoreConfigured = false;

		// Mock and live never share a file, even under one configured root.
		engine::world::SharedStoreEnvironment DataStoreEnvironment =
			engine::world::SharedStoreEnvironment::Live;

		// Remote provider connection. Used only when DataStoreProvider is HTTP.
		engine::datastore::HttpDataStoreSettings HttpDataStore;

		// Write a recording of the run here. Empty means record nothing.
		//
		// A recording is one snapshot plus every envelope applied since, which
		// is complete because a world is deterministic given its state and its
		// inbox. Reading it back reproduces the run exactly - same binary, same
		// machine.
		std::filesystem::path RecordPath;

		// Replay this recording instead of simulating.
		//
		// The world's own outbox is discarded for each replayed barrier, since
		// a replayed world re-derives the same requests and applying both
		// copies would double every operation.
		std::filesystem::path ReplayPath;

		// Write a folded-stack profile of the whole run here. Empty writes none.
		//
		// **A whole run rather than a window, which is what distinguishes it
		// from `--graph`.** `FrameGraph`'s retained history is five seconds deep
		// and keeps one worst reading per span name; a folded capture keeps the
		// call tree and accumulates it for as long as the server runs, which is
		// what a flamegraph of a load test needs. `scripts/flamegraph.py` turns
		// the file into an SVG.
		//
		// Turning it on turns frame collection on with it - a profile of a run
		// nobody collected is an empty file - so a run that names one is a run
		// paying the collector's cost. That is a measurement, not a deployment.
		//
		// @since v0.16
		std::filesystem::path ProfilePath;

		// Collect the frame graph and keep the last ten ticks of it. In a terminal
		// Q and E print them as raw, q50, q90 or max, and F1 saves all four. The
		// control tool `frame_statistics` starts the same collection later.
		//
		// @since v0.28
		bool WatchFrames = false;

		// Write what each tick updated here when the run ends, and what of it was for
		// nothing: JSON for a `.json` path, otherwise Markdown. Empty writes none. It
		// covers this process, and each child host writes its own beside it.
		//
		// @since v0.28
		std::filesystem::path UpdatesReport;
		// Seconds of the run left out of it. What loading does happens once.
		double UpdatesAfter = 5.0;

		// Benchmark report of `BenchmarkSeconds` of ticks, measured after the warm-up.
		std::filesystem::path BenchmarkReport;
		// Minimum wall-clock interval; tick and replay limits still end the run.
		double BenchmarkSeconds = 5.0;
		// Seconds a benchmark run goes on before it is measured.
		double BenchmarkWarmup = 10.0;
		// Warm up and measure only after a viewer is admitted, and end when it leaves.
		bool BenchmarkWaitForClient = false;

		// Ticks between windowed snapshots of `ProfilePath`, each written beside it
		// as `<stem>.window<NNNNN><extension>`. Zero writes none.
		//
		// **A cumulative writer sampled periodically, not a second collector.**
		// `FrameGraph::WriteFolded` reads the running total without clearing it, so
		// two snapshots N ticks apart subtract into exactly that window's folded
		// stacks - `scripts/flamegraph.py --average` does the subtracting. Nothing
		// here has to know that; it only has to sample on a schedule.
		//
		// Ignored when `ProfilePath` is empty, for the same reason `ProfilePath`
		// alone turns collection on: a window of a profile nobody asked for is
		// still a cost with nothing measuring it.
		//
		// @since v0.18
		uint64_t ProfileWindowTicks = 0;

		// Seconds between periodic `core::Metrics` reports. Zero writes none.
		//
		// **The headless server counted things for ten versions and read none
		// of them.** `cdn`, `assets`, `delivery`, `net` and `replication` all
		// write into `core::Metrics`; the only reader in the tree was the
		// client's F5 overlay, which a server does not have. So every counter a
		// host produced went into a sink and was thrown away at exit -
		// `docs/retired/ARCH_REVIEW.md` §G2.
		//
		// **Off by default, and that is deliberate rather than timid.** A report
		// on a schedule is output nobody asked for, and a host's log is scraped:
		// `just stress` reads the tick line out of it. A run that wants the
		// numbers says so, and gets them on the interval it named.
		//
		// The final report at shutdown is **not** gated by this. It costs one
		// snapshot at the end of a run that is already over, and a counter
		// nobody can see is the whole finding.
		//
		// @since v0.19
		double MetricsReportSeconds = 0.0;

		// Write a heap report here when the run ends. Empty writes none.
		//
		// Turning it on turns heap sampling on, for the reason `ProfilePath`
		// turns frame collection on: a run given the flag and nothing else would
		// retain no readings and then report that it had nothing to fit a slope
		// to.
		//
		// **The server is the process this matters most on.** A client is
		// restarted when somebody closes it; a host runs for days, so a leak
		// that is a rounding error over a session is the thing that ends the
		// process over a weekend.
		//
		// @since v0.18
		std::filesystem::path HeapReport;

		// Host the world in a universe that permits several. Named worlds are
		// the unit a supervisor grants and revokes. Above one, a headless server
		// keeps the driver process for presentation and coordination, then spreads
		// every world across physical-core-bound child processes.
		uint32_t Worlds = 1;

		// Run as a supervised host under a driver, rather than as a driver.
		//
		// Empty means driver; set means this process is a supervised host.
		std::string HostName;
		// Private launch mode: the driver supplies fixed frame deltas and phases.
		bool HostTickExchange = false;
		// Optional Client executable. Each listening host launches one live image producer.
		std::filesystem::path PresentationProgram;

		// Directory for physics and portal observation records, one JSONL file per
		// process. Hosts inherit it. Empty leaves observation files off.
		std::filesystem::path ObserveDirectory;

		// Default trace id stamped on portal observation records. Zero is untraced.
		uint64_t ObserveTrace = 0;

		// The worlds this host was granted, by name.
		//
		// Names rather than ids: an id is an index into one process's registry
		// and means something else here. Empty with `HostName` set is an error
		// unless `AwaitGrants` says the worlds come later: a supervisor that
		// granted nothing has a bug in its plan.
		std::vector<std::string> HostWorlds;

		// Worlds to place into supervised host processes rather than hold here.
		//
		// The driver still routes every bus operation, so a world's behaviour
		// does not change when it moves to another address space. Automatic
		// multi-world placement fills this list before the driver starts.
		std::vector<std::string> RemoteWorlds;

		// A world of the game to run as several, by cell, as `Town=x:0` or
		// `Town=z:-4,12`. Empty splits none.
		//
		// The shards are the worlds `Town`, `Town~1` and so on. One that
		// `RemoteWorlds` names runs on a host, and the others here on threads of
		// their own. With `Listening` all but the first have to be on hosts. A
		// player goes to the shard their spawn is in, and a body to the one it moves
		// into. Experimental. A host that joins has to be given the same value.
		std::string SplitWorld;

		// What the ticks of one shard may cost on average, in milliseconds. A shard that
		// stays over it gives cells at its border to a neighbour with room. Zero moves
		// none, and only the driver reads it.
		double ShardBudgetMilliseconds = 0.0;

		// How many reserved servers may run at once. Each is a host process
		// started by the first teleport to it, which ends once it has stood
		// empty for `ReservedServerIdleSeconds`. Zero starts none, and
		// `TeleportService:ReserveServerAsync` then refuses.
		uint32_t ReservedServers = 0;
		double ReservedServerIdleSeconds = 60.0;

		// The TCP port hosts on other machines join on, zero for any free one, or
		// -1 to accept none.
		//
		// With it set, `RemoteWorlds` are given to the hosts that join rather than
		// to processes started here. A host that dies loses its worlds to another
		// one. `HostKey` is required, because whoever joins runs the game.
		int AcceptHostsPort = -1;

		// What a driver and the hosts that join it both have to hold, as 64 hex
		// characters of random bytes. Neither end says anything to a peer that
		// does not prove it.
		std::string HostKey;

		// How many hosts to wait for before the first world is placed, so the
		// first to join does not take them all. After half a minute the worlds
		// go to whoever came.
		uint32_t GatherHosts = 1;

		// How long a world waits for a joined host before one is started on this
		// machine. Negative never starts one.
		double SpawnHostsAfterSeconds = -1.0;

		// Seconds between the copies of each hosted world its driver keeps. Zero
		// keeps none.
		//
		// A world that loses its host then starts again from its last copy rather
		// than from the game. Its scripts start from their first line either way,
		// so a script that builds part of the world has to look for what is
		// already there.
		double CheckpointSeconds = 0.0;

		// Where the streaming cells nobody is near are put while this process
		// runs, and how much of them. Nothing there outlives the run.
		engine::world::CellSpillSettings CellSpill;

		// The driver to join as a host, as `host:port`. The driver decides the
		// rates and which worlds this process gets.
		std::string JoinAddress;

		// The numeric address clients reach this host at, when it is not the one
		// the driver sees it under.
		std::string HostAddress;

		// Starts this host without worlds and waits to be given them. Set by a
		// driver for the hosts it starts, and always on for one that joins.
		bool AwaitGrants = false;

		// How many `Shared` worlds may sit in one host. For a host that joins a
		// driver, how many it offers to hold. A listening host holds one.
		uint32_t WorldsPerHost = 8;

		// The program a host runs. Empty means this executable.
		std::filesystem::path HostProgram;

		// How many processes share this machine, including this one.
		//
		// Zero lets the driver size one shared worker budget for all processes.
		uint32_t Processes = 0;

		// Physical-core slot assigned by the driver. UINT32_MAX means no binding.
		// Host children receive this through their private launch protocol.
		uint32_t PhysicalCore = UINT32_MAX;

		// Stable one-based child index assigned by the driver. Zero is main.
		// Used to keep per-process diagnostic files distinct.
		uint32_t ProcessIndex = 0;

		// Whether to serve the primary world to clients at all.
		//
		// Off by default, and that is what every existing recipe and test gets:
		// a server that opened a socket because nobody said not to would be a
		// behaviour change in the determinism run, and a port bound by accident
		// is a port somebody else cannot bind.
		//
		// **A host that listens holds one world and is the only process that
		// serves it.** Two processes each streaming the same world is the split
		// brain the federated universe exists to prevent.
		bool Listening = false;

		// The UDP port to serve on. Only read when `Listening`.
		//
		// Zero binds an ephemeral port, which is a real answer rather than a
		// way of saying no - a test wants one so that two runs on one machine do
		// not collide. `Server::ListeningOn` says which was chosen. That is why
		// there is a flag beside it rather than zero meaning off.
		uint16_t ListenPort = 0;

		// The hard cap on connected clients, once `Listening`.
		//
		// **A deployment number rather than a library one.**
		// `replication::ListenerSettings::MaximumClients` defaults to 64 and is
		// the bound an unadmitted flood can fill, which `replication/AGENTS.md`
		// is explicit about; what a host can actually carry is a property of the
		// machine and of the world, and until v0.16 no flag said so. A load test
		// with two hundred clients on it had nothing to raise.
		//
		// Raising it costs what the module says it costs: the per-client link
		// budget times this, out of one uplink.
		//
		// @since v0.16
		uint32_t MaximumClients = 64;

		// How many more clients may only look in, from a door in another world.
		// They hold no player, and are told where this server is only while there
		// is room, so onlookers never keep a player out.
		uint32_t MaximumViewers = 64;

		// Make every world this process builds talk on a bus.
		//
		// There is no game yet, so there is no traffic. This is the only thing
		// that crosses a driver-to-host link until a game file arrives with
		// traffic of its own, and it is what makes a multi-process universe
		// demonstrable rather than merely startable. Off by default; passed
		// down to hosts when it is on.
		bool Chatter = false;

		// A content store this server serves to its own clients.
		//
		// Empty disables the attached origin.
		std::filesystem::path ContentStore;

		// The port the attached origin listens on. Only read when
		// `ContentStore` is set. Zero binds an ephemeral one.
		uint16_t ContentPort = 0;

		// Numeric address clients may use to reach the attached origin.
		//
		// Empty keeps the wildcard listening address private. Redirect mode needs
		// an explicit address because `0.0.0.0` is not a client destination.
		std::string ContentPublicHost;

		// The secret shared with whoever issues grants - which, for an attached
		// origin, is this same process.
		//
		// Empty disables grants and therefore cannot serve an attached origin.
		std::string ContentGrantKey;

		// Which way clients are given content.
		//
		// @since v0.16
		ContentMode ContentDelivery = ContentMode::Relay;

		// Whether an operator explicitly selected the mode. False lets a package
		// supply a weaker public hint after config and environment precedence.
		bool ContentDeliveryConfigured = false;

		// Whether public HTTP sources declared by a project may be used.
		// A package never turns this on by itself.
		bool AllowPackageHttp = false;

		// The origins this server fetches content from, in priority order.
		//
		// **Spelled exactly as the client's `--cdn` is** - `dir:PATH` for a
		// published tree and `HOST:PORT` for an origin, optionally `NAME=` in
		// front - because they mean the same thing and a second spelling is a
		// second thing to get wrong. The order *is* the policy, which is
		// `delivery/AGENTS.md`'s rule: there is no strategy flag beside the list.
		//
		// In `Relay` these are where relayed routes come from. In `Redirect` they
		// are what a client is told about. Empty falls back to `ContentStore`,
		// so a self-hosted server needs one flag rather than two saying the same
		// thing.
		//
		// @since v0.16
		std::vector<std::string> ContentSources;

		// The publisher whose signature content must carry, as 64 hex characters.
		//
		// Handed to clients in `Redirect` so they have a root of trust, and used
		// in `Relay` to check a relayed manifest before it is passed on - which is
		// defence in depth rather than a boundary, because the client checks it
		// again regardless.
		//
		// @since v0.16
		std::string ContentPublisherKey;

		// Whether to announce this server on the local subnet.
		//
		// Off by default, and only meaningful with `Listening`: a server that
		// announced a port it never bound would be advertising nothing. The
		// default is off for `Listening`'s reason - a process that broadcast
		// because nobody said not to would be a behaviour change in every
		// existing recipe.
		//
		// @since v0.13
		bool Advertise = false;

		// What to call this session in somebody's browser. Empty uses the game
		// file's name, or a placeholder when there is none.
		//
		// @since v0.13
		std::string SessionName;

		// The pre-shared secret that makes this session private, or empty for a
		// public one.
		//
		// Taken as 64 hex characters when it is exactly that, and as a
		// passphrase otherwise. Both are the same key on the other end, and a
		// person who was given words types words.
		//
		// @since v0.13
		std::string SessionSecret;

		// A rendezvous point to register with, as `host:port`, or empty.
		//
		// What makes this server reachable by somebody who is not on the same
		// subnet. Independent of `Advertise`: a dedicated server on the
		// internet registers and announces to nobody, and a LAN game announces
		// and registers nowhere.
		//
		// @since v0.13
		std::string RendezvousAddress;

		// Which transports this server answers. `quic` by default.
		//
		// **The server decides and the client has no flag.** A client opens with
		// QUIC and falls back when it is refused, so `datagram` and `both` are
		// operator decisions that need nothing changed at the other end. The
		// boolean `--quic` this replaces is gone rather than kept as an alias:
		// nothing in the tree depended on it, and a boolean beside a three-valued
		// flag has an undefined answer when somebody passes both.
		//
		// Both transports prove the configured key or a fresh identity for this run.
		//
		// @since v0.19
		engine::net::WireMode Transport = engine::net::WireMode::Quic;

		// The simulated network in front of the listening socket, one link for
		// each client. Hosts this server starts get the same one, so a client
		// that also simulates a network has both.
		engine::net::NetworkSetup Network;

		// The origins whose web pages may join, such as `https://play.example.com`, or `*` for any.
		// A page connects by WebSocket to the TCP port with the number of `ListenPort`. Empty, the
		// default, opens no such port.
		//
		// @since v0.30
		std::vector<std::string> PageOrigins;

		// Whether those pages may also connect by WebTransport, to the UDP port clients use. A lost
		// packet then holds up nothing behind it. The page has to be told the hash of this server's
		// certificate, which `TellPages` logs.
		//
		// @since v0.30
		bool PageWebTransport = false;

		// The Ed25519 seed this server proves its identity with, as 64 hex
		// characters, or empty for an ephemeral identity. A client must pin the
		// public key through trusted discovery or configuration to identify this host.
		std::string IdentityKey;

		// Client public keys admitted to this server. Empty leaves admission open.
		// The corresponding seeds stay with the platform and clients.
		std::vector<std::string> AdmittedKeys;

		// What this host's game scripts may reach. Nothing by default. A replay
		// reaches nothing whatever this says.
		//
		// @since v0.28
		engine::game::ScriptNetwork ScriptAccess;

		// The process this server must not outlive, or zero. Set by a program
		// that launched it, such as the studio for a team test, so a launcher
		// that crashes does not leave the server running.
		uint64_t ParentProcess = 0;
	};

	// Balanced placement for duplicated headless worlds.
	struct WorldProcessPlan {
		// Total processes, including the presentation and driver process.
		uint32_t Processes = 1;

		// Worlds retained in the driver when no worker core is available.
		uint32_t LocalWorlds = 1;

		// Child host processes to spawn.
		uint32_t RemoteHosts = 0;
	};

	// Chooses at most one process per assignable physical core. In a
	// multiprocess plan the driver occupies the first core for presentation and
	// coordination, while child hosts occupy the remaining cores and own every
	// simulation world.
	//
	// @param worlds        Total duplicated worlds.
	// @param physicalCores Assignable physical cores, or zero when unavailable.
	// @param requested     Explicit process count, or zero for automatic.
	// @return A process count and the local or remote partition.
	// @since v0.20
	WorldProcessPlan PlanWorldProcesses(uint32_t worlds, uint32_t physicalCores, uint32_t requested = 0);

	// Adds a stable process selector before a diagnostic file's extension.
	// Main, index zero, keeps the path exactly as requested.
	//
	// @param path  The main process output path.
	// @param index Zero for main, or a one-based child process index.
	// @return `path`, or its `.processN` sibling.
	// @since v0.20
	std::filesystem::path ProcessOutputPath(const std::filesystem::path &path, uint32_t index);

	// What the run produced. Returned rather than logged only, so a test can
	// assert on it.
	struct RunSummary {
		// A required host service could not start, or a replay ended in another
		// state than its recording, or a world faulted in a run with a tick
		// budget. The executable returns failure for each.
		bool Failed = false;

		// Ticks simulated, read from the world's own clock rather than counted
		// here - there is only ever one tally, so there is nothing to disagree.
		uint64_t Ticks = 0;

		// Wall time the run took, in seconds. Includes the pacing sleep, so
		// against a paced run this is roughly Ticks / TickRate and says nothing
		// about how hard the ticks were.
		double Seconds = 0.0;

		// The worst single tick, in milliseconds.
		//
		// The number to read first. A mean that looks healthy hides a tick that
		// blew its budget once, and it is the once that a player feels.
		float SlowestTickMilliseconds = 0.0f;

		// Mean time spent inside a tick, in milliseconds, over the ticks that
		// ran. Time spent waiting for the next one is not in it.
		float MeanTickMilliseconds = 0.0f;
		// Ticks that overran their budget. The number that says whether the
		// tick rate was actually held.
		uint64_t Overruns = 0;

		// The tick cost distribution, in milliseconds.
		//
		// **A mean and a maximum are two numbers and the shape is a third
		// thing.** A load test's whole question is whether a server holds its
		// rate with N clients on it, and a mean says yes while a fiftieth of the
		// ticks miss the budget - which is what a player feels. Nearest-rank
		// over every tick of the run, so p99 is a tick that actually happened.
		//
		// @since v0.16
		//@{
		float TickP50Milliseconds = 0.0f;
		float TickP95Milliseconds = 0.0f;
		float TickP99Milliseconds = 0.0f;
		//@}
	};

	// One hosted world and the fixed-tick loop that drives it.
	//
	// Initialise, then Run until it returns, then Shutdown. Run blocks for the
	// life of the world, so anything that needs to end it - a signal handler, a
	// test - does so through Stop from another thread.
	class Server {
	  public:
		Server();

		// Applies every pending input, server-authoritatively.
		void ApplyInputs();

		// Writes one client's move onto the humanoid it is allowed to move.
		//
		// **The lookup is the whole of the security here.** A client names
		// nothing - it says only which way it is trying to walk - so the body
		// the intent lands on is the one this server assigned to that
		// connection, and a client that sent a hundred moves still moves one
		// character.
		//
		// @param client Who sent it.
		// @param move   What they asked for, already normalised by the decoder.
		// @param inputTick The client tick that produced the move.
		void ApplyMove(
			engine::replication::ClientId client, const engine::game::MoveInput &move, uint64_t inputTick
		);

		// Where an entity is, for the priority score and its occlusion query.
		//
		// **Only answers during a publish**, because that is the only thing that
		// asks and because the answer comes out of `Publishing` - see that
		// member. Outside one it reports `false`, which the scorer already
		// handles: an entity with no position falls back on the rotation.
		bool PositionOf(engine::ecs::Entity entity, engine::core::Vector3 &out) const;

		// Where a client is looking from, or `false` when nothing placed it.
		bool ViewpointOf(engine::replication::ClientId client, engine::core::Vector3 &out) const;

		// Works out what every client can see, before any of them is served.
		//
		// Refreshes `Visibility` - see that member for why the
		// client-independent half of the interest predicate is hoisted out of
		// the per-client loop.
		//
		// **Not `const`, because `EachEntity` is not**: walking a store binds it
		// to the calling thread, which is a write however read-only the body is.
		//
		// @param store The world about to be published.
		void SurveyVisibility(engine::ecs::Store &store);

		// Settles which streaming cells each player is near. Only the publish
		// path may call it, as for `SurveyVisibility`.
		void SurveyCells(engine::ecs::Store &store);

		// The same for what was dug and built on a planet.
		void SurveyTerrainEdits(engine::ecs::Store &store);

		// Puts one project world's streaming cells in place, before its physics
		// and scripts see it.
		//
		// @return False when a cell its document left out cannot be put back.
		bool OpenCells(engine::world::WorldId world);

		// Tells the authority where a client is looking from, for the priority
		// score.
		//
		// The host resolves a client's viewpoint from its character. A client
		// without a spawned character has no viewpoint and falls back to the
		// authority's round-robin priority.
		//
		// @param client The client.
		// @param at     Where it is looking from, in world space.
		void SetClientViewpoint(engine::replication::ClientId client, const engine::core::Vector3 &at);

		// Forgets where a client was looking.
		//
		// @param client The client.
		void ForgetClientViewpoint(engine::replication::ClientId client);

		// Points every client's viewpoint at its own character.
		//
		// Called once a tick from `ServeClients`, before the delta is built.
		// A client between a join and a spawn is *forgotten* rather than left
		// at its last position, because a round robin is a better answer than a
		// stale one.
		//
		// @since v0.15
		void UpdateClientViewpoints();

		// Declared so the content attachment can stay an incomplete type in
		// this header. `mono.server` links `Mono::cdn`, and a server's public
		// header pulling the origin's in behind it would put a content-delivery
		// dependency on every translation unit that includes this.
		~Server();

		Server(const Server &) = delete;
		Server &operator=(const Server &) = delete;

		// Applies `options`, starts the job system and builds the world.
		//
		// @param options Parsed command line. Copied, not referenced.
		// @return False if the options do not describe a runnable server - a
		//         tick rate of zero or less is the case that exists today. The
		//         caller exits; nothing has been started yet at that point.
		bool Initialise(const Options &options);

		// Tears down the world and stops the job system. Safe after a failed
		// Initialise, so an exit path does not have to know how far it got.
		void Shutdown();

		// Runs the fixed-tick loop until the budget is spent or Stop is called.
		RunSummary Run();

		// What the content relay has done, or nothing when there is none.
		//
		// @return The counters. A caller reads them to tell a client asking too
		//         fast from an upstream that is down, which are two incidents with
		//         two different fixes.
		// @since v0.16
		const ContentRelayStatistics *ContentRelayStats() const;

		// Issues a grant admitting every bundle this server serves.
		//
		// **This is the server's half of the grant and the only half it has.**
		// The server decides what a client may have; the origin checks a token
		// and serves. A client is handed this and presents it, and the origin
		// learns nothing about who asked.
		//
		// Today it grants the whole publication, because there is no interest
		// set to narrow it by - no player, no position, no entitlement. That is
		// the honest scope for what exists rather than a security decision, and
		// it is the line to change when a session knows what it needs.
		//
		// @param session Which session this belongs to.
		// @param nowSeconds The current time.
		// @param lifetimeSeconds How long it is good for.
		// @return The token, or nothing when no content is being served.
		std::optional<std::vector<std::byte>>
		IssueContentGrant(uint64_t session, uint64_t nowSeconds, uint64_t lifetimeSeconds = 300) const;

		// Safe from another thread: the loop reads it between ticks.
		void Stop();

		// Runs `body` against the primary world's storage.
		//
		// **Scoped, because the universe hands out identifiers rather than
		// stores.** A long-lived `Store &` is what makes thread-per-world and
		// process-per-world different designs; a reference that exists for the
		// length of a call does not. The day this world lives in a child
		// process, this becomes a request and the callers do not change.
		//
		// @param body Called as `body(Store &)` on the driver thread.
		// @return `false` when there is no world to enter.
		bool Enter(const std::function<void(engine::ecs::Store &)> &body);

		// The universe this server drives.
		//
		// For a caller that needs more than the primary world - a supervisor,
		// or a test that creates a second one.
		//
		// @return The universe.
		engine::world::Universe &Worlds() {
			return Driver_->Worlds();
		}

		// The engine-owned lifecycle service when this host was started for a
		// data factory. The server only installs host callbacks and MCP rows.
		engine::world::DataFactorySession *DataFactorySession() {
			return DataFactory.get();
		}

		// The universe and the hosts holding the rest of it.
		//
		// @return The driver, or null before Initialise.
		engine::world::Driver *Hosts() {
			return Driver_.get();
		}

		// The primary world's handle.
		//
		// @return The handle, or an invalid one before Initialise.
		engine::world::WorldId Primary() const {
			return PrimaryWorld;
		}

		// Whether this process is a supervised host.
		//
		// @return `true` when it holds worlds for a driver.
		bool IsHost() const {
			return !Settings.HostName.empty();
		}

		// The replication endpoint, when this server is listening.
		//
		// For a caller that wants to declare what is replicated or read how many
		// clients are connected - and for a test, which is the only way to prove
		// the socket was actually bound.
		//
		// @return The listener, or null when `--listen` was not given.
		engine::replication::Listener *Clients() {
			return Replication.get();
		}

		// The address the replication socket is bound to.
		//
		// Worth asking for even though the port was named: `--listen 0` binds an
		// ephemeral port, which is what a test wants so that two runs on one
		// machine do not collide.
		//
		// @return The endpoint, or an invalid one when not listening.
		engine::net::Endpoint ListeningOn() const;

		// The TCP port hosts join on, or zero when none are accepted. Worth
		// asking for the reason `ListeningOn` is.
		uint16_t AcceptingHostsOn() const;

		// How many reserved servers are running or starting. Always zero on a
		// host, which starts none.
		size_t RunningReservedServers() const;

	  private:
		// The VM that owns one world's script callbacks, or null when it has no scripts.
		engine::script::Runtime *RuntimeOf(engine::world::WorldId world);
		// Furnishes one world, from a scene file when `--game` names one and from
		// the default Luau scene otherwise. `StartScripts` runs what it mounted.
		//
		// One place rather than two separate scene loaders: locally and remotely
		// hosted worlds authoring different scenes is a divergence nothing reports,
		// because each side is internally consistent.
		//
		// @param store     The world to build into.
		// @param scheduler The systems to install.
		// @return `false` when a named scene could not be mounted.
		bool BuildWorld(engine::ecs::Store &store, engine::ecs::Scheduler &scheduler);

		// Writes `Options::Upscale` onto a world's Lighting. A replay keeps what was recorded.
		void SetUpscaling(engine::ecs::Store &store) const;

		// Starts the scripts of every local world, live or replayed.
		//
		// One path for a scene, a project and a replay, because a replay that
		// starts its scripts another way is not the run that was recorded.
		//
		// @return `false` when a world has no runtime, or a scene script failed.
		bool StartScripts();

		// Starts one world's scripts. `StartScripts` is this for every local one.
		bool StartScriptsOf(engine::world::WorldId world);

		// Registers every component type a world could need, by building one
		// without source and destroying it. For a process that makes worlds after
		// the component table is sealed.
		bool PrepareLateWorlds();

		// Expands `Worlds` into one balanced local partition and supervised
		// remote partitions before the job pool or any world exists.
		bool ConfigureWorldPlacement();

		// Opens a game, universe folder, or Project ZIP and furnishes its worlds.
		//
		// @return `false` when the file would not load or holds no worlds.
		bool HostProject();

		// Furnishes one world read from a project: its services, physics and
		// collision shapes.
		void PrepareProjectWorld(engine::world::WorldId world);

		// Refuses host options that contradict each other or miss the key.
		bool CheckHostOptions();

		// Reads `Options::SplitWorld` into `Split` and refuses what it excludes.
		bool CheckSplitOption();
		// Whether a world is a shard of the one that is split.
		bool IsShard(engine::core::Name world) const;
		// The place of the game a world is a copy or a shard of.
		std::string PlaceOf(engine::core::Name world) const;
		// Builds the shards this process runs beside the worlds of the project.
		bool MakeShardWorlds();
		// On the driver: gives every group region a shard, finds out whether the
		// world can be split at all, and hands the table to `Driver_`.
		bool DistributeShards();
		// Makes a prepared world the shard its name says it is.
		//
		// @param block The block of handles it mints from.
		// @return The digest of what it loaded, or nothing when it is refused.
		std::optional<uint64_t>
		OpenShard(engine::world::WorldId world, const engine::world::CellTable &table, uint32_t block);
		// What the tick exchange opens shards with. It starts their scripts too.
		engine::world::ShardOpener ShardOpening();
		// The clients of a shard whose players come from another one or go there. See
		// `ShardClients.hpp`.
		bool OpenShardClients();
		void PumpShardClients(double nowSeconds);
		void ReceiveShardRoutes(double nowSeconds);
		// @return Whether the host of `world` can be given to a client.
		bool AskForRoute(const std::string &world, double nowSeconds);
		// @return Whether the message was one of theirs.
		bool ReceiveShardFollow(engine::replication::ClientId client, std::span<const std::byte> payload);
		// Gives a client the player it claims, once that is here.
		//
		// @return Whether the claim is settled.
		bool
		GivePassenger(engine::replication::ClientId client, const engine::game::ShardFollowMessage &request);
		// Counts an input of a player, unless the shard before this one had it.
		bool TakesInput(engine::ecs::Store &store, engine::ecs::Entity player, uint64_t tick);
		// On a host that runs a shard: lets its clients go once the driver has begun no
		// tick for two seconds, because the shard may run elsewhere by now.
		//
		// @return Whether it did.
		bool StopServingWithoutDriver(double nowSeconds);

		// Dials the driver at `Settings.JoinAddress` and takes over the rates it
		// answers with. Waits up to half a minute for a driver that is not up.
		//
		// @return `false` when no driver accepted this host.
		bool JoinAsHost();

		// Opens the port hosts join on, once the worlds they will run are read.
		bool OpenHostGate();

		// Answers the hosts that arrived, and hands the good ones to the driver.
		void PumpHostGate(double nowSeconds);

		// Builds a world the driver gave this host and answers for it.
		//
		// @param world The world.
		// @param tick  The checkpoint that was sent ahead, or zero to build it
		//              from the game.
		// @return `false` when this host can serve nothing and should end.
		bool TakeGrant(engine::core::Name world, uint64_t tick);
		bool BuildGrantedWorld(engine::core::Name world);
		bool RestoreGrantedWorld(const engine::world::Checkpoint &saved);

		// Sends the driver a copy of each world every `CheckpointSeconds`, a
		// piece a call, so a large one never holds up the traffic behind it.
		void SendCheckpoints(double nowSeconds);

		// Loads the configured driver-owned DataStore before any world ticks.
		bool LoadDataStore();

		// Writes only when the driver-owned records changed since the last flush.
		bool FlushDataStore();
		// Durably records sealed portal decisions between world ticks before Commit.
		bool FlushPortalTransferDecisions();

		// Builds the worlds a host was granted and announces itself.
		//
		// @return `false` when there is no link, or no worlds to hold.
		bool InitialiseHost();

		// Opens the discovery presence, once the listening port is known.
		//
		// **After the socket, and it has to be**: `--listen 0` binds an
		// ephemeral port, and an announcement carrying the port that was asked
		// for rather than the one that was bound sends every client somewhere
		// nothing is listening.
		//
		// @return `false` only when a secret was given and is not one. A
		//         subnet that will not carry a broadcast is a fault recorded on
		//         the presence, not a refusal to serve.
		bool BeginAnnouncing();

		// Announces, and tells the world how full this server is.
		//
		// @param nowSeconds The current time.
		void ServeDiscovery(double nowSeconds);

		// Prints what this process is serving and where, once the listening
		// socket and the announcement are known. The bound port is the one
		// that was chosen, which may be an ephemeral one, and every local
		// address is listed beside it so a client on this machine or the
		// local network has something to type.
		void PrintStartupBanner();

		// How many hosts `RemoteWorlds` will be placed into.
		//
		// Run before anything is spawned, because the worker budget depends on
		// it and the job pool starts first.
		//
		// @return The host count, zero when nothing is remote.
		size_t PlannedHosts() const;

		// Places the worlds `RemoteWorlds` names into hosts and starts them.
		//
		// @return `false` when a host could not be started.
		bool StartHosts();
		// The settings a hosted world is planned with.
		engine::world::WorldSettings HostedWorldSettings(engine::core::Name name) const;

		// Exchanges one barrier's worth of frames with the driver.
		//
		// Called once per tick, before the tick: what the driver decided last
		// barrier has to be in the inboxes before the systems that read them
		// run, and what this host's worlds posted goes up straight after.
		//
		// @return `false` when the driver asked this host to stop, or went
		//         away.
		bool ServiceLink();

		// Starts the recorder when `RecordPath` is set, before any script runs.
		//
		// Shared by the fresh-world and the replay path, because a replay that
		// accepted `--record` and wrote nothing is how the recipe that checks
		// the replay path came to check nothing.
		//
		// @return `false` when recording was asked for and cannot be done.
		bool BeginRecording();

		// Starts the attached origin when `ContentStore` is set.
		//
		// @return `false` when a store was asked for and cannot be served.
		bool BeginServingContent();

		// Gives one world the collision geometry its colliders name.
		//
		// The built-in shapes always, because a `MeshPart` set to `Cube` needs
		// one before any content exists, and `ContentShapes` when the store has
		// been read. Called beside `PrepareSimulation`, so every world this
		// process simulates gets it and the default Luau benchmark scene - which
		// has no physics at all - does not. The store's root motion curves come
		// with it.
		void InstallCollisionShapes(engine::ecs::Store &store);

		// Installs the systems and services used by a factory candidate world.
		void PrepareFactoryWorld(engine::ecs::Store &store, engine::ecs::Scheduler &scheduler);

		// Builds the relay that answers clients' content routes.
		//
		// @return `false` when relay mode was asked for and could not be set up,
		//         which is a configuration failure rather than a missing feature:
		//         a server told to relay and quietly relaying nothing is a client
		//         staring at a world with no textures and nothing saying why.
		bool BeginRelayingContent();

		// The content sources this server was configured with.
		//
		// Parsed from `Options::ContentSources`, falling back to `ContentStore`.
		//
		// @return The sources, in priority order.
		std::vector<engine::delivery::Source> ConfiguredContentSources() const;

		// Tells one client where content is, in `ContentMode::Redirect`.
		//
		// @param client Who to tell.
		void OfferContentDirectory(engine::replication::ClientId client);

		// Binds the replication socket and declares what is replicated.
		//
		// @return `false` when a port was asked for and could not be bound.
		bool BeginListening();

		// Logs what a page's address needs to reach this server over WebTransport, at the start and
		// again when the certificate it names has had its week. Nothing when no page may.
		void TellPages();
		bool BeginPresentationProducer();
		void PumpPresentationProducer();
		void StopPresentationProducer();
		bool
		ReceivePlayerPresentation(engine::replication::ClientId client, std::span<const std::byte> bytes);
		void PumpPlayerPresentation(double now);

		// Retain the latest admission reply until the reliable link accepts it.
		void ReplyToAdmission(engine::replication::ClientId client, std::vector<std::byte> bytes);
		void PumpPortalSessions(double nowSeconds);
		void PumpPortalDepartures(double nowSeconds);
		void PumpPortalApproaches(double nowSeconds);

		// Moves teleported players between servers. Sends a leaving player's
		// client to the destination once it answers, fails the teleport when it
		// refuses or stays silent, and tells each client every step of its own.
		// Also answers arrivals from other servers, refusing what this world
		// cannot take, and drops arrivals nobody claimed in time.
		void PumpTeleportHandoffs(double nowSeconds);

		// Gives a client that came in by the front door a player. Set by `Listen`.
		std::function<void(engine::replication::ClientId, uint64_t)> AdmitFresh;

		// Somebody who asks for a player while another connection with their key has
		// one. Either the old connection broke and nobody has noticed yet, so the new
		// one takes its place, or it goes on talking: then two programs share a key,
		// and the new one plays as a guest.
		struct ReturningPlayer {
			engine::replication::ClientId Before;
			engine::replication::ClientId Client;
			uint64_t Attempt = 0;
			// Packets from the old connection when the new one asked.
			uint64_t Heard = 0;
			double Until = 0.0;
		};
		std::vector<ReturningPlayer> Returning;

		// Holds a request back while that is open.
		//
		// @return Whether the request waits. `SettleReturning` answers it then.
		bool WaitForReturning(engine::replication::ClientId client, uint64_t attempt);
		// After the poll, because it drops connections.
		void SettleReturning(double nowSeconds);
		uint64_t PacketsHeardFrom(engine::replication::ClientId client) const;

		// Hands a reserved arrival to the client that presented its token, or
		// refuses with the same `PortalSession` reply a fresh admission uses.
		void ClaimTeleport(engine::replication::ClientId client, const engine::game::TeleportClaim &claim);
		void ProceedThroughPortal(
			engine::replication::ClientId client, const engine::game::PortalSessionMessage &request
		);
		void ResumePortalSession(
			engine::replication::ClientId client, const engine::game::PortalSessionMessage &request
		);

		// Runs one tick's worth of replication: take what arrived, publish what
		// changed, advance the links.
		//
		// Called from inside the world's scope, because the delta is built from
		// the store's change bits and those are the world's.
		//
		// @param nowSeconds The current time.
		void ServeClients(double nowSeconds);

		// Suspends worlds nobody is in, and wakes ones something arrived for.
		//
		// **The decision is `world::DecideLifecycle` and none of it is repeated
		// here.** This gathers what only a server can know and applies what came
		// back: a host growing its own idle policy makes a world that closes in
		// the editor and not on the server,
		// with nothing reporting the difference.
		//
		// What a server supplies that an editor does not: occupancy is a player
		// standing in the world, where the studio also counts the active scene
		// and a viewport looking at it. Nothing here has a viewport.
		//
		// Does nothing at all when `Options::IdleCloseSeconds` is zero, which is
		// the default - see there for why that matters to two recipes.
		//
		// @param nowSeconds The current time.
		void UpdateWorldLifecycle(double nowSeconds);

		// When each active world was last occupied.
		//
		// **Only active worlds have an entry.** Looking the clock up for a
		// suspended world creates an entry it has no use for and delays waking it
		// by a frame - so the lookup happens inside the `Active` branch.
		struct WorldLife {
			engine::world::WorldId World;
			double LastOccupied = 0.0;

			// Whether a `scene::AwakeWorld` claim was holding it up last pass,
			// so the log line is written when that starts rather than every
			// tick it stays true.
			bool HeldAwake = false;
		};
		std::vector<WorldLife> Lives;

		// Whether a claim was holding this world up on the previous pass.
		bool WasHeldAwake(engine::world::WorldId world) const;

		// Records whether a claim is holding this world up.
		void SetHeldAwake(engine::world::WorldId world, bool held);

		// Restarts one world's idle clock, adding an entry if it has none.
		//
		// @param world The world that was just occupied.
		// @param nowSeconds The current time.
		void TouchWorld(engine::world::WorldId world, double nowSeconds);

		// Adds this server's own tools after the permanent engine hooks.
		//
		// **In `src/Control.cpp`, beside the state it reads**, which is the same
		// place the editor keeps its own. The product hook owns the rows and only
		// exists when `--mcp-port` asked for a surface at all.
		//
		// @since v0.19
		void RegisterControlTools(engine::control::HookRegistration &registration);
		// The tools about a world that is split. In ControlShards.cpp.
		void RegisterShardTools(engine::control::HookRegistration &registration);

		// Activates this run's ordered core and data-factory control hooks.
		void ConfigureControlHooks();

		// Turns a departed client's hook families off and points the authority's
		// exchange records at whoever still reads them.
		void FollowHookConsumers();

		// The control surface. Started only when asked; a server that was never
		// started costs a thread that was never spawned.
		engine::control::Server ControlServer;
		engine::control::HookClient ControlHookClient;
		engine::control::Surface ControlSurface{
			"atomic-server",
			"A dedicated server of the atomic game engine, hosting worlds headlessly. `world_list` "
			"is worth calling first: a world is a scene and the universe is the game. In ordinary "
			"mode this program authors nothing. `--data-factory` instead exposes one isolated, "
			"MCP-owned world through the data-factory lifecycle tools."
		};
		engine::control::HookLease ProductControlHook;
		// The profilers in a browser, started by `Options::DashboardPort`.
		engine::dashboard::Dashboard Web;
		// Hands it the worlds and the clients' links when they are due.
		void SampleDashboard();
		// The last ten ticks, idle until `WatchFrames` or `frame_statistics`.
		std::unique_ptr<FrameProfiler> Profiler;
		// Whether `update_counts` was called.
		bool UpdatesAsked = false;
		std::vector<engine::control::HookLease> BuiltinControlHooks;

		Options Settings;

		// Owns temporary package extraction until every world and content user is
		// destroyed. Declared before the driver so reverse destruction is safe.
		std::unique_ptr<engine::game::OpenedProject> HostedProject;

		// Public project content considered after operator policy is applied.
		std::filesystem::path ProjectContentStore;
		std::vector<engine::delivery::Source> ProjectContentSources;
		std::string ProjectPublisherKey;

		// The universe this process holds, plus the hosts holding the rest.
		//
		// Always a driver, even with no hosts: a `Driver` with an empty
		// supervisor is a `Universe` and five lines of nothing, and one code
		// path that sometimes has hosts beats two that differ in where the
		// barrier lives.
		//
		// Held by pointer so the header does not have to be complete before the
		// options are read - a universe binds its driver thread on
		// construction, and that thread is decided in Initialise.
		std::unique_ptr<engine::world::Driver> Driver_;
		std::unique_ptr<engine::world::DataFactorySession> DataFactory;
		// Factory callbacks borrow DataFactory, so their leases close first.
		engine::control::HookLease FactoryLifecycleControlHook;
		engine::control::HookLease FactorySceneControlHook;
		engine::control::HookLease FactoryPhysicsControlHook;
		engine::control::HookLease FactoryCameraRenderingControlHook;
		engine::control::HookLease FactoryPackageControlHook;
		// Replication callbacks borrow the completed-record queue.
		engine::control::HookLease ReplicationObservationControlHook;
		// `network_inspect` and `network_conditions`, while this server listens.
		engine::control::HookLease NetworkControlHook;
		engine::world::WorldId PrimaryWorld;

		// Placement derived once from `Options::Worlds`. The driver keeps the
		// first partition and each supervised host receives one of the rest.
		uint32_t LocalWorlds = 1;
		uint32_t RemoteHosts = 0;
		bool AutomaticWorldPlacement = false;

		// One route and one snapshot for the universe. Worlds reach the shared
		// store through `Driver`, so no per-world persistence copy can diverge.
		std::unique_ptr<engine::world::DataStoreRouter> DataStorePersistence;
		std::vector<engine::world::SharedStoreEntry> PersistedDataStore;
		std::vector<PortalJournalRecord> DurablePortalTransferDecisions;
		bool DataStoreReady = false;

		// How this server is found - the LAN beacon and the rendezvous
		// registration. Null when `--advertise` and `--rendezvous` were both
		// absent, which is every existing recipe.
		//
		// Held by pointer for the reason the driver is: the header stays free
		// of what it takes to build one.
		//
		// @since v0.13
		std::unique_ptr<network::Presence> Discovery;

		// What is being announced, kept so the player count can be refreshed
		// without rebuilding the record every tick.
		network::Advert Announcement;

		// This tick's time, for the foreign-datagram handler. The listener's
		// drain has no clock of its own to pass on, and reading one inside
		// would put a wall clock in the middle of the tick - which is the thing
		// `net/AGENTS.md` bans.
		double DiscoveryNow = 0.0;

		// The clock the last `ServeClients` was called with.
		//
		// Admission and content callbacks use the same clock as the link poll.
		double PollNow = 0.0;

		// The content origin this process serves, when one was asked for.
		//
		// Held by pointer for the reason the driver is: the header stays free
		// of what it takes to build one. Declared in this order because the
		// service borrows the origin and must be destroyed first.
		std::unique_ptr<cdn::Origin> ContentOrigin;
		std::unique_ptr<cdn::Service> ContentService;

		// The relay that answers clients' route requests, in `ContentMode::Relay`.
		//
		// Null in `Redirect`, and null in `Relay` when no content source was
		// configured - a server hosting a game whose content ships inside its game
		// file relays nothing and should build nothing.
		std::unique_ptr<ContentRelay> ContentLink;

		// The issuing half of the shared secret.
		//
		// **Two holders of one key, and that is the design rather than a
		// duplication.** The grant splits the job in two: the server decides
		// what a client may have and issues a token, the origin checks it and
		// serves. Here both ends happen to be this process, and the key still
		// exists twice because the *roles* do - collapsing them into one object
		// would make the in-process arrangement a different code path from the
		// deployed one, which is exactly what the transport refuses too:
		// single-player runs a loopback carrying real encoding.
		std::unique_ptr<engine::assets::GrantKey> ContentGrantSecret;

		// The collision geometry of every mesh in the content store.
		//
		// **Because a headless server has to agree with a client about what a
		// mesh collides as.** A `Collider` naming a hull resolves through
		// `scene::CollisionShapes`, and until v0.17 the only thing that ever
		// filled that table was the client, on the frame an asset arrived. A
		// server therefore had mesh colliders it could not resolve and every one
		// of them silently fell back to the part's bound - which reads as a
		// client and a server disagreeing about where a player is standing.
		//
		// **Baked once and merged into each world**, rather than per world: the
		// hull is quickhull over the model and the table is copied whole by
		// `SetResource`, so a host of eight worlds would otherwise read its
		// store eight times. `game::AddCollisionShapesFrom` fills this;
		// `InstallCollisionShapes` puts it on a world.
		//
		// Held by pointer for the reason the origin is - the header stays free
		// of the geometry types. Null until `BeginServingContent` runs, and null
		// for ever on a server with no `--content-store`, which then has the
		// built-in shapes and nothing else.
		//
		// @since v0.17
		// arch-waiver ecs-copy: baked once for the host and merged into each world
		// by `InstallCollisionShapes`. The paragraph above is the argument: a host
		// of eight worlds would otherwise run quickhull eight times over the same
		// meshes to produce eight identical tables.
		std::unique_ptr<engine::scene::CollisionShapes> ContentShapes;

		// Root channels of the store's animations, read once beside
		// `ContentShapes` for the same reason and merged into each world by
		// `InstallCollisionShapes`, so root motion moves bodies on this host.
		// Null without a `--content-store`.
		// arch-waiver ecs-copy: baked once for the host like `ContentShapes`
		// and merged into each world's resource.
		std::unique_ptr<engine::scene::RootMotionClips> ContentRootMotion;

		// The engine package's clips from the first use, and the mounted content's
		// once it is read.
		engine::scene::SoundLengths &HeldSoundLengths();

		// How long each clip this host holds is, published to each world by
		// `InstallCollisionShapes`. Read through `HeldSoundLengths`.
		// arch-waiver ecs-copy: read once for the host like `ContentShapes` and
		// published into each world's resource.
		std::unique_ptr<engine::scene::SoundLengths> ContentSoundLengths;

		// The maps of planets that the mounted content has, for each world to share.
		// Null without a `--content-store`.
		// arch-waiver ecs-copy: read once for the host like `ContentShapes`; the
		// worlds hold pointers to the same maps.
		std::unique_ptr<engine::scene::PlanetMaps> ContentPlanetMaps;

		// One VM per world, while a game file is being hosted.
		//
		// **Held here as well as by each world's scheduler**, because the
		// scheduler's copy is a capture inside a lambda and nothing else names
		// it. A server that dropped its own would still work and would be one
		// refactor away from not, which is the kind of lifetime nobody wants to
		// re-derive.
		// Shutdown releases these references before destroying the worlds.
		std::vector<std::pair<engine::world::WorldId, std::shared_ptr<engine::script::Runtime>>> Runtimes;

		std::unique_ptr<engine::world::Recorder> Recorder_;
		std::unique_ptr<engine::world::Replayer> Replayer_;

		// The replication socket and the clients on it. Both null unless
		// `--listen` was given, which is what keeps a headless determinism run
		// from binding a port it has no use for.
		std::unique_ptr<engine::net::Transport> Socket;
		std::unique_ptr<engine::replication::Listener> Replication;

		// The last minute of every client together, kept while there is a control
		// port to read it through.
		engine::replication::LinkHistory LinkRecord;
		// Judges what clients say about the bodies they own in the primary world.
		engine::physics::OwnedStateGuard OwnedState;
		std::unique_ptr<engine::replication::ReplicationObservations> ReplicationObservationRecords;
		std::unique_ptr<ObservationSink> Observations;

		// What Discord is told this server is hosting, or null when nothing is
		// configured. Off unless `discord.enabled` and `discord.app-id` are
		// both set, which is every default install.
		//
		// @since v0.17
		std::unique_ptr<discord::Link> DiscordLink;

		// When this process started, as a unix epoch second, for the elapsed
		// timer. Read once, because `discord::Link` takes monotonic seconds and
		// Discord wants epoch ones.
		//
		// @since v0.17
		int64_t DiscordStartedUnixSeconds = 0;

		// Makes the link, if the flags asked for one. Called once, from `Run`.
		//
		// @since v0.17
		void StartDiscord();

		// Says what is being hosted, and keeps the connection alive.
		//
		// **Beside the control surface rather than in the tick.** A presence
		// update is not part of the simulation and changes nothing a recorded
		// run has to reproduce, which is the same argument `ContentService` is
		// pumped here on.
		//
		// @param nowSeconds This process's monotonic clock.
		// @since v0.17
		void PumpDiscord(double nowSeconds);

		// What the Discord templates can name, filled from this tick.
		//
		// @return The tokens and what they resolve to.
		// @since v0.17
		discord::Facts DiscordFacts();

		// The identity `Replication` signs transcripts with, held here because
		// `Listener::SetIdentity` borrows rather than copies: a `SigningKey` is
		// move-only and zeroes itself, and a copy would be a second place a
		// secret lives.
		std::optional<engine::assets::SigningKey> Identity;

		// The certificate shown to pages at a date in seconds since 1970, or empty when none is, and
		// the date `TellPages` speaks again.
		//@{
		std::function<std::shared_ptr<const engine::net::quic::PageCertificate>(int64_t)> PageCertificateAt;
		int64_t PagesToldUntil = 0;
		//@}

		// The platform admission set. Restriction remains active after the final
		// key is revoked so an empty live whitelist denies everybody.
		std::vector<engine::assets::PublicKey> AdmittedClientKeys;
		bool AdmissionRestricted = false;

		// Inputs that did not decode as engine movement.
		uint64_t Dropped = 0;

		// Where one client is looking from.
		struct Viewpoint {
			engine::core::Vector3 At;

			// **Kept beside the position and checked on every read.** A slot is
			// reused when a client leaves and another joins, so an entry keyed
			// on the index alone would hand the new client the old one's
			// viewpoint - and sort its world by where somebody else stood.
			uint32_t Generation = 0;
		};

		// Which `Player` instance one client is.
		struct Occupant {
			engine::ecs::Entity Instance;

			// Checked on every read, for the reason `Viewpoint` carries one: a
			// slot is reused the moment a client leaves, and an entry keyed on
			// the index alone would hand the new client the old one's player -
			// and with it everything that player owned.
			uint32_t Generation = 0;

			// Last completed pose accepted by this connection's send queue.
			uint64_t MotionSentTick = 0;
		};

		// When each connection's join stops waiting for its first message, which is
		// the request for a player. Zero once it has come.
		struct PlayerWait {
			uint32_t Generation = 0;
			double Until = 0.0;
		};
		std::unordered_map<uint32_t, PlayerWait> AwaitingPlayer;

		// Who is in this game, keyed by client slot.
		//
		// **The map ownership is decided through.** A client's delta is checked
		// against `scene::NetworkOwner` on the entity and the player found here;
		// a client with no entry owns nothing, which is where every connection
		// starts.
		std::unordered_map<uint32_t, Occupant> Players;

		struct AdmissionReply {
			engine::replication::ClientId Client;
			std::vector<std::byte> Bytes;
		};
		// One reply per live client slot. New attempts supersede older replies;
		// disconnect removes pending bytes before the slot can be reused.
		std::unordered_map<uint32_t, AdmissionReply> AdmissionReplies;
		engine::game::PortalSessionLeases PortalLeases;
		struct PortalDeparture {
			engine::replication::ClientId Client;
			engine::game::PortalSessionMessage Request;
			std::optional<engine::game::PortalSessionMessage> Route;
			engine::world::PresentationAddress Destination;
			double Deadline = 0;
			double RetryAt = 0;
			bool Notified = false;
			bool Accepted = false;
			bool CrossedSent = false;
			uint64_t MotionSentTick = 0;
		};
		std::unordered_map<uint32_t, PortalDeparture> PortalDepartures;
		struct PortalApproach {
			engine::replication::ClientId Client;
			engine::game::PortalSessionMessage Request;
			engine::world::PresentationAddress Destination;
			double RetryAt = 0;
			bool Advertised = false;
			// The route for the client, kept until its link takes it: one still
			// carrying a join can refuse, and a player can cross before the next ask.
			std::vector<std::byte> Answer;
		};
		void SendApproachAnswer(PortalApproach &approach, double nowSeconds);
		// The worlds each client may look into, `game::MAX_PORTAL_APPROACHES` at most.
		std::unordered_map<uint32_t, std::vector<PortalApproach>> PortalApproaches;

		// A player on the way to another server, keyed by claim token.
		struct TeleportDepartureWait {
			engine::ecs::Entity Player;
			std::string Place;
			// Where its client should go, until the client has been told.
			std::optional<engine::game::TeleportHandoff> Answer;
			// The client that was told.
			std::optional<engine::replication::ClientId> Client = std::nullopt;
			// When to say the destination is slow. Zero once said.
			double WaitingAt = 0;
			// When to give up on the destination, then on the client.
			double Deadline = 0;
		};
		std::unordered_map<std::string, TeleportDepartureWait> TeleportDepartures;
		// What this world still has to tell the sources of its arrivals: where
		// to send a client, and later that the client came.
		struct TeleportAnswer {
			engine::core::Name To;
			std::vector<std::byte> Payload;
			double Deadline = 0;
		};
		std::deque<TeleportAnswer> TeleportAnswers;
		// The names of every world in the hosted project, which are the places a
		// reserved server can be started of.
		std::vector<std::string> ProjectPlaces;
		// Asks the driver to end this host once its reserved world has stood
		// empty long enough.
		void RetireWhenEmpty(double nowSeconds);
		// When the reserved world was first seen empty, or when the driver was
		// last asked to end it. Nothing while it holds somebody.
		std::optional<double> EmptySince;
		// How far into the world's teleport log the clients have been told.
		uint64_t TeleportNoticeCursor = 1;

		// A player who arrived from another server, keyed by claim token.
		struct TeleportReservation {
			engine::ecs::Entity Player;
			std::string Client;
			engine::core::Name From;
			double Deadline = 0;
		};
		std::unordered_map<std::string, TeleportReservation> TeleportReservations;

		// Admits hosts on other machines. Null unless `AcceptHostsPort` is set.
		std::unique_ptr<engine::orchestration::HostGate> Gate;
		uint16_t GatePort = 0;

		// Identifies the worlds this process would build, so a driver and a host
		// that loaded different games refuse each other.
		std::string ContentIdentity;

		// Who owns which cell of the world that is split, as it starts, and the
		// document every shard of it is read from. A host has the names and the cuts
		// from it, and its table from the driver.
		std::optional<engine::world::CellTable> Split;
		std::string SplitDocument;
		std::unique_ptr<ShardClients> Following;
		// When the driver last began a tick here.
		double BegunAt = 0.0;

		// The channel to the driver this process joined, until `Link` takes it.
		std::unique_ptr<engine::parallel::Channel> JoinedChannel;

		// The project's worlds by name, for a host that is given them later.
		std::map<std::string, std::string> GrantDocuments;

		// Saved state arriving ahead of a grant.
		engine::world::CheckpointAssembly Arriving;

		// The copy being sent to the driver, and how much of it has gone.
		engine::world::Checkpoint Departing;
		uint64_t DepartingOffset = 0;

		// When a hosted world was last copied.
		struct CheckpointClock {
			engine::world::WorldId World;
			double TakenAt = 0.0;
			uint64_t Tick = 0;
		};
		std::vector<CheckpointClock> CheckpointClocks;

		// When a host without worlds last said it was alive.
		double IdleBeatAt = 0.0;

		// This process's own address as clients should dial it. Empty on the
		// driver's machine. Stamped on every route this process answers with.
		std::string PublicAddress;

		// The driver machine's address as seen from here. Empty on the driver's
		// machine.
		std::string DriverAddress;

		// Fills both for the route suites, which join no driver.
		friend struct RouteAddresses;

		// The address to forward to a client for a route stamped with `address`.
		//
		// An empty stamp means "on the driver's machine". A client reads empty as
		// "the host I am connected to", so a source elsewhere spells it out.
		const std::string &ForwardedAddress(const std::string &address) const {
			return address.empty() ? DriverAddress : address;
		}

		uint64_t NextPortalAttempt = 1;
		engine::world::PresentationAddress PortalSessionEndpoint;
		engine::parallel::Process ImageProcess;
		std::unique_ptr<engine::world::HostLink> ImageLink;
		std::unique_ptr<engine::world::PresentationRelay> ImageRelay;
		std::optional<engine::assets::PublicKey> ImageIdentity;
		double ImageRetryAt = 0;
		double ImageStartedAt = 0;
		double ImageRetryDelay = 1;
		struct PlayerPresentation {
			engine::replication::ClientId Client;
			engine::world::PresentationStream Stream;
			engine::world::PresentationPeer Grant;
			std::deque<engine::world::PresentationMessage> PendingReplies;
			size_t DiagnosedReplyBackpressure = 0;
			uint64_t PublishedSession = 0, PublishedRevision = 0;
			PlayerPresentation(
				engine::world::Universe &universe,
				engine::world::WorldId world,
				engine::replication::ClientId client
			)
				: Client(client),
				  Grant(
					  universe,
					  world,
					  (client.Index + 1) * 64,
					  {{"portal-image-replies"}, {"portal-image-replies/"}, {"portal-image-requests"}}
				  ) {}
		};
		std::vector<std::unique_ptr<PlayerPresentation>> PlayerPresentations;
		std::vector<engine::world::PresentationOutbound> DriverPresentationOutbound;
		std::vector<engine::world::WorldId> PortalRouteWorlds;

		// Where each client is looking from, for `DistancePriority`.
		//
		// **Keyed by the slot rather than by the whole handle**, so the map is
		// bounded by the client limit rather than growing once per connection
		// for the life of the process. A client absent from here has no
		// viewpoint, which the score reads as "order these by rotation alone".
		std::unordered_map<uint32_t, Viewpoint> Viewpoints;

		// What `SetInterestBatch` needs that does not depend on who is asking, worked
		// out once per publish.
		//
		// **Because two of the predicate's three questions are about the world
		// and only the third is about the client.** Whether an entity is inside
		// a server-scoped service, and which `Player` it sits under, are facts
		// about the tree - and the predicate is asked once per entity *per
		// client*, so on a two-hundred-client host each of those tree walks ran
		// two hundred times for one answer. A capture put 41% of the tick in the
		// interest walk.
		//
		// **Derived, and checked against the store before every publish.**
		// `SurveyVisibility` brings it current immediately before `Publish` walks
		// the same store, and `scene::RefreshClientVisibility` collects again
		// whenever anything it reads moved, so it cannot drift from the tree. A
		// tick that only wrote property values reuses the last list rather than
		// walking every instance, withheld subtrees included.
		//
		// The list is sorted by the complete entity id: rows under a player, and
		// rows that are not shown at all. Everything absent from it is public.
		// The batch callback merge-walks it with the authority's sorted
		// candidates, so it does one player-slot lookup per client instead of
		// one per candidate.
		//
		// Held by pointer so this header does not include `scene/Services.hpp`.
		std::unique_ptr<engine::scene::ClientVisibilitySurvey> Visibility;

		// Which streaming cells each player is near, as `SurveyCells` last left
		// it. Read by the publishing lanes beside `Visibility`.
		std::unique_ptr<CellInterest> Cells;
		// Which edits of a planet's ground each player is near, read beside it.
		std::unique_ptr<engine::scene::TerrainInterest> TerrainEdits;

		// What the clients that only look in are sent of a world that does not
		// stream, looked at again a few times a second while there are any.
		void SurveyViewers(engine::ecs::Store &store, double nowSeconds);
		// Tells each viewer how much of this world it is sent, when that is news.
		void AnswerViewers(double nowSeconds);
		struct Viewer {
			uint32_t Generation = 0;
			// What it asked with, and answers are made from.
			engine::game::PortalSessionMessage Asked;
			// The reach it was last told, or less than zero before the first time.
			float Told = -1.0f;
		};
		std::unordered_map<uint32_t, Viewer> Viewers;
		std::unique_ptr<ViewerRegion> Region;
		double NextViewerSurvey = 0.0;

		// The store `Listener::Publish` is walking, for as long as it is walking
		// it. Null at every other moment.
		//
		// **A borrow rather than a copy, which is the distinction rule 2
		// draws.** Nothing is duplicated and nothing outlives the call: this is
		// the same `ecs::Store` the surrounding `Worlds().Enter` already handed
		// out, kept where the priority callbacks can reach it.
		//
		// **It is here because `Universe::Enter` per candidate is what a
		// two-hundred-client server was spending itself on.** The scorer runs
		// once per candidate per client - which at 200 clients over a two
		// thousand entity world is around a million calls a tick - and each of
		// `PositionOf` and the `ReplicatedFirst` test opened the world again to
		// read one component out of the store the publish was already inside.
		// A capture of that arrangement put 61% of the whole tick in the scorer;
		// `.cache/stress/RESULTS.md` carries the numbers either side.
		engine::ecs::Store *Publishing = nullptr;

		// The `ReplicatedFirst` service of the world being published, and whether
		// it holds anything. Read beside `Publishing` and valid for the same span,
		// so the scorer walks a candidate's ancestors only when one can match.
		struct FirstSent {
			engine::ecs::ClassId Class;
			engine::ecs::Entity Service = engine::ecs::NULL_ENTITY;
			bool Holds = false;
		};
		FirstSent PublishFirst;

		// Present only in host mode. A driver holds one of these per host; a
		// host holds exactly one, to whoever started it.
		std::unique_ptr<engine::world::HostLink> Link;
		std::unique_ptr<engine::world::TickExchangeHost> HostExchange;
		bool HostFrameFinished = false;
		// Publication identity, not a simulation tick count. Duplicate phase
		// acknowledgements must not send the same bus envelopes twice.
		uint64_t PublishedHostFrame = 0;
		std::vector<engine::world::HostFrame> DeferredHostFrames;
		size_t DeferredHostBytes = 0;

		// Reused across barriers so a host servicing its link every tick stops
		// allocating.
		std::vector<engine::world::HostFrame> Frames;

		bool Running = false;

		// There is no tick counter here. The world keeps one - its own clock -
		// and a second copy on the host is a fact that can disagree with itself
		// the first time one of them is advanced in a branch.
	};
}
