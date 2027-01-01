// Thin argument-parsing entry point over the server library.

#include <engine/assets/ContentPolicy.hpp>
#include <engine/control/Server.hpp>
#include <engine/core/Arguments.hpp>
#include <engine/core/Config.hpp>
#include <engine/core/CoreWait.hpp>
#include <engine/core/Flags.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/dashboard/Dashboard.hpp>
#include <engine/deform/ClothSystem.hpp>
#include <engine/deform/StepCapture.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/game/ScriptNetwork.hpp>
#include <engine/net/ConditionOptions.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Settings.hpp>
#include <engine/script/ComputeJobs.hpp>
#include <engine/world/Lifecycle.hpp>
#include <engine/world/PortalTrace.hpp>

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <discord/Settings.hpp>
#include <server/Server.hpp>
#include <server/Settings.hpp>
#include <server/TestHooks.hpp>

namespace {
	server::Server *Running = nullptr;

	// Ctrl-C has to reach the tick loop rather than killing the process where
	// it stands. Only Stop is called from here - it is one atomic store, which
	// is about the limit of what is safe in a signal handler.
	extern "C" void OnInterrupt(int) {
		if (Running) {
			Running->Stop();
		}
	}
}

int main(int argc, char **argv) {
	if (engine::script::ComputeWorkerRequested(argc, argv)) {
		return engine::script::RunComputeWorker();
	}
	engine::script::ConfigureComputeWorkerProgram(argv[0]);
	engine::core::Log::Initialise("server");

	// Declared before anything is parsed or read - see the client's `main` for
	// why the order matters.
	engine::core::Config::DeclareEngineFlags();
	engine::parallel::DeclareFlags();
	engine::examples::DeclareFlags();
	engine::world::DeclarePortalTraceFlags();

	// **Both verbs, because a server is the one program that does both.** It
	// fetches nothing itself, but `--content-store` attaches an origin that
	// publishes, and `Authority` hands content names to clients that decode.
	engine::assets::DeclareContentFlags(engine::assets::ContentVerb::Handle);
	engine::assets::DeclareContentFlags(engine::assets::ContentVerb::Publish);
	server::DeclareFlags();

	// The `discord.*` table, shared with the client and the origin. Declared
	// rather than owned: the wording differs per program and lives in
	// `DiscordPresence.cpp`, but the switches are one table so a config file
	// spells them the same everywhere.
	discord::DeclareFlags();

	engine::core::Arguments arguments("server", "atomic - hosts a game.");
	engine::core::Config::DeclareOptions(arguments);

	arguments.Flag("unpaced", "Tick back to back instead of pacing to the tick rate");
	arguments.Flag(
		"graph",
		"Collect the frame graph. In a terminal, Q and E print the last ten ticks as raw, q50, q90 or max, "
		"and F1 saves all four"
	);
	arguments.Flag("verbose", "Log at trace level");
	arguments.Flag(
		"force-serial-compute",
		"Run every parallel dispatch on one thread, so the frame graph keeps every span"
	);
	arguments.Value(
		"observe-dir", "DIR", "Write physics and portal observation records to DIR/<process>.jsonl"
	);
	arguments.Value("observe-trace", "ID", "Default trace id stamped on portal observation records");

	// The control surface. Off unless asked for - see `Options::ControlPort`.
	// The number is read from the one constant rather than written here, so the
	// help cannot drift from what the flag opens.
	arguments.Value(
		"mcp-port",
		"PORT",
		"Listen for Model Context Protocol on 127.0.0.1:PORT (conventionally " +
			std::to_string(engine::control::DEFAULT_SERVER_PORT) + ")"
	);
	engine::dashboard::AddFlags(arguments, engine::dashboard::DEFAULT_SERVER_PORT);
	arguments.Flag(
		"data-factory",
		"Start an isolated headless data-factory host; scenes are created and retired through MCP"
	);
	arguments.Flag("chatter", "Make every world publish on a shared topic (no game file yet)");

	arguments.Value("tick-rate", "HZ", "Ticks per second (default 30)");
	arguments.Value(
		"wall-clock", "UNIX", "Pin script dates to this Unix second, for byte-identical runs (default: live)"
	);
	arguments.Value("physics-tick-rate", "HZ", "Physics steps per second (default: the tick rate)");
	arguments.Value("replication-tick-rate", "HZ", "Snapshots per second (default: every tick)");
	server::DeclareUpscaleOptions(arguments);
	arguments.Value("entities", "N", "Parts in the default Luau scene (default 4096)");
	arguments.Value("worlds", "N", "Isolated worlds to distribute across physical-core processes");
	arguments.Value("ticks", "N", "Exit after N ticks");
	arguments.Value("seconds", "N", "Exit after N seconds");
	arguments.Value(
		"idle-close",
		"N|never|immediate",
		"Manage world lifetime: suspend after N seconds, never (24/7), or as soon as empty"
	);
	arguments.Value("game", "PATH", "Game, world, or script project to host");
	arguments.Value("record", "PATH", "Write a recording of this run");
	arguments.Value("replay", "PATH", "Replay a recording instead of simulating");
	arguments.Value("override-assets-directory", "DIR", "Read staged data from here");
	arguments.Value("datastore-root", "DIR", "Persist DataStore under this root");
	arguments.Value("datastore-environment", "mock|live", "Select the isolated DataStore environment");
	arguments.Value("host", "NAME", "Run as a supervised host under a driver, with this name");
	arguments.Flag("host-tick-exchange", "Use driver-controlled tick phases for a supervised host");
	arguments.Value("world", "NAME", "A world this host was granted (repeatable, host mode only)");
	arguments.Value("remote-world", "NAME", "Place this world in a supervised host process (repeatable)");
	arguments.Value(
		"split-world",
		"WORLD=AXIS:CELLS",
		"Run one world of a saved game as several, cut before these cells, such as Town=x:0 "
		"(experimental)"
	);
	arguments.Value(
		"shard-budget",
		"MS",
		"Move cells of a split world to a neighbouring shard while one costs more than this a tick "
		"(default 0: never)"
	);
	arguments.Value(
		"reserved-servers", "N", "How many TeleportService reserved servers may run at once (default 0)"
	);
	arguments.Value(
		"reserved-server-idle", "SECONDS", "How long a reserved server stays up empty (default 60)"
	);
	arguments.Value("worlds-per-host", "N", "Shared worlds per host process (default 8)");
	arguments.Value(
		"accept-hosts", "PORT", "Give the --remote-world worlds to hosts that join on this TCP port"
	);
	arguments.Value("join", "HOST:PORT", "Run as a host of the driver there, under the --host name");
	arguments.Value(
		"host-key",
		"HEX",
		"64 hex characters of random bytes that a driver and the hosts joining it share (or server.host-key)"
	);
	arguments.Value("host-address", "IP", "Where clients reach this host, if not where the driver sees it");
	arguments.Value("gather-hosts", "N", "Hosts to wait for before the first world is placed (default 1)");
	arguments.Value(
		"spawn-hosts-after",
		"SECONDS",
		"Start a host here for a world that has waited this long for one to join (default: never)"
	);
	arguments.Value(
		"checkpoint-seconds",
		"SECONDS",
		"Keep a copy of every hosted world this often, to start it from if its host dies (default 0: none)"
	);
	arguments.Value(
		"cell-spill-directory",
		"PATH",
		"Put streaming cells nobody is near here while the server runs (default: this machine's place for "
		"large temporary files)"
	);
	arguments.Value(
		"cell-spill-megabytes", "N", "Most disk those cells may take for each world (default 8192)"
	);
	arguments.Flag("await-grants", "Start a supervised host without worlds; a driver passes this");
	arguments.Value("host-program", "PATH", "The program a host runs (default: this one)");
	arguments.Value(
		"presentation-program",
		"PATH",
		"Client executable to launch for live portal images on each listening host"
	);
#if ENGINE_TEST_HOOKS
	arguments.Value(
		"test-portal-producer-restart",
		"NAME",
		"Test hook: stop this world's portal image producer at its first portal lease"
	);
	arguments.Flag(
		"test-portal-acknowledgement-loss", "Test hook: lose the next inbound portal lease acknowledgement"
	);
	arguments.Value(
		"test-cloth-step-capture",
		"DIRECTORY",
		"Test hook: write what each cloth and soft body step is given, for just bench "
		"suite.engine.deform.bench.cloth-replay"
	);
	arguments.Value(
		"test-cloth-step-capture-every", "TICKS", "Ticks between captured cloth steps (default 100)"
	);
	arguments.Value(
		"test-cloth-islands",
		"TICKS",
		"Test hook: log each world's cloth islands and state hash every TICKS ticks"
	);
	arguments.Value(
		"test-cloth-energy",
		"TICKS",
		"Test hook: meter each world's cloth islands' energy and log it every TICKS ticks"
	);
#endif
	arguments.Value("processes", "N", "How many processes share this machine (default: worked out)");
	arguments.Value("physical-core", "N", "Physical-core slot assigned by a supervising driver");
	arguments.Value("process-index", "N", "Stable child index assigned by a supervising driver");
	arguments.Value("profile-out", "PATH", "Fold this run's frame graph into a .folded flamegraph capture");
	arguments.Value("benchmark-report", "PATH", "Write full-runtime benchmark measurements as JSON");
	arguments.Value("benchmark-seconds", "SECONDS", "Benchmark wall-clock interval (default 5)");
	arguments.Value(
		"benchmark-warmup", "SECONDS", "Run this long before benchmark measurement starts (default 10)"
	);
	arguments.Flag(
		"benchmark-wait-for-client",
		"Start the benchmark warm-up after a client is admitted, and serve it until it leaves"
	);
	arguments.Value(
		"updates-report",
		"PATH",
		"Write what each tick updated, and what of it for nothing, when the run ends; JSON for .json"
	);
	arguments.Value("updates-after", "SECONDS", "Leave this much of the start out of it (default 5)");
	arguments.Value(
		"heap-report", "PATH", "Write a heap profile when the run ends, and sample while running"
	);
	arguments.Value(
		"profile-window",
		"TICKS",
		"With --profile-out, also snapshot every TICKS ticks for scripts/flamegraph.py --average"
	);
	arguments.Value(
		"metrics-every", "SECONDS", "Report the engine's counters every SECONDS (0: only at shutdown)"
	);
	arguments.Value("listen", "PORT", "Serve the world to clients on this UDP port (0 for ephemeral)");
	arguments.Value(
		"page-origin",
		"ORIGIN",
		"Let web pages of this browser origin, or * for any, join as clients, over TCP at the port of "
		"--listen. Repeat it for more. None by default"
	);
	arguments.Flag(
		"page-webtransport",
		"Let those pages connect by WebTransport too, on the UDP port, where a lost packet holds up nothing. "
		"The log says what their address needs"
	);
	engine::net::DeclareConditionOptions(arguments);
	arguments.Value("max-clients", "N", "The hard cap on connected clients (default 64)");
	arguments.Value(
		"max-viewers", "N", "How many more may look in through a wormhole in another world (default 64)"
	);
	arguments.Flag("advertise", "Announce this server on the local subnet so clients can find it");
	arguments.Value("session-name", "NAME", "What to call this session in somebody's browser");
	arguments.Value(
		"session-key",
		"SECRET",
		"Make this session private: 64 hex characters, or a passphrase. Only clients holding it may join"
	);
	arguments.Value(
		"rendezvous", "HOST:PORT", "Register with a rendezvous point, so clients off this subnet can reach it"
	);
	arguments.Value(
		"content-store", "DIR", "Serve this content store to clients - the server serving its own disk"
	);
	arguments.Value("content-port", "PORT", "Port the attached origin listens on (0 for ephemeral)");
	arguments.Value(
		"content-grant-key", "HEX", "64 hex characters - the secret grants are issued and checked with"
	);
	arguments.Value(
		"transport",
		"MODE",
		"Which transports to answer: quic (default), datagram, or both. The server decides; a client "
		"opens with quic and falls back on its own"
	);
	arguments.Value(
		"identity-key",
		"HEX",
		"64 hex characters - the Ed25519 seed this server proves its identity with. Without it a "
		"relay in the path can read everything"
	);
	arguments.Value(
		"admit-key", "HEX", "Admit a client Ed25519 public key. Repeatable; clients prove the matching secret"
	);
	engine::game::DeclareScriptNetworkOptions(arguments);
	arguments.Value(
		"parent-pid", "PID", "Stop when this process ends. Set by a program that launched this one"
	);

	const auto parsed = arguments.Parse(argc, argv);
	if (!parsed.Ok) {
		std::fprintf(stderr, "%s\n\n%s", parsed.Error.c_str(), arguments.Help().c_str());
		return 2;
	}
	if (parsed.VersionRequested) {
		std::fputs(arguments.VersionLine().c_str(), stdout);
		return 0;
	}
	if (parsed.HelpRequested) {
		std::fputs(arguments.Help().c_str(), stdout);
		return 0;
	}
	if (parsed.DescribeRequested) {
		std::fputs(arguments.Describe().c_str(), stdout);
		return 0;
	}

	// **`--verbose` before the settings, so it reaches the settings' own
	// complaints**, and kept beside `engine.log-level` because every recipe in
	// this repository passes it.
	if (arguments.Has("verbose")) {
		engine::core::Log::SetLevel(engine::core::LogLevel::Trace);
	}
	if (arguments.Has("force-serial-compute")) {
		engine::core::Flags::Set("engine.serial-compute", "true", engine::core::FlagSource::CommandLine);
	}

	engine::game::ApplyScriptNetworkOptions(arguments);

	const engine::core::ConfigReport settings = engine::core::Config::Apply(arguments);
	if (!settings.Ok) {
		std::fprintf(stderr, "%s\n", settings.Error.c_str());
		return 2;
	}
	if (engine::core::Config::ListingWanted(arguments)) {
		std::fputs(engine::core::Flags::Listing().c_str(), stdout);
		return 0;
	}

	// Set before startup so every dispatch uses the measured serial path.
	engine::parallel::ApplyFlags();

	// The settings first, the command line over the top - see the client's
	// `main` for the precedence this expresses.
	server::Options options = server::OptionsFromFlags();
	options.TickRate = arguments.GetNumber("tick-rate", options.TickRate);
	options.WallClock = arguments.GetNumber("wall-clock", options.WallClock);
	options.PhysicsTickRate = arguments.GetNumber("physics-tick-rate", options.PhysicsTickRate);
	options.ReplicationTickRate = arguments.GetNumber("replication-tick-rate", options.ReplicationTickRate);
	options.Entities = static_cast<uint32_t>(arguments.GetInteger("entities", options.Entities));
	const int64_t worlds = arguments.GetInteger("worlds", options.Worlds);
	if (worlds < 1 || worlds > UINT32_MAX) {
		std::fprintf(stderr, "--worlds must be between 1 and %u.\n", UINT32_MAX);
		return 2;
	}
	options.Worlds = static_cast<uint32_t>(worlds);
	options.MaximumTicks = arguments.GetInteger("ticks", -1);
	options.Seconds = arguments.GetNumber("seconds", 0.0);
	options.MetricsReportSeconds =
		std::max(0.0, arguments.GetNumber("metrics-every", options.MetricsReportSeconds));
	// **Absent means unmanaged, which is not the same as `never`.** Unmanaged is
	// this program's behaviour before v0.13 and the one `just determinism` and
	// `just replay-check` compare against; `never` is a deliberate 24/7 server
	// that still resumes a suspended world when something arrives for it.
	if (const std::optional<std::string_view> idleFlag = arguments.Get("idle-close"); idleFlag) {
		const std::string_view idle = *idleFlag;
		options.ManageWorldLifetime = true;
		if (idle == "never") {
			options.IdleSleepMode = engine::world::IdleSleep::Never;
		} else if (idle == "immediate") {
			options.IdleSleepMode = engine::world::IdleSleep::Immediate;
		} else {
			options.IdleSleepMode = engine::world::IdleSleep::Timeout;
			options.IdleCloseSeconds = arguments.GetNumber("idle-close", options.IdleCloseSeconds);

			// Said out loud rather than clamped in silence. The decision clamps
			// anyway - see `world::MAXIMUM_IDLE_LIMIT_SECONDS` - and a number
			// quietly ignored reads as the flag not working.
			if (options.IdleCloseSeconds > engine::world::MAXIMUM_IDLE_LIMIT_SECONDS) {
				ENGINE_WARN(
					"--idle-close {:.4g}s is above the {:.4g}s ceiling and will be capped; "
					"use --idle-close never for a server that should not sleep",
					options.IdleCloseSeconds,
					engine::world::MAXIMUM_IDLE_LIMIT_SECONDS
				);
			}
		}
	}
	// **`||` rather than `=` for every bare flag.** An absent `--unpaced` is
	// silence and not "off", so assigning would let a command line with no such
	// flag on it overrule a config file that asked for one.
	options.Unpaced = options.Unpaced || arguments.Has("unpaced");

	// **`Has` then `GetInteger`, and the two-step is the opt-in.** A bare
	// `GetInteger` with a fallback would open the port on every run, because a
	// fallback is returned when the flag is absent. This way no flag at all
	// leaves whatever `server.control-port` said - which is minus one unless a
	// deployment deliberately opened it.
	//
	// `--mcp-port` takes a value; `core::Arguments` refuses the flag without
	// one, so the fallback below is reached only for a value that is not an
	// integer. It is this program's conventional port rather than a literal, for
	// the reason the declaration above gives.
	if (arguments.Has("mcp-port")) {
		options.ControlPort =
			static_cast<int>(arguments.GetInteger("mcp-port", engine::control::DEFAULT_SERVER_PORT));
	}
	if (!engine::dashboard::ReadFlags(
			arguments, engine::dashboard::DEFAULT_SERVER_PORT, options.DashboardPort
		)) {
		std::fprintf(stderr, "--dashboard-port must be a port from 0 to 65535.\n");
		return 2;
	}
	options.DataFactory = options.DataFactory || arguments.Has("data-factory");
	options.Chatter = options.Chatter || arguments.Has("chatter");

	if (auto store = arguments.Get("content-store")) {
		options.ContentStore = std::filesystem::path(*store);
	}
	options.ContentPort = static_cast<uint16_t>(arguments.GetInteger("content-port", options.ContentPort));
	if (auto host = arguments.Get("content-public-host")) {
		options.ContentPublicHost = std::string(*host);
	}
	if (auto key = arguments.Get("content-grant-key")) {
		options.ContentGrantKey = std::string(*key);
	}
	if (auto key = arguments.Get("identity-key")) {
		options.IdentityKey = std::string(*key);
	}
	for (const std::string_view origin : arguments.GetAll("page-origin")) {
		options.PageOrigins.emplace_back(origin);
	}
	options.PageWebTransport = options.PageWebTransport || arguments.Has("page-webtransport");
	for (const std::string_view key : arguments.GetAll("admit-key")) {
		options.AdmittedKeys.emplace_back(key);
	}
	std::string refused;
	if (auto network = engine::game::ScriptNetwork::FromFlags(refused)) {
		options.ScriptAccess = std::move(*network);
	} else {
		std::fprintf(stderr, "%s\n", refused.c_str());
		return 2;
	}
	if (std::string wrong; !server::ReadUpscaleOptions(arguments, options.Upscale, wrong)) {
		std::fprintf(stderr, "%s\n", wrong.c_str());
		return 2;
	}
	options.ParentProcess = static_cast<uint64_t>(arguments.GetInteger("parent-pid", 0));
	if (auto transport = arguments.Get("transport")) {
		if (const std::optional<engine::net::WireMode> mode = engine::net::ParseWireMode(*transport)) {
			options.Transport = *mode;
		} else {
			std::fprintf(
				stderr, "--transport '%s' is not quic, datagram or both\n", std::string(*transport).c_str()
			);
			return 2;
		}
	}

	if (auto game = arguments.Get("game")) {
		options.GamePath = std::string(*game);
	}
	if (auto record = arguments.Get("record")) {
		options.RecordPath = std::filesystem::path(*record);
	}
	if (auto replay = arguments.Get("replay")) {
		options.ReplayPath = std::filesystem::path(*replay);
	}
	if (auto profile = arguments.Get("profile-out")) {
		options.ProfilePath = std::filesystem::path(*profile);
	}
	if (auto report = arguments.Get("benchmark-report")) {
		options.BenchmarkReport = std::filesystem::path(*report);
	}
	options.BenchmarkSeconds = arguments.GetNumber("benchmark-seconds", options.BenchmarkSeconds);
	options.BenchmarkWarmup = arguments.GetNumber("benchmark-warmup", options.BenchmarkWarmup);
	options.BenchmarkWaitForClient = arguments.Has("benchmark-wait-for-client");
	if (auto report = arguments.Get("updates-report")) {
		options.UpdatesReport = std::filesystem::path(*report);
	}
	options.UpdatesAfter = arguments.GetNumber("updates-after", options.UpdatesAfter);
	if (!std::isfinite(options.UpdatesAfter) || options.UpdatesAfter < 0.0) {
		std::fprintf(stderr, "--updates-after needs a number of seconds, zero or more\n");
		return 2;
	}
	if (auto report = arguments.Get("heap-report")) {
		options.HeapReport = std::filesystem::path(*report);
	}
	options.ProcessIndex =
		static_cast<uint32_t>(std::max<int64_t>(0, arguments.GetInteger("process-index", 0)));
	options.ProfilePath = server::ProcessOutputPath(options.ProfilePath, options.ProcessIndex);
	options.BenchmarkReport = server::ProcessOutputPath(options.BenchmarkReport, options.ProcessIndex);
	options.HeapReport = server::ProcessOutputPath(options.HeapReport, options.ProcessIndex);
	options.UpdatesReport = server::ProcessOutputPath(options.UpdatesReport, options.ProcessIndex);
	options.ProfileWindowTicks =
		static_cast<uint64_t>(std::max<int64_t>(0, arguments.GetInteger("profile-window", 0)));
	if (auto assets = arguments.Get("override-assets-directory")) {
		options.AssetsDirectory = std::filesystem::path(*assets);
	}
	if (auto root = arguments.Get("datastore-root")) {
		options.DataStoreRoot = std::filesystem::path(*root);
	}
	if (auto environment = arguments.Get("datastore-environment")) {
		const auto storeEnvironment = engine::world::SharedStoreEnvironmentOf(*environment);
		if (!storeEnvironment) {
			std::fprintf(
				stderr,
				"--datastore-environment '%s' is not mock or live\n",
				std::string(*environment).c_str()
			);
			return 2;
		}
		options.DataStoreEnvironment = *storeEnvironment;
	}
	if (auto host = arguments.Get("host")) {
		options.HostName = std::string(*host);
		options.HostTickExchange = arguments.Has("host-tick-exchange");
		for (const std::string_view world : arguments.GetAll("world")) {
			options.HostWorlds.emplace_back(world);
		}
	} else if (arguments.Has("world")) {
		std::fprintf(stderr, "--world names a world for a host, and needs --host.\n");
		return 2;
	}

	for (const std::string_view world : arguments.GetAll("remote-world")) {
		options.RemoteWorlds.emplace_back(world);
	}
	if (const auto split = arguments.Get("split-world")) options.SplitWorld = std::string(*split);
	options.ShardBudgetMilliseconds =
		std::max(0.0, arguments.GetNumber("shard-budget", options.ShardBudgetMilliseconds));
	options.WorldsPerHost =
		static_cast<uint32_t>(arguments.GetInteger("worlds-per-host", options.WorldsPerHost));
	options.AcceptHostsPort = static_cast<int>(arguments.GetInteger("accept-hosts", options.AcceptHostsPort));
	if (auto driver = arguments.Get("join")) options.JoinAddress = std::string(*driver);
	if (auto key = arguments.Get("host-key")) options.HostKey = std::string(*key);
	if (auto address = arguments.Get("host-address")) options.HostAddress = std::string(*address);
	options.GatherHosts = static_cast<uint32_t>(
		std::max<int64_t>(1, arguments.GetInteger("gather-hosts", options.GatherHosts))
	);
	options.SpawnHostsAfterSeconds = arguments.GetNumber("spawn-hosts-after", options.SpawnHostsAfterSeconds);
	options.CheckpointSeconds = arguments.GetNumber("checkpoint-seconds", options.CheckpointSeconds);
	if (const auto root = arguments.Get("cell-spill-directory"))
		options.CellSpill.Root = std::filesystem::path(*root);
	options.CellSpill.MaximumBytes = engine::world::CellSpillBytes(arguments.GetInteger(
		"cell-spill-megabytes", static_cast<int64_t>(options.CellSpill.MaximumBytes >> 20)
	));
	options.AwaitGrants = arguments.Has("await-grants");
	options.ReservedServers = static_cast<uint32_t>(
		std::max<int64_t>(0, arguments.GetInteger("reserved-servers", options.ReservedServers))
	);
	options.ReservedServerIdleSeconds =
		arguments.GetNumber("reserved-server-idle", options.ReservedServerIdleSeconds);
	if (auto program = arguments.Get("host-program")) {
		options.HostProgram = std::filesystem::path(*program);
	}
	if (auto program = arguments.Get("presentation-program")) {
		options.PresentationProgram = std::filesystem::absolute(std::filesystem::path(*program));
	}
#if ENGINE_TEST_HOOKS
	if (auto world = arguments.Get("test-portal-producer-restart"))
		server::test_support::PortalProducerRestart.Arm(engine::core::Name(*world).Id());
	if (arguments.Has("test-portal-acknowledgement-loss"))
		server::test_support::PortalAcknowledgementLoss.Arm();
	if (auto directory = arguments.Get("test-cloth-step-capture"))
		engine::deform::CaptureSteps(
			*directory, static_cast<int>(arguments.GetNumber("test-cloth-step-capture-every", 100.0))
		);
	if (arguments.Has("test-cloth-islands"))
		engine::deform::WatchClothIslands(static_cast<int>(arguments.GetNumber("test-cloth-islands", 100.0)));
	if (arguments.Has("test-cloth-energy"))
		engine::deform::WatchClothEnergy(static_cast<int>(arguments.GetNumber("test-cloth-energy", 100.0)));
#endif
	if (auto directory = arguments.Get("observe-dir")) options.ObserveDirectory = *directory;
	options.ObserveTrace =
		static_cast<uint64_t>(std::max<int64_t>(0, arguments.GetInteger("observe-trace", 0)));
	options.Processes = static_cast<uint32_t>(arguments.GetInteger("processes", options.Processes));
	if (arguments.Has("physical-core")) {
		options.PhysicalCore =
			static_cast<uint32_t>(arguments.GetInteger("physical-core", options.PhysicalCore));
	}

	if (std::string error; !engine::net::ReadConditionOptions(arguments, options.Network, error)) {
		std::fprintf(stderr, "%s\n", error.c_str());
		return 2;
	}
	if (arguments.Has("listen")) {
		const int64_t port = arguments.GetInteger("listen", 0);
		if (port < 0 || port > 65535) {
			std::fprintf(stderr, "--listen takes a port between 0 and 65535.\n");
			return 2;
		}

		// Zero is a real answer here - bind an ephemeral port - so "was it
		// given" and "what was it set to" are different questions and the flag
		// being present is what turns listening on.
		options.ListenPort = static_cast<uint16_t>(port);
		options.Listening = true;
	}

	options.MaximumClients =
		static_cast<uint32_t>(arguments.GetInteger("max-clients", options.MaximumClients));
	options.MaximumViewers =
		static_cast<uint32_t>(arguments.GetInteger("max-viewers", options.MaximumViewers));

	options.Advertise = options.Advertise || arguments.Has("advertise");
	if (auto name = arguments.Get("session-name")) {
		options.SessionName = std::string(*name);
	}
	if (auto secret = arguments.Get("session-key")) {
		options.SessionSecret = std::string(*secret);
	}
	if (auto point = arguments.Get("rendezvous")) {
		options.RendezvousAddress = std::string(*point);
	}

	if (!options.HostName.empty() && !options.RemoteWorlds.empty()) {
		// A host that spawned hosts of its own would build a tree nobody
		// planned and nothing supervises above the first level.
		std::fprintf(stderr, "--host and --remote-world are for opposite ends of a link.\n");
		return 2;
	}
	if (options.HostName.empty() && options.PhysicalCore != UINT32_MAX) {
		std::fprintf(stderr, "--physical-core is assigned by a supervising driver and needs --host.\n");
		return 2;
	}

	options.WatchFrames = arguments.Has("graph");
	// Before startup, whose spans a Tracy capture and the page want as well.
	engine::core::FrameGraph::SetEnabled(options.WatchFrames || options.DashboardPort >= 0);
	// A machine at work takes the core from a tick now and then. The page says so.
	if (options.DashboardPort >= 0) engine::core::SetCoreWaitsRecorded(true);

	server::Server host;
	if (!host.Initialise(options)) {
		// Initialise may have started the job pool before failing.
		host.Shutdown();
		ENGINE_ERROR("server failed to start");
		return 1;
	}

	// **The component table closes here, and this is what makes the determinism
	// promise real rather than intended.** Registration order fixes component
	// ids, ids identify archetypes, and archetypes are iterated in id order -
	// so two runs that register the same types in a different order visit rows
	// in a different order, and a floating-point sum over those rows diverges.
	// `Components::Seal` is what pins it, and until v0.19 its only caller was a
	// test, which meant the guarantee `just determinism` and `just replay-check`
	// rest on was not switched on in any shipped binary.
	//
	// **After `Initialise`, because that is what registers everything.** Every
	// module's `Register*Components` runs during start-up, and a `Store`'s
	// constructor registers the instance components on the way past. Sealing
	// before that would close an empty table.
	//
	// **A script component may still be declared after this.** Its id never
	// leaves the process, so `Components::RegisterDescribed` accepts it, and a
	// declaration that disagrees with one already held is a readable refusal.
	engine::ecs::Components::Seal();

	Running = &host;
	std::signal(SIGINT, OnInterrupt);
	std::signal(SIGTERM, OnInterrupt);

	const server::RunSummary summary = host.Run();

	Running = nullptr;
	host.Shutdown();
	return summary.Failed ? 1 : 0;
}
