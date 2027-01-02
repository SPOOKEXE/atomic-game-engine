#include <engine/core/Arguments.hpp>
#include <engine/core/Flags.hpp>
#include <engine/core/Locale.hpp>
#include <engine/core/Log.hpp>

#include <algorithm>
#include <client/PlayerSettings.hpp>
#include <client/Settings.hpp>
#include <format>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace client {
	namespace {
		// **Built from a default-constructed `Options`**, so the numbers here are
		// the member initialisers in `Client.hpp` and not a second copy of them.
		const engine::core::FlagTableBuilder &Table() {
			static const engine::core::FlagTableBuilder table = [] {
				const Options defaults;
				engine::core::FlagTableBuilder built;

				built.Integer("client.width", defaults.Width, "Window width in logical pixels");
				built.Integer("client.height", defaults.Height, "Window height in logical pixels");
				built.Number("client.interface-scale", defaults.InterfaceScale, "Screen interface scale");
				built.Number("client.text-scale", defaults.TextScale, "Screen text accessibility scale");
				built.Text(
					"client.locale",
					defaults.Locale,
					"Show the interface in this locale, such as pt-BR. Empty follows the system"
				);
				built.Integer("client.entities", defaults.Entities, "Cubes in the demo scene, per world");
				built.Integer("client.worlds", defaults.Worlds, "Worlds to simulate and composite");
				built.Number(
					"client.view-spacing", defaults.ViewSpacing, "World units between composited views"
				);
				built.Number("client.tick-rate", defaults.TickRate, "Simulation ticks per second");
				built.Boolean(
					"client.editable-meshes",
					defaults.EnableEditableMeshes,
					"Upload live EditableMesh changes"
				);
				built.Boolean(
					"client.editable-images",
					defaults.EnableEditableImages,
					"Upload live EditableImage changes"
				);
				built.Boolean("client.particles", defaults.EnableParticles, "Draw visible particles");
				built.Boolean(
					"client.post-processing",
					defaults.EnablePostProcessing,
					"Run the world's post-processing shader"
				);
				built.Text(
					"client.upscaler",
					engine::scene::NameOf(defaults.Upscale.Method),
					"What builds a picture drawn small up to its target: Default (the game decides), None, "
					"Temporal, FSR1, FSR2, Neural or DLSS"
				);
				built.Text(
					"client.render-scale",
					engine::scene::RenderScaleText(defaults.Upscale.RenderScale),
					"Part of each side client.upscaler draws: auto, or 25% to 100%. The nearest size it "
					"takes "
					"is used"
				);
				built.Text(
					"client.upscale-target",
					engine::scene::UpscaleTargetText(defaults.Upscale.TargetLines),
					"Lines client.upscaler builds up to before the picture is fitted to the window: window, "
					"720p, 1080p, 1440p or 2160p"
				);
				built.Text(
					"client.upscale-sharpness",
					std::format("{}", defaults.Upscale.Sharpness),
					"How much client.upscaler's picture is sharpened, 0 to 1"
				);
				built.Text(
					"client.ray-tracing",
					engine::scene::NameOf(defaults.Graphics.RayTracing),
					"Ray tracing before what the game says: Game (the game decides), Off, Performance, "
					"Quality "
					"or PathTraced"
				);
				built.Text(
					"client.quality",
					engine::scene::NameOf(defaults.Graphics.Quality),
					"How much of what the game asked for is drawn: Game (all of it), Low, Medium or High"
				);
				built.Boolean("client.fullscreen", defaults.Fullscreen, "Cover the whole screen");
				built.Number(
					"client.master-volume",
					defaults.MasterVolume * 100.0f,
					"Loudness of every sound on top of the game's own, 0 to 100 percent"
				);
				built.Boolean(
					"client.shader-edits-behind",
					defaults.ShaderEditsBehind,
					"Without a window, draw with the last or the engine's shader while a new one compiles"
				);
				built.Integer(
					"client.surface-bounces",
					defaults.SurfaceBounces,
					"Levels of mirror-in-mirror per frame, overriding the world, or 0 to let it decide"
				);
				built.Integer(
					"client.max-fps",
					defaults.MaximumFrameRate,
					"Cap presentation FPS while client.uncapped is true (default); 0 means no cap"
				);
				built.Boolean(
					"client.uncapped",
					defaults.Uncapped,
					"Present without waiting for vblank; false enables VSync"
				);

				built.Boolean(
					"client.show-statistics",
					defaults.ShowStatistics,
					"Open the F3 statistics panel at startup"
				);
				built.Boolean(
					"client.show-network",
					defaults.ShowNetwork,
					"Open the F4 network panel at startup. Ignored without a server to report on"
				);
				built.Boolean(
					"client.show-frame-graph", defaults.ShowFrameGraph, "Open the F5 frame graph at startup"
				);
				built.Boolean(
					"client.show-debug-panel", defaults.ShowDebugPanel, "Open the F9 debug panel at startup"
				);

				built.Text(
					"client.connect",
					defaults.ConnectAddress,
					"host:port of a server to replicate a world from"
				);
				built.Boolean(
					"client.browse",
					defaults.Browse,
					"Look for a session on this subnet instead of naming one"
				);
				built.Number(
					"client.browse-seconds", defaults.BrowseSeconds, "How long to look before giving up"
				);
				built.Number(
					"client.reconnect-attempts",
					defaults.ReconnectAttempts,
					"How many times to redial a server after the session is lost"
				);
				built.Text("client.session-name", defaults.SessionName, "Join the session with this name");
				built.Text(
					"client.session-id",
					defaults.SessionIdText,
					"Join the session with this id - 32 hex characters"
				);
				built.Text(
					"client.session-key",
					defaults.SessionSecret,
					"The secret for a private session: 64 hex characters, or a passphrase"
				);
				built.Text(
					"client.rendezvous",
					defaults.RendezvousAddress,
					"Reach a session through this rendezvous point"
				);
				built.Text(
					"client.server-key",
					defaults.ServerKey,
					"64 hex characters - the server identity to pin. Without it a relay in the path can read "
					"everything"
				);
				built.Text(
					"client.play-key",
					defaults.PlayKey,
					"64 hex characters - the platform-issued client identity seed"
				);

				built.List(
					"client.content-sources",
					"A content origin. Repeat the key for more, in priority order. 'dir:PATH' selects a "
					"local store"
				);
				built.List(
					"client.content-allowed-hosts",
					"A host a server-named content origin may live on. Repeat the key for more; empty "
					"allows any host the server names"
				);
				built.Text(
					"client.content-cache",
					defaults.ContentCache.string(),
					"Keep verified content here between runs"
				);
				built.Text(
					"client.content-profile",
					defaults.ContentProfile,
					"Which copies of an asset to prefer: auto, base, desktop, mobile or vr"
				);
				built.Text(
					"client.publisher-key",
					defaults.ContentPublisherKey,
					"64 hex characters - the key whose manifests this client trusts"
				);
				built.Text(
					"client.assets-directory",
					defaults.AssetsDirectory.string(),
					"Read shaders and staged data from here instead of from beside the binary"
				);
				built.Text("client.sound", defaults.SoundPath.string(), "Play this .wav or .mp3 on a loop");

				return built;
			}();
			return table;
		}
	}

	bool DeclareFlags() {
		return engine::core::Flags::Declare(Table().Rows());
	}

	Options OptionsFromFlags() {
		Options options;
		if (!engine::core::Flags::Has("client.width")) {
			// Nothing declared them, so this is whatever `Options` says on its
			// own - the same direction `assets::ContentPolicy::FromFlags` takes
			// for a program that never registered a table.
			return options;
		}

		using engine::core::Flag;

		options.Width = static_cast<int>(Flag("client.width").Integer());
		options.Height = static_cast<int>(Flag("client.height").Integer());
		options.InterfaceScale = static_cast<float>(Flag("client.interface-scale").Number());
		options.TextScale = static_cast<float>(Flag("client.text-scale").Number());
		options.Locale = engine::core::NormalizeLocale(Flag("client.locale").Text());
		options.Entities = static_cast<uint32_t>(Flag("client.entities").Integer());
		options.Worlds = static_cast<uint32_t>(Flag("client.worlds").Integer());
		options.ViewSpacing = static_cast<float>(Flag("client.view-spacing").Number());
		options.TickRate = Flag("client.tick-rate").Number();
		options.EnableEditableMeshes = Flag("client.editable-meshes").Boolean();
		options.EnableEditableImages = Flag("client.editable-images").Boolean();
		options.EnableParticles = Flag("client.particles").Boolean();
		options.EnablePostProcessing = Flag("client.post-processing").Boolean();
		if (const std::string wrong = engine::scene::ApplyUpscaleWords(
				options.Upscale,
				{.Upscaler = std::string(Flag("client.upscaler").Text()),
				 .RenderScale = std::string(Flag("client.render-scale").Text()),
				 .Target = std::string(Flag("client.upscale-target").Text()),
				 .Sharpness = std::string(Flag("client.upscale-sharpness").Text())}
			);
			!wrong.empty())
			ENGINE_WARN("client settings: {}; using the default", wrong);
		for (const auto &[flag, setting] : {
				 std::pair{"client.ray-tracing", "ray-tracing"},
				 std::pair{"client.quality", "quality"},
				 std::pair{"client.master-volume", "master-volume"},
			 })
			if (std::string wrong; !TakeSetting(options, setting, Flag(flag).Text(), wrong))
				ENGINE_WARN("client settings: {}; using the default", wrong);
		options.Fullscreen = Flag("client.fullscreen").Boolean();
		options.ShaderEditsBehind = Flag("client.shader-edits-behind").Boolean();
		options.SurfaceBounces = static_cast<int>(Flag("client.surface-bounces").Integer());
		options.MaximumFrameRate = static_cast<uint32_t>(
			std::clamp<int64_t>(Flag("client.max-fps").Integer(), 0, std::numeric_limits<uint32_t>::max())
		);
		options.Uncapped = Flag("client.uncapped").Boolean();

		options.ShowStatistics = Flag("client.show-statistics").Boolean();
		options.ShowNetwork = Flag("client.show-network").Boolean();
		options.ShowFrameGraph = Flag("client.show-frame-graph").Boolean();
		options.ShowDebugPanel = Flag("client.show-debug-panel").Boolean();

		options.ConnectAddress = std::string(Flag("client.connect").Text());
		options.Browse = Flag("client.browse").Boolean();
		options.BrowseSeconds = Flag("client.browse-seconds").Number();
		options.ReconnectAttempts = static_cast<int>(Flag("client.reconnect-attempts").Number());
		options.SessionName = std::string(Flag("client.session-name").Text());
		options.SessionIdText = std::string(Flag("client.session-id").Text());
		options.SessionSecret = std::string(Flag("client.session-key").Text());
		options.RendezvousAddress = std::string(Flag("client.rendezvous").Text());
		options.ServerKey = std::string(Flag("client.server-key").Text());
		options.PlayKey = std::string(Flag("client.play-key").Text());

		const Flag configured("client.content-sources");
		const std::span<const std::string> sources = configured.Items();
		options.ContentSources.assign(sources.begin(), sources.end());
		const Flag permitted("client.content-allowed-hosts");
		const std::span<const std::string> hosts = permitted.Items();
		options.ContentAllowedHosts.assign(hosts.begin(), hosts.end());
		options.ContentCache = std::filesystem::path(Flag("client.content-cache").Text());
		options.ContentProfile = std::string(Flag("client.content-profile").Text());
		options.ContentPublisherKey = std::string(Flag("client.publisher-key").Text());
		options.AssetsDirectory = std::filesystem::path(Flag("client.assets-directory").Text());
		options.SoundPath = std::filesystem::path(Flag("client.sound").Text());

		return options;
	}

	void DeclareUpscaleOptions(engine::core::Arguments &arguments) {
		arguments.Value(
			"upscaler",
			"NAME",
			"Build a picture drawn small up to its target with None, Temporal, FSR1, FSR2, Neural or DLSS. "
			"Default leaves it to the game"
		);
		arguments.Value(
			"render-scale", "PART", "Part of each side --upscaler draws: auto, or 25% to 100%, such as 67%"
		);
		arguments.Value(
			"upscale-target",
			"LINES",
			"Build up to 720p, 1080p, 1440p or 2160p before fitting the picture to the window. Default window"
		);
		arguments.Value("upscale-sharpness", "N", "Sharpen the upscaled picture, 0 to 1 (default 0.2)");
	}

	bool ReadUpscaleOptions(
		const engine::core::Arguments &arguments, engine::scene::UpscaleOptions &options, std::string &error
	) {
		const auto said = [&](const char *name) {
			return std::string(arguments.Get(name).value_or(std::string_view{}));
		};
		error = engine::scene::ApplyUpscaleWords(
			options,
			{.Upscaler = said("upscaler"),
			 .RenderScale = said("render-scale"),
			 .Target = said("upscale-target"),
			 .Sharpness = said("upscale-sharpness")}
		);
		return error.empty();
	}
}
