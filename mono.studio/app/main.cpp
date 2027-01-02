// A thin main over the studio library. Everything here is argument parsing;
// everything after it is a call into a library.
//
// The same split `mono.client/app/main.cpp` makes, and for the same reason: a
// test binary needs something to link, and a program that is one executable's
// worth of globbed sources cannot be driven by one.

#include <engine/assets/Bundle.hpp>
#include <engine/assets/ContentPolicy.hpp>
#include <engine/control/DeviceBridge.hpp>
#include <engine/control/Server.hpp>
#include <engine/core/Arguments.hpp>
#include <engine/core/Config.hpp>
#include <engine/core/CoreWait.hpp>
#include <engine/core/DriverShaders.hpp>
#include <engine/core/Flags.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/OpenFiles.hpp>
#include <engine/dashboard/Dashboard.hpp>
#include <engine/examples/DemosLoader.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/game/ScriptNetwork.hpp>
#include <engine/net/ConditionOptions.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/parallel/Settings.hpp>
#include <engine/render/Settings.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/script/ComputeJobs.hpp>
#include <engine/world/PortalTrace.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>
#include <studio/RobloxImport.hpp>
#include <studio/Termination.hpp>

int main(int argc, char **argv) {
	if (engine::script::ComputeWorkerRequested(argc, argv)) {
		return engine::script::RunComputeWorker();
	}
	engine::script::ConfigureComputeWorkerProgram(argv[0]);
	engine::core::Log::Initialise("studio");
	// Before SDL, the driver or the audio server open anything.
	if (const uint64_t files = engine::core::RaiseOpenFileLimit(); files != 0)
		ENGINE_INFO("up to {} files may be open", files);
	if (const auto folder = engine::core::KeepDriverShaders(); !folder.empty())
		ENGINE_INFO("the driver keeps its shaders in {}", folder.string());
	if (const auto folder = engine::render::KeepShaderPrograms(); !folder.empty())
		ENGINE_INFO("compiled shaders are kept in {}", folder.string());

	// **The engine's settings and the content policy, and no `studio.*` table.**
	// An editor already persists its own preferences in a document it owns -
	// `studio/Config.hpp` - and a second place to say the same things is the
	// drift rule 2 is about. What a config file adds here is the settings that
	// are *not* the editor's: the log level, the job pool, and which content
	// forms this machine will decode, all three of which a studio shares with
	// the client it is previewing for.
	engine::core::Config::DeclareEngineFlags();
	engine::parallel::DeclareFlags();
	engine::examples::DeclareFlags();
	engine::world::DeclarePortalTraceFlags();
	engine::render::DeclareFlags();
	engine::assets::DeclareContentFlags(engine::assets::ContentVerb::Handle);

	engine::core::Arguments arguments("studio", "atomic studio - builds a game.");
	engine::core::Config::DeclareOptions(arguments);

	engine::game::DeclareScriptNetworkOptions(arguments);

	arguments.Flag("verbose", "Log at trace level");
	arguments.Flag(
		"force-serial-compute",
		"Run every parallel dispatch on one thread, so the frame graph keeps every span"
	);
	arguments.Flag("headless", "Run with no window (needs --frames)");
	arguments.Flag("data-factory", "Start an empty isolated Studio data-factory host (needs --mcp-port)");
	arguments.Flag(
		"uncapped", "Force no frame rate ceiling, overriding saved pacing (fresh default: uncapped)"
	);

	// The client's names for the same two panels. See `Options::ShowStatistics`.
	arguments.Flag("stats", "Open the statistics panel (F7)");
	arguments.Flag("graph", "Open and select the frame graph (F8)");
	arguments.Flag("all-panels", "Open every panel at startup, as View > Show Every Panel does");
	arguments.Flag("assets", "Open the assets manager");
	arguments.Flag("viewport2", "Open the second viewport (same as --viewports 2)");

	arguments.Value("game", "PATH", "Game file to open at startup (.agame or .auniverse)");
	arguments.Value(
		"demo", "NAME", "Add a world from this bundled demo at startup (for example SoftBodies.luau)"
	);
	arguments.Value("rojo", "PATH", "Sync this Rojo project or universe at startup ($ATOMIC_ROJO_PROJECT)");
	arguments.Value("rbxl-to-aworld", "PATH", "Convert one Roblox place to a .aworld without opening Studio");
	arguments.Value("report-rows", "N", "Rows per section in the --rbxl-to-aworld report (default 25)");
	arguments.Flag("no-terrain", "Skip terrain for --rbxl-to-aworld");
	arguments.Flag(
		"keep-scripts-enabled",
		"With --rbxl-to-aworld: leave each script as the place had it (default: every script disabled)"
	);
	arguments.Value(
		"roblox-assets",
		"PATH",
		"With --rbxl-to-aworld: a `rbxl download-assets` folder; meshes found there are drawn"
	);
	arguments.Value(
		"roblox-place",
		"PATH",
		"With --rbxl-to-aworld of a Rojo project: a place imported first, code synced on top"
	);
	arguments.Value(
		"output-world", "PATH", "Write --rbxl-to-aworld here (default: the source path with .aworld)"
	);
	arguments.Value("config-root", "DIR", "Keep this run's Studio configuration in DIR");
	arguments.Value("width", "PX", "Window width (default 1600)");
	arguments.Value("height", "PX", "Window height (default 900)");
	arguments.Value("scale", "FACTOR", "Interface scale (default 1.0)");
	arguments.Value("tick-rate", "HZ", "Simulation ticks per second while running (default 60)");
	engine::net::DeclareConditionOptions(arguments);
	arguments.Value("frames", "N", "Exit after N presented frames");
	arguments.Value("viewports", "N", "Open N viewport panels at startup (default 1)");
	arguments.Value("capture", "PATH", "Write the viewport's world to a BMP and carry on");
	arguments.Value(
		"capture-world", "NAME", "Point --capture at this scene, such as \"Rings (client 1)\" in Play"
	);
	arguments.Value("team-host", "PORT", "Host a Team Create session on this port at startup (0 picks one)");
	arguments.Value("team-join", "HOST:PORT", "Join a Team Create session at startup");
	arguments.Value("team-name", "NAME", "Name other Team Create editors see");
	arguments.Value("asset-pipeline", "NAME", "Open the Asset Pipeline panel on a new pipeline of this name");
	arguments.Flag("asset-pipeline-bake", "Press Bake once on the --asset-pipeline pipeline at startup");
	arguments.Value("camera", "X,Y,Z", "Start the editor camera here, looking at the origin");
	arguments.Value("profile-snapshot", "PATH", "Write a frame-graph snapshot when the run ends");
	arguments.Value("profile-folded", "PATH", "Write folded frame-graph stacks when the run ends");
	arguments.Value(
		"heap-report", "PATH", "Write a heap profile when the run ends, and sample while running"
	);
	arguments.Value("frames-in-flight", "N", "Frames the CPU may queue ahead of the GPU: 1 to 3 (default 2)");
	arguments.Value("idle-close", "SECONDS", "Close an empty world after this long (default 300)");
	arguments.Value("run", "MODE", "Start in edit, server or play (default edit)");
	arguments.Value("play-clients", "N", "Clients each Play opens: 1 to 16 (default 1)");
	arguments.Flag("decoupled-display", "Never wait for the display; present only when it is free");
	arguments.Value(
		"surface-bounces",
		"N",
		"Levels of mirror-in-mirror per frame, overriding the world (default: measured)"
	);

	// The control surface. Off unless asked for - see `Options::ControlPort`.
	//
	// **"conventionally" rather than "default", because there is no default.**
	// `core::Arguments::Value` requires a value, so `--mcp-port` on its own is a
	// parse error and no number is ever supplied for the caller. The help said
	// "default 8738" and the comment beside it described what a bare flag would
	// open, which was a shape this parser has never had. The number is still read
	// from the one constant so the text cannot drift from what `.mcp.json` dials.
	arguments.Value(
		"mcp-port",
		"PORT",
		"Listen for Model Context Protocol on 127.0.0.1:PORT (conventionally " +
			std::to_string(engine::control::DEFAULT_PORT) + ")"
	);
	engine::dashboard::AddFlags(arguments, engine::dashboard::DEFAULT_STUDIO_PORT);
	arguments.Value(
		"device-bridge",
		"PORT",
		"Let programs on this machine feed virtual devices through 127.0.0.1:PORT (conventionally " +
			std::to_string(engine::control::DEFAULT_DEVICE_BRIDGE_PORT) + ")"
	);
	arguments.Value(
		"device-bridge-token", "FILE", "Where the device bridge's token is (default: a private one)"
	);
	arguments.Value("override-assets-directory", "DIR", "Read shaders and data from here");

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
		// A program that ships as one file has its demos in the bundle.
		(void)engine::assets::OpenBundle(engine::assets::LinkedBundle());
		arguments.Choices("demo", engine::examples::DemosLoader().Names());
		std::fputs(arguments.Describe().c_str(), stdout);
		return 0;
	}

	// Applied before the first preference, keybind, recent-project or layout
	// read. This is one override for the whole editor rather than a test mode
	// each configuration owner has to remember independently.
	if (const auto configRoot = arguments.Get("config-root")) {
		studio::SetConfigRoot(std::filesystem::path(*configRoot));
	}

	// **Before anything starts a world or a job.** The flag is read on every
	// dispatch, so setting it late would leave the frames before it with the
	// shape it exists to remove - and those are the frames somebody was
	// watching while the program came up.
	//
	// It makes the program slower on purpose. See `parallel::SetForceSerialCompute`:
	// this is a measurement instrument, and the number it produces is a serial
	// cost rather than a verdict on the parallel one.
	if (arguments.Has("force-serial-compute")) {
		engine::core::Flags::Set("engine.serial-compute", "true", engine::core::FlagSource::CommandLine);
		engine::parallel::SetForceSerialCompute(true);
		ENGINE_INFO("serial compute forced: every dispatch runs on its caller's thread");
	}

	if (arguments.Has("verbose")) {
		engine::core::Log::SetLevel(engine::core::LogLevel::Trace);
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
	engine::parallel::ApplyFlags();

	const auto robloxSource = arguments.Get("rbxl-to-aworld");
	if (!robloxSource && arguments.Get("output-world")) {
		std::fputs("--output-world needs --rbxl-to-aworld\n", stderr);
		return 2;
	}
	if (robloxSource) {
		const auto output = arguments.Get("output-world");
		const std::filesystem::path robloxDestination =
			output ? std::filesystem::path(*output)
				   : std::filesystem::path(*robloxSource).replace_extension(".aworld");
		studio::RobloxAssetMappings assetMappings;
		studio::RobloxClassMappings classMappings;
		std::string error;
		if (!studio::LoadRobloxAssetMappings(assetMappings, error) ||
			!studio::LoadRobloxClassMappings(classMappings, error)) {
			std::fprintf(stderr, "%s\n", error.c_str());
			return 1;
		}

		// The editor starts the job pool when its window opens; a headless port
		// needs it for parallel terrain meshing and script lint.
		engine::parallel::Jobs::Start(engine::parallel::WorkersPerHost(1));
		studio::RobloxImportOptions portOptions;
		portOptions.ConvertTerrain = !arguments.Has("no-terrain");
		portOptions.DisableScripts = !arguments.Has("keep-scripts-enabled");
		if (auto place = arguments.Get("roblox-place")) {
			portOptions.BasePlace = std::filesystem::path(*place);
		}
		if (auto assets = arguments.Get("roblox-assets")) {
			portOptions.RobloxAssets = std::filesystem::path(*assets);
		}
		studio::RobloxWorldPortResult report;
		if (!studio::PortRobloxPlace(
				std::filesystem::path(*robloxSource),
				robloxDestination,
				assetMappings,
				classMappings,
				report,
				error,
				portOptions
			)) {
			std::fprintf(stderr, "%s\n", error.c_str());
			return 1;
		}
		const auto rows = static_cast<size_t>(std::max<int64_t>(arguments.GetInteger("report-rows", 25), 1));
		std::fputs(studio::FormatRobloxPortReport(report, rows).c_str(), stdout);
		return 0;
	}

	// **The configured values first, then the flags over the top.** Only this
	// function can tell a flag that was given from one that was left at its
	// default - `Arguments::GetNumber(name, fallback)` answers the fallback for
	// an absent flag - so the reconciliation belongs here and nowhere else.
	// `studio/Config.hpp` states the rule: a flag is for one run and a
	// preference is a thing somebody set and expects to find again.
	studio::Preferences preferences;
	preferences.Load();

	studio::Options options;
	options.Scale = preferences.Scale;
	options.Width = static_cast<int>(arguments.GetInteger("width", options.Width));
	options.Height = static_cast<int>(arguments.GetInteger("height", options.Height));
	options.Scale = static_cast<float>(arguments.GetNumber("scale", options.Scale));
	options.ScaleAuthored = arguments.Has("scale");
	options.TickRate = arguments.GetNumber("tick-rate", options.TickRate);
	options.TickRateAuthored = arguments.Has("tick-rate");
	if (std::string error; !engine::net::ReadConditionOptions(arguments, options.Network, error, true)) {
		std::fprintf(stderr, "%s\n", error.c_str());
		return 2;
	}
	std::string refused;
	if (auto network = engine::game::ScriptNetwork::FromFlags(refused)) {
		options.ScriptAccess = std::move(*network);
	} else {
		std::fprintf(stderr, "%s\n", refused.c_str());
		return 2;
	}
	options.MaximumFrames = arguments.GetInteger("frames", -1);
	// **`Has` then `GetInteger`, and the two-step is the opt-in.** A bare
	// `GetInteger` with a fallback would open the port on every run, because a
	// fallback is returned when the flag is absent. This way no flag at all
	// leaves the socket shut.
	//
	// `--mcp-port` takes a value; the parser refuses the flag without one, so
	// the fallback below is reached only for a value that is not an integer.
	// It is the configured port rather than a number written here, so somebody
	// who set one in the panel gets it back rather than a literal.
	options.ControlPort = arguments.Has("mcp-port")
							  ? static_cast<int>(arguments.GetInteger("mcp-port", preferences.ControlPort))
							  : -1;
	if (!engine::dashboard::ReadFlags(
			arguments, engine::dashboard::DEFAULT_STUDIO_PORT, options.DashboardPort
		)) {
		std::fprintf(stderr, "--dashboard-port must be a port from 0 to 65535.\n");
		return 2;
	}
	if (arguments.Has("device-bridge")) {
		options.DeviceBridgePort = static_cast<int>(arguments.GetInteger("device-bridge", -1));
		if (options.DeviceBridgePort < 0 || options.DeviceBridgePort > 65535) {
			std::fprintf(stderr, "--device-bridge must be a port from 0 to 65535.\n");
			return 2;
		}
	}
	if (auto token = arguments.Get("device-bridge-token")) options.DeviceBridgeToken = *token;
	options.SurfaceBounces = static_cast<int>(arguments.GetInteger("surface-bounces", 0));
	options.Headless = arguments.Has("headless");
	options.DataFactory = arguments.Has("data-factory");
	options.Uncapped = arguments.Has("uncapped");
	// A flag turns a panel on for this run, on top of what was open last time
	// (`panels.json`, applied by `Editor::RestoreOpenPanels`).
	options.ShowStatistics = arguments.Has("stats");
	options.ShowFrameGraph = arguments.Has("graph");
	options.FocusFrameGraph = arguments.Has("graph");
	options.ShowEveryPanel = arguments.Has("all-panels");
	options.ShowAssetsPanel = arguments.Has("assets");
	// **`--viewport2` is the old spelling of `--viewports 2` and still works.**
	// Whichever asks for more wins, because both mean "open at least this many"
	// and neither can sensibly close a panel the other opened.
	//
	// The floor of one is not politeness about bad input: `StartViewports` is
	// unsigned, so a negative would arrive as a request for four billion panels.
	options.StartViewports = static_cast<size_t>(
		std::max<int64_t>({arguments.GetInteger("viewports", 1), arguments.Has("viewport2") ? 2 : 1, 1})
	);

	// A headless run has no window to close, so without a budget it would never
	// stop. Refused rather than given a default, because a default here is a
	// number nobody chose deciding how long a build server waits.
	if (options.Headless && options.MaximumFrames < 0) {
		std::fprintf(stderr, "--headless needs --frames N: there is no window to close\n");
		return 2;
	}

	if (auto game = arguments.Get("game")) {
		options.Game = std::filesystem::path(*game);
	}

	// **The flag, or the variable when there is no flag.** Same reconciliation
	// as every other option on this page and in the same direction: what
	// somebody typed for this run wins over what their shell has been carrying
	// all day. Nothing writes the variable back, so `--rojo` cannot make an
	// environment sticky.
	if (auto project = arguments.Get("rojo")) {
		options.RojoProject = std::filesystem::path(*project);
		// arch-waiver environment-read: a second spelling of `--rojo`, named in its help
	} else if (const char *environment = std::getenv("ATOMIC_ROJO_PROJECT");
			   environment != nullptr && environment[0] != '\0') {
		options.RojoProject = std::filesystem::path(environment);
	}
	if (auto mode = arguments.Get("run")) {
		if (*mode == "play") {
			options.StartIn = studio::RunMode::Play;
		} else if (*mode == "server") {
			options.StartIn = studio::RunMode::Server;
		} else if (*mode != "edit") {
			std::fprintf(
				stderr,
				"--run: expected edit, server or play, not '%.*s'\n",
				static_cast<int>(mode->size()),
				mode->data()
			);
			return 2;
		}
	}
	if (auto demo = arguments.Get("demo")) {
		options.Demo = *demo;
	}
	if (auto world = arguments.Get("capture-world")) {
		options.CaptureWorld = *world;
	}
	if (auto port = arguments.Get("team-host")) {
		options.TeamHost = std::atoi(std::string(*port).c_str());
	}
	if (auto address = arguments.Get("team-join")) {
		options.TeamJoin = *address;
	}
	if (auto name = arguments.Get("team-name")) {
		options.TeamName = *name;
	}
	if (auto pipeline = arguments.Get("asset-pipeline")) {
		options.AssetPipelineStart = *pipeline;
	}
	options.AssetPipelineBake = arguments.Has("asset-pipeline-bake");
	if (auto camera = arguments.Get("camera")) {
		options.CameraStart = *camera;
	}
	if (auto capture = arguments.Get("capture")) {
		options.Capture = std::filesystem::path(*capture);

		// **A headless capture pins the animation clock, and it is not a flag.**
		// The only reason to take one is to compare it with another, and a clock
		// accumulated from the measured frame delta lands frame N on a different
		// phase every run - two captures of one unchanged world differ by about
		// an eighth of their bytes, which swamps most changes worth checking.
		//
		// Headless only, because a capture taken while somebody is watching is a
		// screenshot of what they are watching, and pinning the clock there would
		// make the picture disagree with the window it came from.
		if (options.Headless) {
			options.FixedAnimationStep = 1.0 / 60.0;
		}
	}
	if (auto folded = arguments.Get("profile-folded")) {
		options.ProfileFolded = std::filesystem::path(*folded);
	}
	if (auto snapshot = arguments.Get("profile-snapshot")) {
		options.ProfileSnapshot = std::filesystem::path(*snapshot);
	}
	if (auto report = arguments.Get("heap-report")) {
		options.HeapReport = std::filesystem::path(*report);
	}
	options.DecoupledDisplay = arguments.Has("decoupled-display");
	options.PlayClients = static_cast<int>(arguments.GetInteger("play-clients", options.PlayClients));
	options.FramesInFlight =
		static_cast<int>(arguments.GetInteger("frames-in-flight", options.FramesInFlight));
	options.IdleCloseSeconds =
		static_cast<float>(arguments.GetNumber("idle-close", options.IdleCloseSeconds));
	options.IdleCloseSecondsAuthored = arguments.Has("idle-close");
	if (auto assets = arguments.Get("override-assets-directory")) {
		options.Assets = std::filesystem::path(*assets);
	}

	// Before `Initialise` calls `SDL_Init`, so SDL keeps its hands off them.
	studio::InstallTerminationHandlers();

	studio::Editor editor;
	if (!editor.Initialise(options)) {
		ENGINE_ERROR("the studio failed to start");
		return 1;
	}

	// The profiler's sums, averages and layout run beside the frame, not in it.
	engine::core::FrameGraph::SetBackgroundAnalysis(true);
	// A machine at work takes the core from the frame now and then. The graph says so.
	engine::core::SetCoreWaitsRecorded(true);
	const int result = editor.Run();
	engine::core::FrameGraph::SetBackgroundAnalysis(false);
	return result;
}
