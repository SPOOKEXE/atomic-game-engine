// Thin argument-parsing entry point over the client library.

#include "../src/FrameObservationChannel.hpp"

#include <engine/assets/Bundle.hpp>
#include <engine/assets/ContentPolicy.hpp>
#include <engine/assets/LocalStore.hpp>
#include <engine/control/DeviceBridge.hpp>
#include <engine/control/Server.hpp>
#include <engine/core/Arguments.hpp>
#include <engine/core/Config.hpp>
#include <engine/core/CoreWait.hpp>
#include <engine/core/DriverShaders.hpp>
#include <engine/core/Flags.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Locale.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/OpenFiles.hpp>
#include <engine/dashboard/Dashboard.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/examples/DemosLoader.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/game/Game.hpp>
#include <engine/net/ConditionOptions.hpp>
#include <engine/net/Settings.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/ProcessChannel.hpp>
#include <engine/parallel/Settings.hpp>
#include <engine/render/Settings.hpp>
#include <engine/render/diagnostics/DebugPanels.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/script/ComputeJobs.hpp>
#include <engine/world/PortalTrace.hpp>
#include <engine/world/RenderingProfile.hpp>

#include <cctype>
#include <client/Client.hpp>
#include <client/PlayerSettings.hpp>
#include <client/Scene.hpp>
#include <client/Settings.hpp>
#include <cmath>
#include <cstdio>
#include <discord/Settings.hpp>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace {

	// Matches a tab by name, case-insensitively, so `--profiler-tab systems`
	// does not depend on how the enum happens to be spelled.
	bool ParseProfilerTab(std::string_view given, engine::render::ProfilerTab &out) {
		std::string wanted(given);
		for (char &character : wanted) {
			character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
		}

		for (uint8_t index = 0; index < static_cast<uint8_t>(engine::render::ProfilerTab::Count); index++) {
			const auto candidate = static_cast<engine::render::ProfilerTab>(index);
			if (engine::render::GetProfilerTabName(candidate) == wanted) {
				out = candidate;
				return true;
			}
		}
		return false;
	}
}

