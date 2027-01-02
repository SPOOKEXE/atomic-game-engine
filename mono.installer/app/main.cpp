// A thin main over the installer library. Everything here is argument
// parsing, as in every other program in the tree.

#include <engine/core/Arguments.hpp>
#include <engine/core/Config.hpp>
#include <engine/core/Flags.hpp>
#include <engine/core/Log.hpp>

#include <cstdio>
#include <filesystem>
#include <installer/Catalogue.hpp>
#include <installer/Commands.hpp>
#include <installer/Download.hpp>
#include <installer/InstallerApp.hpp>
#include <installer/Shortcuts.hpp>
#include <installer/Window.hpp>
#include <string>

int main(int argc, char **argv) {
	engine::core::Log::Initialise("installer");

	engine::core::Config::DeclareEngineFlags();

	engine::core::Arguments arguments("installer", "atomic installer - install only what you need.");
	engine::core::Config::DeclareOptions(arguments);

	arguments.Flag("verbose", "Log at trace level");
	arguments.Flag("headless", "Run with no window (needs --frames)");
	arguments.Flag("list", "Print the releases and what is installed, and exit");
	arguments.Value(
		"install", "IDS", "Install components without a window: runtime,client,server,cdn,studio,launcher"
	);
	arguments.Value("remove", "IDS", "Remove components without a window");
	arguments.Value("release", "TAG", "Release to install from (default: the newest)");
	arguments.Flag("no-shortcuts", "Make no shortcuts for what --install installs");
	arguments.Value(
		"repo", "OWNER/NAME", "GitHub repository to install from (default SPOOKEXE/atomic-game-engine)"
	);
	arguments.Value("root", "DIR", "Install root (default: atomic in the home folder)");
	arguments.Value("platform", "LABEL", "Platform label to install for (default: this machine)");
	arguments.Value("width", "PX", "Window width (default 900)");
	arguments.Value("height", "PX", "Window height (default 640)");
	arguments.Value("scale", "FACTOR", "Interface scale (default 1.0)");
	arguments.Value("frames", "N", "Exit after N presented frames");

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
	if (arguments.Has("verbose")) engine::core::Log::SetLevel(engine::core::LogLevel::Trace);

	const engine::core::ConfigReport settings = engine::core::Config::Apply(arguments);
	if (!settings.Ok) {
		std::fprintf(stderr, "%s\n", settings.Error.c_str());
		return 2;
	}
	if (engine::core::Config::ListingWanted(arguments)) {
		std::fputs(engine::core::Flags::Listing().c_str(), stdout);
		return 0;
	}

	installer::Options options;
	options.Width = static_cast<int>(arguments.GetInteger("width", options.Width));
	options.Height = static_cast<int>(arguments.GetInteger("height", options.Height));
	options.Scale = static_cast<float>(arguments.GetNumber("scale", options.Scale));
	options.Headless = arguments.Has("headless");
	options.MaximumFrames = arguments.GetInteger("frames", -1);
	if (const auto repo = arguments.Get("repo")) options.Repo = *repo;
	if (const auto root = arguments.Get("root")) options.Root = std::filesystem::path(*root);
	if (const auto platform = arguments.Get("platform")) options.Platform = *platform;

	if (arguments.Has("list") || arguments.Has("install") || arguments.Has("remove")) {
		installer::CommandRequest request;
		request.Repo = options.Repo;
		// A shortcut needs the whole path.
		request.Root =
			options.Root.empty() ? installer::DefaultRoot() : std::filesystem::absolute(options.Root);
		request.Platform = options.Platform.empty() ? installer::DetectPlatform() : options.Platform;
		request.Release = std::string(arguments.Get("release").value_or(""));
		request.Install = installer::SplitNames(std::string(arguments.Get("install").value_or("")));
		request.Remove = installer::SplitNames(std::string(arguments.Get("remove").value_or("")));
		request.List = arguments.Has("list");
		request.Shortcuts = !arguments.Has("no-shortcuts");
		return installer::RunCommands(request, installer::MakeNetworkAsker());
	}

	if (options.Headless && options.MaximumFrames < 0) {
		std::fprintf(stderr, "--headless needs --frames N: there is no window to close\n");
		return 2;
	}

	installer::InstallerApp app;
	std::string error;
	if (!app.Initialise(options, error)) {
		ENGINE_ERROR("the installer failed to start: {}", error);
		if (!options.Headless)
			installer::ShowStartupError("The installer cannot open its window.\n\n" + error);
		return 1;
	}
	return app.Run();
}
