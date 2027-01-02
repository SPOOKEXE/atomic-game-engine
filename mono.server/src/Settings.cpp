#include <engine/core/Arguments.hpp>
#include <engine/core/Flags.hpp>
#include <engine/core/Log.hpp>
#include <engine/net/Wire.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <optional>
#include <server/Settings.hpp>
#include <span>
#include <string>
#include <utility>

namespace server {
	namespace {
		using engine::scene::UpscaleWords;

		// Each word beside its option.
		constexpr std::array<std::pair<const char *, std::string UpscaleWords::*>, 4> UPSCALE_WORDS{{
			{"upscaler", &UpscaleWords::Upscaler},
			{"render-scale", &UpscaleWords::RenderScale},
			{"upscale-target", &UpscaleWords::Target},
			{"upscale-sharpness", &UpscaleWords::Sharpness},
		}};

		// **Built from a default-constructed `Options`**, so the numbers here
		// are the member initialisers in `Server.hpp` and not a second copy.
		const engine::core::FlagTableBuilder &Table() {
			static const engine::core::FlagTableBuilder table = [] {
				const Options defaults;
				engine::core::FlagTableBuilder built;

				built.Number("server.tick-rate", defaults.TickRate, "Ticks per second");
				built.Number(
					"server.physics-tick-rate",
					defaults.PhysicsTickRate,
					"Physics steps per second, or 0 to follow the tick rate"
				);
				built.Number(
					"server.replication-tick-rate",
					defaults.ReplicationTickRate,
					"Snapshots published per second, or 0 to publish every tick"
				);
				built.Text(
					"server.upscaler",
					defaults.Upscale.Upscaler,
					"Ask clients to upscale with this: None, Temporal, FSR1, FSR2, Neural or DLSS. Empty "
					"keeps "
					"what each world says"
				);
				built.Text(
					"server.render-scale",
					defaults.Upscale.RenderScale,
					"Ask clients to draw this part of each side: auto, or 25% to 100%. Empty keeps what each "
					"world says"
				);
				built.Text(
					"server.upscale-target",
					defaults.Upscale.Target,
					"Ask clients to build up to window, 720p, 1080p, 1440p or 2160p. Empty keeps what each "
					"world "
					"says"
				);
				built.Text(
					"server.upscale-sharpness",
					defaults.Upscale.Sharpness,
					"Ask clients to sharpen the upscaled picture this much, 0 to 1. Empty keeps what each "
					"world "
					"says"
				);
				built.Integer("server.entities", defaults.Entities, "Parts in the default Luau scene");
				built.Boolean(
					"server.unpaced", defaults.Unpaced, "Tick back to back instead of pacing to the tick rate"
				);
				built.Boolean(
					"server.chatter",
					defaults.Chatter,
					"Make every world publish on a shared topic, so a multi-process universe has traffic"
				);

				built.Boolean(
					"server.manage-world-lifetime",
					defaults.ManageWorldLifetime,
					"Suspend worlds nobody is in. Off is this program's behaviour before v0.13"
				);
				built.Text(
					"server.idle-sleep",
					"timeout",
					"timeout, never or immediate - what happens to a world that empties"
				);
				built.Number(
					"server.idle-close-seconds",
					defaults.IdleCloseSeconds,
					"How long a world may sit empty under the timeout mode"
				);

				built.Boolean(
					"server.listen", defaults.Listening, "Serve the primary world to clients over UDP"
				);
				built.Integer(
					"server.listen-port",
					defaults.ListenPort,
					"The UDP port to serve on. Zero binds an ephemeral one, which is a real answer"
				);
				built.Integer(
					"server.max-clients", defaults.MaximumClients, "The hard cap on connected clients"
				);
				built.Integer(
					"server.max-viewers",
					defaults.MaximumViewers,
					"How many more may look in through a wormhole in another world"
				);
				built.Boolean(
					"server.advertise", defaults.Advertise, "Announce this server on the local subnet"
				);
				built.Text(
					"server.session-name",
					defaults.SessionName,
					"What to call this session in somebody's browser"
				);
				built.Text(
					"server.session-key",
					defaults.SessionSecret,
					"Make this session private: 64 hex characters, or a passphrase"
				);
				built.Text(
					"server.rendezvous",
					defaults.RendezvousAddress,
					"Register with this rendezvous point, so clients off this subnet can reach it"
				);
				built.Text(
					"server.transport",
					engine::net::Describe(defaults.Transport),
					"Which transports to answer: quic, datagram, or both. The server decides; a "
					"client opens with quic and falls back on its own"
				);
				built.Text(
					"server.identity-key",
					defaults.IdentityKey,
					"64 hex characters - the Ed25519 seed this server proves its identity with"
				);
				built.List(
					"server.page-origins",
					"An origin whose web pages may join, as https://play.example.com, or * for any. Listens "
					"on "
					"TCP at the same port number. Repeat the key for more"
				);
				built.Boolean(
					"server.page-webtransport",
					defaults.PageWebTransport,
					"Let the pages of server.page-origins connect by WebTransport too, on the UDP port. The "
					"log "
					"says what their address needs"
				);
				built.List(
					"server.admitted-keys",
					"A client Ed25519 public key this server admits. Repeat the key for more"
				);

				built.Text(
					"server.profile-out",
					defaults.ProfilePath.string(),
					"Fold this run's frame graph into a .folded file for scripts/flamegraph.py"
				);
				built.Integer(
					"server.profile-window",
					static_cast<int64_t>(defaults.ProfileWindowTicks),
					"With server.profile-out, also snapshot every N ticks for flamegraph.py --average"
				);

				built.Number(
					"server.metrics-every",
					defaults.MetricsReportSeconds,
					"Report core::Metrics every N seconds. 0 reports only at shutdown"
				);

				built.Integer(
					"server.control-port",
					defaults.ControlPort,
					"Listen for Model Context Protocol on 127.0.0.1:PORT, or -1 for off"
				);
				built.Integer(
					"server.dashboard-port",
					defaults.DashboardPort,
					"Show the profilers' graphs in a browser on 127.0.0.1:PORT, or -1 for off"
				);
				built.Boolean(
					"server.data-factory",
					defaults.DataFactory,
					"Start an isolated headless data-factory lifecycle host"
				);

				built.Text(
					"server.content-store",
					defaults.ContentStore.string(),
					"Serve this content store to clients"
				);
				built.Integer(
					"server.content-port", defaults.ContentPort, "Port the attached origin listens on"
				);
				built.Text(
					"server.content-public-host",
					defaults.ContentPublicHost,
					"Numeric address clients use for the attached origin in redirect mode"
				);
				built.Text(
					"server.content-grant-key",
					defaults.ContentGrantKey,
					"64 hex characters - the secret grants are issued and checked with"
				);
				built.Text(
					"server.content-mode",
					Describe(defaults.ContentDelivery),
					"relay or redirect - whether this server streams content to clients or names the "
					"origins they should fetch from"
				);
				built.Boolean(
					"server.allow-package-http",
					defaults.AllowPackageHttp,
					"Allow public HTTP content sources declared by a universe or Project ZIP"
				);
				// **Repeatable, and the order is the priority** - the same shape
				// `client.content-sources` has, because it means the same thing. A
				// repeated key appends and a source that outranks it replaces, so a
				// file naming three origins and a `--flag` naming one is one origin.
				built.List(
					"server.content-sources",
					"An origin to fetch content from, as dir:PATH or HOST:PORT, optionally NAME=. "
					"Repeatable; the order is the priority"
				);
				built.Text(
					"server.content-publisher-key",
					defaults.ContentPublisherKey,
					"64 hex characters - the publisher whose signature content must carry"
				);

				built.Integer(
					"server.worlds", defaults.Worlds, "Isolated worlds to distribute across processes"
				);
				built.Integer(
					"server.worlds-per-host",
					defaults.WorldsPerHost,
					"Shared worlds per supervised host process"
				);
				built.Text("server.host-program", defaults.HostProgram.string(), "The program a host runs");
				built.Integer(
					"server.accept-hosts",
					defaults.AcceptHostsPort,
					"TCP port hosts on other machines join on, or -1 to accept none"
				);
				built.Text("server.join", defaults.JoinAddress, "host:port of the driver to join as a host");
				built.Text(
					"server.host-key",
					defaults.HostKey,
					"64 hex characters of random bytes that a driver and its joining hosts share"
				);
				built.Text(
					"server.host-address",
					defaults.HostAddress,
					"Numeric address clients reach this host at, if not where the driver sees it"
				);
				built.Integer(
					"server.gather-hosts",
					defaults.GatherHosts,
					"Hosts to wait for before the first world is placed"
				);
				built.Number(
					"server.spawn-hosts-after",
					defaults.SpawnHostsAfterSeconds,
					"Seconds a world waits for a joined host before one is started here, or -1 for never"
				);
				built.Number(
					"server.checkpoint-seconds",
					defaults.CheckpointSeconds,
					"Seconds between the copies kept of each hosted world, or 0 for none"
				);
				built.Text(
					"server.cell-spill-directory",
					defaults.CellSpill.Root.string(),
					"Where streaming cells nobody is near go while the server runs, or empty for this "
					"machine's place for large temporary files"
				);
				built.Integer(
					"server.cell-spill-megabytes",
					static_cast<int64_t>(defaults.CellSpill.MaximumBytes >> 20),
					"Most disk those cells may take for each world, in mebibytes"
				);
				built.Integer(
					"server.processes",
					defaults.Processes,
					"How many processes share this machine, or 0 to work it out"
				);
				built.Text(
					"server.assets-directory",
					defaults.AssetsDirectory.string(),
					"Read staged data from here instead of from beside the binary"
				);
				built.Text(
					"server.datastore-provider",
					engine::datastore::Describe(defaults.DataStoreProvider),
					"file or http; selects the adapter assigned to the default datastore"
				);
				built.Text(
					"server.datastore-root",
					defaults.DataStoreRoot.string(),
					"Persist DataStore under this root; empty keeps it process-local"
				);
				built.Text(
					"server.datastore-backend",
					engine::datastore::Describe(defaults.DataStoreBackend),
					"binary or sqlite; selects the local durable file format"
				);
				built.Text(
					"server.datastore-environment",
					engine::world::Describe(defaults.DataStoreEnvironment),
					"mock or live; each uses a separate directory"
				);
				built.Text(
					"server.datastore-http-endpoint",
					defaults.HttpDataStore.Server.Text(),
					"Numeric HOST:PORT for the plain HTTP datastore provider"
				);
				built.Text(
					"server.datastore-http-host",
					defaults.HttpDataStore.Host,
					"HTTP Host header for the datastore provider"
				);
				built.Text(
					"server.datastore-http-prefix",
					defaults.HttpDataStore.TargetPrefix,
					"HTTP target prefix ending in /"
				);
				built.Text(
					"server.datastore-http-authorization",
					defaults.HttpDataStore.Authorization,
					"Optional complete Authorization header value"
				);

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
		if (!engine::core::Flags::Has("server.tick-rate")) {
			return options;
		}

		using engine::core::Flag;

		options.TickRate = Flag("server.tick-rate").Number();
		options.PhysicsTickRate = Flag("server.physics-tick-rate").Number();
		options.ReplicationTickRate = Flag("server.replication-tick-rate").Number();
		options.Upscale = {
			.Upscaler = std::string(Flag("server.upscaler").Text()),
			.RenderScale = std::string(Flag("server.render-scale").Text()),
			.Target = std::string(Flag("server.upscale-target").Text()),
			.Sharpness = std::string(Flag("server.upscale-sharpness").Text()),
		};
		engine::scene::UpscaleOptions tried;
		if (const std::string wrong = engine::scene::ApplyUpscaleWords(tried, options.Upscale);
			!wrong.empty()) {
			ENGINE_WARN("server settings: {}; the worlds keep their own upscaling", wrong);
			options.Upscale = {};
		}
		options.Entities = static_cast<uint32_t>(Flag("server.entities").Integer());
		options.Unpaced = Flag("server.unpaced").Boolean();
		options.Chatter = Flag("server.chatter").Boolean();

		options.ManageWorldLifetime = Flag("server.manage-world-lifetime").Boolean();
		options.IdleCloseSeconds = Flag("server.idle-close-seconds").Number();
		if (const std::string_view mode = Flag("server.idle-sleep").Text(); mode == "never") {
			options.IdleSleepMode = engine::world::IdleSleep::Never;
		} else if (mode == "immediate") {
			options.IdleSleepMode = engine::world::IdleSleep::Immediate;
		} else if (mode == "timeout") {
			options.IdleSleepMode = engine::world::IdleSleep::Timeout;
		} else {
			// **Named rather than defaulted**, for `engine.log-level`'s reason: a
			// misspelling that silently means `timeout` is a 24/7 server that
			// suspends after five minutes and a deployment that thinks it said
			// otherwise.
			ENGINE_WARN("server.idle-sleep: '{}' is not timeout, never or immediate; using timeout", mode);
		}

		options.Listening = Flag("server.listen").Boolean();
		options.ListenPort = static_cast<uint16_t>(Flag("server.listen-port").Integer());
		options.MaximumClients = static_cast<uint32_t>(Flag("server.max-clients").Integer());
		options.MaximumViewers = static_cast<uint32_t>(Flag("server.max-viewers").Integer());
		options.Advertise = Flag("server.advertise").Boolean();
		options.SessionName = std::string(Flag("server.session-name").Text());
		options.SessionSecret = std::string(Flag("server.session-key").Text());
		options.RendezvousAddress = std::string(Flag("server.rendezvous").Text());
		if (const std::optional<engine::net::WireMode> mode =
				engine::net::ParseWireMode(Flag("server.transport").Text())) {
			options.Transport = *mode;
		} else {
			// **Named rather than defaulted**, the position `server.idle-sleep`
			// and `server.content-mode` both take: a misspelling that silently
			// means `quic` is a deployment that thinks it said otherwise, and
			// the clients that then cannot join look like a firewall problem.
			ENGINE_WARN(
				"server.transport: '{}' is not quic, datagram or both; using quic",
				Flag("server.transport").Text()
			);
			options.Transport = engine::net::WireMode::Quic;
		}
		options.IdentityKey = std::string(Flag("server.identity-key").Text());
		const std::span<const std::string> pages = Flag("server.page-origins").Items();
		options.PageOrigins.assign(pages.begin(), pages.end());
		options.PageWebTransport = Flag("server.page-webtransport").Boolean();
		const std::span<const std::string> admitted = Flag("server.admitted-keys").Items();
		options.AdmittedKeys.assign(admitted.begin(), admitted.end());

		options.ProfilePath = std::filesystem::path(Flag("server.profile-out").Text());
		options.ProfileWindowTicks =
			static_cast<uint64_t>(std::max<int64_t>(0, Flag("server.profile-window").Integer()));

		options.MetricsReportSeconds = std::max(0.0, Flag("server.metrics-every").Number());

		options.ControlPort = static_cast<int>(Flag("server.control-port").Integer());
		options.DashboardPort = static_cast<int>(Flag("server.dashboard-port").Integer());
		options.DataFactory = Flag("server.data-factory").Boolean();

		options.ContentStore = std::filesystem::path(Flag("server.content-store").Text());
		options.ContentPort = static_cast<uint16_t>(Flag("server.content-port").Integer());
		options.ContentPublicHost = std::string(Flag("server.content-public-host").Text());
		options.ContentGrantKey = std::string(Flag("server.content-grant-key").Text());
		const Flag contentMode("server.content-mode");
		options.ContentDeliveryConfigured = contentMode.Source() != engine::core::FlagSource::Default;
		if (const std::optional<ContentMode> mode = ContentModeOf(contentMode.Text())) {
			options.ContentDelivery = *mode;
		} else {
			// **Named rather than defaulted**, the same position `server.idle-sleep`
			// takes: a misspelling that silently means `relay` is a deployment that
			// believes it redirected and is quietly paying for every byte.
			ENGINE_WARN(
				"server.content-mode: '{}' is not relay or redirect; using relay",
				Flag("server.content-mode").Text()
			);
		}
		// **The span is taken off a named flag rather than a temporary**, which
		// is `-Wdangling-reference` and is the warning that made `ci` uncompilable
		// twice inside v0.15 - see `RUNNING.md`. The items live in the table, not
		// in the handle, and the compiler cannot see that.
		const Flag configured("server.content-sources");
		const std::span<const std::string> sources = configured.Items();
		options.ContentSources.assign(sources.begin(), sources.end());
		options.ContentPublisherKey = std::string(Flag("server.content-publisher-key").Text());
		options.AllowPackageHttp = Flag("server.allow-package-http").Boolean();

		options.Worlds = static_cast<uint32_t>(Flag("server.worlds").Integer());
		options.WorldsPerHost = static_cast<uint32_t>(Flag("server.worlds-per-host").Integer());
		options.HostProgram = std::filesystem::path(Flag("server.host-program").Text());
		options.AcceptHostsPort = static_cast<int>(Flag("server.accept-hosts").Integer());
		options.JoinAddress = std::string(Flag("server.join").Text());
		options.HostKey = std::string(Flag("server.host-key").Text());
		options.HostAddress = std::string(Flag("server.host-address").Text());
		options.GatherHosts =
			static_cast<uint32_t>(std::max<int64_t>(1, Flag("server.gather-hosts").Integer()));
		options.SpawnHostsAfterSeconds = Flag("server.spawn-hosts-after").Number();
		options.CheckpointSeconds = Flag("server.checkpoint-seconds").Number();
		options.CellSpill.Root = std::filesystem::path(Flag("server.cell-spill-directory").Text());
		options.CellSpill.MaximumBytes =
			engine::world::CellSpillBytes(Flag("server.cell-spill-megabytes").Integer());
		options.Processes = static_cast<uint32_t>(Flag("server.processes").Integer());
		options.AssetsDirectory = std::filesystem::path(Flag("server.assets-directory").Text());
		const Flag dataStoreProvider("server.datastore-provider");
		const Flag dataStoreRoot("server.datastore-root");
		const Flag dataStoreBackend("server.datastore-backend");
		const Flag dataStoreEnvironment("server.datastore-environment");
		const Flag dataStoreHttpEndpoint("server.datastore-http-endpoint");
		const Flag dataStoreHttpHost("server.datastore-http-host");
		const Flag dataStoreHttpPrefix("server.datastore-http-prefix");
		const Flag dataStoreHttpAuthorization("server.datastore-http-authorization");
		options.DataStoreConfigured =
			dataStoreProvider.Source() != engine::core::FlagSource::Default ||
			dataStoreRoot.Source() != engine::core::FlagSource::Default ||
			dataStoreBackend.Source() != engine::core::FlagSource::Default ||
			dataStoreEnvironment.Source() != engine::core::FlagSource::Default ||
			dataStoreHttpEndpoint.Source() != engine::core::FlagSource::Default ||
			dataStoreHttpHost.Source() != engine::core::FlagSource::Default ||
			dataStoreHttpPrefix.Source() != engine::core::FlagSource::Default ||
			dataStoreHttpAuthorization.Source() != engine::core::FlagSource::Default;

		if (const auto provider = engine::datastore::ProviderOf(dataStoreProvider.Text())) {
			options.DataStoreProvider = *provider;
		} else {
			ENGINE_WARN(
				"server.datastore-provider: '{}' is not file or http; using file", dataStoreProvider.Text()
			);
		}
		options.DataStoreRoot = std::filesystem::path(dataStoreRoot.Text());
		if (const auto backend = engine::datastore::BackendOf(dataStoreBackend.Text())) {
			options.DataStoreBackend = *backend;
		} else {
			ENGINE_WARN(
				"server.datastore-backend: '{}' is not binary or sqlite; using binary",
				dataStoreBackend.Text()
			);
		}
		if (const auto environment = engine::world::SharedStoreEnvironmentOf(dataStoreEnvironment.Text())) {
			options.DataStoreEnvironment = *environment;
		} else {
			ENGINE_WARN(
				"server.datastore-environment: '{}' is not mock or live; using live",
				dataStoreEnvironment.Text()
			);
		}
		if (const auto endpoint = engine::net::Endpoint::Parse(dataStoreHttpEndpoint.Text())) {
			options.HttpDataStore.Server = *endpoint;
		} else if (options.DataStoreProvider == engine::datastore::Provider::Http) {
			ENGINE_WARN(
				"server.datastore-http-endpoint: '{}' is not a numeric endpoint", dataStoreHttpEndpoint.Text()
			);
		}
		options.HttpDataStore.Host = std::string(dataStoreHttpHost.Text());
		options.HttpDataStore.TargetPrefix = std::string(dataStoreHttpPrefix.Text());
		options.HttpDataStore.Authorization = std::string(dataStoreHttpAuthorization.Text());

		return options;
	}

	void DeclareUpscaleOptions(engine::core::Arguments &arguments) {
		arguments.Value(
			"upscaler", "NAME", "Ask clients to upscale with None, Temporal, FSR1, FSR2, Neural or DLSS"
		);
		arguments.Value(
			"render-scale", "PART", "Ask clients to draw this part of each side: auto, or 25% to 100%"
		);
		arguments.Value(
			"upscale-target", "LINES", "Ask clients to build up to window, 720p, 1080p, 1440p or 2160p"
		);
		arguments.Value("upscale-sharpness", "N", "Ask clients to sharpen the upscaled picture, 0 to 1");
	}

	bool
	ReadUpscaleOptions(const engine::core::Arguments &arguments, UpscaleWords &words, std::string &error) {
		for (const auto &[option, word] : UPSCALE_WORDS)
			if (const auto said = arguments.Get(option)) words.*word = std::string(*said);
		engine::scene::UpscaleOptions tried;
		error = engine::scene::ApplyUpscaleWords(tried, words);
		return error.empty();
	}

	std::vector<std::string> UpscaleArguments(const UpscaleWords &words) {
		std::vector<std::string> arguments;
		for (const auto &[option, word] : UPSCALE_WORDS) {
			if ((words.*word).empty()) continue;
			arguments.push_back("--" + std::string(option));
			arguments.push_back(words.*word);
		}
		return arguments;
	}
}