int main(int argc, char **argv) {
	if (engine::script::ComputeWorkerRequested(argc, argv)) {
		return engine::script::RunComputeWorker();
	}
	engine::script::ConfigureComputeWorkerProgram(argv[0]);
	engine::core::Log::Initialise("client");
	// Before SDL, the driver or the audio server open anything.
	if (const uint64_t files = engine::core::RaiseOpenFileLimit(); files != 0)
		ENGINE_INFO("up to {} files may be open", files);
	if (const auto folder = engine::core::KeepDriverShaders(); !folder.empty())
		ENGINE_INFO("the driver keeps its shaders in {}", folder.string());
	if (const auto folder = engine::render::KeepShaderPrograms(); !folder.empty())
		ENGINE_INFO("compiled shaders are kept in {}", folder.string());

	// **Declared before anything is parsed or read**, because a config key that
	// names a flag no registrar declared is an error and a program that
	// declared its tables late would refuse its own settings.
	engine::core::Config::DeclareEngineFlags();
	engine::parallel::DeclareFlags();
	engine::examples::DeclareFlags();
	engine::world::DeclarePortalTraceFlags();
	engine::net::DeclareFlags();
	engine::render::DeclareFlags();
	engine::assets::DeclareContentFlags(engine::assets::ContentVerb::Handle);
	client::DeclareFlags();

	// The `discord.*` table, shared with the server and the origin. Declared
	// rather than owned: what it says differs per program and the wording lives
	// in `DiscordPresence.cpp`, but the switches are one table so a config file
	// spells them the same everywhere.
	discord::DeclareFlags();

	engine::core::Arguments arguments("client", "atomic - runs a game.");
	engine::core::Config::DeclareOptions(arguments);

	arguments.Flag("stats", "Open the F3 statistics panel at startup");
	arguments.Flag("net", "Open the F4 network panel at startup (needs --connect)");
	arguments.Flag("debug-panel", "Open the F9 debug panel at startup");
	arguments.Flag("graph", "Open the F5 frame graph at startup");
	arguments.Flag("uncapped", "Present without waiting for vblank (default); overrides configured VSync");
	arguments.Flag("vsync", "Wait for vblank instead of uncapped presentation; ignores --max-fps");
	arguments.Value("frames-in-flight", "N", "Frames the CPU may queue ahead of the GPU: 1 (default) to 3");
	arguments.Value(
		"texture-budget-mib",
		"N",
		"Texture-table capacity in MiB. Default 512; raise only for an explicit residency benchmark"
	);
	arguments.Value(
		"texture-streaming-mib",
		"N",
		"GPU bytes in MiB for streamed texture mips. Default 384; 0 keeps every texture fully resident"
	);
	arguments.Value(
		"texture-anisotropy",
		"N",
		"Texture reads along a surface seen at a low angle, 1 to 16. Default 4; 1 is plain filtering"
	);
	arguments.Flag("headless", "Run with no window (needs --frames except for --data-factory)");
	arguments.Flag(
		"data-factory",
		"Enable the single-world paused data-factory capture host; runs until stopped unless --frames is "
		"given"
	);
	arguments.Value(
		"presentation-world", "NAME", "Serve one game world's portal images on an inherited driver link"
	);
	arguments.Value("presentation-session", "N", "Fresh driver-assigned session for the presentation host");
	arguments.Value(
		"frame-observation-channel",
		"RUN",
		"Return bounded native frame observations over an inherited diagnostic link"
	);
	arguments.Value("max-fps", "N", "Cap presentation FPS (default 0, no cap). Ignored with --vsync");
	arguments.Flag("verbose", "Log at trace level");
	// Value-taking and absent by default. The conventional number remains in
	// one constant, while any valid port supplied here is used as written.
	arguments.Value(
		"mcp-port",
		"PORT",
		"Listen for Model Context Protocol on 127.0.0.1:PORT (conventionally " +
			std::to_string(engine::control::DEFAULT_CLIENT_PORT) + ")"
	);
	engine::dashboard::AddFlags(arguments, engine::dashboard::DEFAULT_CLIENT_PORT);
	arguments.Value(
		"device-bridge",
		"PORT",
		"Let programs on this machine feed virtual devices through 127.0.0.1:PORT (conventionally " +
			std::to_string(engine::control::DEFAULT_DEVICE_BRIDGE_PORT) + ")"
	);
	arguments.Value(
		"device-bridge-token", "FILE", "Where the device bridge's token is (default: a private one)"
	);
	arguments.Flag("no-script-input", "Refuse input made by AutomationService scripts until F11 allows it");
	arguments.Flag(
		"force-serial-compute",
		"Run every parallel dispatch on one thread, so the frame graph keeps every span"
	);

	arguments.Value("entities", "N", "Cubes in the demo scene, per world (default 2048)");
	arguments.Value("worlds", "N", "Worlds to simulate and composite (default 1)");
	arguments.Value("view-spacing", "UNITS", "World units between composited views (default 40)");
	arguments.Value("tick-rate", "HZ", "Simulation ticks per second (default 60)");
	arguments.Flag("disable-editable-meshes", "Do not upload live EditableMesh changes");
	arguments.Flag("disable-editable-images", "Do not upload live EditableImage changes");
	arguments.Flag("disable-particles", "Do not draw particles");
	arguments.Flag("disable-post-processing", "Do not run world post-processing shaders");
	client::DeclareUpscaleOptions(arguments);
	client::DeclareSettingOptions(arguments);
	arguments.Value("frames", "N", "Exit after N presented frames");
	arguments.Value(
		"surface-bounces",
		"N",
		"Levels of mirror-in-mirror per frame, overriding the world (default: measured)"
	);
	arguments.Value("width", "PX", "Window width (default 1280)");
	arguments.Value("height", "PX", "Window height (default 720)");
	arguments.Value(
		"device", "ID", "Play as another device, such as phone-notch or tablet-10: size, insets and input"
	);
	arguments.Flag("landscape", "Hold --device sideways");
	arguments.Value("interface-scale", "FACTOR", "Screen interface scale (default 1.0)");
	arguments.Value("text-scale", "FACTOR", "Screen text accessibility scale (default 1.0)");
	arguments.Value(
		"input-profiles",
		"DIR",
		"Folder of this person's own controls, or none (default: input beside the content store, and none "
		"with --headless, --frames or --profile-seconds)"
	);
	arguments.Value(
		"settings",
		"FILE",
		"File of this person's own settings, or none (default: settings.json beside the content store, and "
		"none with --headless, --frames or --profile-seconds)"
	);
	arguments.Value("profiler-tab", "NAME", "frame, categories, systems, counters or heap");

	arguments.Value("demo", "NAME", "Built-in demo to play (for example Rally.luau)");
	arguments.Value("script", "PATH", "Luau script to run at startup (v0.6)");
	arguments.Value("game", "PATH", "Game or world file to play single-player (.agame or .aworld)");
	arguments.Value(
		"render-pipeline",
		"FILE",
		"Pipeline document, or a built-in frame as in --rendering-profile, for every demo world; "
		"incompatible with --game"
	);
	arguments.Value(
		"rendering-profile",
		"NAME",
		"Draw every world with this member of Enum.RenderingProfile: a frame of the game's own, or one of " +
			client::FrameChoices()
	);
	arguments.Value("enable-profiler", "SECONDS", "Wait for a Tracy profiler before starting");
	arguments.Value("profile-seconds", "SECONDS", "Run for this long, then exit");
	arguments.Value(
		"benchmark-report", "PATH", "Write what profile-seconds of running did as JSON; requires heap hooks"
	);
	arguments.Value(
		"benchmark-warmup", "SECONDS", "Run this long before benchmark measurement starts (default 10)"
	);
	arguments.Flag("benchmark-wait-for-join", "Start the benchmark warm-up after the connected world joins");
	arguments.Value("profile-snapshot", "PATH", "Write a frame-graph snapshot when the run ends");
	arguments.Value(
		"profile-snapshot-interval",
		"SECONDS",
		"Also write a numbered frame-graph snapshot every SECONDS, each covering only its interval"
	);
	arguments.Value("profile-folded", "PATH", "Write folded frame-graph stacks when the run ends");
	arguments.Value("profile-folded-from", "FRAME", "Leave the frames before this one out of profile-folded");
	arguments.Value(
		"updates-report",
		"PATH",
		"Write what each frame updated, and what of it for nothing, when the run ends; JSON for .json"
	);
	arguments.Value(
		"updates-after",
		"SECONDS",
		"Leave this much of the start out of it, and count profile-seconds from there (default 5)"
	);
	arguments.Value(
		"heap-report", "PATH", "Write a heap profile when the run ends, and sample while running"
	);
	arguments.Value("heap-growth-limit", "BYTES_PER_SECOND", "Exit 3 if a tag climbs faster than this");
	arguments.Value(
		"heap-warmup", "SECONDS", "Leave this much of the start out of the growth fit (default 10)"
	);
	arguments.Value("override-assets-directory", "DIR", "Read shaders and data from here");
	arguments.Value("connect", "HOST:PORT", "Replicate a world from this server, beside the demo");
	arguments.Flag("browse", "Look for a server announcing itself on this subnet instead of naming one");
	arguments.Value("browse-seconds", "N", "How long to look before giving up (default 3)");
	arguments.Value(
		"reconnect-attempts", "N", "How many times to redial a server after the session is lost (default 5)"
	);
	arguments.Value(
		"parent-pid", "PID", "Stop when this process ends. Set by a program that launched this one"
	);
	arguments.Value("session-name", "NAME", "Join the session with this name rather than the first found");
	arguments.Value("session-id", "HEX", "Join the session with this id - 32 hex characters");
	arguments.Value(
		"session-key", "SECRET", "The secret for a private session: 64 hex characters, or a passphrase"
	);
	arguments.Value("rendezvous", "HOST:PORT", "Reach a session through this rendezvous point");
	arguments.Value(
		"server-key",
		"HEX",
		"64 hex characters - the server identity to pin. Without it a relay in the path can read "
		"everything"
	);
	arguments.Value(
		"play-key",
		"HEX",
		"64 hex characters - a platform-issued client identity seed. The secret is never sent"
	);
	arguments.Value(
		"cdn", "HOST:PORT", "A content origin, in priority order. 'dir:PATH' for a local store. Repeatable"
	);
	arguments.Value(
		"cdn-allow-host",
		"HOST",
		"Permit a server-named content origin on this host. Repeatable; empty allows any"
	);
	engine::net::DeclareConditionOptions(arguments);
	arguments.Value("content-cache", "DIR", "Keep verified content here between runs");
	arguments.Value("publisher-key", "HEX", "64 hex characters - the key whose manifests this client trusts");
	arguments.Value("sound", "PATH", "Play this .wav or .mp3 on a loop - proves audio runs in-game");
	arguments.Value(
		"click",
		"NAME",
		"Press the interface element with this name once, mid-run. A diagnostic; see Options::ClickElement"
	);
	arguments.Value(
		"type",
		"TEXT",
		"Type this into the focused TextBox once, mid-run. Pairs with --click; see Options::TypedText"
	);
	arguments.Value(
		"locale", "TAG", "Show the interface in this locale, for example fr-CA. Follows the system without it"
	);
	arguments.Value(
		"capture",
		"PATH",
		"Write a BMP of the scene near the end of the run. Needs --frames; renders offscreen"
	);

	arguments.Value(
		"capture-sequence", "DIR", "Write each rendered frame as BMP and camera-state JSON. Needs --frames"
	);
	arguments.Value(
		"capture-alpha", "PHASE", "Fix interpolation to [0, 1) for --capture-sequence comparisons"
	);
	arguments.Value(
		"frame-timings",
		"PATH",
		"Write one CSV row per drawn frame: interval, CPU step, resolved GPU ms and ms without a core; "
		"PATH.passes.csv gets GPU ms per pass"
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
		// A program that ships as one file has its demos in the bundle.
		(void)engine::assets::OpenBundle(engine::assets::LinkedBundle());
		arguments.Choices("demo", engine::examples::DemosLoader().Names());
		std::fputs(arguments.Describe().c_str(), stdout);
		return 0;
	}
	if (arguments.Has("uncapped") && arguments.Has("vsync")) {
		std::fputs("--uncapped and --vsync cannot be combined.\n", stderr);
		return 2;
	}

	if (arguments.Has("demo") && (arguments.Has("script") || arguments.Has("game"))) {
		std::fputs("--demo cannot be combined with --script or --game.\n", stderr);
		return 2;
	}

	// **`--verbose` before the settings, so it reaches the settings' own
	// complaints.** It is the one option that has to act before anything can be
	// read, and it is deliberately kept beside `engine.log-level` rather than
	// replaced by it: every recipe in this repository passes it.
	if (arguments.Has("verbose")) {
		engine::core::Log::SetLevel(engine::core::LogLevel::Trace);
	}
	if (arguments.Has("force-serial-compute")) {
		engine::core::Flags::Set("engine.serial-compute", "true", engine::core::FlagSource::CommandLine);
	}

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

	// **The settings first, the command line over the top.** Every `Get*` below
	// takes what the flags produced as its fallback, so the precedence a person
	// expects - built-in, config file, environment, then what they typed -
	// falls out of one rule rather than being re-derived per option.
	client::Options options = client::OptionsFromFlags();
	options.Width = static_cast<int>(arguments.GetInteger("width", options.Width));
	options.Height = static_cast<int>(arguments.GetInteger("height", options.Height));
	if (auto device = arguments.Get("device")) options.Device = *device;
	options.DeviceLandscape = arguments.Has("landscape");
	if (std::string error; !engine::net::ReadConditionOptions(arguments, options.Network, error)) {
		std::fprintf(stderr, "%s\n", error.c_str());
		return 2;
	}
	options.InterfaceScale =
		static_cast<float>(arguments.GetNumber("interface-scale", options.InterfaceScale));
	options.TextScale = static_cast<float>(arguments.GetNumber("text-scale", options.TextScale));
	options.Entities = static_cast<uint32_t>(arguments.GetInteger("entities", options.Entities));
	options.Worlds = static_cast<uint32_t>(arguments.GetInteger("worlds", options.Worlds));
	options.ViewSpacing = static_cast<float>(arguments.GetNumber("view-spacing", options.ViewSpacing));
	options.TickRate = arguments.GetNumber("tick-rate", options.TickRate);
	options.EnableEditableMeshes = options.EnableEditableMeshes && !arguments.Has("disable-editable-meshes");
	options.EnableEditableImages = options.EnableEditableImages && !arguments.Has("disable-editable-images");
	options.EnableParticles = options.EnableParticles && !arguments.Has("disable-particles");
	options.EnablePostProcessing = options.EnablePostProcessing && !arguments.Has("disable-post-processing");
	if (std::string error; !client::ReadUpscaleOptions(arguments, options.Upscale, error)) {
		std::fprintf(stderr, "%s\n", error.c_str());
		return 2;
	}
	if (std::string error; !client::ReadSettingOptions(arguments, options, error)) {
		std::fprintf(stderr, "%s\n", error.c_str());
		return 2;
	}
	options.MaximumFrames = arguments.GetInteger("frames", -1);
	options.DataFactory = arguments.Has("data-factory");
	options.AllowScriptInput = !arguments.Has("no-script-input");
	if (auto locale = arguments.Get("locale")) {
		options.Locale = engine::core::NormalizeLocale(*locale);
		if (options.Locale.empty()) {
			std::fprintf(stderr, "--locale must be a locale tag such as fr or pt-BR.\n");
			return 2;
		}
	}
	// A run without a window, or of a set length, has nobody to change a control and
	// must play the same on every machine. It is nobody a server should know again either.
	const bool somebodyPlays = !arguments.Has("headless") && !arguments.Has("data-factory") &&
							   !arguments.Has("frames") && !arguments.Has("profile-seconds");
	const std::filesystem::path ownFolder = engine::assets::DefaultLocalPaths().Root.parent_path();
	if (auto profiles = arguments.Get("input-profiles")) {
		if (*profiles != "none") options.InputProfiles = *profiles;
	} else if (somebodyPlays) {
		options.InputProfiles = ownFolder / "input";
	}
	if (auto file = arguments.Get("settings")) {
		if (*file != "none") options.PlayerSettingsFile = *file;
	} else if (somebodyPlays) {
		options.PlayerSettingsFile = ownFolder / "settings.json";
	}
	if (somebodyPlays) options.PlayKeyFolder = ownFolder / "identity";
	if (auto world = arguments.Get("presentation-world")) options.PresentationWorld = *world;
	if (arguments.Has("presentation-session")) {
		const auto session = arguments.GetInteger("presentation-session", 0);
		if (session <= 0) {
			std::fprintf(stderr, "--presentation-session must be positive.\n");
			return 2;
		}
		options.PresentationSession = static_cast<uint64_t>(session);
	}
	if (arguments.Has("mcp-port")) {
		options.ControlPort =
			static_cast<int>(arguments.GetInteger("mcp-port", engine::control::DEFAULT_CLIENT_PORT));
	}
	if (!engine::dashboard::ReadFlags(
			arguments, engine::dashboard::DEFAULT_CLIENT_PORT, options.DashboardPort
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
	options.SurfaceBounces =
		static_cast<int>(arguments.GetInteger("surface-bounces", options.SurfaceBounces));

	// An absent panel flag preserves a config file that asked for the panel.
	options.ShowStatistics = options.ShowStatistics || arguments.Has("stats");
	options.ShowNetwork = options.ShowNetwork || arguments.Has("net");
	options.ShowDebugPanel = options.ShowDebugPanel || arguments.Has("debug-panel");
	options.ShowFrameGraph = options.ShowFrameGraph || arguments.Has("graph");
	if (arguments.Has("uncapped")) options.Uncapped = true;
	if (arguments.Has("vsync")) options.Uncapped = false;
	options.FramesInFlight =
		static_cast<int>(arguments.GetInteger("frames-in-flight", options.FramesInFlight));
	if (arguments.Has("texture-budget-mib")) {
		const int64_t requestedMiB = arguments.GetInteger("texture-budget-mib", 0);
		const auto textureBudget = client::Options::TextureBudgetBytesForMiB(requestedMiB);
		if (!textureBudget) {
			std::fprintf(stderr, "--texture-budget-mib must fit in a positive byte count.\n");
			return 2;
		}
		options.TextureBudgetBytes = *textureBudget;
	}
	if (arguments.Has("texture-streaming-mib")) {
		const int64_t requestedMiB = arguments.GetInteger("texture-streaming-mib", 0);
		if (requestedMiB == 0) {
			options.TextureStreamingBytes = 0;
		} else {
			const auto streaming = client::Options::TextureBudgetBytesForMiB(requestedMiB);
			if (!streaming) {
				std::fprintf(stderr, "--texture-streaming-mib must be 0 or fit in a positive byte count.\n");
				return 2;
			}
			options.TextureStreamingBytes = *streaming;
		}
	}
	if (arguments.Has("texture-anisotropy")) {
		const int64_t places = arguments.GetInteger("texture-anisotropy", 0);
		if (places < 1 || places > 16) {
			std::fprintf(stderr, "--texture-anisotropy must be from 1 to 16.\n");
			return 2;
		}
		options.TextureAnisotropy = static_cast<uint32_t>(places);
	}
	options.Headless = arguments.Has("headless");

	// Ordinary headless runs need a frame budget. A presentation host instead
	// ends with its inherited driver link, which startup requires before running.
	if (options.Headless && options.MaximumFrames < 0 && options.PresentationSession == 0 &&
		!options.DataFactory) {
		std::fprintf(stderr, "--headless needs --frames N: there is no window to close.\n");
		return 2;
	}
	const int64_t maximumFrameRate = arguments.GetInteger("max-fps", options.MaximumFrameRate);
	if (maximumFrameRate < 0 ||
		static_cast<uint64_t>(maximumFrameRate) > std::numeric_limits<uint32_t>::max()) {
		std::fprintf(stderr, "--max-fps must be between 0 and %u.\n", std::numeric_limits<uint32_t>::max());
		return 2;
	}
	options.MaximumFrameRate = static_cast<uint32_t>(maximumFrameRate);
	options.ProfileSeconds = arguments.GetNumber("profile-seconds", 0.0);
	if (auto report = arguments.Get("benchmark-report")) {
		options.BenchmarkReport = std::filesystem::path(*report);
		options.BenchmarkWarmup = arguments.GetNumber("benchmark-warmup", options.BenchmarkWarmup);
		if (options.BenchmarkReport.empty() || !std::isfinite(options.ProfileSeconds) ||
			options.ProfileSeconds <= 0.0 || !std::isfinite(options.BenchmarkWarmup) ||
			options.BenchmarkWarmup < 0.0) {
			std::fprintf(
				stderr,
				"--benchmark-report requires a path, finite positive --profile-seconds and a "
				"--benchmark-warmup of zero or more\n"
			);
			return 2;
		}
	}
	if (auto snapshot = arguments.Get("profile-snapshot")) {
		options.ProfileSnapshot = std::filesystem::path(*snapshot);
	}
	options.ProfileSnapshotInterval = arguments.GetNumber("profile-snapshot-interval", 0.0);
	if (!std::isfinite(options.ProfileSnapshotInterval) || options.ProfileSnapshotInterval < 0.0 ||
		(options.ProfileSnapshotInterval > 0.0 && options.ProfileSnapshot.empty())) {
		std::fprintf(stderr, "--profile-snapshot-interval needs a positive number and --profile-snapshot\n");
		return 2;
	}
	if (auto folded = arguments.Get("profile-folded")) {
		options.ProfileFolded = std::filesystem::path(*folded);
	}
	options.ProfileFoldedFrom = arguments.GetInteger("profile-folded-from", 0);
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
	options.HeapGrowthLimit = arguments.GetNumber("heap-growth-limit", 0.0);
	options.HeapWarmupSeconds = arguments.GetNumber("heap-warmup", options.HeapWarmupSeconds);

	if (arguments.Has("enable-profiler")) {
		options.ProfilerWaitSeconds = arguments.GetNumber("enable-profiler", 10.0);
	}

	if (auto demo = arguments.Get("demo")) {
		options.Demo = std::string(*demo);
	}
	if (auto script = arguments.Get("script")) {
		options.ScriptPath = std::string(*script);
	}
	if (auto game = arguments.Get("game")) {
		options.GameFile = std::filesystem::path(*game);

		// Loudly rather than silently. A run given both a game file and a scene
		// script has to choose, and a choice nobody was told about is a run
		// that did something other than what was asked.
		if (!options.ScriptPath.empty()) {
			ENGINE_WARN("--game and --script were both given; playing the game file");
			options.ScriptPath.clear();
		}
	}

	// **A world next to an assets folder is a runnable game.** Without this,
	// playing a shipped world meant repeating three flags - the assets root, a
	// content origin and the publisher key - and any one of them missing looked
	// like a broken build rather than an omitted argument. The folder is only
	// adopted when it actually carries staged data, so a world in a source tree
	// still resolves exactly as it did before.
	if (!options.GameFile.empty()) {
		const std::filesystem::path gameRoot = std::filesystem::absolute(options.GameFile).parent_path();
		const std::filesystem::path localAssets = gameRoot / "assets";
		if (options.AssetsDirectory.empty() &&
			std::filesystem::exists(localAssets / "shaders/resources/settings.txt")) {
			options.AssetsDirectory = localAssets;
		}

		// A named origin is a decision, so it keeps its precedence. When nobody
		// named one, the store beside the world is the closest thing to the
		// game's own data and sits in front of any configured source.
		if (arguments.GetAll("cdn").empty()) {
			const std::filesystem::path localStore = localAssets / "content";
			if (std::filesystem::exists(localStore / "manifest.acm")) {
				options.ContentSources.insert(
					options.ContentSources.begin(), "dir:" + std::filesystem::absolute(localStore).string()
				);
				if (options.ContentCache.empty()) {
					options.ContentCache = localAssets / "cache";
				}
				if (options.ContentPublisherKey.empty()) {
					std::ifstream keyFile(localAssets / "publisher-key.txt");
					std::string key;
					if (std::getline(keyFile, key)) {
						while (!key.empty() && std::isspace(static_cast<unsigned char>(key.back()))) {
							key.pop_back();
						}
						if (!key.empty()) {
							options.ContentPublisherKey = key;
						}
					}
				}
			}
		}
	}
	if (auto pipeline = arguments.Get("render-pipeline")) {
		options.RenderPipelineFile = std::filesystem::path(*pipeline);
	}
	if (auto profile = arguments.Get("rendering-profile")) {
		options.RenderingProfile = engine::world::FrameNameInFile(*profile);
	}
	if (auto assets = arguments.Get("override-assets-directory")) {
		options.AssetsDirectory = std::filesystem::path(*assets);
	}
	if (auto server = arguments.Get("connect")) {
		options.ConnectAddress = std::string(*server);
	}
	options.BenchmarkWaitForJoin = arguments.Has("benchmark-wait-for-join");
	if (options.BenchmarkWaitForJoin &&
		(options.BenchmarkReport.empty() || options.ConnectAddress.empty() || options.DataFactory ||
		 options.PresentationSession != 0 || !options.PresentationWorld.empty())) {
		std::fprintf(
			stderr,
			"--benchmark-wait-for-join requires --benchmark-report and --connect without a data-factory or "
			"presentation host\n"
		);
		return 2;
	}
	options.Browse = options.Browse || arguments.Has("browse");
	options.BrowseSeconds = arguments.GetNumber("browse-seconds", options.BrowseSeconds);
	options.ReconnectAttempts =
		static_cast<int>(arguments.GetNumber("reconnect-attempts", options.ReconnectAttempts));
	options.ParentProcess = static_cast<uint64_t>(arguments.GetInteger("parent-pid", 0));
	if (auto name = arguments.Get("session-name")) {
		options.SessionName = std::string(*name);
	}
	if (auto session = arguments.Get("session-id")) {
		options.SessionIdText = std::string(*session);
	}
	if (auto secret = arguments.Get("session-key")) {
		options.SessionSecret = std::string(*secret);
	}
	if (auto point = arguments.Get("rendezvous")) {
		options.RendezvousAddress = std::string(*point);
	}
	if (auto key = arguments.Get("server-key")) {
		options.ServerKey = std::string(*key);
	}
	if (auto key = arguments.Get("play-key")) {
		options.PlayKey = std::string(*key);
	}

	// **Prepended, so a named origin outranks a configured one.** The list is
	// priority order and the first that answers wins, so what somebody typed has
	// to sit in front of what their config file already held - which is the same
	// precedence every other setting here follows, expressed as position.
	if (const std::vector<std::string_view> named = arguments.GetAll("cdn"); !named.empty()) {
		std::vector<std::string> sources(named.begin(), named.end());
		sources.insert(sources.end(), options.ContentSources.begin(), options.ContentSources.end());
		options.ContentSources = std::move(sources);
	}

	// **The local store, when nobody named an origin.** `ROADMAP.md` v0.10 asks
	// for the cdn to be hooked up by default, and this is what that means in
	// practice: content published into `~/Documents/atomic-game-engine/cdn`
	// resolves with no flag at all, where before it took `assetc`, `cdn
	// --publish` and a `--cdn dir:...` on every run.
	//
	// **Appended rather than prepended, and only when the list is empty.** A
	// caller who named an origin meant it, and quietly adding a second one behind
	// theirs would make "which store did that texture come from" a question with
	// no answer in the command line.
	//
	// The folder is created rather than merely looked for, so a first run leaves
	// somewhere to drag files into instead of a path that does not exist.
	if (options.ContentSources.empty()) {
		const engine::assets::LocalPaths local = engine::assets::DefaultLocalPaths();
		if (engine::assets::EnsureLocalStore(local)) {
			options.ContentSources.push_back("dir:" + local.Processed.string());
		}
	}
	if (const std::vector<std::string_view> permitted = arguments.GetAll("cdn-allow-host");
		!permitted.empty()) {
		// **Replaces rather than appends**, which is the command line outranking a
		// config file: an allow-list somebody typed is the whole of what they meant
		// to permit, and adding it to a list they cannot see would widen it.
		options.ContentAllowedHosts.assign(permitted.begin(), permitted.end());
	}
	if (auto cache = arguments.Get("content-cache")) {
		options.ContentCache = std::filesystem::path(*cache);
	} else if (options.ContentCache.empty() && (options.Browse || !options.ConnectAddress.empty())) {
		// Somebody else's content is played out of the cache rather than out of
		// memory, so a client that joins servers has one unless it was told
		// `--content-cache ""`. Beside the screenshots, and size-capped.
		options.ContentCache = engine::assets::DefaultLocalPaths().Root.parent_path() / "content-cache";
	}
	if (auto element = arguments.Get("click")) {
		options.ClickElement = std::string(*element);
	}
	if (auto typed = arguments.Get("type")) {
		options.TypedText = std::string(*typed);
	}
	if (auto capture = arguments.Get("capture")) {
		options.Capture = std::filesystem::path(*capture);
	}
	if (auto timings = arguments.Get("frame-timings")) {
		options.FrameTimings = std::filesystem::path(*timings);
	}
	if (auto sequence = arguments.Get("capture-sequence")) {
		options.CaptureSequence = std::filesystem::path(*sequence);
	}
	if (arguments.Get("capture-alpha")) {
		const double alpha = arguments.GetNumber("capture-alpha", -1.0);
		if (options.CaptureSequence.empty() || !std::isfinite(alpha) || alpha < 0.0 || alpha >= 1.0) {
			std::fprintf(stderr, "--capture-alpha needs --capture-sequence and a phase in [0, 1)\n");
			return 2;
		}
		options.CaptureAlpha = static_cast<float>(alpha);
	}
	if (auto sound = arguments.Get("sound")) {
		options.SoundPath = std::filesystem::path(*sound);
	}
	if (auto key = arguments.Get("publisher-key")) {
		options.ContentPublisherKey = std::string(*key);
	} else if (options.ContentPublisherKey.empty() && options.ContentSources.size() == 1 &&
			   options.ContentSources.front() ==
				   "dir:" + engine::assets::DefaultLocalPaths().Processed.string()) {
		// **The development key, and only for the store on this machine.** A
		// client with no `--publisher-key` refused to start at all, which is
		// right for an origin across a network and was pure friction for the
		// well-known local folder: the same sixty-four characters had to be
		// typed for `--publish` and again here, and getting one wrong produced a
		// client that refused every asset with no hint which half was wrong.
		//
		// **The condition is the whole safety of it.** This fires only when
		// nobody named a source *and* the only source is the default local
		// store's own directory. Naming any origin - `--cdn`, a remote, even
		// another directory - leaves the key required, because a key that
		// everybody knows is not a trust boundary and must never become one for
		// content somebody else served. `engine::assets::DevelopmentSigningKey` carries the
		// same argument from the publishing end.
		//
		// **And never a pin.** A server that names its own publisher replaces
		// this key and this store together, because its content is what the
		// session is about and the development key cannot verify it.
		options.ContentPublisherKey = engine::assets::DevelopmentPublisher().ToHex();
		options.ContentDevelopmentDefaults = true;
	}

	if (auto tab = arguments.Get("profiler-tab")) {
		if (!ParseProfilerTab(*tab, options.Tab)) {
			std::fprintf(
				stderr, "--profiler-tab: no tab called '%.*s'\n", static_cast<int>(tab->size()), tab->data()
			);
			return 2;
		}
		options.ShowFrameGraph = true;
	}

	options.ShowFrameGraph = options.ShowFrameGraph || options.OpensFrameGraph();

	const bool observeFrames = arguments.Has("frame-observation-channel");
	const int64_t observationRun = arguments.GetInteger("frame-observation-channel", 0);
	if (observeFrames && (observationRun <= 0 || !options.Headless || options.DataFactory ||
						  options.PresentationSession != 0 || !options.PresentationWorld.empty() ||
						  !options.CaptureSequence.empty() || !options.Capture.empty() ||
						  !engine::parallel::HasInheritedChannel())) {
		std::fprintf(
			stderr,
			"--frame-observation-channel requires a positive run, --headless and its sole inherited channel; "
			"capture files, data-factory and presentation hosting cannot share it\n"
		);
		return 2;
	}
	client::Client client;
	std::unique_ptr<client::FrameObservationChannel> frameChannel;
	if (observeFrames) {
		frameChannel = std::make_unique<client::FrameObservationChannel>(
			client,
			engine::parallel::AdoptInheritedChannel(client::FrameObservationChannelSettings()),
			static_cast<uint64_t>(observationRun)
		);
		if (!frameChannel->Ready()) {
			ENGINE_ERROR("native frame observation startup: {}", frameChannel->Failure());
			return 2;
		}
	}
	if (!client.Initialise(options)) {
		ENGINE_ERROR("client failed to start");
		return 1;
	}
	if (options.DataFactory) {
		// An empty data-factory host does not load a game or create a presentation
		// world, so neither normal registration path runs before the table seals.
		engine::game::RegisterGameClasses();
		client::RegisterClientComponents();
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
	// **After `Initialise`, so startup scripts retain their registration
	// window.** Every normal startup path registers its components there. The
	// empty data-factory host has no game or presentation world, so it registers
	// its game and client types explicitly just above before the table closes.
	//
	// **A script component may still be declared after this.** Its id never
	// leaves the process, so `Components::RegisterDescribed` accepts it, and a
	// declaration that disagrees with one already held is a readable refusal.
	engine::ecs::Components::Seal();

	// The profiler's sums and averages run beside the frame, not in it. A
	// benchmark reads each frame back as it ends, so it keeps them inline.
	engine::core::FrameGraph::SetBackgroundAnalysis(!arguments.Has("benchmark-report"));
	// A machine at work takes the core from the frame now and then. The graph says so.
	engine::core::SetCoreWaitsRecorded(true);
	const int runResult = client.Run();
	engine::core::FrameGraph::SetBackgroundAnalysis(false);
	if (frameChannel) {
		const bool observationsCompleted = frameChannel->Finish(runResult);
		client.Shutdown();
		if (!observationsCompleted) {
			ENGINE_ERROR("native frame observation completion: {}", frameChannel->Failure());
			return runResult != 0 ? runResult : 1;
		}
	}
	return runResult;
}
